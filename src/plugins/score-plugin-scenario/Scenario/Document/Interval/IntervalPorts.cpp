#include "IntervalPorts.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Dataflow/UserPorts.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <utility>

namespace Scenario
{
bool isUsed(const Process::Port& port) noexcept
{
  const auto outlet = qobject_cast<const Process::Outlet*>(&port);
  return !port.cables().empty() || port.address().isSet()
         || (outlet && !outlet->propagate());
}

bool showsPorts(const IntervalModel& interval, Process::PortType type)
{
  const auto used = [&](const auto& ports) {
    return ossia::any_of(
        ports, [&](const auto& p) { return p && p->type() == type && isUsed(*p); });
  };
  const auto has = [&](const auto& ports) {
    return ossia::any_of(ports, [&](const auto* p) { return p->type() == type; });
  };
  return used(interval.otherInlets) || used(interval.otherOutlets)
         || ossia::any_of(
             interval.processes,
             [&](const auto& p) { return has(p.inlets()) || has(p.outlets()); })
         || !Dataflow::outletsLeaving(interval, type).empty();
}

static constexpr double inlet_spacing = 12.;
//! With the arrow of what propagates
static constexpr double outlet_spacing = 17.;

IntervalPorts::IntervalPorts(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* parent,
    bool inputs, QPointF pos)
    : QGraphicsItem{parent}
    , m_interval{&interval}
    , m_context{ctx}
    , m_pos{pos}
    , m_inputs{inputs}
{
  setFlag(ItemHasNoContents);
  if(auto item = inputs             ? (interval.inlet ? add(*interval.inlet) : nullptr)
                 : interval.outlet ? add(*interval.outlet)
                                   : nullptr)
    item->setPos(pos);
  update();
  con(ctx.document.commandStack(), &score::CommandStack::stackChanged, this,
      [this] {
    if(!std::exchange(m_pending, true))
      QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
  });
}

template <typename Port>
Dataflow::PortItem* IntervalPorts::add(const Port& port)
{
  const auto factory
      = m_context.app.interfaces<Process::PortFactoryList>().get(port.concreteKey());
  return factory ? factory->makePortItem(const_cast<Port&>(port), m_context, this, this)
                 : nullptr;
}

void IntervalPorts::update()
{
  m_pending = false;
  if(!m_interval)
    return;
  auto pos = m_pos;
  for(std::size_t i = 0; i < m_others.size(); i++)
  {
    const auto show = [&](const auto& port) {
      const bool shown = port && showsPorts(*m_interval, port->type());
      auto& item = m_others[i];
      if(shown && !item)
        item = add(*port);
      else if(!shown && item)
        delete std::exchange(item, nullptr);
      if(!item)
        return;
      pos.rx() += m_inputs ? inlet_spacing : outlet_spacing;
      item->setPos(pos);
    };
    if(m_inputs)
      show(m_interval->otherInlets[i]);
    else
      show(m_interval->otherOutlets[i]);
  }
}

IntervalPorts* IntervalPorts::inHeader(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* header)
{
  return new IntervalPorts{
      interval, ctx, header, true,
      {SlotHeader::handleWidth(), Process::headerIconSize / 2. - 6.}};
}

IntervalPorts* IntervalPorts::inFooter(
    const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* footer,
    double x)
{
  return new IntervalPorts{interval, ctx, footer, false, {x, 0.}};
}
}
