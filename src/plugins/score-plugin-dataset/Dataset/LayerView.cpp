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
