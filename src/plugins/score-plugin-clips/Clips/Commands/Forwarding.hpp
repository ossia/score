#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <Scenario/Application/ProcessAddedHandler.hpp>

#include <score_plugin_clips_export.h>

#include <span>

namespace Scenario
{
class IntervalModel;
}
namespace Scenario::Command
{
class Macro;
}

namespace Clips
{
//! What the processes of a clip produce leaves it, whatever its kind, and what
//! its effects need comes in it: for clips made with processes in them, in the
//! same undo step. The track or the launcher gets the ports it lacks for it.
SCORE_PLUGIN_CLIPS_EXPORT void
forwardOutlets(Scenario::Command::Macro& macro, const Scenario::IntervalModel& content);

//! The same for what was added since to a clip.
class ForwardAdded final : public Scenario::ProcessAddedHandler
{
  SCORE_CONCRETE("0b9e4f1d-3c57-4d0a-a5f2-7be1d9c60a38")
  void added(
      Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
      std::span<const Process::ProcessModel* const> processes) const override;
};

//! Whether something of this type leaves the clip which has this content.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool
leaves(const Scenario::IntervalModel& content, Process::PortType type);
}
