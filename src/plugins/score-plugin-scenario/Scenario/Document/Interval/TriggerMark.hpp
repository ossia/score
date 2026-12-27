#pragma once
#include <State/Expression.hpp>

#include <Process/Scene/Scene.hpp>

#include <QString>

#include <score_plugin_scenario_export.h>

#include <functional>

class QPainter;
class QObject;
class QPointF;
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;

//! How the trigger of a scene or of a clip is shown
enum class TriggerLook : uint8_t
{
  None,
  //! There is one, and nothing plays
  Set,
  Armed,
  Fired,
  //! One of its addresses does not exist
  Broken
};

//! Costs a search of the addresses in the document when nothing plays: to be
//! kept, until ScriptableTreeBase::referencesChanged.
SCORE_PLUGIN_SCENARIO_EXPORT TriggerLook triggerLook(
    const State::Expression& trigger, Process::TriggerState state,
    const score::DocumentContext& ctx);
SCORE_PLUGIN_SCENARIO_EXPORT TriggerLook
triggerLook(const IntervalModel& interval, const Process::Scene& scene);

//! That of all the scenes of an interval: what matters the most
SCORE_PLUGIN_SCENARIO_EXPORT TriggerLook triggerLook(const IntervalModel& interval);

//! Calls f when what one of these holds may exist now, or not anymore
SCORE_PLUGIN_SCENARIO_EXPORT void onTriggerAddressesChanged(
    const score::DocumentContext& ctx, const QObject& receiver,
    std::function<void(const QObject* holder)> f);

//! The expression, and what is wrong with it. Empty without a trigger.
SCORE_PLUGIN_SCENARIO_EXPORT QString triggerHelp(
    const State::Expression& trigger, TriggerLook look,
    const score::DocumentContext& ctx);

inline constexpr double trigger_mark_width = 13.;
//! The trigger of a sync, small
SCORE_PLUGIN_SCENARIO_EXPORT void
paintTriggerMark(QPainter& p, QPointF center, TriggerLook look);
}
