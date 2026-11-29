#include "LibavDevice.hpp"

#if SCORE_HAS_LIBAV
#include <State/MessageListSerialization.hpp>

#include <Audio/AudioTick.hpp>
#include <Audio/BridgeSettings.hpp>
#include <Audio/BridgeStatus.hpp>
#include <Audio/EngineFormat.hpp>
#include <Audio/Settings/Model.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxParameter.hpp>
#include <Gfx/Graph/VideoNode.hpp>
#include <Gfx/Libav/LibavEncoder.hpp>
#include <Gfx/Libav/LibavEncoderNode.hpp>
#include <Gfx/Libav/LibavOutputStream.hpp>
#include <Gfx/Libav/LibavSettingsWidget.hpp>
#include <Media/LibavIntrospection.hpp>
#include <Video/LibavStreamInput.hpp>

#include <score/serialization/JSONParse.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/serialization/MimeVisitor.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/audio/bridged_audio_parameter.hpp>
#include <ossia/network/generic/generic_node.hpp>

#include <ossia-qt/name_utils.hpp>

#include <wobjectimpl.h>

#include <atomic>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
}

namespace Gfx
{
// Audio parameter that reads from LibavStreamInput's AudioRingBuffer
// Resolve file paths (<PROJECT>:, <LIBRARY>:, relative) but leave URLs and
// filter graphs (lavfi) untouched.
static QString resolveLibavPath(
    const QString& path, const ossia::hash_map<QString, QString>& options,
    const score::DocumentContext& ctx)
{
  if(path.contains("://"))
    return path;

  auto it = options.find(QStringLiteral("format"));
  if(it != options.end() && it->second == QStringLiteral("lavfi"))
    return path;

  auto resolved = score::locateFilePath(path, ctx);
  return resolved.isEmpty() ? path : resolved;
}

// Protocol for FFmpeg input
class libav_input_protocol : public ossia::net::protocol_base
{
public:
  std::shared_ptr<Video::LibavStreamInput> stream;
  ossia::net::parameter_base* path_param{};

  // Stored so we can reload with the same options when the path changes at runtime
  ossia::hash_map<QString, QString> m_opts;
  std::map<std::string, std::string> m_std_opts;
  const score::DocumentContext& m_ctx;

  libav_input_protocol(
      const std::string& url, const ossia::hash_map<QString, QString>& opts,
      const score::DocumentContext& ctx,
      const ossia::audio_bridge_config& audio = {})
      : ossia::net::protocol_base{flags{}}
      , stream{std::make_shared<Video::LibavStreamInput>()}
      , m_opts{opts}
      , m_ctx{ctx}
  {
    for(const auto& [k, v] : opts)
      m_std_opts[k.toStdString()] = v.toStdString();

    const auto fmt = Audio::engineFormat(score::AppContext());
    stream->set_audio_engine_format(fmt.rate, fmt.max_block);
    stream->set_audio_bridge_config(audio);
    load_and_probe(url);
  }

  void load_and_probe(const std::string& url)
  {
    if(m_std_opts.empty())
      stream->load(url);
    else
      stream->load(url, m_std_opts);

    // Probe the stream to discover width/height/audio metadata.
    // This opens the format context and keeps it alive for later start().
    stream->probe();
  }

  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override
  {
    return false;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }

  std::string resolvePath(const std::string& path) const
  {
    return resolveLibavPath(QString::fromStdString(path), m_opts, m_ctx).toStdString();
  }

  void start_execution() override
  {
    // Read the current path from the parameter (user may have changed it
    // in the device explorer before hitting play)
    if(path_param)
    {
      try
      {
        auto v = path_param->value();
        if(auto s = v.target<std::string>())
        {
          if(!s->empty())
          {
            stream->stop();
            load_and_probe(resolvePath(*s));
          }
        }
      }
      catch(...)
      {
      }
    }

    stream->start();
  }
  void stop_execution() override { stream->stop(); }

  void pre_tick(std::size_t buffer_size) override
  {
    if(audio_parameter)
    {
      audio_parameter->bridge().set_reader_rate(
          Audio::execution_sample_rate.load(std::memory_order_relaxed));
      audio_parameter->pre_tick(buffer_size);
    }
  }

