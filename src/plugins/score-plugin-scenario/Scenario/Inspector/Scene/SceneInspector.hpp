#pragma once
#include <Process/Scene/Scene.hpp>

#include <Inspector/InspectorWidgetFactoryInterface.hpp>

#include <score_plugin_scenario_export.h>

namespace Scenario
{
class IntervalModel;

//! Selects this scene, which shows its inspector
SCORE_PLUGIN_SCENARIO_EXPORT
void selectScene(const IntervalModel& interval, const Id<Process::Scene>& scene);

//! With only what is about this scene
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT QWidget* makeSceneInspector(
    const IdentifiedObjectAbstract& object, const IntervalModel& interval,
    const Id<Process::Scene>& scene, const score::DocumentContext& ctx, QWidget* parent);

class SceneInspectorFactory final : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("8d6a2b39-3a55-4b0b-9fd4-0d4f9c6f6c52")

  QWidget* make(
      const InspectedObjects& objects, const score::DocumentContext& ctx,
      QWidget* parent) const override;
  bool matches(const InspectedObjects& objects) const override;
};
}
