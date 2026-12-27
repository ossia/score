#pragma once
#include <Scenario/Application/TakeHost.hpp>

namespace Recording
{
//! The Record entries of a process which can hold takes: the processes
//! selected or armed, and the addresses selected in the explorer, into it
class RecordTakeHostMenu final : public Scenario::TakeHostMenu
{
  SCORE_CONCRETE("5d1f0b6a-90a5-4d5c-8f43-0e6b8f1b7c29")
public:
  void setupMenu(
      QMenu& menu, const Process::ProcessModel& host, TimeVal date,
      const std::optional<Selection>& selection, const Process::Context& ctx) const override;
  void setupIntervalMenu(
      QMenu& menu, const Scenario::IntervalModel& interval,
      const std::optional<Selection>& selection, const Process::Context& ctx) const override;
};
}
