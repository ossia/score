#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ExternalFiles.hpp>

#include <Audio/Settings/Model.hpp>
#include <Media/AudioLoopMetadata.hpp>
#include <Media/AudioProbe.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/PathHints.hpp>
#include <Media/Sound/Drop/SoundDrop.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/Tempo.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/File.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia-qt/invoke.hpp>

#include <QScopedValueRollback>
#include <QSignalBlocker>

#include <wobjectimpl.h>

#include <string>
W_OBJECT_IMPL(Media::Sound::ProcessModel)
namespace Media
{
static const struct default_stretch_modes
{
  default_stretch_modes()
  {
    map["none"] = ossia::audio_stretch_mode::None;
    map["rubberbandstandard"] = ossia::audio_stretch_mode::RubberBandStandard;
    map["rubberbandpercussive"] = ossia::audio_stretch_mode::RubberBandPercussive;
    map["repitch"] = ossia::audio_stretch_mode::Repitch;
    map["rubberbandstandardhq"] = ossia::audio_stretch_mode::RubberBandStandardHQ;
    map["rubberbandpercussivehq"] = ossia::audio_stretch_mode::RubberBandPercussiveHQ;
    map["repitchmediumq"] = ossia::audio_stretch_mode::RepitchMediumQ;
    map["repitchfastestq"] = ossia::audio_stretch_mode::RepitchFastestQ;
    if(auto env = qEnvironmentVariable("SCORE_SOUND_DEFAULT_STRETCH_MODE_UNKNOWN");
       !env.isEmpty())
      unknown = parse(env);
    if(auto env = qEnvironmentVariable("SCORE_SOUND_DEFAULT_STRETCH_MODE_RHYTHM");
       !env.isEmpty())
      rhythm = parse(env);
    if(auto env = qEnvironmentVariable("SCORE_SOUND_DEFAULT_STRETCH_MODE_MELODY");
       !env.isEmpty())
      melody = parse(env);
  }
  ossia::audio_stretch_mode parse(const QString& b)
  {
    auto it = map.find(b);
    if(it != map.end())
      return it->second;
    return ossia::audio_stretch_mode::None;
  }
  boost::container::flat_map<QString, ossia::audio_stretch_mode> map;
  ossia::audio_stretch_mode unknown = ossia::audio_stretch_mode::None;
  ossia::audio_stretch_mode rhythm = ossia::audio_stretch_mode::RubberBandPercussive;
  ossia::audio_stretch_mode melody = ossia::audio_stretch_mode::RubberBandStandard;
} default_stretch_modes;

std::optional<double> estimateTempo(const AudioFile& file)
{
  return estimateTempo(file.absoluteFileName(), file.samples(), file.sampleRate());
}

namespace Sound
{
QString fileOf(const Process::ControlInlet& inlet)
{
  if(auto* p = inlet.value().target<std::string>())
    return QString::fromStdString(*p);
  return {};
}

std::unique_ptr<Process::AudioFileChooser> makeFileInlet(QObject* parent)
{
  QStringList exts;
  for(const auto& e : DropHandler{}.fileExtensions())
    exts.push_back("*." + e);
  exts.sort();
  return std::make_unique<Process::AudioFileChooser>(
      QString{}, QObject::tr("Sound files (%1)").arg(exts.join(' ')), QObject::tr("File"),
      Id<Process::Port>(1), parent);
}

ProcessModel::ProcessModel(
    const TimeVal& duration, const QString& data, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::
          ProcessModel{duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
    , outlet{std::make_unique<Process::AudioOutlet>(
          "Audio Out", Id<Process::Port>(0), this)}
    , fileInlet{makeFileInlet(this)}
    , m_file{std::make_shared<AudioFile>()}
    , m_mode{default_stretch_modes.unknown}
{
  outlet->setPropagate(true);
  metadata().setInstanceName(*this);
  init();
  watchFileInlet();
  setFile(data);

  auto& settings = score::AppContext().settings<Audio::Settings::Model>();
  connect(&settings, &Audio::Settings::Model::RateChanged, this, &ProcessModel::reload);
}

ProcessModel::~ProcessModel()
{
  if(!m_file->absoluteFileName().isEmpty())
  {
    m_file = std::make_shared<AudioFile>();
    AudioFileManager::instance().releaseUnusedMappings();
  }
}

void ProcessModel::loadFile(const QString& file, int stream)
{
  m_file->on_mediaChanged.disconnect<&ProcessModel::on_mediaChanged>(*this);

  m_userFilePath = file;
  auto& ctx = score::IDocument::documentContext(*this);

  const auto abspath = score::locateFilePath(file, ctx);
  m_file = AudioFileManager::instance().get(abspath, stream, ctx);
  m_missing.watch(abspath, [this] { reload(); });
  AudioFileManager::instance().releaseUnusedMappings();

  m_file->on_mediaChanged.connect<&ProcessModel::on_mediaChanged>(*this);
}

void ProcessModel::reload()
{
  if(m_file)
  {
    loadFile(m_userFilePath, m_stream);
    on_mediaChanged();
  }
}

PlaybackState ProcessModel::playbackState() const
{
  return {
      .path = m_userFilePath,
      .length = loopDuration(),
      .offset = startOffset(),
      .tempo = m_nativeTempo,
      .stream = m_stream,
      .upmix = m_upmixChannels,
      .mode = m_mode,
      .loops = loops()};
}

static ossia::audio_stretch_mode
importStretchMode(const AudioLoopMetadata* tags, const QString& path, bool tempoLoop)
{
  if(tempoLoop)
  {
    return stretchCharacter(tags, path) == StretchCharacter::Melody
               ? default_stretch_modes.melody
               : default_stretch_modes.rhythm;
  }

  if(tags && (tags->tempoSync == false || tags->loop == false))
    return ossia::audio_stretch_mode::None;
  return default_stretch_modes.unknown;
}

AudioImport ProcessModel::importFile(
    const QString& file, std::optional<ossia::audio_stretch_mode> requested) const
{
  const auto& ctx = score::IDocument::documentContext(*this);
  const auto& settings = ctx.app.settings<Audio::Settings::Model>();
  const auto absolute = score::locateFilePath(file, ctx);
  const double timeline = tempoAtStartDate(*this);

  AudioImport result;
  auto& state = result.playback;
  state.path = file;
  state.tempo = timeline;
  state.upmix = m_upmixChannels;

  const auto info = Media::probe(absolute);
  if(!info)
  {
    state.mode = ossia::effective_stretch_mode(
        requested.value_or(default_stretch_modes.unknown));
    return result;
  }

  const auto* tags = info->musicalMetadata();
  const auto tempo = info->importTempo(
      settings.getPreferStoredTempo(), settings.getPreferFilenameTempo());
  const bool synced = tempo && (!tags || tags->tempoSync != false);
  state.tempo = tempo.value_or(timeline);
  state.loops = tags ? tags->loop.value_or(synced) : synced;
  if(info->channels == 1 && settings.getAutoStereo())
    state.upmix = 2;

  if(requested)
    state.mode = *requested;
  else
    state.mode = importStretchMode(tags, absolute, synced && state.loops);
  state.mode = ossia::effective_stretch_mode(state.mode);

  if(info->fileRate <= 0 || info->fileLength <= 0)
    return result;

  // Raw boundaries are file seconds, as in manually authored documents.
  // Only the enclosing interval follows the transport speed. A stretched
  // window is in musical time and its inverse uses the same native tempo.
  const bool raw = state.mode == ossia::audio_stretch_mode::None;
  const double scale = raw ? 1. : state.tempo / ossia::root_tempo;
  const auto window
      = [scale](double sec) { return TimeVal::fromMsecs(1000. * sec * scale); };

  const double seconds = double(info->importFrames()) / info->fileRate;
  state.length = window(seconds);
  result.duration = state.length;
  if(raw)
    result.duration = TimeVal::fromMsecs(1000. * seconds * timeline / ossia::root_tempo);

  if(!state.loops || !tags || !tags->range)
    return result;

  // ProcessModel would silently enlarge shorter regions to 0.1 ms.
  const auto length = window(tags->range->duration);
  if(length < TimeVal::fromMsecs(0.1))
  {
    state.loops = false;
    return result;
  }

  state.offset = window(tags->range->start);
  state.length = length;
  return result;
}

void ProcessModel::applyPlayback(const PlaybackState& state)
{
  const auto old = playbackState();
  QScopedValueRollback publishing{m_publishingFile, true};
  {
    const QSignalBlocker block{this};
    m_stream = state.stream;
    loadFile(state.path, state.stream);
    m_nativeTempo = state.tempo;
    m_mode = state.mode;
    m_upmixChannels = state.upmix;
    setLoops(state.loops);
    if(state.length > TimeVal::zero())
      setLoopDuration(state.length);
    setStartOffset(state.offset);
    if(fileInlet)
      fileInlet->setValue(state.path.toStdString());
  }
  // Publish once for execution. Inspector and waveform listeners still
  // receive the individual notifications, all reading the final state.
  fileChanged();
  if(old.stream != m_stream)
    streamChanged(m_stream);
  if(old.tempo != m_nativeTempo)
    nativeTempoChanged(m_nativeTempo);
  if(old.mode != m_mode)
    stretchModeChanged(m_mode);
  if(old.upmix != m_upmixChannels)
    upmixChannelsChanged(m_upmixChannels);
  if(old.loops != loops())
    loopsChanged(loops());
  if(old.length != loopDuration())
    loopDurationChanged(loopDuration());
  if(old.offset != startOffset())
    startOffsetChanged(startOffset());
  contentDurationChanged();
  prettyNameChanged();
}

void ProcessModel::setFile(const QString& file)
{
  if(file != m_userFilePath)
    applyPlayback(importFile(file).playback);
}

QString ProcessModel::userFilePath() const noexcept
{
  return m_userFilePath;
}

double ProcessModel::fileTempoRatio() const noexcept
{
  // The very mapping Sound::LayerPresenter uses to draw the waveform: what is
  // trimmed is then what the user sees drawn, which is the only definition of
  // "the part that is used" they can check.
  const double tempo
      = (ossia::effective_stretch_mode(m_mode) == ossia::audio_stretch_mode::None)
            ? Media::tempoAtStartDate(*this)
            : nativeTempo();
  if(tempo < 0.1)
    return 0.;
  return ossia::root_tempo / tempo;
}

double ProcessModel::materialTimeRatio() const noexcept
{
  return ossia::effective_stretch_mode(m_mode) == ossia::audio_stretch_mode::None
             ? 1.
             : fileTempoRatio();
}

std::optional<Process::MediaRange> ProcessModel::usedFileRange() const noexcept
{
  const double ratio = fileTempoRatio();
  if(ratio <= 0.)
    return std::nullopt;

  const double windowRatio = materialTimeRatio();
  const double start = startOffset().sec() * windowRatio;
  const double length
      = loops() ? loopDuration().sec() * windowRatio : duration().sec() * ratio;
  if(!(length > 0.) || !std::isfinite(start) || !std::isfinite(length))
    return std::nullopt;

  return Process::MediaRange{std::max(0., start), length};
}

void ProcessModel::mapExternalFiles(Process::ExternalFileMap& map)
{
  // Its one file control is its file, mapped here with the part it plays
  if(m_userFilePath.isEmpty())
    return;

  const QString next = map.map(
      {.path = m_userFilePath,
       .kind = score::FileKind::Audio,
       .usage = Process::FileUsage::Input,
       .directory = false,
       .rewritable = true,
       .owner = map.owner,
       .usedRange = usedFileRange()});

  if(!next.isEmpty())
    map.addCommand(new Media::RelocateAudioFile{*this, next});
}

void ProcessModel::setFileForced(const QString& file, int stream)
{
  m_userFilePath = file;
  m_stream = stream;
  loadFile(file, stream);
  if(fileInlet)
    fileInlet->setValue(file.toStdString());

  on_mediaChanged();
  prettyNameChanged();
}

std::shared_ptr<AudioFile>& ProcessModel::file()
{
  return m_file;
}

const std::shared_ptr<AudioFile>& ProcessModel::file() const
{
  return m_file;
}

QString ProcessModel::prettyName() const noexcept
{
  return m_file->empty() ? Process::ProcessModel::prettyName() : m_file->fileName();
}

int ProcessModel::stream() const noexcept
{
  return m_stream;
}

int ProcessModel::upmixChannels() const noexcept
{
  return m_upmixChannels;
}

int ProcessModel::startChannel() const noexcept
{
  return m_startChannel;
}

double ProcessModel::nativeTempo() const noexcept
{
  return m_nativeTempo;
}

ossia::audio_stretch_mode ProcessModel::stretchMode() const noexcept
{
  return m_mode;
}

void ProcessModel::setUpmixChannels(int upmixChannels)
{
  if(m_upmixChannels == upmixChannels)
    return;

  m_upmixChannels = upmixChannels;
  upmixChannelsChanged(m_upmixChannels);
}

void ProcessModel::setStartChannel(int startChannel)
{
  if(m_startChannel == startChannel)
    return;

  m_startChannel = startChannel;
  startChannelChanged(m_startChannel);
}

void ProcessModel::setStream(int stream)
{
  if(m_stream == stream)
    return;

  m_stream = stream;

  reload();
  streamChanged(m_stream);
}

void ProcessModel::setNativeTempo(double t)
{
  if(t != m_nativeTempo)
  {
    m_nativeTempo = t;
    nativeTempoChanged(t);
    contentDurationChanged();
  }
}

void ProcessModel::setStretchMode(ossia::audio_stretch_mode t)
{
  if(t != m_mode)
  {
    m_mode = t;
    stretchModeChanged(t);
    contentDurationChanged();
  }
}

void ProcessModel::on_mediaChanged()
{
  auto& audio_settings = score::GUIAppContext().settings<Audio::Settings::Model>();
  if(audio_settings.getAutoStereo() && m_file->channels() == 1)
  {
    setUpmixChannels(2);
  }

  fileChanged();
  contentDurationChanged();
}

TimeVal ProcessModel::contentDuration() const noexcept
{
  if(!m_file || m_file->sampleRate() <= 0 || m_file->samples() <= 0)
    return TimeVal::zero();
  const double seconds = double(m_file->samples()) / m_file->sampleRate();
  // Stretched, a file plays its bars in the bars of the score
  const double tempo
      = ossia::effective_stretch_mode(m_mode) == ossia::audio_stretch_mode::None
                || nativeTempo() <= 0.
            ? ossia::root_tempo
            : nativeTempo();
  return TimeVal::fromMsecs(1000. * seconds * tempo / ossia::root_tempo);
}

void ProcessModel::init()
{
  m_inlets.push_back(fileInlet.get());
  m_outlets.push_back(outlet.get());
}

void ProcessModel::watchFileInlet()
{
  // A file chosen in the File control is the process's file, with what it
  // brings, in one command
  fileInlet->makeCommand = [this](const ossia::value& v) -> score::Command* {
    if(auto* p = v.target<std::string>())
      return Media::SetSoundFile::make(*this, QString::fromStdString(*p));
    return nullptr;
  };
  // The File control's value set otherwise, e.g. by a script: the same file
  connect(
      fileInlet.get(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) {
    if(auto* p = v.target<std::string>())
      setFile(QString::fromStdString(*p));
  });
}

void ProcessModel::ancestorStartDateChanged()
{
  scoreTempoChanged();
}

void ProcessModel::ancestorTempoChanged()
{
  scoreTempoChanged();
}
}
}

template <>
void DataStreamReader::read(const Media::Sound::ProcessModel& proc)
{
  m_stream << proc.m_upmixChannels << proc.m_startChannel << proc.m_mode
           << proc.m_nativeTempo << proc.m_stream << *proc.outlet << *proc.fileInlet;

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Media::Sound::ProcessModel& proc)
{
  m_stream >> proc.m_upmixChannels >> proc.m_startChannel >> proc.m_mode
      >> proc.m_nativeTempo >> proc.m_stream;

  proc.outlet = load_audio_outlet(*this, &proc);
  proc.fileInlet.reset(
      static_cast<Process::AudioFileChooser*>(load_control_inlet(*this, &proc).release()));
  proc.loadFile(Media::Sound::fileOf(*proc.fileInlet), proc.m_stream);

  checkDelimiter();
}

template <>
void JSONReader::read(const Media::Sound::ProcessModel& proc)
{
  obj["Outlet"] = *proc.outlet;
  obj["FileInlet"] = *proc.fileInlet;
  obj["Upmix"] = proc.m_upmixChannels;
  obj["Start"] = proc.m_startChannel;
  obj["Mode"] = (int)proc.m_mode;
  obj["Tempo"] = proc.m_nativeTempo;
  obj["Stream"] = proc.m_stream;
}

template <>
void JSONWriter::write(Media::Sound::ProcessModel& proc)
{
  proc.m_upmixChannels = obj["Upmix"].toInt();
  proc.m_startChannel = obj["Start"].toInt();
  proc.m_mode = (ossia::audio_stretch_mode)obj["Mode"].toInt();
  proc.m_nativeTempo = obj["Tempo"].toDouble();
  if(auto stream = obj.tryGet("Stream"))
  {
    proc.m_stream = stream->toInt();
  }

  JSONWriter writer{obj["Outlet"]};
  proc.outlet = Process::load_audio_outlet(writer, &proc);
  // Documents from before it have none
  if(auto in = obj.tryGet("FileInlet"))
  {
    JSONWriter w{*in};
    auto ctl = Process::load_control_inlet(w, &proc);
    if(auto* chooser = qobject_cast<Process::AudioFileChooser*>(ctl.get()))
    {
      ctl.release();
      proc.fileInlet.reset(chooser);
    }
  }
  if(!proc.fileInlet)
    proc.fileInlet = Media::Sound::makeFileInlet(&proc);
  // Older documents keep the file apart from the control
  if(auto file = obj.tryGet("File"))
    proc.fileInlet->setValue(file->toString().toStdString());
  proc.loadFile(Media::Sound::fileOf(*proc.fileInlet), proc.m_stream);
}
