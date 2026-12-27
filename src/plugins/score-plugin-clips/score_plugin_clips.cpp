#include "score_plugin_clips.hpp"

#include <Clips/ClipRow.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/ClipResizer.hpp>
#include <Clips/Commands/CommandFactory.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Commands/TrackPresetFactory.hpp>
#include <Clips/Commands/Triggers.hpp>
#include <Clips/Execution/LauncherComponent.hpp>
#include <Clips/Execution/TrackComponent.hpp>
#include <Clips/Inspector/ClipInspector.hpp>
#include <Clips/Inspector/LauncherInspector.hpp>
#include <Clips/Launcher/LauncherLayer.hpp>
#include <Clips/Launcher/TimelineDrop.hpp>
#include <Clips/LocalTree/ScriptableClips.hpp>
#include <Clips/Recording/TrackTakes.hpp>
#include <Clips/Settings/ClipsSettings.hpp>
#include <Clips/Track/TrackColor.hpp>
#include <Clips/Track/TrackLayer.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/plugins/FactorySetup.hpp>

#include <score_plugin_clips_commands_files.hpp>

score_plugin_clips::score_plugin_clips() = default;
score_plugin_clips::~score_plugin_clips() = default;

std::vector<score::InterfaceBase*> score_plugin_clips::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext,
      FW<Process::ProcessModelFactory, Clips::Track::ProcessFactory,
         Clips::Launcher::ProcessFactory>,
      FW<Process::LayerFactory, Clips::Track::LayerFactory,
         Clips::Launcher::LayerFactory>,
      FW<Inspector::InspectorWidgetFactory, Clips::ClipInspectorFactory,
         Clips::Launcher::ClipInspectorFactory, Clips::Launcher::InspectorFactory>,
      FW<Scenario::IntervalInspectorExtension, Clips::ClipInspectorExtension,
         Clips::Launcher::ClipInspectorExtension>,
      FW<Process::LoadPresetCommandFactory, Clips::TrackPresetFactory,
         Clips::LauncherPresetFactory>,
      FW<Scenario::IntervalDropHandler, Clips::DropClipsInInterval>,
      FW<Scenario::IntervalFileDrop, Clips::DropFilesInTracks>,
      FW<Scenario::DropHandler, Clips::DropClipsInScenario>,
      FW<score::SettingsDelegateFactory, Clips::Settings::Factory>,
      FW<LocalTree::ScriptableProcessFactory, Clips::ScriptableClipsFactory>,
      FW<Scenario::TakeHost, Clips::TrackTakes>,
      FW<Scenario::ProcessAddedHandler, Clips::ForwardAdded, Clips::ColorAdded>,
      FW<Scenario::IntervalResizer, Clips::ClipResizer>,
      FW<Scenario::IntervalRowFactory, Clips::ClipRowFactory>,
      FW<Scenario::Command::TriggerCommandFactory, Clips::TriggerCommands>,
      FW<Execution::ProcessComponentFactory, Clips::Track::ComponentFactory,
         Clips::Launcher::ComponentFactory>>(ctx, key);
}

std::pair<const CommandGroupKey, CommandGeneratorMap> score_plugin_clips::make_commands()
{
  using namespace Clips;
  using namespace Clips::Command;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};

  ossia::for_each_type<
#include <score_plugin_clips_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});

  return cmds;
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_clips)
