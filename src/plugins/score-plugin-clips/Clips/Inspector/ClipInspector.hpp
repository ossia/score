#pragma once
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
}
