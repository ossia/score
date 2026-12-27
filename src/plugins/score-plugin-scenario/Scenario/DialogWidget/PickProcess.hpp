#pragma once
#include <Process/ProcessFlags.hpp>

#include <QPointF>

#include <Library/ProcessPicker.hpp>
#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>

namespace score
{
struct ApplicationContext;
struct GUIApplicationContext;
struct DocumentContext;
struct Dispatcher;
class AggregateCommand;
}
namespace Process
{
class ProcessModel;
class Port;
}
namespace Scenario
{
class IntervalModel;
class ProcessModel;
struct Point;
namespace Command
{
class Macro;
}

//! A layer view with places of its own for processes: Tab over one of them asks
//! which process goes there.
class SCORE_PLUGIN_SCENARIO_EXPORT AddsProcesses
{
public:
  virtual ~AddsProcesses();
  //! False when there is no such place there.
  virtual bool addProcessAt(QPointF scenePos) = 0;
};

//! Opens the process picker at the mouse, for the processes with one of the
//! `acceptable` flags: `picked` gets the choice, if one is made.
SCORE_PLUGIN_SCENARIO_EXPORT
void pickProcess(
    const score::GUIApplicationContext& ctx, Process::ProcessFlags acceptable,
    std::function<void(const Library::PickedProcess&)> picked,
    Library::PickerOptions options = {});

//! Names the new process as the library does, when it would only show its kind:
//! a shader, a script...
SCORE_PLUGIN_SCENARIO_EXPORT
void keepPickedName(
    const Process::ProcessModel& process, const QString& name,
    const score::ApplicationContext& ctx, score::Dispatcher& disp);

//! Adds the picked process to `interval` in a new slot, with its preset if one
//! was picked; its node goes at `pos` in the node view, or where a new one
//! goes when none is given (newProcessPosition).
SCORE_PLUGIN_SCENARIO_EXPORT
Process::ProcessModel* addPickedProcess(
    Command::Macro& m, const IntervalModel& interval, const Library::PickedProcess& p,
    std::optional<QPointF> pos = {});

//! Adds the picked process to `interval` as addPickedProcess does, in one
//! `macro` (taken over) that is committed, then selects the new process.
SCORE_PLUGIN_SCENARIO_EXPORT
Process::ProcessModel* addPickedProcessAndSelect(
    const score::DocumentContext& ctx, score::AggregateCommand* macro,
    const IntervalModel& interval, const Library::PickedProcess& p,
    std::optional<QPointF> pos = {});

//! Makes a box starting at `pt` in `scenario`, with the picked process in it,
//! and returns that process.
//! It starts when the score plays, as a state made by double-clicking does.
SCORE_PLUGIN_SCENARIO_EXPORT
Process::ProcessModel* addPickedProcessInNewBox(
    const score::DocumentContext& ctx, const Scenario::ProcessModel& scenario,
    const Scenario::Point& pt, const Library::PickedProcess& p);

//! A cable from `from` let go of over `interval`, away from any port: opens
//! the picker with what can be cabled to it, as Tab on the port does, and
//! adds the choice to `interval`, cabled to the port (addProcessCabledToPort).
//! `setup` gets the new process before it is cabled; when it returns false,
//! nothing is made.
SCORE_PLUGIN_SCENARIO_EXPORT
void pickProcessForPort(
    const score::DocumentContext& ctx, const IntervalModel& interval,
    const Process::Port& from, std::optional<QPointF> nodePos,
    std::function<bool(
        Process::ProcessModel&, const Process::Port&, score::Dispatcher&)>
        setup
    = {});

//! A cable from `from` let go of over the emptiness of `scenario`: opens the
//! picker with what can be cabled to it, and puts the choice in a new box at
//! `pt`, cabled to the port, started on play as a double-click's box.
SCORE_PLUGIN_SCENARIO_EXPORT
void pickProcessForPortInNewBox(
    const score::DocumentContext& ctx, const Scenario::ProcessModel& scenario,
    const Scenario::Point& pt, const Process::Port& from,
    std::function<bool(
        Process::ProcessModel&, const Process::Port&, score::Dispatcher&)>
        setup
    = {});

//! What a cable from `port` can go to in the picker: a port of its type, of
//! the other direction.
SCORE_PLUGIN_SCENARIO_EXPORT
Library::PortFilter portFilter(const Process::Port& port);
}
