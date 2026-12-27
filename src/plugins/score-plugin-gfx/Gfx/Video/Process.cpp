#include "Process.hpp"

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/TexturePort.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/LibavMediaInfo.hpp>
#include <Media/Sound/Drop/SoundDrop.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/Tempo.hpp>
#include <Video/GpuFormats.hpp>

#include <score/tools/File.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/mutex.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QMimeData>
#include <QPointer>
#include <QUrl>

#include <wobjectimpl.h>

#include <algorithm>
#include <string_view>

W_OBJECT_IMPL(Gfx::Video::Model)
namespace Gfx::Video
{
struct VideoProps
{
  TimeVal duration;

  struct Stream
  {
    AVMediaType type;
    std::string name;
  };
  std::vector<AVMediaType> streams;
  //! Its length depends on other files, whose changes do not show in it.
  bool playlist{};
};

static std::optional<VideoProps> probeVideo(const QString& path)
{
  auto info = score::libav::probe(path);
  if(!info)
    return std::nullopt;

  VideoProps ret;
  ret.streams = info->streams;
  if(const auto* format = info->format_context->iformat; format && format->name)
  {
    const std::string_view name{format->name};
    ret.playlist = name == "concat" || name.starts_with("hls") || name == "dash"
                   || name == "imf";
  }

  if(info->duration_av)
  {
    const auto flicks_per_av_time_base = ossia::flicks_per_second<double> / AV_TIME_BASE;
    ret.duration = TimeVal{(int64_t)(*info->duration_av * flicks_per_av_time_base)};
  }
  return ret;
}

namespace
{
class VideoPropsCache
{
public:
  struct Generation
  {
    QString target;
    qint64 size{};
    qint64 modified{};
    bool operator==(const Generation&) const = default;
  };

  std::optional<VideoProps> find(const QString& path, const Generation& generation)
  {
    ossia::lock_t lock{m_mutex};
    const auto it = m_entries.find(path);
    if(it == m_entries.end() || it->second.generation != generation)
      return std::nullopt;
    it->second.lastUse = ++m_clock;
    return it->second.props;
  }

  void insert(const QString& path, const Generation& generation, const VideoProps& props)
  {
    ossia::lock_t lock{m_mutex};
    if(m_entries.size() >= capacity && !m_entries.contains(path))
      m_entries.erase(
          std::min_element(
              m_entries.begin(), m_entries.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.second.lastUse < rhs.second.lastUse;
      }));
    m_entries.insert_or_assign(path, Entry{generation, props, ++m_clock});
  }

private:
  struct Entry
  {
    Generation generation;
    VideoProps props;
    quint64 lastUse{};
  };
  static constexpr std::size_t capacity = 256;
  ossia::mutex_t m_mutex;
  ossia::hash_map<QString, Entry> m_entries;
  quint64 m_clock{};
};
}

static std::optional<VideoProps> guessVideoProps(const QString& path)
{
  const auto generation = [&]() -> std::optional<VideoPropsCache::Generation> {
    if(score::isRemoteUrl(path))
      return std::nullopt;
    const QFileInfo file{path};
    if(!file.isFile())
      return std::nullopt;
    return VideoPropsCache::Generation{
        file.canonicalFilePath(), file.size(), file.lastModified().toMSecsSinceEpoch()};
  };
  static VideoPropsCache cache;
  const auto before = generation();
  if(!before)
    return probeVideo(path);
  if(auto known = cache.find(path, *before))
    return known;

  auto props = probeVideo(path);
  if(props && !props->playlist && generation() == before)
    cache.insert(path, *before, *props);
  return props;
}

