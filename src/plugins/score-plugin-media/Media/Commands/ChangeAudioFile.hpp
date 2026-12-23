#pragma once
#include <Media/Commands/MediaCommandFactory.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/Path.hpp>

namespace Media
{

class SCORE_PLUGIN_MEDIA_EXPORT ChangeAudioFile final : public score::Command
{
  SCORE_COMMAND_DECL(Media::CommandFactoryName(), ChangeAudioFile, "Change audio file")
public:
  ChangeAudioFile(
      const Sound::ProcessModel&, const QString& text, const score::DocumentContext& ctx,
      std::optional<ossia::audio_stretch_mode> mode = {});

  ~ChangeAudioFile();

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Sound::ProcessModel> m_model;
  Sound::PlaybackState m_old;
  Sound::PlaybackState m_new;
  score::Command* m_resizeInterval{};
};

/**
 * @brief A file chosen in the File control of a sound process.
 *
 * The file brings its tempo, stretch mode and loop with it: undone, the
 * process gets back all of what it had.
 */
class SCORE_PLUGIN_MEDIA_EXPORT SetSoundFile final : public score::Command
{
  SCORE_COMMAND_DECL(Media::CommandFactoryName(), SetSoundFile, "Set sound file")
public:
  //! No command (and no undo entry) for the current file or an alias of it.
  static SetSoundFile* make(const Sound::ProcessModel&, QString file);
  SetSoundFile(const Sound::ProcessModel&, QString file);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Sound::ProcessModel> m_model;
  Sound::PlaybackState m_old;
  Sound::PlaybackState m_new;
};

/**
 * @brief Points a sound process at the same audio, in another place.
 *
 * Unlike ChangeAudioFile this touches nothing but the path: no interval
 * resize, no tempo detection, no stream reset. That is what project
 * consolidation needs — the audio is byte-identical, only its location moved.
 */
class SCORE_PLUGIN_MEDIA_EXPORT RelocateAudioFile final : public score::Command
{
  SCORE_COMMAND_DECL(
      Media::CommandFactoryName(), RelocateAudioFile, "Relocate audio file")
public:
  RelocateAudioFile(const Sound::ProcessModel&, QString newPath);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Sound::ProcessModel> m_model;
  QString m_old, m_new;
  int m_stream{-1};
};

class SCORE_PLUGIN_MEDIA_EXPORT LoadProcessedAudioFile final : public score::Command
{
  SCORE_COMMAND_DECL(
      Media::CommandFactoryName(), LoadProcessedAudioFile, "Load processed audio file")
public:
  LoadProcessedAudioFile(const Sound::ProcessModel&, const QString& text);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Sound::ProcessModel> m_model;
  QString m_old, m_new;
};
}

PROPERTY_COMMAND_T(Media, ChangeStream, Sound::ProcessModel::p_stream, "Change stream")
PROPERTY_COMMAND_T(
    Media, ChangeStart, Sound::ProcessModel::p_startChannel, "Change start channel")
PROPERTY_COMMAND_T(
    Media, ChangeUpmix, Sound::ProcessModel::p_upmixChannels, "Change upmix channels")
PROPERTY_COMMAND_T(
    Media, ChangeStretchMode, Sound::ProcessModel::p_stretchMode, "Change stretch mode")
PROPERTY_COMMAND_T(
    Media, ChangeTempo, Sound::ProcessModel::p_nativeTempo, "Change file tempo")
SCORE_COMMAND_DECL_T(Media::ChangeStream)
SCORE_COMMAND_DECL_T(Media::ChangeStart)
SCORE_COMMAND_DECL_T(Media::ChangeUpmix)
SCORE_COMMAND_DECL_T(Media::ChangeTempo)
SCORE_COMMAND_DECL_T(Media::ChangeStretchMode)
