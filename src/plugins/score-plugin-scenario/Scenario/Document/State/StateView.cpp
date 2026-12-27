// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "StateView.hpp"

#include <score/model/Skin.hpp>

#include "StateMenuOverlay.hpp"
#include "StatePresenter.hpp"

#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/model/ColorReference.hpp>
#include <score/widgets/MimeData.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QWidget>
#include <qnamespace.h>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::StateView)
namespace Scenario
{
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, smallNonDilated, ([] {
  QPainterPath p;
  p.addEllipse({0, 0}, StateView::pointRadius, StateView::pointRadius);
  return p;
}()));
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, fullNonDilated, ([] {
  QPainterPath p;
  p.addEllipse({0, 0}, StateView::fullRadius, StateView::fullRadius);
  return p;
}()));
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, fullProcessNonDilated, ([] {
  QPainterPath p;
  p.addPolygon({
      {0, StateView::fullRadius},
      {StateView::fullRadius, 0},
      {0, -StateView::fullRadius},
      {-StateView::fullRadius, 0},
  });
  return p;
}()));
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, smallDilated, ([] {
  QPainterPath p;
  p.addEllipse(
      {0, 0}, StateView::pointRadius * StateView::dilated,
      StateView::pointRadius * StateView::dilated);
  return p;
}()));
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, fullDilated, ([] {
  QPainterPath p;
  p.addEllipse(
      {0, 0}, StateView::fullRadius * StateView::dilated,
      StateView::fullRadius * StateView::dilated);
  return p;
}()));
Q_GLOBAL_STATIC_WITH_ARGS(QPainterPath, fullProcessDilated, ([] {
  QPainterPath p;
  p.addPolygon({
      {0, StateView::fullRadius * StateView::dilated},
      {StateView::fullRadius * StateView::dilated, 0},
      {0, -StateView::fullRadius * StateView::dilated},
      {-StateView::fullRadius * StateView::dilated, 0},
  });
  return p;
}()));
static bool is_hidpi()
{
  static const bool vector_gui = score::AppContext().applicationSettings.vector_gui;
  static const bool res
      = vector_gui || (qApp->screens().front()->devicePixelRatio() > 1.5);
  return res;
}
StateView::StateView(StatePresenter& pres, QGraphicsItem* parent)
    : QGraphicsItem(parent)
    , m_presenter{pres}
    , m_dilated{}
    , m_containMessage{}
    , m_brokenReferences{}
    , m_emphasized{}
    , m_selected{}
    , m_hovered{}
    , m_hasOverlay{true}
    , m_moving{}
{
  if(!is_hidpi())
    this->setCacheMode(QGraphicsItem::CacheMode::ItemCoordinateCache);
  this->setParentItem(parent);
  this->setToolTip(QStringLiteral("State view"));

  auto& skin = score::Skin::instance();
  this->setCursor(skin.CursorMove);
  this->setZValue(ZPos::State);
  this->setAcceptDrops(true);
  this->setAcceptHoverEvents(true);
}

StateView::~StateView()
{
  delete m_overlays;
}

QRectF StateView::boundingRect() const
{
  const auto radius = m_dilated ? fullRadius * dilated : fullRadius;
  return {-radius, -radius, 2. * radius, 2. * radius};
}

QPainterPath StateView::shape() const
{
  QPainterPath p;
  if(m_dilated)
  {
    p = *smallDilated;
    if(m_containMessage)
      p |= *fullDilated;
    if(m_containProcess)
      p |= *fullProcessDilated;
  }
  else
  {
    p = *smallNonDilated;
    if(m_containMessage)
      p |= *fullNonDilated;
    if(m_containProcess)
      p |= *fullProcessNonDilated;
  }
  return p;
}

QPainterPath StateView::opaqueArea() const
{
  return shape();
}

bool StateView::contains(const QPointF& point) const
{
  return shape().contains(point);
}

void StateView::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  painter->setRenderHint(QPainter::Antialiasing, true);
  auto& skin = Process::Style::instance();
  painter->setPen(skin.NoPen());

  if(m_containMessage)
  {
    if(m_brokenReferences)
      painter->setBrush(score::Skin::instance().Warn2.main.brush);
    else if(m_sceneColor)
      painter->setBrush(m_sceneColor->brush);
    else
      painter->setBrush(skin.StateOutline());
    if(m_dilated)
      painter->drawPath(*fullDilated);
    else
      painter->drawPath(*fullNonDilated);
  }
  if(m_execPing.running())
  {
    const auto& nextPen = m_execPing.getNextPen(
        skin.StateDot().color(), skin.EventHappened().color(),
        skin.StateDot().main.pen_cosmetic);
    painter->setPen(nextPen);
    painter->setBrush(nextPen.brush());
    update();
  }
  else
  {
    auto& brush = (m_status.get() != ExecutionStatus::Editing)
                      ? m_status.stateStatusColor(skin)
                      : (m_selected ? skin.StateSelected() : skin.StateDot());

    painter->setPen(skin.StateTemporalPointPen(brush));
    painter->setBrush(brush);
  }
  if(m_dilated)
    painter->drawPath(*smallDilated);
  else
    painter->drawPath(*smallNonDilated);

  if(m_emphasized)
  {
    painter->setPen(QPen{skin.StateSelected().color(), 2.});
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(m_dilated ? *fullDilated : *fullNonDilated);
  }