static ::Video::DecoderConfiguration videoDecoderConfiguration() noexcept
{
  static const Gfx::Settings::HardwareVideoDecoder decoders;
  ::Video::DecoderConfiguration conf;
  auto& set = score::AppContext().settings<Gfx::Settings::Model>();
  conf.decoder = "";
  conf.threads = set.getDecodingThreads();
  conf.graphicsApi = static_cast<int>(set.graphicsApiEnum());
  if(auto hw = set.getHardwareDecode(); !hw.isEmpty() && hw != decoders.None)
  {
    if(hw == decoders.Auto)
    {
      // "Auto" mode: let DirectVideoNodeRenderer::selectHardwareAcceleration()
      // pick the best backend per graphics API and codec at runtime.
      // For the background-thread VideoDecoder path, we signal "auto" via
      // a special sentinel value; the decoder will use the platform-preferred
      // acceleration. For now, pick a reasonable default per platform.
#if defined(_WIN32)
      // Match the RHI backend when possible
      if(conf.graphicsApi == static_cast<int>(score::gfx::D3D12))
      {
#if defined(_WIN32) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 29, 100)
        conf.hardwareAcceleration = AV_PIX_FMT_D3D12;
#else
        conf.hardwareAcceleration = AV_PIX_FMT_D3D11;
#endif
      }
      else
        conf.hardwareAcceleration = AV_PIX_FMT_D3D11;
#elif defined(__APPLE__)
      conf.hardwareAcceleration = AV_PIX_FMT_VIDEOTOOLBOX;
#elif defined(__linux__)
      if(::Video::hardwareDecoderIsAvailable(AV_PIX_FMT_VAAPI))
        conf.hardwareAcceleration = AV_PIX_FMT_VAAPI;
      else if(::Video::hardwareDecoderIsAvailable(AV_PIX_FMT_CUDA))
        conf.hardwareAcceleration = AV_PIX_FMT_CUDA;
      else if(::Video::hardwareDecoderIsAvailable(AV_PIX_FMT_VULKAN))
        conf.hardwareAcceleration = AV_PIX_FMT_VULKAN;
#endif
    }
    else if(hw == decoders.CUDA)
      conf.hardwareAcceleration = AV_PIX_FMT_CUDA;
    else if(hw == decoders.QSV)
      conf.hardwareAcceleration = AV_PIX_FMT_QSV;
    else if(hw == decoders.VDPAU)
      conf.hardwareAcceleration = AV_PIX_FMT_VDPAU;
    else if(hw == decoders.VAAPI)
      conf.hardwareAcceleration = AV_PIX_FMT_VAAPI;
    else if(hw == decoders.D3D)
      conf.hardwareAcceleration = AV_PIX_FMT_D3D11;
#if defined(_WIN32) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 29, 100)
    else if(hw == decoders.D3D12)
      conf.hardwareAcceleration = AV_PIX_FMT_D3D12;
#endif
    else if(hw == decoders.DXVA)
      conf.hardwareAcceleration = AV_PIX_FMT_DXVA2_VLD;
    else if(hw == decoders.VideoToolbox)
      conf.hardwareAcceleration = AV_PIX_FMT_VIDEOTOOLBOX;
    else if(hw == decoders.V4L2)
      conf.hardwareAcceleration = AV_PIX_FMT_DRM_PRIME;
    else if(hw == decoders.VulkanVideo)
      conf.hardwareAcceleration = AV_PIX_FMT_VULKAN;
  }
  return conf;
}

