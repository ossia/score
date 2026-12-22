#include <Media/Libav.hpp>
#if SCORE_HAS_LIBAV
#include "CameraInput.hpp"

#include <Video/CameraPermission.hpp>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <Video/GpuFormats.hpp>
#include <Video/CameraOpenOptions.hpp>
#include <Video/NewestPacket.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/fmt.hpp>
#include <ossia/detail/thread.hpp>

#include <QDebug>
#include <QElapsedTimer>

#include <chrono>
#include <functional>
#include <mutex>
#include <thread>
namespace Video
{

ExternalInput::~ExternalInput() = default;

bool ExternalInput::notifyFormatChange(
    int new_w, int new_h, AVPixelFormat new_pixfmt) noexcept
{
  if(new_w == this->width && new_h == this->height
     && new_pixfmt == this->pixel_format)
    return false;
  this->width = new_w;
  this->height = new_h;
  this->pixel_format = new_pixfmt;
  return true;
}

struct CameraInput::PendingStart
{
  //! Held while the answer is acted on, so that the input can neither die nor be
  //! stopped from another thread while the device is being opened.
  //! Recursive: libavdevice runs the main run loop while it opens the device,
  //! which can deliver a stop() on that same thread.
  std::recursive_mutex mutex;
  CameraInput* self{};

