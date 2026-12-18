#include "LayerView.hpp"

#include <score/model/Skin.hpp>

#include <QPainter>

#include <Dataset/Model.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::LayerView)

namespace Dataset
{
LayerView::LayerView(
    const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent)
    : Process::LayerView{parent}
    , m_model{m}
{
  setFlag(ItemClipsToShape, true);
  rebuild();
}

LayerView::~LayerView() = default;

void LayerView::rebuild()
{
  const auto cols = m_model.outputColumns();
  if(const auto& s = m_model.stream())
    m_plot.build(s, m_model.range(), cols);
  else
    m_plot.build(m_model.table(), m_model.range(), cols);
  update();
}

void LayerView::setScale(double pxPerNs, double periodPx)
{
  if(pxPerNs == m_pxPerNs && periodPx == m_periodPx)
    return;
  m_pxPerNs = pxPerNs;
  m_periodPx = periodPx;
  update();
}

void LayerView::setPlayhead(double ns, int64_t repetition)
{
  if(ns == m_playheadNs && repetition == m_playheadRepetition)
    return;
  m_playheadNs = ns;
  m_playheadRepetition = repetition;
  update();
}

void LayerView::setMessage(const QString& msg)
{
  if(msg == m_message)
    return;
  m_message = msg;
  update();
}

void LayerView::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const QRectF bounds = boundingRect();
  const QRectF exposed
      = p.hasClipping() ? p.clipBoundingRect().intersected(bounds) : bounds;
  if(exposed.isEmpty())
    return;

  m_plot.paint(
      p, bounds, exposed, m_pxPerNs, m_periodPx, m_playheadNs, m_playheadRepetition);

  if(m_model.stream() && m_message.isEmpty())
  {
    // Played from the file: what is drawn is an overview
    const auto& skin = score::Skin::instance();
    p.setFont(skin.Medium7Pt);
    p.setPen(skin.Gray.main.pen_cosmetic);
    QString text = tr("streaming");
    if(const auto m = m_model.streamMisses(); m > 0)
      text += tr(", %n row(s) missed", nullptr, int(std::min<int64_t>(m, INT32_MAX)));
    p.drawText(bounds.adjusted(4., 2., -4., -2.), Qt::AlignRight | Qt::AlignTop, text);
  }

  if(!m_message.isEmpty())
  {
    const auto& skin = score::Skin::instance();
    p.setFont(skin.Medium10Pt);
    p.setPen(
        m_model.status() == ProcessModel::Status::Error ? skin.Warn1.main.pen_cosmetic
                                                        : skin.Gray.main.pen_cosmetic);
    p.drawText(
        bounds.adjusted(4., 4., -4., -4.), Qt::AlignCenter | Qt::TextWordWrap, m_message);
  }
}
}
