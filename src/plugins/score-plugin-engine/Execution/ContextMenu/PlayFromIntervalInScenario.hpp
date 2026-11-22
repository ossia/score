#pragma once
#include <Process/TimeValue.hpp>

#include <score_plugin_engine_export.h>

#include <Scenario/Document/Graph.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QPointer>

namespace Execution
{
struct Context;
class BaseScenarioElement;
/**
 * @brief Sets the execution engine to play only the required parts.
 */
struct SCORE_PLUGIN_ENGINE_TEST_EXPORT PlayFromIntervalScenarioPruner
{
  PlayFromIntervalScenarioPruner(
      const Scenario::ScenarioInterface& scenar, Scenario::IntervalModel& interval,
      TimeVal time);

  //! Null when the scenario is not a Scenario process, or is gone
  QPointer<const Scenario::ProcessModel> scenar;
  QPointer<Scenario::IntervalModel> interval;
  TimeVal time;

  ossia::hash_set<Scenario::IntervalModel*> intervalsToKeep() const;

  bool toRemove(
      const ossia::hash_set<Scenario::IntervalModel*>& toKeep,
      Scenario::IntervalModel& cst) const;

  void operator()(const Context& exec_ctx, const BaseScenarioElement& bs);
};
}