Model::Model(
    const TimeVal& duration, const QString& path, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{duration, id, "VideoProcess", parent}
    , m_nativeTempo{120}
{
  metadata().setInstanceName(*this);
  setLoops(true);
  setNativeTempo(Media::tempoAtStartDate(*this));
  setPath(path);
  setSize(QSizeF{size().width(), 54});

  m_outlets.push_back(new TextureOutlet{"Video Out", Id<Process::Port>(0), this});
}

Model::~Model()
{
  unwatchFile();
}

std::shared_ptr<video_decoder> Model::makeDecoder() const noexcept
try
{
  auto dec = std::make_shared<video_decoder>(videoDecoderConfiguration());
  if(!dec->load(absolutePath().toStdString()))
    return {};
  return dec;
}
catch(...)
{
  return {};
}

QString Model::absolutePath() const noexcept
{
  // A stream url is already absolute; locateFilePath would anchor it to the
  // document folder and hand the decoder "/home/me/proj/rtsp:/host/stream".
  if(score::isRemoteUrl(m_path))
    return m_path;
  return score::locateFilePath(m_path, score::IDocument::documentContext(*this));
}

void Model::setPath(const QString& f)
{
  if(f == m_path)
    return;

  m_path = f;

  const auto path = absolutePath();
  watchFile(path);
  // A stream has no length to look for, and may never answer.
  std::optional<VideoProps> prop;
  if(!score::isRemoteUrl(f))
    prop = guessVideoProps(path);
  const auto before = m_fileDuration;
  setFileDuration(prop ? prop->duration : TimeVal::zero());
  if(m_fileDuration.impl > 0)
    setLoopDuration(m_fileDuration);
  pathChanged(f);
  if(m_fileDuration == before)
    contentDurationChanged();
}

void Model::setFile(const QString& f, TimeVal loop)
{
  const bool changed = f != m_path;
  m_path = f;
  setLoopDuration(loop);
  if(changed)
  {
    followFile();
    pathChanged(f);
  }
}

void Model::setFileDuration(TimeVal d)
{
  if(d == m_fileDuration)
    return;
  m_fileDuration = d;
  contentDurationChanged();
}

void Model::watchFile(const QString& path)
{
  unwatchFile();
  m_missing.watch(
      score::isRemoteUrl(path) ? QString{} : path, [this] { contentDurationChanged(); });
  // A stream has no file to follow.
  if(path.isEmpty() || score::isRemoteUrl(path))
    return;
  m_watchedPath = path;
  m_onFileChanged = std::make_shared<std::function<void()>>([self = QPointer{this}] {
    ossia::qt::run_async(qApp, [self] {
      if(self)
        self->probeFile();
    });
  });
  score::FileWatch::instance().add(m_watchedPath, m_onFileChanged);
}

void Model::unwatchFile()
{
  if(m_onFileChanged)
    score::FileWatch::instance().remove(m_watchedPath, m_onFileChanged);
  m_onFileChanged.reset();
  m_watchedPath.clear();
}

void Model::followFile()
{
  watchFile(absolutePath());
  if(m_watchedPath.isEmpty())
    setFileDuration(TimeVal::zero());
  probeFile();
}

void Model::probeFile()
{
  if(m_watchedPath.isEmpty())
    return;
  // One at a time, however often a file that is being written changes.
  if(m_probing)
  {
    m_probeAgain = true;
    return;
  }
  m_probing = true;
  score::TaskPool::instance().post([self = QPointer{this}, path = m_watchedPath] {
    const auto prop = guessVideoProps(path);
    ossia::qt::run_async(
        qApp, [self, path, d = prop ? prop->duration : TimeVal::zero()] {
      if(!self)
        return;
      self->m_probing = false;
      if(path == self->m_watchedPath)
        self->setFileDuration(d);
      if(std::exchange(self->m_probeAgain, false))
        self->probeFile();
    });
  });
}

TimeVal Model::contentDuration() const noexcept
{
  // A stream has no end.
  return score::isRemoteUrl(m_path) ? TimeVal::zero() : m_fileDuration;
}

void Model::mapExternalFiles(Process::ExternalFileMap& map)
{
  Process::ProcessModel::mapExternalFiles(map);
  const QString path = m_path.trimmed();
  if(path.isEmpty())
    return;

  const QString next = map.map(
      {.path = path,
       .kind = score::FileKind::Video,
       .usage = Process::FileUsage::Input,
       .directory = false,
       .rewritable = true,
       .owner = map.owner});
  if(!next.isEmpty() && next != path)
    map.addCommand(new RelocateVideo{*this, next});
}

score::gfx::ScaleMode Model::scaleMode() const noexcept
{
  return m_scaleMode;
}

void Model::setScaleMode(score::gfx::ScaleMode t)
{
  if(t != m_scaleMode)
  {
    m_scaleMode = t;
    scaleModeChanged(t);
  }
}

score::gfx::PlaybackMode Model::playbackMode() const noexcept
{
  return m_playbackMode;
}

void Model::setPlaybackMode(score::gfx::PlaybackMode t)
{
  if(t != m_playbackMode)
  {
    m_playbackMode = t;
    playbackModeChanged(t);
  }
}

::Video::OutputFormat Model::outputFormat() const noexcept
{
  return m_outputFormat;
}

void Model::setOutputFormat(::Video::OutputFormat t)
{
  if(t != m_outputFormat)
  {
    m_outputFormat = t;
    outputFormatChanged(t);
  }
}

::Video::Tonemap Model::tonemap() const noexcept
{
  return m_tonemap;
}

void Model::setTonemap(::Video::Tonemap t)
{
  if(t != m_tonemap)
  {
    m_tonemap = t;
    tonemapChanged(t);
  }
}

double Model::nativeTempo() const noexcept
{
  return m_nativeTempo;
}

void Model::setNativeTempo(double t)
{
  if(t != m_nativeTempo)
  {
    m_nativeTempo = t;
    nativeTempoChanged(t);
  }
}

bool Model::ignoreTempo() const noexcept
{
  return m_ignoreTempo;
}

void Model::setIgnoreTempo(bool t)
{
  if(t != m_ignoreTempo)
  {
    m_ignoreTempo = t;
    ignoreTempoChanged(t);
  }
}

QSet<QString> DropHandler::mimeTypes() const noexcept
{
  return {}; // TODO
}

QSet<QString> LibraryHandler::acceptedFiles() const noexcept
{
  return {"mkv", "mov", "mp4", "h264", "avi", "hap",  "mpg", "mpeg",
          "imf", "mxf", "mts", "m2ts", "mj2", "webm", "y4m", "nut", "ts"};
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  return {"mkv", "mov", "mp4", "h264", "avi", "hap",  "mpg", "mpeg",
          "imf", "mxf", "mts", "m2ts", "mj2", "webm", "y4m", "nut", "ts"};
}

bool NodeDropHandler::accepts(
    const Process::ProcessModel& proc, const QString& path) const noexcept
{
  return qobject_cast<const Model*>(&proc)
         && DropHandler{}.fileExtensions().contains(QFileInfo{path}.suffix().toLower());
}

void NodeDropHandler::drop(
    const Process::ProcessModel& proc, const score::FilePath& path,
    const score::DocumentContext& ctx) const
{
  auto* video = qobject_cast<const Model*>(&proc);
  if(!video || video->path() == path.relative)
    return;
  CommandDispatcher<>{ctx.commandStack}.submit<ChangeVideo>(*video, path.relative);
}

bool acceptsDrop(const QMimeData& mime) noexcept
{
  const auto urls = mime.urls();
  if(urls.empty())
    return false;
  const QFileInfo file{urls.front().toLocalFile()};
  return DropHandler{}.fileExtensions().contains(file.suffix().toLower());
}

// The sound of a video file comes with the video, in its own processes, in
// sync with it: a sound file process of it alone is not what is asked for.
std::vector<DropHandler::ConcreteKey> DropHandler::supersedes() const noexcept
{
  return {Media::Sound::DropHandler::static_concreteKey()};
}

UuidKey<Process::ProcessModel> DropHandler::processKey() const noexcept
{
  return Metadata<ConcreteKey_k, Gfx::Video::Model>::get();
}

void DropHandler::dropPath(
    std::vector<ProcessDrop>& vec, const score::FilePath& filename,
    const score::DocumentContext& ctx) const noexcept
{
  Process::ProcessDropHandler::ProcessDrop p;
  p.creation.prettyName = filename.basename;
  p.creation.customData = filename.relative;

  if(auto props = guessVideoProps(filename.absolute))
  {
    p.duration = props->duration;

    // First all the video streams
    for(std::size_t i = 0; i < props->streams.size(); i++)
    {
      if(props->streams[i] == AVMEDIA_TYPE_VIDEO)
      {
        p.creation.key = Metadata<ConcreteKey_k, Gfx::Video::Model>::get();
        p.setup = {};
        vec.push_back(p);
      }
    }

    // Then all the audio streams
    for(std::size_t i = 0; i < props->streams.size(); i++)
    {
      if(props->streams[i] == AVMEDIA_TYPE_AUDIO)
      {
        p.creation.key = Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get();
        p.setup = [i](Process::ProcessModel& proc, score::Dispatcher& disp) {
          auto& p = safe_cast<Media::Sound::ProcessModel&>(proc);
          disp.submit(new Media::ChangeStream(p, (int)i));
        };
        vec.push_back(p);
      }
    }
  }
}

}