  ossia::bridged_audio_input_parameter* audio_parameter{};
};

// Device tree for FFmpeg input
class libav_input_device : public ossia::net::device_base
{
  ossia::net::generic_node root;

public:
  ~libav_input_device()
  {
    static_cast<libav_input_protocol*>(m_protocol.get())->audio_parameter = nullptr;
  }

  libav_input_device(
      GfxExecutionAction& ctx, std::unique_ptr<libav_input_protocol> proto,
      std::string name)
      : ossia::net::device_base{std::move(proto)}
      , root{name, *this}
  {
    m_capabilities.change_tree = true;
    auto* p = static_cast<libav_input_protocol*>(m_protocol.get());
    auto& input = p->stream;

    // Video output node
    if(input->width > 0 && input->height > 0)
    {
      root.add_child(
          std::make_unique<Gfx::simple_texture_input_node>(
              new score::gfx::CameraNode(input), &ctx, *this, "Video"));
    }

    // Audio output node
    if(input->has_audio() && input->audio_bridge())
    {
      const auto fmt = Audio::engineFormat(score::AppContext());
      auto audio_node = std::make_unique<ossia::net::generic_node>("Audio", *this, root);
      auto param = std::make_unique<ossia::bridged_audio_input_parameter>(
          *audio_node, input->audio_bridge(), fmt.max_block);
      p->audio_parameter = param.get();
      audio_node->set_parameter(std::move(param));
      Audio::addBridgeStatus(*audio_node, input->audio_bridge());
      root.add_child(std::move(audio_node));
    }

    // Expose path as a controllable parameter:
    // Setting it during execution stops the current stream and opens the new one.
    {
      auto path_node = std::make_unique<ossia::net::generic_node>("path", *this, root);
      auto* param = path_node->create_parameter(ossia::val_type::STRING);
      if(param)
      {
        param->set_access(ossia::access_mode::BI);
        param->push_value(input->url());

        p->path_param = param;

        param->add_callback([p](const ossia::value& v) {
          if(auto val = v.target<std::string>())
          {
            // Stop current stream and reload with the new path
            p->stream->stop();

            if(!val->empty())
            {
              p->load_and_probe(p->resolvePath(*val));
              p->stream->start();
            }
          }
        });
      }
      root.add_child(std::move(path_node));
    }
  }

  const ossia::net::generic_node& get_root_node() const override { return root; }
  ossia::net::generic_node& get_root_node() override { return root; }
};

// Protocol for FFmpeg output
class libav_output_protocol : public Gfx::gfx_protocol_base
{
public:
  LibavEncoder encoder;
  ossia::net::parameter_base* path_param{};
  const score::DocumentContext& m_ctx;

  explicit libav_output_protocol(
      const LibavOutputSettings& set, GfxExecutionAction& ctx,
      const score::DocumentContext& docCtx)
      : gfx_protocol_base{ctx}
      , encoder{set}
      , m_ctx{docCtx}
  {
  }

  ~libav_output_protocol() { stop_audio_thread(); }

  std::shared_ptr<ossia::audio_bridge> audio_bridge;
  ossia::bridged_audio_output_parameter* audio_parameter{};

  void post_tick(std::size_t buffer_size) override
  {
    if(audio_parameter)
    {
      audio_parameter->bridge().set_writer_rate(
          Audio::execution_sample_rate.load(std::memory_order_relaxed));
      audio_parameter->post_tick(buffer_size);
    }
  }

