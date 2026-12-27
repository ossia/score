#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <EffectSequencer/Model.hpp>

#include <score_plugin_nodal_export.h>

class QCheckBox;
class QComboBox;
class QSpinBox;

namespace EffectSequencer
{
class LevelSpinBox;

class SCORE_PLUGIN_NODAL_TEST_EXPORT InspectorWidget final
    : public Process::InspectorWidgetDelegate_T<Model>
{
public:
  InspectorWidget(
      const Model& model, const score::DocumentContext& ctx, QWidget* parent);
};

//! The settings of a lane, in the inspector of its graph: its header has none of them.
class SCORE_PLUGIN_NODAL_TEST_EXPORT LaneWidget final
    : public Process::InspectorWidgetDelegate_T<Model>
{
public:
  LaneWidget(
      const Model& model, const Id<Process::ProcessModel>& graph,
      const score::DocumentContext& ctx, QWidget* parent);
  ~LaneWidget() override;

private:
  template <typename F>
  void editLane(F f);
  template <typename F>
  void editSteps(int pattern, F f);
  const Lane* lane() const noexcept;
  void showLane();

  const score::DocumentContext& m_context;
  const Id<Process::ProcessModel> m_graph;
  Inspector::Layout* m_form{};
  LevelSpinBox* m_mix{};
  LevelSpinBox* m_pan{};
  LevelSpinBox* m_volume{};
  QComboBox* m_plays{};
  QCheckBox* m_restarts{};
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

class LaneInspector final : public Process::InspectorExtension
{
  SCORE_CONCRETE("e3a7d3b2-52c4-4f0e-9f0c-5f5a0e2c7d64")

  bool matches(const Process::ProcessModel& process) const override;
  QWidget* make(
      const Process::ProcessModel& process,
      const score::DocumentContext& ctx) const override;
};
}