namespace Gfx
{
ChangeVideo::ChangeVideo(const Video::Model& model, QString path)
    : m_model{model}
    , m_old{model.path()}
    , m_new{std::move(path)}
    , m_oldLoop{model.loopDuration()}
{
}

void ChangeVideo::undo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setFile(m_old, m_oldLoop);
}

void ChangeVideo::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setPath(m_new);
}

void ChangeVideo::update(const Video::Model&, QString path)
{
  m_new = std::move(path);
}

void ChangeVideo::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_oldLoop;
}

void ChangeVideo::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new >> m_oldLoop;
}

RelocateVideo::RelocateVideo(const Video::Model& model, QString path)
    : m_model{model}
    , m_old{model.path()}
    , m_new{std::move(path)}
{
}

void RelocateVideo::undo(const score::DocumentContext& ctx) const
{
  auto& video = m_model.find(ctx);
  video.setFile(m_old, video.loopDuration());
}

void RelocateVideo::redo(const score::DocumentContext& ctx) const
{
  auto& video = m_model.find(ctx);
  video.setFile(m_new, video.loopDuration());
}

void RelocateVideo::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new;
}

void RelocateVideo::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new;
}
}

template <>
void DataStreamReader::read(const Gfx::Video::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);

  m_stream << proc.m_path << proc.m_scaleMode << proc.m_nativeTempo
           << proc.m_ignoreTempo << proc.m_playbackMode
           << proc.m_outputFormat << proc.m_tonemap;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::Video::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);

  // Not setPath: the loop length that was saved is the one to keep.
  m_stream >> proc.m_path >> proc.m_scaleMode >> proc.m_nativeTempo >> proc.m_ignoreTempo
      >> proc.m_playbackMode >> proc.m_outputFormat >> proc.m_tonemap;
  proc.followFile();
  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::Video::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);
  obj["FilePath"] = proc.m_path;
  obj["Scale"] = (int)proc.m_scaleMode;
  obj["Playback"] = (int)proc.m_playbackMode;
  obj["Tempo"] = proc.m_nativeTempo;
  obj["IgnoreTempo"] = proc.m_ignoreTempo;
  obj["OutputFormat"] = (int)proc.m_outputFormat;
  obj["Tonemap"] = (int)proc.m_tonemap;
}

template <>
void JSONWriter::write(Gfx::Video::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  // Documents from before the loop length was saved take the file's.
  if(obj.tryGet("LoopDuration"))
  {
    proc.m_path = obj["FilePath"].toString();
    proc.followFile();
  }
  else
    proc.setPath(obj["FilePath"].toString());

  if(auto sc = obj.tryGet("Scale"))
    proc.m_scaleMode = static_cast<score::gfx::ScaleMode>(sc->toInt());

  if(auto pb = obj.tryGet("Playback"))
    proc.m_playbackMode = static_cast<score::gfx::PlaybackMode>(pb->toInt());

  if(auto pb = obj.tryGet("OutputFormat"))
    proc.m_outputFormat = static_cast<::Video::OutputFormat>(pb->toInt());
  else
    proc.m_outputFormat = ::Video::OutputFormat::SDR;

  if(auto pb = obj.tryGet("Tonemap"))
    proc.m_tonemap = static_cast<::Video::Tonemap>(pb->toInt());
  else
    proc.m_tonemap = ::Video::Tonemap::Auto;

  proc.m_nativeTempo = obj["Tempo"].toDouble();
  proc.m_ignoreTempo = obj["IgnoreTempo"].toBool();
}