  std::atomic_bool requested{};
  std::atomic_bool wanted{};
};

CameraInput::CameraInput() noexcept
    : m_pendingStart{std::make_shared<PendingStart>()}
{
  realTime = true;
  m_pendingStart->self = this;
}

CameraInput::~CameraInput() noexcept
{
  {
    std::lock_guard lock{m_pendingStart->mutex};
    m_pendingStart->self = nullptr;
  }
  close_file();
}

// On macOS, avformat_open_input on a camera the user has not allowed waits for a
// first frame that never comes, on the calling thread. Find out beforehand, and if
// the user still has to answer, ask them and open the device once they agree.
// Returns false when start() must not go on opening the device now.
bool CameraInput::start_when_authorized() noexcept
{
  if(m_inputKind != "avfoundation")
    return true;

  // libavdevice's "Capture screen N" devices are screens, not cameras: they are
  // covered by the screen recording permission, which macOS asks for by itself.
  if(m_inputDevice.starts_with("Capture screen"))
    return true;

  switch(cameraAuthorization())
  {
    case CameraAuthorization::Authorized:
      return true;

    case CameraAuthorization::Denied:
      qWarning() << "Camera: access denied. Allow it in System Settings > "
                    "Privacy & Security > Camera.";
      return false;

    case CameraAuthorization::NotDetermined:
      break;
  }

  qDebug() << "Camera: waiting for the user to allow camera access";
  m_pendingStart->wanted = true;
  if(m_pendingStart->requested.exchange(true))
    return false;

  requestCameraAuthorization(
      [weak = std::weak_ptr<PendingStart>{m_pendingStart}](bool granted) {
    auto pending = weak.lock();
    if(!pending)
      return;

    std::lock_guard lock{pending->mutex};
    pending->requested = false;
    // Stopped or destroyed while the prompt was up
    if(!pending->wanted.exchange(false) || !pending->self)
      return;

    if(granted)
    {
      if(!pending->self->start())
        qWarning() << "Camera: could not start after access was granted";
    }
    else
    {
      qWarning() << "Camera: access denied by the user";
    }
  });
  return false;
}

bool CameraInput::load(
    const std::string& inputKind, const std::string& inputDevice, int w, int h,
    double fps, int codec, int pixelfmt) noexcept
{
  close_file();
  m_inputKind = inputKind;
  if(auto it = m_inputKind.find(','); it != std::string::npos)
    m_inputKind.erase(it);
  if(auto it = m_inputKind.find(' '); it != std::string::npos)
    m_inputKind.erase(it);
  if(auto it = m_inputKind.find(':'); it != std::string::npos)
    m_inputKind.erase(it);
  m_inputDevice = inputDevice;

  this->width = w;
  this->height = h;
  this->fps = fps;
  this->m_requestedFps = fps;
  this->m_requestedCodec = (AVCodecID)codec;
  this->m_requestedPixfmt = (AVPixelFormat)pixelfmt;
  this->m_conf.ignorePTS = realTime;
  this->m_conf.useCase = DecodeUseCase::Live;

  auto ifmt = av_find_input_format(m_inputKind.c_str());
  return (bool)ifmt;
}

bool CameraInput::alloc_format_context() noexcept
{
  m_formatContext = avformat_alloc_context();
  if(!m_formatContext)
    return false;

  m_formatContext->flags |= AVFMT_FLAG_NONBLOCK;
  m_formatContext->flags |= AVFMT_FLAG_NOBUFFER;
  m_formatContext->flags |= AVFMT_FLAG_FLUSH_PACKETS;
  m_interrupt.install(*m_formatContext);
  return true;
}

bool CameraInput::start() noexcept
{
  if(m_running)
    return false;

  auto ifmt = av_find_input_format(m_inputKind.c_str());
  if(!ifmt)
    return false;

  if(!start_when_authorized())
    return false;

  m_interrupt.reset();

  if(!alloc_format_context())
    return false;

  // An opened stream replaces it with what the device says it delivers.
  fps = m_rate > 0. ? m_rate : m_requestedFps;
  AVDictionary* options = cameraOpenOptions(
      m_requestedCodec, m_requestedPixfmt, fps, this->width, this->height);

  // "input_format" is v4l2's own option name. dshow has no codec option at all --
  // it reads the forced codec off the format context -- so a compressed mode
  // selected on Windows was dropped and the demuxer took whichever format matched
  // the size and framerate first, usually raw YUY2.
  m_formatContext->video_codec_id = this->m_requestedCodec;

  int ret{};
  {
    LibavTimeout timeout{m_interrupt, open_timeout};

    ret = avformat_open_input(&m_formatContext, m_inputDevice.c_str(), ifmt, &options);
    av_dict_free(&options);

    if(ret < 0)
    {
      qDebug() << "avformat_open_input" << av_to_string(ret);

      // Not expired(): an elapsed deadline is exactly when to try the fallback.
      if(m_interrupt.aborted())
      {
        close_file();
        return false;
      }

      // avformat_open_input freed the context: the flags and the interrupt
      // callback have to be installed again before retrying.
      if(!alloc_format_context())
      {
        close_file();
        return false;
      }

      // A fresh budget, not what the first attempt left.
      LibavTimeout retry_timeout{m_interrupt, open_timeout};

      // Let's try with the default settings if the requested settings did not work:
      ret = avformat_open_input(&m_formatContext, m_inputDevice.c_str(), ifmt, nullptr);
      if(ret < 0)
      {
        qDebug() << "avformat_open_input" << av_to_string(ret);

        close_file();
        return false;
      }
    }
  }

  {
    LibavTimeout timeout{m_interrupt, open_timeout};

    ret = avformat_find_stream_info(m_formatContext, nullptr);
    if(ret < 0)
    {
      qDebug() << "avformat_find_stream_info" << av_to_string(ret);
      close_file();
      return false;
    }
  }

  if(!open_stream())
  {
    close_file();
    return false;
  }

  m_running.store(true, std::memory_order_release);
  // TODO use a thread pool
  m_thread = std::thread{[this] {
    ossia::set_thread_name("ossia camera");
    this->buffer_thread();
  }};
  return true;
}

void CameraInput::stop() noexcept
{
  // The answer to the camera prompt starts the device on the main thread, while
  // stop() may come from the render thread: one after the other.
  std::lock_guard lock{m_pendingStart->mutex};
  close_file();
}

AVFrame* CameraInput::dequeue_frame() noexcept
{
  return m_frames.dequeue();
}

void CameraInput::release_frame(AVFrame* frame) noexcept
{
  m_frames.release(frame);
}

bool CameraInput::notifyFormatChange(
    int new_w, int new_h, AVPixelFormat new_pixfmt) noexcept
{
  if(new_w == width && new_h == height && new_pixfmt == pixel_format)
    return false;
  // Drain stale-geometry frames before the renderer can dequeue them.
  m_frames.drain();
  return ExternalInput::notifyFormatChange(new_w, new_h, new_pixfmt);
}

void CameraInput::buffer_thread() noexcept
{
  while(m_running.load(std::memory_order_acquire))
  {
    Read read;
    {
      LibavTimeout timeout{m_interrupt, read_timeout};
      const int idleReads = std::max(20, int(2. * fps));
      const bool idle = m_intraOnly && m_idle.idle(m_frames.polls(), idleReads);
      if(idle && !m_wasIdle)
        m_frames.discard_queued();
      m_wasIdle = idle;

      read = read_frame_impl(!idle);
      if(read.consumed)
        m_delivered++;
      if(auto f = read.frame)
      {
        if(f->format != (int)pixel_format || f->width != width
           || f->height != height)
        {
          notifyFormatChange(
              f->width, f->height, static_cast<AVPixelFormat>(f->format));
        }
        m_frames.enqueue_latest(f, frames_to_queue);
      }
    }

    if(!read.consumed)
    {
      int wait_ms = std::clamp((this->fps > 0.) ? (1000. / fps) / 4. : 4, 1., 100.);
      std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms));
    }
  }
}

