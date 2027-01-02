#pragma once
#include <Process/Commands/LoadPresetCommandFactory.hpp>

namespace Clips
{
//! The clips a track had come back with their cables when the preset is undone.
class TrackPresetFactory final : public Process::LoadPresetCommandFactory
{
  SCORE_CONCRETE("6f0c5a0e-52c4-4b8a-9d1e-2f7a3f1f9b64")
public:
  bool matches(
      const Process::ProcessModel& obj, unused_t,
      const score::DocumentContext& ctx) const noexcept override;
  score::Command* make(
      const Process::ProcessModel& obj, Process::Preset preset,
      const score::DocumentContext& ctx) const override;
  std::vector<std::string_view> contentKeys() const override;
  Content makeContent(
      const Process::ProcessModel& obj, const Process::Preset& preset,
      const score::DocumentContext& ctx) const override;
};

//! The clips a launcher had come back with their cables when the preset is undone.
class LauncherPresetFactory final : public Process::LoadPresetCommandFactory
{
  SCORE_CONCRETE("c1b7f0de-3f0b-4d59-8a59-77a1a3a0e0f2")
public:
  bool matches(
      const Process::ProcessModel& obj, unused_t,
      const score::DocumentContext& ctx) const noexcept override;
  score::Command* make(
      const Process::ProcessModel& obj, Process::Preset preset,
      const score::DocumentContext& ctx) const override;
  std::vector<std::string_view> contentKeys() const override;
  Content makeContent(
      const Process::ProcessModel& obj, const Process::Preset& preset,
      const score::DocumentContext& ctx) const override;
};
}
