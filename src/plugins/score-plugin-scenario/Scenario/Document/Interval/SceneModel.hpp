#pragma once
#include <Process/Instantiations.hpp>
#include <Process/Process.hpp>
#include <Process/Scene/Scene.hpp>

#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/selection/Selectable.hpp>

#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace Scenario
{
class IntervalModel;

//! A scene of an interval as an object, with the same id: what is selected to edit it,
//! and where the processes that run each time it starts are. Its settings are those of
//! IntervalModel::sceneSettings().
class SCORE_PLUGIN_SCENARIO_EXPORT SceneModel final : public IdentifiedObject<SceneModel>
{
  W_OBJECT(SceneModel)
public:
  SceneModel(const Id<SceneModel>& id, IntervalModel& interval);
  ~SceneModel() override;

  [[nodiscard]] const IntervalModel& interval() const noexcept;
  [[nodiscard]] Id<Process::Scene> scene() const noexcept
  {
    return Id<Process::Scene>{id().val()};
  }
  //! Null once the interval does not have it any more
  [[nodiscard]] const Process::Scene* settings() const noexcept;

  Selectable selection{this};
  score::EntityMap<Process::ProcessModel, true> processes;
};
}

Q_DECLARE_METATYPE(Id<Scenario::SceneModel>)
W_REGISTER_ARGTYPE(Id<Scenario::SceneModel>)
