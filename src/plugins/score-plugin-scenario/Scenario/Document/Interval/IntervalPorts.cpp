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
IntervalPorts::IntervalPorts(QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
  setFlag(ItemHasNoContents);
}

template <typename Port>
void IntervalPorts::add(const Port& port, const Process::Context& ctx, QPointF pos)
{
  const auto factory
      = ctx.app.interfaces<Process::PortFactoryList>().get(port.concreteKey());
  if(auto* item
     = factory ? factory->makePortItem(const_cast<Port&>(port), ctx, this, this) : nullptr)
    item->setPos(pos);
}

IntervalPorts* IntervalPorts::inHeader(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* header)
{
  const auto res = new IntervalPorts{header};
  if(interval.inlet)
    res->add(
        *interval.inlet, ctx,
        {SlotHeader::handleWidth(), Process::headerIconSize / 2. - 6.});
  return res;
}

IntervalPorts* IntervalPorts::inFooter(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* footer,
    double x)
{
  const auto res = new IntervalPorts{footer};
  if(interval.outlet)
    res->add(*interval.outlet, ctx, {x, 0.});
  return res;
}
}
