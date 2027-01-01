#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <Scenario/Inspector/Interval/IntervalInspectorParts.hpp>

#include <Clips/Launcher/LauncherModel.hpp>

#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/InspectorWidgetFactoryInterface.hpp>

#include <score/widgets/FormRows.hpp>

#include <optional>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;

namespace Clips
{
class VolumeSpinBox;
}

namespace Clips::Launcher
{
//! One clip, or all those which are selected at once.
class ClipInspectorFactory final : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("3a5a1f0e-6d5c-4c43-9a4f-7f4f3a5c0b9e")

  QWidget* make(
      const InspectedObjects& objects, const score::DocumentContext& ctx,
      QWidget* parent) const override;
  bool matches(const InspectedObjects& objects) const override;
};

//! The fields of a clip of a launcher, in the inspector of its interval
class ClipInspectorExtension final : public Scenario::IntervalInspectorExtension
{
  SCORE_CONCRETE("d2f0c1b4-7a0e-4b3a-9d1c-5e2b8a7c4f22")

  bool matches(const Scenario::IntervalModel& interval) const override;
  QString kind() const override;
  void setup(
      const Scenario::IntervalModel& interval,
      const Scenario::IntervalInspectorParts& parts) const override;
};

//! The lanes
class InspectorWidget final
    : public Process::InspectorWidgetDelegate_T<Clips::Launcher::Model>
{
public:
  InspectorWidget(
      const Model& launcher, const score::DocumentContext& ctx, QWidget* parent);

private:
  struct LaneRow
  {
    Id<Lane> id;
    QLabel* title{};
    QLineEdit* name{};
    VolumeSpinBox* gain{};
    QCheckBox* ignores{};
    std::optional<Lane> shown;

    void show(const Lane& lane);
  };
  void showLanes();
  void addLaneRows(LaneRow& row);

  const score::DocumentContext& m_context;
  Inspector::Layout* m_form{};
  //! In the order of their rows, which are the last ones of the form
  std::vector<LaneRow> m_rows;
  std::optional<Inspector::FormRows> m_lanes;
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<Model, InspectorWidget>
{
  SCORE_CONCRETE("b1f7a4cc-2d3c-4d2e-a0d5-3b0f8f6b5a17")

  QWidget* makeProcess(
      const Process::ProcessModel& process, const score::DocumentContext& ctx,
      QWidget* parent) const override;
};
}