  void start_audio_thread()
  {
    if(!audio_bridge || m_audioThread.joinable())
      return;
    m_audioRunning = true;
    m_audioThread = std::thread{[this] {
      audio_bridge->reset();
      while(m_audioRunning.load(std::memory_order_acquire))
      {
        if(!encode_available(audio_block))
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }};
  }

  void stop_audio_thread()
  {
    m_audioRunning = false;
    if(m_audioThread.joinable())
      m_audioThread.join();
    if(audio_bridge)
      while(encode_available(1))
        ;
  }


  void start_execution() override
  {
    // Read the current path from the parameter (user may have changed it
    // in the device explorer before hitting play)
    if(path_param)
    {
      try
      {
        auto v = path_param->value();
        if(auto s = v.target<std::string>())
        {
          auto resolved = resolveLibavPath(
              QString::fromStdString(*s), {}, m_ctx);
          encoder.m_set.path = resolved;
        }
      }
      catch(...)
      {
      }
    }

    if(!encoder.m_set.path.isEmpty())
      encoder.start();
    start_audio_thread();
  }

  void stop_execution() override
  {
    stop_audio_thread();
    encoder.stop();
  }

private:
  static constexpr int audio_block = 1024;

  //! Encodes up to audio_block frames once at least min_frames are buffered
  bool encode_available(int min_frames)
  {
    const int n = std::min(audio_bridge->readable_frames(), audio_block);
    if(n < min_frames || n <= 0)
      return false;
    const int nch = audio_bridge->channels();
    m_audioData.resize(nch);
    float* ptrs[ossia::audio_ring::max_channels];
    for(int c = 0; c < nch; c++)
    {
      m_audioData[c].resize(n);
      ptrs[c] = m_audioData[c].data();
    }
    audio_bridge->read(std::span<float* const>(ptrs, nch), n);
    if(encoder.available())
      encoder.add_frame(m_audioData);
    return true;
  }

  std::vector<ossia::float_vector> m_audioData;
  std::thread m_audioThread;
  std::atomic_bool m_audioRunning{};
};

// Device tree for FFmpeg output
class libav_output_device : public ossia::net::device_base
{
  ossia::net::generic_node root;

public:
  ~libav_output_device()
  {
    static_cast<libav_output_protocol*>(m_protocol.get())->audio_parameter = nullptr;
  }

  libav_output_device(
      const LibavOutputSettings& set, LibavEncoder& enc,
      std::unique_ptr<gfx_protocol_base> proto, std::string name)
      : ossia::net::device_base{std::move(proto)}
      , root{name, *this}
  {
    auto& p = *static_cast<gfx_protocol_base*>(m_protocol.get());
    auto& out_proto = *static_cast<libav_output_protocol*>(m_protocol.get());
    auto node = new LibavEncoderNode{set, enc, 0};
    root.add_child(std::make_unique<gfx_node_base>(*this, p, node, "Video"));

    if(set.audio_channels > 0 && !set.audio_encoder_short.isEmpty())
    {
      const auto fmt = Audio::engineFormat(score::AppContext());
      auto bridge = std::make_shared<ossia::audio_bridge>();
      bridge->prepare(
          set.audio_channels, fmt.rate, fmt.rate, fmt.max_block, 1024,
          {.mode = ossia::audio_bridge_mode::back_pressure, .max_latency_ms = 2000.});
      auto audio = root.add_child(
          std::make_unique<ossia::net::generic_node>("Audio", *this, root));
      auto param = std::make_unique<ossia::bridged_audio_output_parameter>(
          *audio, bridge, fmt.max_block);
      Audio::addBridgeStatus(*audio, bridge);
      out_proto.audio_bridge = std::move(bridge);
      out_proto.audio_parameter = param.get();
      audio->set_parameter(std::move(param));
    }

    // Expose path as a controllable parameter:
    // Setting it during execution starts/stops/changes the output file.
    {
      auto path_node = std::make_unique<ossia::net::generic_node>("path", *this, root);
      auto* param = path_node->create_parameter(ossia::val_type::STRING);
      if(param)
      {
        param->set_access(ossia::access_mode::BI);
        param->push_value(set.path.toStdString());

        out_proto.path_param = param;

        param->add_callback([&enc, &out_proto](const ossia::value& v) {
          if(auto val = v.target<std::string>())
          {
            // Hold the mux mutex to prevent concurrent add_frame during stop/start
            std::lock_guard lock{enc.m_muxMutex};

            // Stop current encoding (use stop_impl — lock already held)
            enc.stop_impl();

            if(!val->empty())
            {
              // Resolve path and restart
              enc.m_set.path = resolveLibavPath(
                  QString::fromStdString(*val), {}, out_proto.m_ctx);
              enc.start();
            }
          }
        });
      }
      root.add_child(std::move(path_node));
    }
  }

  const ossia::net::generic_node& get_root_node() const override { return root; }
  ossia::net::generic_node& get_root_node() override { return root; }
};

// Unified Score-facing device (handles both Input and Output based on direction)
class LibavDevice final : public Gfx::GfxOutputDevice
{
  W_OBJECT(LibavDevice)
public:
  using GfxOutputDevice::GfxOutputDevice;
  ~LibavDevice();

private:
  void disconnect() override;
  bool reconnect() override;
  ossia::net::device_base* getDevice() const override { return m_dev.get(); }

