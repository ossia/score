#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <EffectSequencer/Model.hpp>

#include <nano_observer.hpp>
#include <score_plugin_nodal_export.h>

class QCheckBox;
class QComboBox;
class QSpinBox;

namespace EffectSequencer
{
class LevelSpinBox;

//! The settings of the lane which is selected: its header has none of them.
class SCORE_PLUGIN_NODAL_TEST_EXPORT InspectorWidget final
    : public Process::InspectorWidgetDelegate_T<Model>
    , public Nano::Observer
{
public:
  InspectorWidget(
      const Model& model, const score::DocumentContext& ctx, QWidget* parent);
  ~InspectorWidget() override;

private:
  template <typename F>
  void editLane(int32_t id, F f);
  template <typename F>
  void editSteps(int32_t id, int pattern, F f);
  void showLanes();
  void showLane(int32_t id);

  const score::DocumentContext& m_context;
  Inspector::Layout* m_form{};
  QComboBox* m_lane{};
  LevelSpinBox* m_mix{};
  LevelSpinBox* m_pan{};
  LevelSpinBox* m_volume{};
  QComboBox* m_plays{};
  QComboBox* m_cut{};
  QSpinBox* m_length{};
  QSpinBox* m_division{};
  QCheckBox* m_solo{};
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<Model, InspectorWidget>
{
  SCORE_CONCRETE("5c0f3a0e-9b0f-4d0c-8f5e-6f7b1c2d9a41")
};
}
