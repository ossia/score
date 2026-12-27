#pragma once
#include <Scenario/Application/TakeHost.hpp>

namespace Clips
{
//! Takes recorded in armed tracks: a clip each.
class TrackTakes final : public Scenario::TakeHost
{
  SCORE_CONCRETE("d2a0f1b8-5c3e-4f0e-a6e9-3b7f0c1d9a24")

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool accepts(const Process::ProcessModel& proc, Process::PortType type)
      const noexcept override;
  void arm(const Process::ProcessModel& proc, bool armed,
           const score::DocumentContext& ctx) const override;
  const Scenario::IntervalModel* makeInterval(
      Scenario::Command::Macro& macro, const Process::ProcessModel& proc,
      Take take) const override;
  void filled(Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval)
      const override;
};
}
