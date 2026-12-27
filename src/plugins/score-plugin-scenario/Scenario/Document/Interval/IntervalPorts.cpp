#include "IntervalPorts.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>

#include <score/application/GUIApplicationContext.hpp>

namespace Scenario
{
IntervalPorts::IntervalPorts(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* header)
    : QGraphicsItem{header}
{
  setFlag(ItemHasNoContents);
  const auto& factories = ctx.app.interfaces<Process::PortFactoryList>();
  double x = SlotHeader::handleWidth();
  const auto add = [&](auto& port) {
    const auto factory = factories.get(port.concreteKey());
    auto* item = factory ? factory->makePortItem(port, ctx, this, this) : nullptr;
    if(!item)
      return;
    item->setPos(x, Process::headerIconSize / 2. - 6.);
    x += static_cast<const QGraphicsItem*>(item)->boundingRect().width() - 2.;
  };
  if(interval.inlet)
    add(*interval.inlet);
  if(interval.outlet)
    add(*interval.outlet);
}
}