#if defined(SCORE_SCENARIO_DEBUG_RECTS)
  painter->setBrush(Qt::NoBrush);
  painter->setPen(Qt::darkYellow);
  painter->drawRect(boundingRect());
#endif

  painter->setRenderHint(QPainter::Antialiasing, false);
  if(m_containProcess)
  {
    painter->setBrush(skin.StateOutline());
    if(m_dilated)
      painter->drawPath(*fullProcessDilated);
    else
      painter->drawPath(*fullProcessNonDilated);
  }
}

void StateView::setContainMessage(bool arg)
{
  m_containMessage = arg;
  update();
}

void StateView::setBrokenReferences(bool arg)
{
  if(m_brokenReferences == arg)
    return;
  m_brokenReferences = arg;
  update();
}

void StateView::setEmphasized(bool arg)
{
  if(m_emphasized == arg)
    return;
  m_emphasized = arg;
  update();
}

void StateView::setScene(const QString& name, const score::BrushSet* color)
{
  if(name.isEmpty() || !color)
  {
    delete m_sceneName;
    m_sceneName = nullptr;
    m_sceneColor = nullptr;
  }
  else
  {
    if(!m_sceneName)
    {
      m_sceneName = new score::SimpleTextItem{*color, this};
      m_sceneName->setFont(score::Skin::instance().Medium8Pt);
      m_sceneName->setPos(-fullRadius, fullRadius * dilated);
      m_sceneName->setAcceptedMouseButtons(Qt::NoButton);
    }
    m_sceneColor = color;
    m_sceneName->setColor(*color);
    m_sceneName->setText(name);
  }
  update();
}

void StateView::setContainProcess(bool arg)
{
  m_containProcess = arg;
  update();
}

void StateView::setSelected(bool b)
{
  m_selected = b;
  setDilatation(m_selected);
  setZValue(m_selected ? ZPos::SelectedState : ZPos::State);

  updateOverlay();
}

void StateView::setStatus(ExecutionStatus status)
{
  if(m_status.get() == status)
    return;
  m_status.set(status);
  if(status == ExecutionStatus::Happened)
  {
    m_execPing.start();
  }
  else
  {
    m_execPing.stop();
  }
  update();
}

void StateView::disableOverlay()
{
  m_hasOverlay = false;
  delete m_overlays;
  m_overlays = nullptr;
}

void StateView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  m_moving = false;
  if(event->button() == Qt::MouseButton::LeftButton)
    m_presenter.pressed(event->scenePos());
  event->accept();
}

void StateView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->buttons() & Qt::MiddleButton)
  {
    const auto& state = m_presenter.model();
    JSONReader r;
    copyDraggedState(r, state, score::IDocument::documentContext(state));

    if(!r.empty())
    {
      const QPointer self{this};
      auto d = new QDrag{qApp->activeWindow()};
      auto m = new QMimeData;
      m->setData(score::mime::scenariodata(), r.toByteArray());
      d->setMimeData(m);
      d->exec();
      if(!self)
        return;
    }
  }
  if(m_moving
     || (event->buttonDownScreenPos(Qt::LeftButton) - event->screenPos())
                .manhattanLength()
            > QApplication::startDragDistance())
  {
    m_moving = true;
    m_presenter.moved(event->scenePos());
  }
  event->accept();
}

void StateView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_moving = false;
  m_presenter.released(event->scenePos());
  event->accept();
}

void StateView::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = true;
  updateOverlay();
  event->accept();
}

void StateView::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = false;
  updateOverlay();
  event->accept();
}

void StateView::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  setDilatation(true);
}

void StateView::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  setDilatation(m_selected);
}

void StateView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(*event->mimeData());
  setDilatation(m_selected);
}

void StateView::setDilatation(bool val)
{
  prepareGeometryChange();
  m_dilated = val;
  this->update();
}

void StateView::updateOverlay()
{
  if(m_hasOverlay)
  {
    if(m_selected || m_hovered)
    {
      if(m_overlays)
        return;

      m_overlays = new StateOverlays{this};
    }
    else
    {
      delete m_overlays;
      m_overlays = nullptr;
    }
  }
}
}
