#pragma once
#include <Process/Drop/FileDrop.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Gfx/CommandFactory.hpp>
#include <Gfx/Graph/Scale.hpp>
#include <Gfx/Video/Metadata.hpp>
#include <Library/LibraryInterface.hpp>
#include <Video/VideoEnums.hpp>
#include <Video/VideoDecoder.hpp>

#include <score/command/PropertyCommand.hpp>
#include <score/model/path/Path.hpp>
#include <score/tools/FileWatch.hpp>

#include <score_plugin_gfx_export.h>
namespace Gfx::Video
{
using video_decoder = ::Video::VideoDecoder;
class SCORE_PLUGIN_GFX_EXPORT Model final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Gfx::Video::Model)
  W_OBJECT(Model)

public:
  Model(
      const TimeVal& duration, const QString& path, const Id<Process::ProcessModel>& id,
      QObject* parent);

  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  ~Model() override;

  std::shared_ptr<video_decoder> makeDecoder() const noexcept;

  QString absolutePath() const noexcept;
  QString path() const noexcept { return m_path; }
  //! The loop becomes as long as the file, which is read for it. A stream is
  //! not read and leaves the loop as it is.
  void setPath(const QString& f);
  //! Sets the file with a loop length known already: nothing is read.
  void setFile(const QString& f, TimeVal loop);
  void pathChanged(const QString& f) W_SIGNAL(pathChanged, f);

  void mapExternalFiles(Process::ExternalFileMap& map) override;

  bool isMissing() const noexcept { return m_missing.missing(); }

  double nativeTempo() const noexcept;
  void setNativeTempo(double);
  void nativeTempoChanged(double t) W_SIGNAL(nativeTempoChanged, t);

  score::gfx::ScaleMode scaleMode() const noexcept;
  void setScaleMode(score::gfx::ScaleMode);
  void scaleModeChanged(score::gfx::ScaleMode t) W_SIGNAL(scaleModeChanged, t);

  score::gfx::PlaybackMode playbackMode() const noexcept;
  void setPlaybackMode(score::gfx::PlaybackMode);
  void playbackModeChanged(score::gfx::PlaybackMode t) W_SIGNAL(playbackModeChanged, t);

  ::Video::OutputFormat outputFormat() const noexcept;
  void setOutputFormat(::Video::OutputFormat);
  void outputFormatChanged(::Video::OutputFormat t) W_SIGNAL(outputFormatChanged, t);

  ::Video::Tonemap tonemap() const noexcept;
  void setTonemap(::Video::Tonemap);
  void tonemapChanged(::Video::Tonemap t) W_SIGNAL(tonemapChanged, t);

  //! How long the whole file plays on the timeline: its own length, whatever
  //! its tempo, as the frames follow the date of the timeline. Never reads the
  //! file: contentDurationChanged() tells when it changed on disk.
  TimeVal contentDuration() const noexcept override;

  bool ignoreTempo() const noexcept;
  void setIgnoreTempo(bool);
  void ignoreTempoChanged(bool t) W_SIGNAL(ignoreTempoChanged, t);

  PROPERTY(
      score::gfx::ScaleMode,
      scaleMode READ scaleMode WRITE setScaleMode NOTIFY scaleModeChanged)
  PROPERTY(
      score::gfx::PlaybackMode,
      playbackMode READ playbackMode WRITE setPlaybackMode NOTIFY playbackModeChanged)
  PROPERTY(
      ::Video::OutputFormat,
      outputFormat READ outputFormat WRITE setOutputFormat NOTIFY outputFormatChanged)
  PROPERTY(
      ::Video::Tonemap,
      tonemap READ tonemap WRITE setTonemap NOTIFY tonemapChanged)

  PROPERTY(QString, path READ path WRITE setPath NOTIFY pathChanged)
  PROPERTY(
      double,
      nativeTempo READ nativeTempo WRITE setNativeTempo NOTIFY nativeTempoChanged,
      W_Final)
  PROPERTY(
      bool, ignoreTempo READ ignoreTempo WRITE setIgnoreTempo NOTIFY ignoreTempoChanged,
      W_Final)