  mutable std::unique_ptr<ossia::net::device_base> m_dev;
};

W_OBJECT_IMPL(Gfx::LibavDevice)

LibavDevice::~LibavDevice() { }

void LibavDevice::disconnect()
{
  GfxOutputDevice::disconnect();
  auto prev = std::move(m_dev);
  m_dev = {};
  if(prev)
    deviceChanged(prev.get(), nullptr);
}

bool LibavDevice::reconnect()
{
  disconnect();

  try
  {
    auto set = this->settings().deviceSpecificSettings.value<LibavSettings>();
    auto plug = m_ctx.findPlugin<Gfx::DocumentPlugin>();
    if(!plug)
      return false;

    // Video and sound, either way; the direction is a setting, hence here
    // rather than in the constructor.
    using Device::NodeKind;
    m_capas.nodeKinds = set.direction == LibavSettings::Input
                            ? NodeKind::TextureIn | NodeKind::AudioIn
                            : NodeKind::TextureOut | NodeKind::AudioOut;

    // Resolve <PROJECT>:, <LIBRARY>:, and relative paths before passing to FFmpeg.
    // URLs (rtsp://, srt://, etc.) and filter graphs (lavfi) are left as-is.
    auto resolvedPath = resolveLibavPath(set.path, set.options, m_ctx);

    if(set.direction == LibavSettings::Input)
    {
      auto proto = std::make_unique<libav_input_protocol>(
          resolvedPath.toStdString(), set.options, m_ctx,
          Audio::BridgeSettings::fromString(set.audio_buffering).config());
      m_dev = std::make_unique<libav_input_device>(
          plug->exec, std::move(proto), this->settings().name.toStdString());
    }
    else
    {
      auto outSet = set.toOutputSettings();
      outSet.path = resolvedPath;
      auto proto = new libav_output_protocol{outSet, plug->exec, m_ctx};
      m_dev = std::make_unique<libav_output_device>(
          outSet, proto->encoder, std::unique_ptr<libav_output_protocol>(proto),
          this->settings().name.toStdString());
    }
    deviceChanged(nullptr, m_dev.get());
  }
  catch(std::exception& e)
  {
    qDebug() << "FFmpeg: Could not connect:" << e.what();
  }
  catch(...)
  {
  }

  return connected();
}

// ============================================================================
// PROTOCOL FACTORY
// ============================================================================

QString LibavProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("FFmpeg");
}

QString LibavProtocolFactory::category() const noexcept
{
  return StandardCategories::media;
}

QUrl LibavProtocolFactory::manual() const noexcept
{
  return {};
}

Device::DeviceInterface* LibavProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  return new LibavDevice(settings, ctx);
}

const Device::DeviceSettings& LibavProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "FFmpeg";
    LibavSettings specif;
    specif.direction = LibavSettings::Input;
    s.deviceSpecificSettings = QVariant::fromValue(specif);
    return s;
  }();
  return settings;
}

Device::AddressDialog* LibavProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
    QWidget* parent)
{
  return nullptr;
}

Device::AddressDialog* LibavProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& set, const Device::DeviceInterface& dev,
    const score::DocumentContext& ctx, QWidget* parent)
{
  return nullptr;
}

Device::ProtocolSettingsWidget* LibavProtocolFactory::makeSettingsWidget()
{
  return new LibavSettingsWidget;
}

QVariant
LibavProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<LibavSettings>(visitor);
}

void LibavProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<LibavSettings>(data, visitor);
}

QVariant LibavProtocolFactory::relocateExternalFiles(
    const QVariant& settings, const FileMapper& map) const
{
  auto set = settings.value<LibavSettings>();
  if(set.path.isEmpty())
    return {};

  // An input device reads a media file, which is a project dependency like
  // any other; an output device writes one, so only its destination follows
  // the project.
  const bool output = set.direction == LibavSettings::Output;
  const QString next = map(
      set.path, output ? score::FileKind::Video : score::guessFileKind(set.path),
      output);
  if(next.isEmpty() || next == set.path)
    return {};

  set.path = next;
  return QVariant::fromValue(set);
}

