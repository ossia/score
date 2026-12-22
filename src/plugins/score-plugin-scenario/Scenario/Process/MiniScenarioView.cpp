// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MiniScenarioView.hpp"

#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <QPainter>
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
}

void MiniScenarioView::paint_impl(QPainter* p) const
{
  auto& skin = Process::Style::instance();
  // Compact: every interval in a strip 12 px high. Otherwise the layer's
  // whole height, the interval at its height in it as in the timeline, and
  // its box below it.
  const double vscale = verticalScale();
  const auto h = vscale > 0. ? height() : 12.;
  const auto top = vscale > 0. ? 0. : 1.;

  for(const Scenario::IntervalModel& c : m_scenario.intervals)
  {
    const auto& col = c.metadata().getColor();
    const auto& brush = &col.getBrush() == &skin.IntervalDefaultBackground()
                            ? skin.IntervalHeaderText()
                            : col.getBrush();

    const auto def = c.duration.defaultDuration().toPixels(zoom());
    const auto st = c.date().toPixels(zoom());
    const auto y = top + c.heightPercentage() * h;
    if(vscale > 0. && c.smallViewVisible() && !c.smallView().empty())
    {
      double rack = 0.;
      for(const Slot& slot : c.smallView())
        rack += slot.height + SlotHeader::headerHeight() + SlotFooter::footerHeight();
      QColor fill = brush.color();
      fill.setAlphaF(0.35);
      p->fillRect(QRectF{st, y, std::max(def, 1.), std::max(rack * vscale, 1.)}, fill);
    }
    p->setPen(skin.MiniScenarioPen(brush));
    p->drawLine(QPointF{st, y}, QPointF{st + def, y});
  }
}
}
