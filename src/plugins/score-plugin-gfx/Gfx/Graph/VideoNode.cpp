#include <Gfx/Graph/DirectVideoNodeRenderer.hpp>
#include <Gfx/Graph/VideoNode.hpp>
#include <Gfx/Graph/VideoNodeRenderer.hpp>
#include <Video/ExternalInput.hpp>
#include <Video/FrameQueue.hpp>
#include <Video/PlaybackTime.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/flat_set.hpp>

#include <QGuiApplication>

#include <cmath>

extern "C" {
#include <libavcodec/avcodec.h>
}
namespace score::gfx
{
void VideoNodeBase::setScaleMode(ScaleMode s)
{
  m_scaleMode = s;
}

void VideoNodeBase::setPlaybackMode(PlaybackMode s)
{
  m_playbackMode = s;
}

void VideoNodeBase::setOutputFormat(::Video::OutputFormat s)
{
  m_outputFormat = s;
}

void VideoNodeBase::setTonemap(::Video::Tonemap s)
{
  m_tonemap = s;
}

void VideoNodeBase::setDecodingSettings(QString hardwareDecode, int threads)
{
  m_hardwareDecode = std::move(hardwareDecode);
  m_decodingThreads = threads;
}

VideoNode::VideoNode(
    std::shared_ptr<Video::VideoInterface> dec, std::optional<double> nativeTempo)
    : m_nativeTempo{nativeTempo}
{
  this->reader.m_decoder = std::move(dec);
  output.push_back(new Port{this, {}, Types::Image, {}});
}

VideoNode::~VideoNode() { }

// Returns true for codecs whose packets go directly to the GPU
// without CPU decoding (HAP, DXV).
static bool isRawGPUCodec(const Video::VideoMetadata& metadata)
{
  return metadata.codec_id == AV_CODEC_ID_HAP || metadata.codec_id == AV_CODEC_ID_DXV;
}

// Returns true for sources whose every frame is a keyframe (ProRes, DNxHD,
// AVC-Intra, image sequences...): any frame costs one decode.
static bool isEveryFrameSource(const Video::VideoMetadata& metadata)
{
  return metadata.frame_access == Video::FrameAccess::EveryFrame;
}

score::gfx::NodeRenderer* VideoNode::createRenderer(RenderList& r) const noexcept
{
  auto& decoder = *reader.m_decoder;
  switch(m_playbackMode)
  {
    case PlaybackMode::Direct:
      return new DirectVideoNodeRenderer{*this, decoder};
    case PlaybackMode::FrameQueue:
      return new VideoNodeRenderer{
          *this,
          const_cast<VideoFrameShare&>(static_cast<const VideoFrameShare&>(reader))};
    case PlaybackMode::AutoPlayback:
    default:
      if(isRawGPUCodec(decoder) || isEveryFrameSource(decoder))
        return new DirectVideoNodeRenderer{*this, decoder};
      return new VideoNodeRenderer{
          *this,
          const_cast<VideoFrameShare&>(static_cast<const VideoFrameShare&>(reader))};
  }
}

void VideoNode::seeked()
{
  SCORE_TODO;
}

void VideoNode::process(Message&& msg)
{
  // The rate time moves at, for update() to carry it on between messages:
  // backwards when playing backwards, faster or slower with the speed.
  // Messages come at the audio buffer's pace and are handled at the
  // render's, several at once or none: measured from one to the next, the
  // rate swings with the phase between the two clocks, and the time carried
  // on with it overshoots. It is measured over a quarter second instead. A
  // jump (transport, loop) is not a rate: the measure starts again after it,
  // and the previous rate is kept meanwhile.
  const int64_t date = msg.token.date.impl;
  const double step
      = double(date - m_lastToken.date.impl) / ossia::flicks_per_second<double>;
  if(!m_rateTimer.isValid() || std::abs(step) >= 0.5)
  {
    m_rateTimer.start();
    m_rateFrom = date;
  }
  else if(const double wall = m_rateTimer.nsecsElapsed() / 1e9; wall >= 0.25)
  {
    m_rate = double(date - m_rateFrom) / ossia::flicks_per_second<double> / wall;
    m_rateTimer.start();
    m_rateFrom = date;
  }
  m_lastToken = msg.token;

  m_timer.start();
}

void VideoNode::update()
{
  if(m_pause)
  {
    m_timer.restart();
    m_rateTimer.invalidate();
    return;
  }

  ProcessNode::process(m_lastToken);
  auto elapsed = m_timer.nsecsElapsed() / 1e9;
  this->standardUBO.time += m_rate * elapsed;

  reader.readNextFrame(*this);
}

void VideoNode::pause(bool b)
{
  m_pause = b;
}

CameraNode::CameraNode(std::shared_ptr<Video::ExternalInput> dec, QString f)
{
  this->m_filter = std::move(f);
  this->m_scaleMode = ScaleMode::Stretch;
  this->reader.m_decoder = std::move(dec);
  output.push_back(new Port{this, {}, Types::Image, {}});
}

CameraNode::~CameraNode() { }

score::gfx::NodeRenderer* CameraNode::createRenderer(RenderList& r) const noexcept
{
  return new VideoNodeRenderer{*this, const_cast<VideoFrameShare&>(reader)};
}

void CameraNode::process(Message&& msg)
{
  update();
}

void CameraNode::update()
{
  if(this->renderedNodes.size() > 0)
  {
    if(auto frame = reader.m_decoder->dequeue_frame())
    {
      reader.updateCurrentFrame(frame);
    }
  }

  reader.releaseFramesToFree();
}

void CameraNode::renderedNodesChanged()
{
  if(this->renderedNodes.size() == 0)
  {
    reader.releaseAllFrames();
    if(must_stop.exchange(false))
    {
      static_cast<::Video::ExternalInput*>(reader.m_decoder.get())->stop();
    }
  }
}

std::shared_ptr<RefcountedFrame> VideoFrameShare::currentFrame() const noexcept
{
  std::lock_guard<std::mutex> lock{m_frameLock};
  if(m_currentFrame)
  {
    m_currentFrame->use_count++;
  }
  return m_currentFrame;
}

void VideoFrameShare::updateCurrentFrame(AVFrame* frame)
{
  auto old_frame = this->m_currentFrame;

  {
    std::lock_guard l{m_frameLock};
    this->m_currentFrame = std::make_shared<RefcountedFrame>();
    this->m_currentFrame->frame = frame;
    this->m_currentFrame->use_count = 1;
  }

  if(old_frame)
  {
    if(old_frame->use_count == 1)
      m_framesToFree.push_back(old_frame->frame);
    else
      m_framesInFlight.push_back(std::move(old_frame));
  }

  m_currentFrameIdx++;
}

VideoFrameShare::VideoFrameShare() { }

VideoFrameShare::~VideoFrameShare()
{
  releaseAllFrames();
  QMetaObject::invokeMethod(
      qApp,
      [dec = std::move(m_decoder)] {

      },
      Qt::QueuedConnection);
}

void VideoFrameShare::releaseAllFrames()
{
  ossia::flat_set<AVFrame*> remaining;

  auto& decoder = *m_decoder;
  if(m_currentFrame && m_currentFrame->frame)
    remaining.insert(m_currentFrame->frame);
  m_currentFrame.reset();

  for(auto& frame : m_framesInFlight)
  {
    if(frame)
      remaining.insert(frame->frame);
  }
  m_framesInFlight.clear();

  for(auto frame : m_framesToFree)
  {
    remaining.insert(frame);
  }
  m_framesToFree.clear();

  for(auto f : remaining)
    decoder.release_frame(f);
}

void VideoFrameShare::releaseFramesToFree()
{
  // Give back the frames that aren't used by any thread anymore
  for(auto it = m_framesInFlight.begin(); it != m_framesInFlight.end();)
  {
    auto& frame = **it;
    if(frame.use_count == 1)
    {
      m_framesToFree.push_back(frame.frame);
      it = m_framesInFlight.erase(it);
    }
    else
    {
      ++it;
    }
  }

  auto& decoder = *m_decoder;

  // Release frames from the previous update (which have necessarily been uploaded)
  for(auto frame : m_framesToFree)
    decoder.release_frame(frame);
  m_framesToFree.clear();
}

VideoFrameReader::VideoFrameReader()
{
  m_timer.start();
}

VideoFrameReader::~VideoFrameReader()
{
  m_framesToFree.push_back(m_nextFrame);
}

void VideoFrameReader::readNextFrame(VideoNode& node)
{
  auto& decoder = *m_decoder;


  if(mustReadVideoFrame(node))
  {
    // Video files which require more precise timing handling
    if(auto frame = VideoFrameReader::nextFrame(
           node, decoder, m_framesToFree, m_nextFrame, m_showing))
    {
      updateCurrentFrame(frame);
      m_showing = true;

      auto& nodem = const_cast<VideoNode&>(node);
      m_lastPlaybackTime = nodem.standardUBO.time;
      m_lastFrameTime = (decoder.flicks_per_dts * double(frame->pts - decoder.start_pts))
                        / ossia::flicks_per_second<double>;
      m_earliestFrameTime = std::min(m_earliestFrameTime, m_lastFrameTime);
      m_timer.restart();
    }
  }

  // Going backwards: the queue only decodes forward, so seek, one request at
  // a time (a new one once seeks_done shows the last was taken). Not
  // before the earliest frame: a video starting after its container shows it
  // from time 0.
  // Playing forwards, a time a little before the frame on screen is the time
  // carried on between two messages overshooting, then brought back by the
  // next one: the frame is kept. A seek lands on a keyframe, possibly
  // seconds back, and decodes from there.
  constexpr double carried_time_jitter = 0.2;
  const double behind = m_lastFrameTime - double(node.standardUBO.time);
  if(m_showing && m_lastFrameTime > m_earliestFrameTime
     && (behind > carried_time_jitter || (node.m_rate < 0. && behind > 1e-6)))
  {
    const int done = decoder.seeks_done.load(std::memory_order_acquire);
    if(done != m_backwardSeeksDone)
    {
      m_backwardSeeksDone = done;
      decoder.seek(int64_t(
          std::max(0., double(node.standardUBO.time)) * ossia::flicks_per_second<double>));
    }
  }

  releaseFramesToFree();
}

void VideoFrameReader::pause(bool p)
{
  m_timer.restart();
}

bool VideoFrameReader::mustReadVideoFrame(const VideoNode& node)
{
  if(!std::exchange(m_readFrame, true))
    return true;

  auto& nodem = const_cast<VideoNode&>(node);
  auto& decoder = *m_decoder;

  double tempoRatio = 1.;
  if(nodem.m_nativeTempo)
  {
    if(*nodem.m_nativeTempo <= 0.)
    {
      return false;
    }

    tempoRatio = (*nodem.m_nativeTempo) / 120.;
  }

  auto current_time = nodem.standardUBO.time * tempoRatio; // In seconds
  auto next_frame_time = m_lastFrameTime;

  // what more can we do ?
  const double inv_fps
      = decoder.fps > 0 ? (1. / (tempoRatio * decoder.fps)) : (1. / 24.);
  next_frame_time += inv_fps;

  // If we are late
  if(current_time > next_frame_time)
    return true;

  // If we must display the next frame
  if(abs(m_timer.elapsed() - (1000. * inv_fps)) > 0.)
    return true;

  return false;
}

AVFrame* VideoFrameReader::nextFrame(
    const VideoNode& node, Video::VideoInterface& decoder,
    std::vector<AVFrame*>& m_framesToFree, AVFrame*& m_nextFrame, bool showing)
{
  auto& nodem = const_cast<VideoNode&>(node);

  double fps = decoder.fps > 0. ? decoder.fps : 24.;

  double current_flicks = nodem.standardUBO.time * ossia::flicks_per_second<double>;
  double flicks_per_frame = ossia::flicks_per_second<double> / fps;

  // The current time relative to a frame, in units of its span: [0, 1) is
  // due, < 0 not yet, >= 1 past. Same mapping and comparison, in stream ticks,
  // as DirectVideoNodeRenderer.
  const double frame_ticks = flicks_per_frame / decoder.flicks_per_dts;
  const int64_t now = decoder.time_base.num > 0
                          ? Video::flicksToPts(
                              int64_t(current_flicks), decoder.time_base, decoder.start_pts)
                          : int64_t(current_flicks / decoder.flicks_per_dts)
                                + decoder.start_pts;
  auto drift = [&](const AVFrame* frame) {
#if(LIBAVUTIL_VERSION_MAJOR < 58)
    const int64_t duration = frame->pkt_duration;
#else
    const int64_t duration = frame->duration;
#endif
    const double span = duration > 0 ? double(duration) : frame_ticks;
    const int64_t delta = now - frame->pts;
    if(delta >= 0 && double(delta) < span)
      return delta / span; // in [0, 1), not rounded up to 1 by the division
    return double(delta) / (span > 0. ? span : 1.);
  };

  ossia::small_vector<AVFrame*, 8> prev{};

  // Frames decoded before the last seek are dropped (Video::frameGeneration).
  const int generation = decoder.seek_generation.load(std::memory_order_acquire);
  auto stale = [&](const AVFrame* frame) {
    return Video::frameGeneration(*frame) < generation;
  };
  if(m_nextFrame && stale(m_nextFrame))
    m_framesToFree.push_back(std::exchange(m_nextFrame, nullptr));

  // A frame whose time has not come is held back and the current one kept;
  // one whose time is past is skipped.
  if(auto frame = m_nextFrame)
  {
    const auto d = drift(frame);
    if((d >= 0. && d < 1.) || (!showing && d < 0.))
    {
      // we can finally show this frame; or it is the first one, shown early
      // as the direct renderer does
      m_nextFrame = nullptr;
      return frame;
    }
    else if(d < 0.)
    {
      // we early, keep showing the current frame (e.g. do nothing)
      return nullptr;
    }
    else
    {
      // we late, move on to the dequeue
      prev.push_back(frame);
      m_nextFrame = nullptr;
    }
  }

  while(auto frame = decoder.dequeue_frame())
  {
    if(stale(frame))
    {
      m_framesToFree.push_back(frame);
      continue;
    }
    const auto d = drift(frame);

    if((d >= 0. && d < 1.) || (!showing && prev.empty() && d < 0.))
    {
      m_framesToFree.insert(m_framesToFree.end(), prev.begin(), prev.end());
      return frame;
    }
    else if(d < 0.)
    {
      // Its time has not come: it is held back. A frame passed over before it
      // started before the current time and is still the one shown, its
      // duration ending before this frame starts in a rounded time base.
      m_nextFrame = frame;
      if(prev.empty())
        return nullptr;
      m_framesToFree.insert(m_framesToFree.end(), prev.begin(), prev.end() - 1);
      return prev.back();
    }
    else
    {
      //current_time is past this frame: fetch new frames
      prev.push_back(frame);
      if(prev.size() >= 8)
        break;
    }
  }

  switch(prev.size())
  {
    case 0: {
      return nullptr;
    }
    case 1: {
      return prev.back(); // display the closest frame we got
    }
    default: {
      for(std::size_t i = 0; i < prev.size() - 1; ++i)
      {
        m_framesToFree.push_back(prev[i]);
      }
      return prev.back();
    }
  }
  return nullptr;
}

}

#if !defined(__EMSCRIPTEN__)
#include <hap/source/hap.c>
#endif