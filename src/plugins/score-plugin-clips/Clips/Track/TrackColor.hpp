#pragma once
#include <Scenario/Application/ProcessAddedHandler.hpp>

namespace Clips
{
//! The first track made in an interval has the color of the interval, each of the
//! next ones a color of its own.
class ColorAdded final : public Scenario::ProcessAddedHandler
{
  SCORE_CONCRETE("f3c6e9f3-b542-489c-8039-06ed647428e6")
  void created(
      Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
      std::span<const Process::ProcessModel* const> processes) const override;
};
}
