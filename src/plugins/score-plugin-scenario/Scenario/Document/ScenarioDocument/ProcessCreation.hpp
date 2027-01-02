#pragma once

#include <State/Address.hpp>

#include <Process/Dataflow/PortType.hpp>
#include <Process/TimeValue.hpp>

#include <score_plugin_scenario_export.h>

#include <QPointF>
#include <QSizeF>

#include <functional>
#include <optional>
#include <span>

namespace score
{
struct Dispatcher;
struct DocumentContext;
}
namespace Process
{
class Cable;
class Inlet;
class Outlet;
class Port;
class ProcessHost;
class ProcessModel;
struct Preset;
struct Context;
struct ProcessData;
}

namespace Scenario
{
class IntervalModel;
class ScenarioDocumentModel;
class ScenarioDocumentPresenter;
namespace Command
{
class Macro;
}

//! First port of that type which carries signal flow: control ports are
//! First port of that type, preferring signal ports over control ones.
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::Inlet*
firstInletOfType(const Process::ProcessModel& proc, Process::PortType type) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::Outlet*
firstOutletOfType(const Process::ProcessModel& proc, Process::PortType type) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::Outlet* firstSignalOutlet(const Process::ProcessModel& proc) noexcept;

//! What AddChildProcess gives a child, until its node is laid out
inline constexpr QSizeF newChildSize{100., 100.};

//! Where a process added to a host without a place goes: in a row, right of
//! those it has.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newChildPosition(const Process::ProcessHost& host) noexcept;

//! What an outlet says about where its signal goes once it leaves the chain.
//! Gain and pan are not part of it: outlets chained in series both apply theirs,
//! so moving them would change the level.
struct OutletRouting
{
  State::AddressAccessor address;
  std::optional<bool> propagate;
};

SCORE_PLUGIN_SCENARIO_EXPORT
OutletRouting outletRouting(const Process::Outlet& p) noexcept;

SCORE_PLUGIN_SCENARIO_EXPORT
void applyOutletRouting(
    Command::Macro& m, const Process::Outlet& to, const OutletRouting& routing);

//! Whether `proc` can be dropped on `cbl`: it has no cables yet and
//! insertProcessInCable would connect at least one of its ports.
SCORE_PLUGIN_SCENARIO_EXPORT
bool canInsertProcessInCable(
    const Process::Context& ctx, const Process::ProcessModel& proc,
    const Process::Cable& cbl);

//! Moves `nodes`, which were just added to `interval` by `m`, as one block: its
//! top-left corner at `pos`, in the node view's coordinates, or as close to it
//! as the other nodes allow.
SCORE_PLUGIN_SCENARIO_EXPORT
void placeNodesNear(
    Command::Macro& m, const IntervalModel& interval, QPointF pos,
    std::span<const Process::ProcessModel* const> nodes);

//! Insert `proc` in `cbl` when it has both an inlet and an outlet of the
//! cable's type; when only one end matches, leave the cable alone and just
//! connect that end.
SCORE_PLUGIN_SCENARIO_EXPORT
void insertProcessInCable(
    score::Dispatcher& disp, const Process::Context& ctx,
    const Scenario::ScenarioDocumentModel& model, const Process::ProcessModel& proc,
    const Process::Cable& cbl);

SCORE_PLUGIN_SCENARIO_EXPORT
void createProcessInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::ProcessData& dat, std::optional<TimeVal>,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)>,
    const Process::Cable& cbl, std::optional<QPointF> nodePos = std::nullopt);

//! Moves `proc`, an existing process, to `nodePos` or next to the cable's source
//! (into its host or interval) and inserts it in the cable. Nothing happens when it
//! cannot be inserted there (canInsertProcessInCable). `slot` when it was
//! dragged by its slot (removeEmptiedBox).
SCORE_PLUGIN_SCENARIO_EXPORT
void moveProcessInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::ProcessModel& proc, const Process::Cable& cbl,
    std::optional<QPointF> nodePos = std::nullopt, bool slot = false);

SCORE_PLUGIN_SCENARIO_EXPORT
void loadPresetInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::Preset& dat, const Process::Cable& cbl,
    std::optional<QPointF> nodePos = std::nullopt);

SCORE_PLUGIN_SCENARIO_EXPORT
void createProcessBeforePort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::ProcessData& dat,
    std::optional<TimeVal>,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)>,
    const Process::ProcessModel& parentProcess, const Process::Inlet& p);
SCORE_PLUGIN_SCENARIO_EXPORT
void loadPresetBeforePort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::Preset& dat,
    const Process::ProcessModel& parentProcess, const Process::Inlet& p);

SCORE_PLUGIN_SCENARIO_EXPORT
void createProcessAfterPort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::ProcessData& dat,
    std::optional<TimeVal>,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)>,
    const Process::ProcessModel& parentProcess, const Process::Outlet& p,
    bool tryOtherOutlets = false);
//! Places `proc`, just made in `interval` by `m`, and cables it to `from` as
//! addProcessCabledToPort does, in the same macro. False when `proc` has no
//! port to cable to `from`, or `setup` failed: nothing of the macro is to be
//! kept then.
SCORE_PLUGIN_SCENARIO_EXPORT
bool cableNewProcessToPort(
    Command::Macro& m, const score::DocumentContext& ctx,
    const Scenario::IntervalModel& interval, Process::ProcessModel& proc,
    const Process::Port& from, std::optional<QPointF> nodePos,
    const std::function<bool(Process::ProcessModel&, score::Dispatcher&)>& setup = {});

//! Adds the process that `create` makes to `interval`, cabled to `from` as Tab
//! on the port chains it: after an outlet, before an inlet.
//! Its node goes at `nodePos`, beside the cursor on the port's side, or below
//! the nodes there; without one, beside the port's node.
//! `setup` runs once it exists, before the cable is made. Nothing is made, and
//! null returned, when the process has no port to cable to `from` or `setup`
//! returns false.
SCORE_PLUGIN_SCENARIO_EXPORT
Process::ProcessModel* addProcessCabledToPort(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
    const Process::Port& from, std::optional<QPointF> nodePos,
    const std::function<Process::ProcessModel*(Command::Macro&)>& create,
    const std::function<bool(Process::ProcessModel&, score::Dispatcher&)>& setup = {});

SCORE_PLUGIN_SCENARIO_EXPORT
void loadPresetAfterPort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::Preset& dat,
    const Process::ProcessModel& parentProcess, const Process::Outlet& p,
    bool tryOtherOutlets = false);

}
