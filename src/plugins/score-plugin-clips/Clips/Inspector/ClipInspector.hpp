#pragma once
#include <Scenario/Inspector/Interval/IntervalInspectorParts.hpp>

#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/InspectorWidgetFactoryInterface.hpp>

namespace Clips
{
class TrackClip;

class ClipInspectorFactory final : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("6f7f0b54-3f4e-4b39-8e8b-1b6a2f9f7d08")

  QWidget* make(
      const InspectedObjects& objects, const score::DocumentContext& ctx,
      QWidget* parent) const override;
  bool matches(const InspectedObjects& objects) const override;
};

//! The fields of a clip of a track, in the inspector of its interval
class ClipInspectorExtension final : public Scenario::IntervalInspectorExtension
{
  SCORE_CONCRETE("0b7d1f0c-9c55-4d5e-8b8e-6f0a2c6f3d11")

  bool matches(const Scenario::IntervalModel& interval) const override;
  QString kind() const override;
  void setup(
      const Scenario::IntervalModel& interval,
      const Scenario::IntervalInspectorParts& parts) const override;
};
}
