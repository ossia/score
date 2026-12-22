// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MiniScenarioView.hpp"

#include <Process/Schematic.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <QPainter>

#include <algorithm>

namespace Scenario
{

MiniScenarioView::MiniScenarioView(const ProcessModel& sc, QGraphicsItem* p)
    : MiniLayer{p}
    , m_scenario{sc}
{
  m_scenario.intervals.added.connect<&MiniScenarioView::on_elementChanged>(this);
  m_scenario.intervals.removed.connect<&MiniScenarioView::on_elementChanged>(this);

  connect(
      &m_scenario, &Scenario::ProcessModel::intervalMoved, this, [this] { update(); });
  connect(&m_scenario, &Process::ProcessModel::loopsChanged, this, [this] { update(); });
  connect(&m_scenario, &Process::ProcessModel::loopDurationChanged, this, [this] {
    update();
  });
  connect(&m_scenario, &Process::ProcessModel::startOffsetChanged, this, [this] {
    update();
  });
}

namespace
{
//! A box and each of its slots with what it shows, drawn small. Opaque, as
//! boxes over one another are in the timeline: the one in front hides the
//! others instead of blending with them, and an edge sets it apart.
void paintBox(
    QPainter& p, const Scenario::IntervalModel& c, double x, double y, double w,
    double vscale)
{
  const auto& skin = Process::Style::instance();
  double rack = 0.;
  for(const Slot& slot : c.smallView())
    rack += slot.height + SlotHeader::headerHeight() + SlotFooter::footerHeight();
  const QRectF box{x, y, w, std::max(rack * vscale, 1.)};

  const auto& col = c.metadata().getColor();
  const bool defaultColor = &col.getBrush() == &skin.IntervalDefaultBackground();
  QColor tint = defaultColor ? skin.IntervalHeaderText().color() : col.getBrush().color();
  tint.setAlphaF(defaultColor ? 0.15 : 0.35);
  p.fillRect(box, VerticalMinimap::bandColor());
  p.fillRect(box, tint);

  double slotY = y;
  for(const Slot& slot : c.smallView())
  {
    slotY += SlotHeader::headerHeight() * vscale;
    const QRectF body{x, slotY, w, std::max(slot.height * vscale, 1.)};
    // What the slot shows: its front process, else its first
    std::optional<Id<Process::ProcessModel>> id;
    if(slot.frontProcess)
      id = *slot.frontProcess;
    else if(!slot.processes.empty())
      id = slot.processes.front();
    if(id)
      if(auto proc = c.processes.find(*id); proc != c.processes.end())
      {
        if(slot.nodal)
          Process::paintSchematicBlock(p, *proc, body);
        else
          Process::paintSchematic(p, *proc, body, c.duration.defaultDuration());
      }
    slotY = body.bottom() + SlotFooter::footerHeight() * vscale;
  }

  // The edge, when it leaves something to see inside
  if(box.width() >= 4. && box.height() >= 4.)
  {
    const QColor edge = skin.MinimapBackground().color();
    p.fillRect(QRectF{box.left(), box.top(), 1., box.height()}, edge);
    p.fillRect(QRectF{box.right() - 1., box.top(), 1., box.height()}, edge);
    p.fillRect(QRectF{box.left(), box.bottom() - 1., box.width(), 1.}, edge);
  }
}
}

void MiniScenarioView::paint_impl(QPainter* p) const
{
  const auto& skin = Process::Style::instance();
  const double vscale = verticalScale();
  if(vscale <= 0.)
  {
    // Compact: every interval in a strip 12 px high
    constexpr double h = 12.;
    for(const Scenario::IntervalModel& c : m_scenario.intervals)
    {
      const auto& col = c.metadata().getColor();
      if(&col.getBrush() == &skin.IntervalDefaultBackground())
        p->setPen(skin.MiniScenarioPen(skin.IntervalHeaderText()));
      else
        p->setPen(skin.MiniScenarioPen(col.getBrush()));

      const auto def = c.duration.defaultDuration().toPixels(zoom());
      const auto st = c.date().toPixels(zoom());
      const auto y = 1. + c.heightPercentage() * h;
      p->drawLine(QPointF{st, y}, QPointF{st + def, y});
    }
    return;
  }

  // The layer's whole height, each interval at its height in it as in the
  // timeline, with its box below. In the timeline's order: the lines, the
  // boxes over them, then what is selected.
  const auto hasBox = [](const Scenario::IntervalModel& c) {
    return c.smallViewVisible() && !c.smallView().empty();
  };
  const auto paint = [&](const Scenario::IntervalModel& c) {
    const auto def = c.duration.defaultDuration().toPixels(zoom());
    const auto x = c.date().toPixels(zoom());
    const auto y = c.heightPercentage() * height();
    if(hasBox(c))
      paintBox(*p, c, x, y, std::max(def, 1.), vscale);
    p->setPen(skin.MiniScenarioPen(
        c.selection.get() ? skin.IntervalSelected() : skin.IntervalBase()));
    p->drawLine(QPointF{x, y}, QPointF{x + def, y});
  };
  const auto paintAll = [&] {
    for(const Scenario::IntervalModel& c : m_scenario.intervals)
      if(!c.selection.get() && !hasBox(c))
        paint(c);
    for(const Scenario::IntervalModel& c : m_scenario.intervals)
      if(!c.selection.get() && hasBox(c))
        paint(c);
    for(const Scenario::IntervalModel& c : m_scenario.intervals)
      if(c.selection.get())
        paint(c);
  };

  // From its start offset, and once per loop up to the end of its interval, as
  // the timeline shows it
  const double shift = -m_scenario.startOffset().toPixels(zoom());
  const auto parent = qobject_cast<const Scenario::IntervalModel*>(m_scenario.parent());
  const TimeVal whole = parent ? parent->duration.defaultDuration() : TimeVal::zero();
  const TimeVal loop = m_scenario.loopDuration();
  if(!m_scenario.loops() || loop <= TimeVal::zero() || loop >= whole)
  {
    p->translate(shift, 0.);
    paintAll();
    p->translate(-shift, 0.);
    return;
  }

  const double period = loop.toPixels(zoom());
  const double end = std::min(whole.toPixels(zoom()), width());
  // Bounded: tiny loops over a long interval are drawn as one block
  if(period < 2.)
  {
    Process::paintSchematicBlock(*p, m_scenario, QRectF{0., 0., end, height()});
    return;
  }
  for(double x = 0.; x < end; x += period)
  {
    p->save();
    p->setClipRect(
        QRectF{x, 0., std::min(period, end - x), height()}, Qt::IntersectClip);
    p->translate(x + shift, 0.);
    paintAll();
    p->restore();
  }
}
}
