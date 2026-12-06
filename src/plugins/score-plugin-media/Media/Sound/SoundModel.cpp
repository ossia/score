#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ExternalFiles.hpp>

#include <Audio/Settings/Model.hpp>
#include <Media/AudioDecoder.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/Sound/Drop/SoundDrop.hpp>
#include <Media/Tempo.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/File.hpp>
#include <score/tools/FilePath.hpp>


#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QLatin1StringMatcher>
#endif

#include <ctre.hpp>

#include <charconv>
#include <string>

#include <wobjectimpl.h>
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

std::optional<double> estimateTempo(const QString& path)
{
  // we live in a society
  // A compile-time regex: files are probed from several decoding threads at
  // once, and matching on one shared QRegularExpression from several threads
  // corrupts the heap.
  const std::string str = path.toStdString();
  if(auto m = ctre::search<"([0-9]+) ?(bpm|BPM|Bpm)">(str))
  {
    const auto digits = m.get<1>().to_view();
    int bpm{};
    if(std::from_chars(digits.data(), digits.data() + digits.size(), bpm).ec
       == std::errc{})
      return bpm;
  }

  return {};
}

std::optional<double> estimateTempo(const AudioFile& file)
{
  return estimateTempo(file.absoluteFileName());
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

  m_file
      = AudioFileManager::instance().get(score::locateFilePath(file, ctx), stream, ctx);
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

void ProcessModel::setFile(const QString& file)
{
  if(file != m_userFilePath)
  {
    m_stream = -1;
    loadFile(file);

    // The File control holds it: the one place the document keeps it
    if(fileInlet)
      fileInlet->setValue(file.toStdString());

    if(auto tempo = m_file->knownTempo())
    {
      setNativeTempo(*tempo);

      auto mode = default_stretch_modes.rhythm;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
      {
        using namespace Qt::StringLiterals;
        static constexpr QLatin1String melodic[]
            = {"pad"_L1,     "key"_L1,         "piano"_L1,     "lead"_L1,
               "flute"_L1,   "guitar"_L1,      "violin"_L1,    "viola"_L1,
               "cello"_L1,   "banjo"_L1,       "sax"_L1,       "clarinet"_L1,
               "oboe"_L1,    "harpischord"_L1, "clavinet"_L1,  "string"_L1,
               "choir"_L1,   "ensemble"_L1,    "vocal"_L1,     "voice"_L1,
               "vox"_L1,     "brass"_L1,       "marimba"_L1,   "bell"_L1,
               "bell"_L1,    "bassline"_L1,    "ambiance"_L1,  "ambient"_L1,
               "sitar"_L1,   "mandolin"_L1,    "bandoneon"_L1, "melody"_L1,
               "melodic"_L1, "orchestra"_L1};
        QLatin1StringMatcher matcher;
        for(auto& m : melodic)
        {
          if(file.contains(m, Qt::CaseInsensitive))
            mode = default_stretch_modes.melody;
        }
      }
#endif
      setStretchMode(mode);
      setLoops(true);

      // Loop the file itself, not the parent interval, so RubberBand reads
      // the correct loop_duration before ChangeAudioFile::redo settles it.
      auto& ctx = score::IDocument::documentContext(*this);
      if(auto info = AudioDecoder::find_info(score::locateFilePath(file, ctx)))
      {
        const auto file_duration = info->duration();
        if(file_duration > TimeVal::zero())
          setLoopDuration(file_duration);
      }
    }
    else
    {
      setNativeTempo(tempoAtStartDate(*this));
    }
    on_mediaChanged();
    prettyNameChanged();
  }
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
  const double tempo = (m_mode == ossia::audio_stretch_mode::None)
                           ? Media::tempoAtStartDate(*this)
                           : nativeTempo();
  if(tempo < 0.1)
    return 0.;
  return ossia::root_tempo / tempo;
}

std::optional<Process::MediaRange> ProcessModel::usedFileRange() const noexcept
{
  const double ratio = fileTempoRatio();
  if(ratio <= 0.)
    return std::nullopt;

  const auto seconds = [ratio](const TimeVal& t) {
    // sec() is score's own timeline; the ratio takes it into the file's.
    return t.sec() * ratio;
  };

  const double start = seconds(startOffset());
  const double length = seconds(loops() ? loopDuration() : duration());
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
  const double tempo = m_mode == ossia::audio_stretch_mode::None || nativeTempo() <= 0.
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
      return new Media::SetSoundFile{*this, QString::fromStdString(*p)};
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