private:
  void setFileDuration(TimeVal d);
  void watchFile(const QString& path);
  void unwatchFile();
  //! For a path set without reading its file
  void followFile();
  //! Reads the length of the watched file on another thread.
  void probeFile();

  QString m_path;
  score::MissingFile m_missing;
  score::gfx::ScaleMode m_scaleMode{};
  score::gfx::PlaybackMode m_playbackMode{};
  ::Video::OutputFormat m_outputFormat{};
  ::Video::Tonemap m_tonemap{};
  double m_nativeTempo{};
  bool m_ignoreTempo{};
  bool m_probing{};
  bool m_probeAgain{};
  TimeVal m_fileDuration{};
  QString m_watchedPath;
  score::comparable_function m_onFileChanged;
};

using ProcessFactory = Process::ProcessFactory_T<Gfx::Video::Model>;

class LibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("be66d573-571f-4c33-9f60-0791f53c7266")

  QSet<QString> acceptedFiles() const noexcept override;
};

class DropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("12d1ed39-0fac-43da-8520-b7e32f9fad7d")

public:
  QSet<QString> mimeTypes() const noexcept override;
  QSet<QString> fileExtensions() const noexcept override;
  std::vector<ConcreteKey> supersedes() const noexcept override;
  UuidKey<Process::ProcessModel> processKey() const noexcept override;
  void dropPath(
      std::vector<ProcessDrop>& vec, const score::FilePath& filename,
      const score::DocumentContext& ctx) const noexcept override;
};

//! A video file dropped on the node of a video: the video it plays
class NodeDropHandler final : public Process::FileDropOnProcessHandler
{
  SCORE_CONCRETE("7e413f5c-f61f-4fda-a539-3dca7774a665")

public:
  bool accepts(const Process::ProcessModel& proc, const QString& path) const noexcept override;
  void drop(
      const Process::ProcessModel& proc, const score::FilePath& path,
      const score::DocumentContext& ctx) const override;
};

//! Whether a drag carries what Presenter::on_drop reads: a video file first.
bool acceptsDrop(const QMimeData& mime) noexcept;

}

namespace Gfx
{
//! The loop follows the new file; undone, it gets its former length back.
class SCORE_PLUGIN_GFX_EXPORT ChangeVideo : public score::Command
{
  SCORE_COMMAND_DECL(Gfx::CommandFactoryName(), ChangeVideo, "Change video")
public:
  ChangeVideo(const Video::Model& model, QString path);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(const Video::Model& model, QString path);

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Video::Model> m_model;
  QString m_old, m_new;
  TimeVal m_oldLoop{};
};

//! The same video in another place: the loop stays as it is.
class SCORE_PLUGIN_GFX_EXPORT RelocateVideo final : public score::Command
{
  SCORE_COMMAND_DECL(Gfx::CommandFactoryName(), RelocateVideo, "Relocate video")
public:
  RelocateVideo(const Video::Model& model, QString path);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Video::Model> m_model;
  QString m_old, m_new;
};
}
namespace score
{
template <>
template <>
struct PropertyCommand_T<Gfx::Video::Model::p_path>::command<void>
{
  using type = Gfx::ChangeVideo;
};
}
PROPERTY_COMMAND_T(Gfx, ChangeTempo, Video::Model::p_nativeTempo, "Change video tempo")
SCORE_COMMAND_DECL_T(Gfx::ChangeTempo)
PROPERTY_COMMAND_T(
    Gfx, ChangeIgnoreTempo, Video::Model::p_ignoreTempo, "Ignore video tempo")
SCORE_COMMAND_DECL_T(Gfx::ChangeIgnoreTempo)
PROPERTY_COMMAND_T(
    Gfx, ChangeVideoScaleMode, Video::Model::p_scaleMode, "Video scale mode")
SCORE_COMMAND_DECL_T(Gfx::ChangeVideoScaleMode)
PROPERTY_COMMAND_T(
    Gfx, ChangePlaybackMode, Video::Model::p_playbackMode, "Video playback mode")
SCORE_COMMAND_DECL_T(Gfx::ChangePlaybackMode)
PROPERTY_COMMAND_T(
    Gfx, ChangeOutputFormat, Video::Model::p_outputFormat, "Video output format")
SCORE_COMMAND_DECL_T(Gfx::ChangeOutputFormat)
PROPERTY_COMMAND_T(
    Gfx, ChangeTonemap, Video::Model::p_tonemap, "Video tonemap")
SCORE_COMMAND_DECL_T(Gfx::ChangeTonemap)

W_REGISTER_ARGTYPE(score::gfx::ScaleMode)
W_REGISTER_ARGTYPE(score::gfx::PlaybackMode)
W_REGISTER_ARGTYPE(::Video::OutputFormat)
W_REGISTER_ARGTYPE(::Video::Tonemap)
