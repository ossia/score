#pragma once
#include <State/Expression.hpp>

#include <score/model/Identifier.hpp>

#include <score_plugin_scenario_export.h>

#include <optional>

class QMimeData;
namespace Device
{
struct AddressSettingsCommon;
}
namespace Process
{
struct Scene;
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;

//! What becomes true when a parameter is used: any message for an impulse, a
//! note, a text or a list, `== true` for a boolean, and for a number `>` the
//! middle of its domain, or 0 without one.
SCORE_PLUGIN_SCENARIO_EXPORT State::Expression
triggerFor(const State::Address& address, const Device::AddressSettingsCommon& settings);

//! For a parameter dragged from the device explorer, which says what it is.
//! Null for a device or a folder, and for messages and states: these only have
//! values.
SCORE_PLUGIN_SCENARIO_EXPORT std::optional<State::Expression>
draggedTrigger(const QMimeData& mime);

//! The same, or for messages an impulse of the address of the first one.
SCORE_PLUGIN_SCENARIO_EXPORT std::optional<State::Expression>
droppedExpression(const QMimeData& mime);
SCORE_PLUGIN_SCENARIO_EXPORT bool canDropExpression(const QMimeData& mime);

//! Whether these are messages, a control or processes that a scene can send.
SCORE_PLUGIN_SCENARIO_EXPORT bool canDropInSceneState(const QMimeData& mime);
//! Adds them to what the scene sends: an undo step. False if nothing was added.
SCORE_PLUGIN_SCENARIO_EXPORT bool dropInSceneState(
    const IntervalModel& interval, const Id<Process::Scene>& scene, const QMimeData& mime,
    const score::DocumentContext& ctx);

//! As the two above, with what the library has: files of messages, and processes,
//! presets, layers, snippets and files that make processes. These are added to the
//! interval in the same undo step.
SCORE_PLUGIN_SCENARIO_EXPORT bool
canDropInScene(const QMimeData& mime, const score::DocumentContext& ctx);
SCORE_PLUGIN_SCENARIO_EXPORT bool dropInScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene, const QMimeData& mime,
    const score::DocumentContext& ctx);

//! Sets the trigger of a scene, an undo step, and says it in the status bar.
SCORE_PLUGIN_SCENARIO_EXPORT void setSceneTrigger(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    State::Expression trigger);

//! In the status bar: what now launches something, and what did before.
SCORE_PLUGIN_SCENARIO_EXPORT void showTriggerSet(
    const QString& name, const State::Expression& before, const State::Expression& now,
    const score::DocumentContext& ctx);
}
