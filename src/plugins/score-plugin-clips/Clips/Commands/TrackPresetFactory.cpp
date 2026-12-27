#include "TrackPresetFactory.hpp"

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/tools/ProjectFiles.hpp>

namespace Clips
{
template <typename Command_T, typename Owner>
static Process::LoadPresetCommandFactory::Content
hostedPreset(const Process::ProcessModel& obj, const Process::Preset& preset)
{
  auto& owner = safe_cast<const Owner&>(obj);
  auto edit = owner.presetEdit(preset, PresetCables::OfHost);
  std::vector<ObjectPath> replaced;
  const auto add = [&](const auto& edits) {
    for(const auto& e : edits)
      for(const auto& [id, data] : e.removed)
        replaced.push_back(score::IDocument::path(owner).extend(id).unsafePath());
  };
  if constexpr(std::is_same_v<Owner, Track::Model>)
    add(edit.tracks);
  else
    add(edit.launchers);
  return {std::make_unique<Command_T>(std::move(edit)), std::move(replaced)};
}

bool TrackPresetFactory::matches(
    const Process::ProcessModel& obj, unused_t,
    const score::DocumentContext&) const noexcept
{
  return dynamic_cast<const Track::Model*>(&obj);
}

score::Command* TrackPresetFactory::make(
    const Process::ProcessModel& obj, Process::Preset preset,
    const score::DocumentContext& ctx) const
{
  preset.enterProject(score::pathRoots(ctx));
  return new Command::LoadTrackPreset{
      safe_cast<const Track::Model&>(obj).presetEdit(preset)};
}

std::vector<std::string_view> TrackPresetFactory::contentKeys() const
{
  return {"Clips"};
}

TrackPresetFactory::Content TrackPresetFactory::makeContent(
    const Process::ProcessModel& obj, const Process::Preset& preset,
    const score::DocumentContext&) const
{
  return hostedPreset<Command::LoadTrackPreset, Track::Model>(obj, preset);
}

bool LauncherPresetFactory::matches(
    const Process::ProcessModel& obj, unused_t,
    const score::DocumentContext&) const noexcept
{
  return dynamic_cast<const Launcher::Model*>(&obj);
}

score::Command* LauncherPresetFactory::make(
    const Process::ProcessModel& obj, Process::Preset preset,
    const score::DocumentContext& ctx) const
{
  preset.enterProject(score::pathRoots(ctx));
  return new Command::LoadLauncherPreset{
      safe_cast<const Launcher::Model&>(obj).presetEdit(preset)};
}

std::vector<std::string_view> LauncherPresetFactory::contentKeys() const
{
  return {"FirstNote", "Lanes", "Scenes", "Clips"};
}

LauncherPresetFactory::Content LauncherPresetFactory::makeContent(
    const Process::ProcessModel& obj, const Process::Preset& preset,
    const score::DocumentContext&) const
{
  return hostedPreset<Command::LoadLauncherPreset, Launcher::Model>(obj, preset);
}
}