void CameraInput::close_file() noexcept
{
  // Stop the running status
  m_running.store(false, std::memory_order_release);

  // A start still waiting for the user to answer the camera prompt is cancelled
  m_pendingStart->wanted = false;

  // The buffer thread may be blocked in av_read_frame: joining without
  // unblocking it first would hang for as long as the device does.
  m_interrupt.abort();

  if(m_thread.joinable())
    m_thread.join();

  // Remove frames that were in flight
  m_frames.drain();

  // Clear the stream
  close_stream();

  // Clear the fmt context
  if(m_formatContext)
  {
    avformat_close_input(&m_formatContext);
    m_formatContext = nullptr;
  }

  m_rescale.close();
}

bool CameraInput::read_newest_packet() noexcept
{
  return readNewestPacket(
      [this](AVPacket* pkt) { return av_read_frame(m_formatContext, pkt); },
      [this] {
        if(!m_running.load(std::memory_order_acquire) || m_interrupt.expired())
          return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return true;
      },
      *m_newest, *m_scratch, m_avstream->index, max_backlog,
      inputMayBlock(m_inputKind) ? std::chrono::steady_clock::duration(blocked_read)
                                 : std::chrono::steady_clock::duration::max());
}

CameraInput::Read CameraInput::read_frame_impl(bool decode) noexcept
{
  if(!m_avstream)
    return {};

  if(m_intraOnly && m_newest && m_scratch)
  {
    if(!read_newest_packet())
      return {};

    Read ret{nullptr, true};
    if(decode)
      ret.frame = enqueue_frame(m_newest).frame;
    av_packet_unref(m_newest);
    return ret;
  }

  ReadFrame res;
  AVPacket packet;
  memset(&packet, 0, sizeof(AVPacket));

  // AVFMT_FLAG_NONBLOCK: a device with no signal (v4l2 DQBUF on a capture
  // card with nothing plugged in) answers EAGAIN forever, and libav never
  // polls the interrupt callback on that path. Without checking m_running
  // here, close_file() joins this thread forever.
  for(;;)
  {
    res = read_one_frame_avcodec(packet);
    if(res.error != AVERROR(EAGAIN))
      break;
    if(!m_running.load(std::memory_order_acquire) || m_interrupt.expired())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return {res.frame, res.frame != nullptr};
}

bool CameraInput::open_stream() noexcept
{
  bool res = false;

  if(!m_formatContext)
  {
    close_stream();
    return false;
  }

  m_avstream = nullptr;

  for(unsigned int i = 0; i < m_formatContext->nb_streams; i++)
  {
    auto stream = m_formatContext->streams[i];
    auto codecPar = stream->codecpar;
    if(!codecPar)
      continue;

    if((m_codec = avcodec_find_decoder(codecPar->codec_id)))
    {
      qDebug() << "Codec: " << m_codec->long_name << m_codec->name;
    }

    if(codecPar->codec_type == AVMEDIA_TYPE_VIDEO)
    {
      if((m_codec = avcodec_find_decoder(codecPar->codec_id)))
      {
        m_avstream = stream;
        const auto* desc = avcodec_descriptor_get(codecPar->codec_id);
        m_intraOnly = desc && (desc->props & AV_CODEC_PROP_INTRA_ONLY);
        if(!m_newest)
          m_newest = av_packet_alloc();
        if(!m_scratch)
          m_scratch = av_packet_alloc();
        m_idle = {};
        m_wasIdle = false;
        pixel_format = static_cast<AVPixelFormat>(codecPar->format);
        width = codecPar->width;
        height = codecPar->height;
        if(m_avstream->avg_frame_rate.num != 0 && m_avstream->avg_frame_rate.den != 0)
          fps = av_q2d(m_avstream->avg_frame_rate);

        res = open_codec_context(*this, stream, [this, stream](AVCodecContext& ctx) {
          ctx.framerate = av_guess_frame_rate(m_formatContext, (AVStream*)stream, NULL);
          m_codecContext->flags |= AV_CODEC_FLAG_LOW_DELAY;
          m_codecContext->flags2 |= AV_CODEC_FLAG2_FAST;
        });
      }
    }
  }

  if(!res)
  {
    close_stream();
    return false;
  }

  return true;
}

void CameraInput::close_stream() noexcept
{
  if(m_codecContext)
  {
    avcodec_free_context(&m_codecContext);
  }

  m_rescale.close();
  av_packet_free(&m_newest);
  av_packet_free(&m_scratch);

  m_codecContext = nullptr;
  m_codec = nullptr;
  m_avstream = nullptr;
}
}
#endif
