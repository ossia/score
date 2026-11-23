#include "TextureRecorder.hpp"
#include "VideoEncoding.hpp"

#include <Media/Libav.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableData.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxInputDevice.hpp>
#include <Gfx/Libav/LibavEncoder.hpp>
#include <Gfx/Libav/LibavEncoderNode.hpp>
#include <Gfx/Libav/LibavOutputStream.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <QTimer>

#if SCORE_HAS_LIBAV
extern "C" {
#include <libavcodec/avcodec.h>
}
#endif

namespace Recording
{
QString VideoSettings::extension() const
{
  return extensionOfMuxer(videoEncodingFromJson(encoder).value_or(defaultVideoEncoding()).muxer);
}

namespace
{
#if SCORE_HAS_LIBAV
Gfx::LibavOutputSettings videoSettings(const QString& file, QSize size, int fps)
{
  // The FFmpeg output device's settings, as chosen, else the first preset
  const auto e = videoEncodingFromJson(v.encoder).value_or(defaultVideoEncoding());
  auto s = e.toOutputSettings();
  s.path = file;
  s.audio_channels = 0;
  s.video_render_pixfmt = QStringLiteral("rgba");
  // H.264 when it is there, else lossless FFV1, which every FFmpeg has
  if(avcodec_find_encoder_by_name("libx264"))
  {
    s.video_encoder_short = QStringLiteral("libx264");
    s.video_converted_pixfmt = QStringLiteral("yuv420p");
    s.options = {{"preset", "veryfast"}, {"crf", "18"}};
  }
  else
  {
    s.video_encoder_short = QStringLiteral("ffv1");
    s.video_converted_pixfmt = QStringLiteral("yuv420p");
    s.options.clear();
  }
  return s;
}
#endif
}

bool TextureRecorder::canRecord(const Process::Port& port) noexcept
{
  return qobject_cast<const Gfx::TextureOutlet*>(&port)
         || qobject_cast<const Gfx::TextureInlet*>(&port);
}

ossia::gfx::port_index
TextureRecorder::producerOf(const Process::Port& port, const score::DocumentContext& doc)
{
  constexpr ossia::gfx::port_index none{-1, -1};
  if(auto* out = qobject_cast<const Gfx::TextureOutlet*>(&port))
    return out->graphicsPort();
  // An inlet: what its cables bring, else the device its address names
  for(const auto& path : port.cables())
    if(auto* cable = path.try_find(doc))
      if(auto* src = qobject_cast<Gfx::TextureOutlet*>(cable->source().try_find(doc)))
        return src->graphicsPort();
  const auto& addr = port.address().address;
  if(addr.device.isEmpty())
    return none;
  auto* devices = doc.findPlugin<Explorer::DeviceDocumentPlugin>();
  auto* dev = devices ? devices->list().findDevice(addr.device) : nullptr;
  auto* ossia_dev = dev ? dev->getDevice() : nullptr;
  if(!ossia_dev)
    return none;
  if(auto* node = Device::findNodeFromPath(addr.path, *ossia_dev))
    if(auto* p = dynamic_cast<Gfx::texture_source_parameter*>(node->get_parameter()))
      return p->source();
  return none;
}

TextureRecorder::TextureRecorder(
    const Process::Port& port, const score::DocumentContext& ctx, QString file, int fps)
    : m_port{&port}
    , m_ctx{ctx}
    , m_file{std::move(file)}
    , m_fps{std::max(1, fps)}
{
  m_follow.setInterval(250);
  connect(&m_follow, &QTimer::timeout, this, &TextureRecorder::follow);
}

TextureRecorder::~TextureRecorder()
{
  stop();
}

#if SCORE_HAS_LIBAV
namespace
{
// The node is let go of by the render thread, some time after it is
// unregistered: it keeps the encoder it writes to alive until then. The
// holder is a base listed first, so that the encoder outlives the node part.
struct EncoderHolder
{
  std::shared_ptr<Gfx::LibavEncoder> held;
};
struct TakeEncoderNode final
    : EncoderHolder
    , Gfx::LibavEncoderNode
{
  TakeEncoderNode(
      const Gfx::LibavOutputSettings& set, std::shared_ptr<Gfx::LibavEncoder> enc)
      : EncoderHolder{std::move(enc)}
      , Gfx::LibavEncoderNode{set, *held, 0}
  {
  }
};
}
#endif
  auto* out = qobject_cast<const Gfx::TextureOutlet*>(m_port.data());
  auto* plug = m_ctx.findPlugin<Gfx::DocumentPlugin>();
  if(!out || !plug)
    return false;
  m_preview = std::make_unique<Gfx::TexturePreview>();
  m_preview->attach(&plug->context, out->graphicsPort(), QSize{max_side, max_side});
  if(!m_preview->attached())
    return false;
  }
  m_node = plug->context.register_preview_node(
      std::make_unique<TakeEncoderNode>(set, m_encoder));
  follow();
  m_follow.start();
  return true;
#else
  return false;
#endif
}

void TextureRecorder::follow()
{
  // The producer is made again when its process or its device is
  auto* plug = m_ctx.findPlugin<Gfx::DocumentPlugin>();
  if(!plug || m_node < 0)
    return;
  // The outlet gets another producer when its process is made again
  if(auto* out = qobject_cast<const Gfx::TextureOutlet*>(m_port.data()))
    m_preview->setProducer(out->graphicsPort());

  QImage img = m_preview->image();
  if(img.isNull())
    return;
  auto& gfx = plug->context;
  if(m_source.node >= 0)
    gfx.disconnect_preview_node(
        {m_source, {m_node, 0}, Process::CableType::ImmediateGlutton});
  m_source = src;
  if(m_source.node >= 0)
    gfx.connect_preview_node({m_source, {m_node, 0}, Process::CableType::ImmediateGlutton});
}

int64_t TextureRecorder::frames() const noexcept
{
#if SCORE_HAS_LIBAV
  Gfx::LibavEncoder enc{videoSettings(m_file, m_frameSize, m_fps)};
  if(enc.start() != 0)
  {
    std::unique_lock lk{m_lock};
    m_queue.clear();
    return;
  }
  for(;;)
  {
    QImage img;
    {
      std::unique_lock lk{m_lock};
      m_cond.wait(lk, [this] { return m_done || !m_queue.empty(); });
      if(m_queue.empty() && m_done)
        break;
      img = std::move(m_queue.front());
      m_queue.pop_front();
    }
    if(enc.add_frame(img.constBits(), AV_PIX_FMT_RGBA, img.width(), img.height()) == 0)
      m_written++;
  }
  enc.stop();
#endif
  return m_frames;
}

void TextureRecorder::stop()
{
  m_follow.stop();
#if SCORE_HAS_LIBAV
  if(!m_encoder)
    return;
  m_frames = frames();
  if(auto* plug = m_ctx.findPlugin<Gfx::DocumentPlugin>())
  {
    auto& gfx = plug->context;
    if(m_source.node >= 0)
      gfx.disconnect_preview_node(
          {m_source, {m_node, 0}, Process::CableType::ImmediateGlutton});
    if(m_node >= 0)
      gfx.unregister_preview_node(m_node);
  }
  m_node = -1;
  m_source = {-1, -1};
  // Frames still being rendered find the file closed: the encoder checks
  // under its lock. The node keeps it alive until the render thread lets go.
  m_encoder->stop();
  m_encoder.reset();
#endif
}
}
