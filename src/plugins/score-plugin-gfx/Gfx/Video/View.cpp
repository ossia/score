#include "View.hpp"

#include <Process/Style/ScenarioStyle.hpp>

#include <Gfx/Video/Process.hpp>
#include <Video/Thumbnailer.hpp>

#include <score/graphics/GraphicsItem.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ThreadPool.hpp>
#include <score/tools/std/Invoke.hpp>

#include <ossia/detail/closest_element.hpp>
#include <ossia/detail/flicks.hpp>

#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMimeData>
#include <QPainter>

namespace Gfx::Video
{

View::View(const Model& model, QGraphicsItem* parent)
    : LayerView{parent}
    , m_model{model}
{
  this->setAcceptDrops(true);
  this->setAcceptedMouseButtons(Qt::NoButton);
  setFlag(ItemClipsToShape, true);
  con(model, &Model::pathChanged, this,
      [this, &model] { onPathChanged(model.absolutePath()); });
  con(model, &Model::startOffsetChanged, this, [this](auto) {
    m_images.clear();
    widthChanged(width());
  });
  con(model, &Model::loopDurationChanged, this, [this](auto) {
    m_images.clear();
    widthChanged(width());
  });
  con(model, &Model::loopsChanged, this, [this](auto) {
    m_images.clear();
    widthChanged(width());
  });
  onPathChanged(model.absolutePath());
}

View::~View()
{
  if(m_thumb)
  {
    // Not through run_async: releaseThread() may quit the thumbnailer's
    // thread before the queued call runs, and it would leak. A posted
    // DeferredDelete is still honoured when the thread finishes.
    m_thumb->deleteLater();

   // score::ThreadPool::instance().releaseThread();
  }
}

void View::setZoom(ZoomRatio r)
{
  if(r <= 1000)
    return;
  m_zoom = r;
  widthChanged(width());
  update();
}

void View::onPathChanged(const QString& str)
{
  auto& inst = score::ThreadPool::instance();
  QThread* oldThread{};

  if(m_thumb)
  {
    disconnect(m_thumb, &::Video::VideoThumbnailer::thumbnailReady, this, nullptr);
    oldThread = m_thumb->thread();
    m_thumb->deleteLater();
  }

  m_images.clear();

  m_thumb = new ::Video::VideoThumbnailer{str};
  if(oldThread)
    m_thumb->moveToThread(oldThread);
  else
    m_thumb->moveToThread(inst.acquireThread());

  connect(
      m_thumb, &::Video::VideoThumbnailer::thumbnailReady, this,
      [this](const int64_t req, const int64_t flicks, QImage img) {
    if(req == m_lastRequestIndex)
    {
      if(m_images.size() > 50)
      {
        auto it = m_images.upper_bound(flicks);
        if(it != m_images.end())
          m_images.erase(it);
      }
      m_images[flicks] = std::move(img);
    }
    update();
      },
      Qt::QueuedConnection);

  updateFrameSize();
}

void View::heightChanged(qreal)
{
  updateFrameSize();
}

void View::updateFrameSize()
{
  if(!m_thumb)
    return;

  const double h = height();
  if(h < 1.)
    return;

  m_frameWidth = h * m_thumb->aspectRatio();
  m_images.clear();
  m_thumb->requestHeight(h);
  widthChanged(width());
}

void View::widthChanged(qreal w)
{
  if(w < 10 || !m_thumb)
    return;

  // TODO we also have to fetch new frames if we scroll !
  const double frame_width = m_frameWidth;
  if(frame_width < 1.)
    return;

  auto view = ::getView(*this);
  if(!view)
    return;
  QPointF sceneDrawableTopLeft = view->mapToScene(-10, 0);
  QPointF sceneDrawableBottomRight
      = view->mapToScene(view->width() + 10, view->height() + 10);
  double itemDrawableLeft = this->mapFromScene(sceneDrawableTopLeft).x();
  double itemDrawableRight = this->mapFromScene(sceneDrawableBottomRight).x();

  const int count = (itemDrawableRight - itemDrawableLeft) / frame_width + 2;
  const int start = itemDrawableLeft / frame_width;

  const double flicks_advance = TimeVal::fromPixels(frame_width, m_zoom).impl;
  if(flicks_advance < ossia::flicks_per_millisecond<double>)
    return;

  const int64_t startOff = m_model.startOffset().impl;
  const int64_t loopDur = m_model.loopDuration().impl;
  const bool loops = m_model.loops() && loopDur > 0;

  QVector<int64_t> v;
  for(int i = 0; i < count; i++)
  {
    int64_t flicks = (i + start) * flicks_advance;
    if(loops)
      flicks = startOff + (flicks % loopDur);
    else
      flicks = startOff + flicks;
    // Before the media (a negative start offset delays it): no frame
    if(flicks >= 0)
      v.push_back(flicks);
  }

  m_lastRequestIndex++;
  m_thumb->requestThumbnails(m_lastRequestIndex, std::move(v));
  update();
}

void View::paint_impl(QPainter* painter) const
{
  if(m_images.empty())
    return;

  auto view = ::getView(*this);
  if(!view)
    return;
  QPointF sceneDrawableTopLeft = view->mapToScene(-10, 0);
  QPointF sceneDrawableBottomRight
      = view->mapToScene(view->width() + 10, view->height() + 10);
  double itemDrawableLeft = this->mapFromScene(sceneDrawableTopLeft).x();
  double itemDrawableRight = this->mapFromScene(sceneDrawableBottomRight).x();

  const double frame_width = m_frameWidth;
  if(frame_width < 1.)
    return;

  const int count = (itemDrawableRight - itemDrawableLeft) / frame_width + 2;
  const int start = itemDrawableLeft / frame_width;
  const double flicks_advance = TimeVal::fromPixels(frame_width, m_zoom).impl;
  if(flicks_advance < ossia::flicks_per_millisecond<double>)
    return;

  const int64_t startOff = m_model.startOffset().impl;
  const int64_t loopDur = m_model.loopDuration().impl;
  const bool loops = m_model.loops() && loopDur > 0;

  auto& images = m_images;

  auto it = images.cbegin();

  const double frame_height = height();

  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
  for(int i = 0; i < count; i++)
  {
    const int64_t rawFlicks = (start + i) * flicks_advance;
    int64_t flicks;
    if(loops)
    {
      flicks = startOff + (rawFlicks % loopDur);
      // Looped flick values are non-monotonic, restart search from beginning
      it = ossia::closest_next_element(images.cbegin(), images.cend(), flicks);
    }
    else
    {
      flicks = startOff + rawFlicks;
      it = ossia::closest_next_element(it, images.cend(), flicks);
    }
    if(flicks >= 0 && it != images.end())
    {
      const double px = TimeVal{rawFlicks}.toPixels(m_zoom);
      painter->drawImage(QRectF{px, 0., frame_width, frame_height}, it->second);
    }
  }
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  if(acceptsDrop(*event->mimeData()))
    event->accept();
  else
    Process::LayerView::dragEnterEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  if(acceptsDrop(*event->mimeData()))
  {
    dropReceived(event->pos(), *event->mimeData());
    event->accept();
  }
  else
  {
    Process::LayerView::dropEvent(event);
  }
}
}
