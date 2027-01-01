#pragma once
#include <Process/TimeValueSerialization.hpp>

#include <Clips/Commands/CommandFactory.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <Scenario/Commands/MoveBaseEvent.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>

namespace Clips::Command
{
//! What the commands on clips have in common: they differ by what the undo
//! history says.
class SCORE_PLUGIN_CLIPS_EXPORT ClipsCommand : public score::Command
{
public:
  ClipsCommand();
  explicit ClipsCommand(Edit edit);
  ~ClipsCommand() override;

  [[nodiscard]] const Edit& edit() const noexcept { return m_edit; }

  void undo(const score::DocumentContext& ctx) const final override;
  void redo(const score::DocumentContext& ctx) const final override;

  //! While a gesture goes on: `next` starts from what this command did. Only
  //! for edits which add and remove nothing.
  void update(const Edit& next);
  //! Whether update() starts to change nothing more, and goes on with all of it
  [[nodiscard]] bool changesTheSameAs(const Edit& next) const noexcept;

private:
  void serializeImpl(DataStreamInput& s) const final override;
  void deserializeImpl(DataStreamOutput& s) final override;

  Edit m_edit;
};

class SCORE_PLUGIN_CLIPS_EXPORT AddClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddClips, "Add clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT RemoveClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveClips, "Remove clips")
public:
  using ClipsCommand::ClipsCommand;
};

//! What the clips are for, once the launcher plays other scenes
class SCORE_PLUGIN_CLIPS_EXPORT ChangeScenes final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ChangeScenes, "Change the scenes of clips")
public:
  ChangeScenes(const Launcher::Model& launcher, Launcher::Model::Placement after);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<Launcher::Model> m_launcher;
  Launcher::Model::Placement m_before, m_after;
};

class SCORE_PLUGIN_CLIPS_EXPORT MoveClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MoveClips, "Move clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT LoadLauncherPreset final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), LoadLauncherPreset, "Load a preset")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT TrimClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), TrimClips, "Trim clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SlipClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SlipClips, "Slip clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SplitClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SplitClips, "Split clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT DuplicateClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DuplicateClips, "Duplicate clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT PasteClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteClips, "Paste clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT LoadTrackPreset final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), LoadTrackPreset, "Load a preset")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT FadeClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), FadeClips, "Change the fades of clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsGain final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsGain, "Change the volume of clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT MuteClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MuteClips, "Mute clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsLayer final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsLayer, "Change the layer of clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsEnd final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsEnd, "Change what clips do at their end")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsLoop final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsLoop, "Change the loop of clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT TrimBelowClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), TrimBelowClips, "Trim what is below clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT CrossfadeClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), CrossfadeClips, "Crossfade clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT OverwriteClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), OverwriteClips, "Overwrite with clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT InsertClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), InsertClips, "Insert clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT EditClips final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), EditClips, "Edit clips")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT RecordClip final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RecordClip, "Record a clip")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsLaunch final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsLaunch, "Change how clips are launched")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT EditLanes final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), EditLanes, "Edit the lanes of a launcher")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT SetFirstNote final : public ClipsCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetFirstNote, "Change the first note of a launcher")
public:
  using ClipsCommand::ClipsCommand;
};

class SCORE_PLUGIN_CLIPS_EXPORT EditLauncher final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), EditLauncher, "Edit a launcher")
public:
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
};

class SCORE_PLUGIN_CLIPS_EXPORT DropInLauncher final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DropInLauncher, "Drop in a launcher")
public:
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
};

class SCORE_PLUGIN_CLIPS_EXPORT WritePerformance final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), WritePerformance, "Write a performance in tracks")
};

class SCORE_PLUGIN_CLIPS_EXPORT DropInTrack final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DropInTrack, "Drop in a track")
};

class SCORE_PLUGIN_CLIPS_EXPORT PasteInNewTracks final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteInNewTracks, "Paste clips in new tracks")
};

class SCORE_PLUGIN_CLIPS_EXPORT SetClipsColor final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClipsColor, "Change the color of clips")
};

class SCORE_PLUGIN_CLIPS_EXPORT AddFadePort final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddFadePort, "Add the fade of a clip")
public:
  explicit AddFadePort(const ClipModel& clip);
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<ClipModel> m_clip;
};

class SCORE_PLUGIN_CLIPS_EXPORT RemoveFadePort final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveFadePort, "Remove the fade of a clip")
public:
  RemoveFadePort(const ClipModel& clip, const Process::Outlet& port);
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<ClipModel> m_clip;
  QByteArray m_port;
  Dataflow::SerializedCables m_cables;
};

class SCORE_PLUGIN_CLIPS_EXPORT ResizeClipContent final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ResizeClipContent, "Resize a clip's content")
public:
  ResizeClipContent(
      const ClipModel& clip, TimeVal duration, double height, ExpandMode mode, LockMode);
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(
      const ClipModel& clip, TimeVal duration, double height, ExpandMode mode, LockMode);

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Scenario::Command::MoveBaseEvent<ClipModel> m_cmd;
};
}

PROPERTY_COMMAND_T(
    Clips, SetTrackArmed, Track::Model::p_armed, "Arm a track")
SCORE_COMMAND_DECL_T(Clips::SetTrackArmed)
PROPERTY_COMMAND_T(
    Clips, SetTrackLane, Track::Model::p_lane, "Link a track to a lane")
SCORE_COMMAND_DECL_T(Clips::SetTrackLane)
PROPERTY_COMMAND_T(
    Clips, SetFollowsScenes, Launcher::Model::p_followsScenes, "Follow the scenes")
SCORE_COMMAND_DECL_T(Clips::SetFollowsScenes)
