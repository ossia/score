#pragma once
#include <Scenario/Commands/Interval/ResizeInterval.hpp>

namespace Clips
{
//! The content of a clip changes length by itself: neither the window of the
//! clip nor its neighbours follow.
class ClipResizer final : public Scenario::IntervalResizer
{
  SCORE_CONCRETE("e0a3f6b4-0d0b-4a27-9b54-6f0d2b0a5f43")

  bool matches(const Scenario::IntervalModel& itv) const noexcept override;
  score::Command* make(
      const Scenario::IntervalModel& itv, TimeVal duration, ExpandMode mode,
      LockMode lock) const noexcept override;
  void update(
      score::Command& cmd, const Scenario::IntervalModel& itv, TimeVal duration,
      ExpandMode mode, LockMode lock) const noexcept override;
};
}