bool LibavProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  return true;
}

}

// ============================================================================
// SERIALIZATION
// ============================================================================

SCORE_SERALIZE_DATASTREAM_DEFINE(Gfx::LibavSettings);

template <>
void DataStreamReader::read(const Gfx::LibavSettings& n)
{
  m_stream << (int)n.direction << n.path << n.width << n.height << n.rate
           << n.audio_channels << n.threads << n.audio_encoder_short
           << n.audio_encoder_long << n.audio_converted_smpfmt << n.audio_sample_rate
           << n.video_encoder_short << n.video_encoder_long << n.video_render_pixfmt
           << n.video_converted_pixfmt << n.muxer << n.muxer_long << n.options
           << n.input_transfer << n.audio_buffering;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::LibavSettings& n)
{
  int dir{};
  m_stream >> dir >> n.path >> n.width >> n.height >> n.rate >> n.audio_channels
      >> n.threads >> n.audio_encoder_short >> n.audio_encoder_long
      >> n.audio_converted_smpfmt >> n.audio_sample_rate >> n.video_encoder_short
      >> n.video_encoder_long >> n.video_render_pixfmt >> n.video_converted_pixfmt
      >> n.muxer >> n.muxer_long >> n.options >> n.input_transfer >> n.audio_buffering;
  n.direction = (Gfx::LibavSettings::Direction)dir;
  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::LibavSettings& n)
{
  obj["Direction"] = (int)n.direction;
  obj["Path"] = n.path;
  obj["Width"] = n.width;
  obj["Height"] = n.height;
  obj["Rate"] = n.rate;
  obj["AudioChannels"] = n.audio_channels;
  obj["Threads"] = n.threads;
  obj["AudioEncoderShort"] = n.audio_encoder_short;
  obj["AudioEncoderLong"] = n.audio_encoder_long;
  obj["AudioSmpFmt"] = n.audio_converted_smpfmt;
  obj["AudioSampleRate"] = n.audio_sample_rate;
  obj["VideoEncoderShort"] = n.video_encoder_short;
  obj["VideoEncoderLong"] = n.video_encoder_long;
  obj["VideoRenderPixFmt"] = n.video_render_pixfmt;
  obj["VideoConvertedPixFmt"] = n.video_converted_pixfmt;
  obj["Muxer"] = n.muxer;
  obj["MuxerLong"] = n.muxer_long;
  obj["Options"] = n.options;
  obj["InputTransfer"] = n.input_transfer;
  if(!n.audio_buffering.isEmpty())
    obj["AudioBuffering"] = n.audio_buffering;
}

template <>
void JSONWriter::write(Gfx::LibavSettings& n)
{
  score::parseJsonField(obj, "Direction", n.direction);
  score::parseJsonField(obj, "Path", n.path);
  score::parseJsonField(obj, "Width", n.width);
  score::parseJsonField(obj, "Height", n.height);
  score::parseJsonField(obj, "Rate", n.rate);
  score::parseJsonField(obj, "AudioChannels", n.audio_channels);
  score::parseJsonField(obj, "Threads", n.threads);
  score::parseJsonField(obj, "AudioEncoderShort", n.audio_encoder_short);
  score::parseJsonField(obj, "AudioEncoderLong", n.audio_encoder_long);
  score::parseJsonField(obj, "AudioSmpFmt", n.audio_converted_smpfmt);
  score::parseJsonField(obj, "AudioSampleRate", n.audio_sample_rate);
  score::parseJsonField(obj, "VideoEncoderShort", n.video_encoder_short);
  score::parseJsonField(obj, "VideoEncoderLong", n.video_encoder_long);
  score::parseJsonField(obj, "VideoRenderPixFmt", n.video_render_pixfmt);
  score::parseJsonField(obj, "VideoConvertedPixFmt", n.video_converted_pixfmt);
  score::parseJsonField(obj, "Muxer", n.muxer);
  score::parseJsonField(obj, "MuxerLong", n.muxer_long);
  if(auto v = obj.tryGet("Options"); v && v->obj.IsArray())
    n.options <<= *v;
  score::parseJsonField(obj, "InputTransfer", n.input_transfer);
  score::parseJsonField(obj, "AudioBuffering", n.audio_buffering);
}

#endif
