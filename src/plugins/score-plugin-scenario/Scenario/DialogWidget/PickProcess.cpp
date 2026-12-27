#include "PickProcess.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionStack.hpp>

#include <QCoreApplication>
#include <QCursor>
#include <QTimer>
#include <QPointer>

namespace Scenario
{
void pickProcess(
    const score::GUIApplicationContext& ctx, Process::ProcessFlags acceptable,
    std::function<void(const Library::PickedProcess&)> picked,
    Library::PickerOptions options)
{
  Library::ProcessPicker::open(
      ctx, acceptable, QCursor::pos(), std::move(picked), std::move(options));
}

Process::ProcessModel* addPickedProcessInNewBox(
    const score::DocumentContext& ctx, const Scenario::ProcessModel& scenario,
    const Scenario::Point& pt, const Library::PickedProcess& p)
{
  // As long as a process dropped in a scenario
  constexpr auto duration = TimeVal::fromMsecs(10000.);

  Command::Macro m{new Command::AddProcessInNewBoxMacro, ctx};
  auto& box = m.createBox(scenario, pt.date, pt.date + duration, pt.y);
  addStartOnPlayTrigger(m, startTimeSync(box, scenario));
  // Nothing is made if the process cannot be
  auto proc = addPickedProcess(m, box, p);
  if(!proc)
    return nullptr;
  m.showRack(box);
  if(const QString& name = p.preset ? p.preset->name : p.name; !name.isEmpty())
    m.submit(new Command::ChangeElementName{box, name});
  m.commit();
  return proc;
}

Process::ProcessModel* addPickedProcessAndSelect(
    const score::DocumentContext& ctx, score::AggregateCommand* macro,
    const IntervalModel& interval, const Library::PickedProcess& p,
    std::optional<QPointF> pos)
{
  Command::Macro m{macro, ctx};
  auto proc = addPickedProcess(m, interval, p, pos);
  if(!proc)
    return nullptr;
  m.commit();
  // What was just added is what the user goes on with: its inspector, Tab again...
  ctx.selectionStack.pushNewSelection({proc});
  return proc;
}

Library::PortFilter portFilter(const Process::Port& port)
{
  return {port.type(), qobject_cast<const Process::Outlet*>(&port) != nullptr};
}

AddsProcesses::~AddsProcesses() = default;

void keepPickedName(
    const Process::ProcessModel& process, const QString& name,
    const score::ApplicationContext& ctx, score::Dispatcher& disp)
{
  if(name.isEmpty() || process.metadata().touchedName())
    return;
  const auto factory
      = ctx.interfaces<Process::ProcessFactoryList>().get(process.concreteKey());
  if(!factory)
    return;
  // Some processes do not write their kind as their factory does
  const auto isKind = [kind = factory->prettyName()](const QString& str) {
    return str.compare(kind, Qt::CaseInsensitive) == 0;
  };
  if(isKind(Process::titleOf(process)) && !isKind(name))
    disp.submit(new Command::ChangeElementName<Process::ProcessModel>{process, name});
}

Process::ProcessModel* addPickedProcess(
    Command::Macro& m, const IntervalModel& interval, const Library::PickedProcess& p,
    std::optional<QPointF> pos)
{
  const QPointF at = pos ? *pos : newProcessPosition(interval);
  if(p.preset)
    return m.loadProcessFromPreset(interval, *p.preset, at);
  const auto proc = m.createProcessInNewSlot(interval, p.key, p.customData, at);
  if(proc)
  {
    score::Dispatcher_T disp{m};
    keepPickedName(*proc, p.name, interval.context().app, disp);
    m.begin(*proc);
  }
  return proc;
}

void pickProcessForPort(
    const score::DocumentContext& ctx, const IntervalModel& interval,
    const Process::Port& from, std::optional<QPointF> nodePos,
    std::function<bool(Process::ProcessModel&, const Process::Port&, score::Dispatcher&)>
        setup)
{
  // The picker stays open while the document changes, or closes. It opens
  // once the drag that let the cable go is over: a pop-up shown from inside it
  // would be closed with it.
  QPointer<const IntervalModel> itv = &interval;
  QPointer<const Process::Port> port = &from;
  const auto options = Library::PickerOptions{portFilter(from)};
  QTimer::singleShot(0, qApp, [&ctx, itv, port, nodePos, setup = std::move(setup), options] {
  if(!itv || !port)
    return;
  pickProcess(
      ctx.app, Process::ProcessFlags::SupportsTemporal,
      [&ctx, itv, port, nodePos, setup](const Library::PickedProcess& p) {
    if(!itv || !port)
      return;
    // A preset is what was chosen: setup does not get to replace it
    addProcessCabledToPort(
        ctx, *itv, *port, nodePos,
        [&](Command::Macro& m) { return addPickedProcess(m, *itv, p, QPointF{}); },
        [&](Process::ProcessModel& proc, score::Dispatcher& disp) {
      return !setup || p.preset || setup(proc, *port, disp);
    });
  }, options);
  });
}

void pickProcessForPortInNewBox(
    const score::DocumentContext& ctx, const Scenario::ProcessModel& scenario,
    const Scenario::Point& pt, const Process::Port& from,
    std::function<bool(Process::ProcessModel&, const Process::Port&, score::Dispatcher&)>
        setup)
{
  // See pickProcessForPort
  QPointer<const Scenario::ProcessModel> sc = &scenario;
  QPointer<const Process::Port> port = &from;
  const auto options = Library::PickerOptions{portFilter(from)};
  QTimer::singleShot(0, qApp, [&ctx, sc, pt, port, setup = std::move(setup), options] {
  if(!sc || !port)
    return;
  pickProcess(
      ctx.app, Process::ProcessFlags::SupportsTemporal,
      [&ctx, sc, pt, port, setup](const Library::PickedProcess& p) {
    if(!sc || !port)
      return;
    // As long as a process dropped in a scenario, and started on play like a
    // box made by a double-click: a box in the void has nothing else to start it
    constexpr auto duration = TimeVal::fromMsecs(10000.);
    Command::Macro m{new Command::AddProcessInNewBoxMacro, ctx};
    auto& box = m.createBox(*sc, pt.date, pt.date + duration, pt.y);
    addStartOnPlayTrigger(m, startTimeSync(box, *sc));
    // Nothing is made, the box neither, if it cannot be cabled to the port:
    // the macro rolls back.
    const auto proc = addPickedProcess(m, box, p);
    if(!proc)
      return;
    if(!cableNewProcessToPort(
           m, ctx, box, *proc, *port, std::nullopt,
           [&](Process::ProcessModel& created, score::Dispatcher& disp) {
      return !setup || p.preset || setup(created, *port, disp);
    }))
      return;
    m.showRack(box);
    if(const QString& name = p.preset ? p.preset->name : p.name; !name.isEmpty())
      m.submit(new Command::ChangeElementName{box, name});
    m.commit();
    ctx.selectionStack.pushNewSelection({proc});
  }, options);
  });
}
}
