#include "DropPortInScenario.hpp"

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <Scenario/DialogWidget/PickProcess.hpp>

#include <Automation/AutomationModel.hpp>
#include <Dataflow/PortItem.hpp>

#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
namespace Dataflow
{
DropPortInScenario::DropPortInScenario() { }

namespace
{
//! An automation made for a control draws its values; one that cannot, for a
//! control without a finite range, is not made.
bool setupForPort(
    Process::ProcessModel& proc, const Process::Port& from, score::Dispatcher& disp)
{
  auto ctrl = qobject_cast<const Process::ControlInlet*>(&from);
  auto autom = qobject_cast<Automation::ProcessModel*>(&proc);
  if(ctrl && autom)
    return setupAutomationOf(
        *ctrl, *autom, [&](score::Command* cmd) { disp.submit(cmd); });
  return true;
}
}

bool DropPortInScenario::canDrop(const QMimeData& mime) const noexcept
{
  return mime.hasFormat(score::mime::port()) && Dataflow::PortItem::clickedPort;
}

bool DropPortInScenario::drop(
    const Scenario::ScenarioPresenter& pres, QPointF pos, const QMimeData& mime)
{
  if(!canDrop(mime))
    return false;

  // A cable let go of in the emptiness of a scenario: what can be cabled to
  // the port, as Tab on it offers, in a new box there.
  Scenario::pickProcessForPortInNewBox(
      pres.context().context, pres.model(), pres.toScenarioPoint(pos),
      Dataflow::PortItem::clickedPort->port(), setupForPort);
  return true;
}

bool DropPortInInterval::canDrop(
    const score::DocumentContext&, const Scenario::IntervalModel&,
    const QMimeData& mime) const
{
  return mime.hasFormat(score::mime::port()) && Dataflow::PortItem::clickedPort;
}

bool DropPortInInterval::drop(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
    QPointF p, const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::port()))
    return false;

  const auto base_port = Dataflow::PortItem::clickedPort;
  if(!base_port)
    return false;

  // A cable let go of in the interval, away from any port: what can be cabled
  // to it, as Tab on the port offers, goes where it was dropped. The drop
  // position is the one of the node view; elsewhere (a box in the timeline)
  // there is none.
  std::optional<QPointF> nodePos;
  if(!p.isNull())
    nodePos = p;

  Scenario::pickProcessForPort(
      ctx, interval, base_port->port(), nodePos, setupForPort);
  return true;
}

}
