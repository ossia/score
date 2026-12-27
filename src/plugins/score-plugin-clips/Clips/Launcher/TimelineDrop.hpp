#pragma once
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>

namespace Clips
{
//! Clips dragged out of a launcher or a track make tracks where they fall.
class DropClipsInInterval final : public Scenario::IntervalDropHandler
{
  SCORE_CONCRETE("0f2b7a0e-52a0-4c62-9d0b-6a7f6b2c9d51")

  bool canDrop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&,
      const QMimeData& mime) const override;
  bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
      QPointF pos, const QMimeData& mime) override;
};

//! Sounds, MIDI files and videos: in a clip, of a new track, of one for each track
//! of a MIDI file, or of the last of the interval, if the settings or the user say
//! so.
class DropFilesInTracks final : public Scenario::IntervalFileDrop
{
  SCORE_CONCRETE("1ece3046-9916-4964-be93-c96f43df3638")

  bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
      const QMimeData& mime, TimeVal date) const override;
  std::optional<BoxContent> inNewBox(
      const score::DocumentContext& ctx, const QObject& receiver,
      const QMimeData& mime) const override;
};

//! In a scenario, in a new interval.
class DropClipsInScenario final : public Scenario::GhostIntervalDropHandler
{
  SCORE_CONCRETE("d6c9a3f4-1f8e-4f1b-8a55-2f3f0f7d6e0a")
public:
  DropClipsInScenario();

private:
  bool drop(const Scenario::ScenarioPresenter& pres, QPointF pos, const QMimeData& mime)
      override;
};
}
