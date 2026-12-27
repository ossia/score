#pragma once
#include <functional>
#include <memory>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/MediaRange.hpp>
#include <Process/Process.hpp>

#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundMetadata.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>
#include <score/tools/FileWatch.hpp>

#include <ossia/dataflow/audio_stretch_mode.hpp>

#include <verdigris>

Q_DECLARE_METATYPE(ossia::audio_stretch_mode)
W_REGISTER_ARGTYPE(ossia::audio_stretch_mode)
namespace Media
{
namespace Sound
{
//! The control holding the file it plays; a path received on it plays while
//! playing (#1522)
SCORE_PLUGIN_MEDIA_EXPORT std::unique_ptr<Process::AudioFileChooser> makeFileInlet(QObject* parent);
//! The path a File control holds
SCORE_PLUGIN_MEDIA_EXPORT QString fileOf(const Process::ControlInlet& inlet);

struct PlaybackState
{
  QString path;
  TimeVal length{};
  TimeVal offset{};
  double tempo{};
  int stream{-1};
  int upmix{};
  ossia::audio_stretch_mode mode{};
  bool loops{};

  bool operator==(const PlaybackState&) const noexcept = default;
};

struct AudioImport
{
  PlaybackState playback;
  TimeVal duration{};
};

class SCORE_PLUGIN_MEDIA_EXPORT ProcessModel final
    : public Process::ProcessModel
    , public Nano::Observer
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Media::Sound::ProcessModel)

  W_OBJECT(ProcessModel)

public:
  explicit ProcessModel(
      const TimeVal& duration, const QString& data, const Id<Process::ProcessModel>& id,
      QObject* parent);

  ~ProcessModel() override;

  QString prettyName() const noexcept override;

  template <typename Impl>
  explicit ProcessModel(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
      , m_file{std::make_shared<AudioFile>()}
  {
    vis.writeTo(*this);
    init();
    watchFileInlet();
  }

  /**
   * Will load a new audio file, load its tempo, etc
   */
  void setFile(const QString& file);
  QString userFilePath() const noexcept;
  PlaybackState playbackState() const;
  AudioImport importFile(
      const QString& file, std::optional<ossia::audio_stretch_mode> mode = {}) const;
  void applyPlayback(const PlaybackState& state);
  bool publishingFile() const noexcept { return m_publishingFile; }

  /**
   * Forces the reloading of only the audio data in a new file.
   * - Will not reload metadata such as tempo, etc.
   * - Will still reload the file even if it's the same file name.
   */
  void setFileForced(const QString& file, int stream = -1);

  std::shared_ptr<AudioFile>& file();
  const std::shared_ptr<AudioFile>& file() const;

  int stream() const noexcept;
  int upmixChannels() const noexcept;
  int startChannel() const noexcept;
  double nativeTempo() const noexcept;
  ossia::audio_stretch_mode stretchMode() const noexcept;

  void setUpmixChannels(int upmixChannels);
  void setStartChannel(int startChannel);
  void setStream(int stream);
  void setNativeTempo(double);
  void setStretchMode(ossia::audio_stretch_mode);

  void on_mediaChanged();
  TimeVal contentDuration() const noexcept override;

  void mapExternalFiles(Process::ExternalFileMap& map) override;

  //! Seconds of the file per second of score's timeline.
  double fileTempoRatio() const noexcept;

  //! File seconds per second of startOffset / loopDuration, not interval time.
  double materialTimeRatio() const noexcept;

  //! The region of the file this process reads, in the file's own seconds.
  std::optional<Process::MediaRange> usedFileRange() const noexcept;

  std::unique_ptr<Process::AudioOutlet> outlet;
  //! A path received while playing plays that file instead, until playback
  //! stops; the document keeps its file (a live looper's takes, #1522)
  std::unique_ptr<Process::AudioFileChooser> fileInlet;

public:
  void fileChanged() E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, fileChanged);
  void scoreTempoChanged() E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, scoreTempoChanged);
  void nativeTempoChanged(double t)
      E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, nativeTempoChanged, t);
  void streamChanged(int stream)
      E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, streamChanged, stream);
  void upmixChannelsChanged(int upmixChannels)
      E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, upmixChannelsChanged, upmixChannels);
  void startChannelChanged(int startChannel)
      E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, startChannelChanged, startChannel);
  void stretchModeChanged(ossia::audio_stretch_mode mode)
      E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, stretchModeChanged, mode);

  PROPERTY(int, stream READ stream WRITE setStream NOTIFY streamChanged, W_Final)
  PROPERTY(
      int,
      startChannel READ startChannel WRITE setStartChannel NOTIFY startChannelChanged,
      W_Final)
  PROPERTY(
      int,
      upmixChannels READ upmixChannels WRITE setUpmixChannels NOTIFY
          upmixChannelsChanged,
      W_Final)
  PROPERTY(
      double,
      nativeTempo READ nativeTempo WRITE setNativeTempo NOTIFY nativeTempoChanged,
      W_Final)
  PROPERTY(
      ossia::audio_stretch_mode,
      stretchMode READ stretchMode WRITE setStretchMode NOTIFY stretchModeChanged,
      W_Final)

private:
  void loadFile(const QString& str, int stream = -1);
  void reload();
  void init();
  void watchFileInlet();

  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  QString m_userFilePath{};
  std::shared_ptr<AudioFile> m_file;
  //! Where the file was not found: loaded once it is there
  score::MissingFile m_missing;
  int m_upmixChannels{};
  int m_startChannel{};
  ossia::audio_stretch_mode m_mode{};
  double m_nativeTempo{};
  int m_stream{-1};
  bool m_publishingFile{};
};
}
}
