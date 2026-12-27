#pragma once
#include <Scenario/Document/DisplayedElements/DisplayedElementsToolPalette/DisplayedElementsToolPaletteFactory.hpp>

namespace Scenario
{
//! For an interval whose place is given by something else than a scenario, a
//! clip: it is selected with its states, and none of them moves.
class ContentDisplayedElementsToolPaletteFactory final
    : public DisplayedElementsToolPaletteFactory
{
  SCORE_CONCRETE("69474219-c3b6-47d2-b58b-f1e4070a241d")
public:
  bool matches(const IntervalModel& interval) const override;

  std::unique_ptr<GraphicsSceneToolPalette> make(
      ScenarioDocumentPresenter& pres, DisplayedElementsPresenter& presenters,
      const IntervalModel& interval, QGraphicsItem* parent) override;
};
}
