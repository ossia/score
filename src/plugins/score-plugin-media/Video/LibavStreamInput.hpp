#pragma once
#include <Media/Libav.hpp>
#if SCORE_HAS_LIBAV

#include <Video/ExternalInput.hpp>
#include <Video/FrameQueue.hpp>
#include <Video/LibavInterrupt.hpp>
#include <Video/Rescale.hpp>

extern "C" {
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
}

#include <ossia/audio/audio_bridge.hpp>

#include <score_plugin_media_export.h>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace Video
{

// Demuxes any URL/file/device via avformat, decoding both video and audio.
// Video frames go into a FrameQueue (standard ExternalInput pattern).
//! Audio samples go into an audio bridge read by the audio engine.
class SCORE_PLUGIN_MEDIA_EXPORT LibavStreamInput final
    : public ExternalInput
    , public LibAVDecoder
{
public:
  LibavStreamInput() noexcept;
  ~LibavStreamInput() noexcept;

  bool load(const std::string& url) noexcept;
  bool load(
      const std::string& url,
      const std::map<std::string, std::string>& options) noexcept;

  // Open the format context and discover streams (populates width/height/etc).
  // Keeps the context alive for later start().
  bool probe() noexcept;

  bool start() noexcept override;
  void stop() noexcept override;

  AVFrame* dequeue_frame() noexcept override;
  void release_frame(AVFrame* frame) noexcept override;

  bool has_audio() const noexcept { return m_audioStream != nullptr; }
  //! How a live source's audio is buffered; files are back-pressured
  void set_audio_bridge_config(const ossia::audio_bridge_config& c) noexcept
  {
    m_audioConfig = c;
  }

  //! What the audio bridge is read at, for the probes that create it
  void set_audio_engine_format(double rate, int max_block) noexcept
  {
    m_engineRate = rate;
    m_engineMaxBlock = max_block;
  }

  //! Converts a decoded frame of any sample format to planar float, channel
  //! after channel. False if the format is not one libavutil defines.
  static bool to_planar_float(const AVFrame& frame, std::vector<float>& out);

  //! Created by the first probe that finds an audio stream
  const std::shared_ptr<ossia::audio_bridge>& audio_bridge() const noexcept
  {
    return m_audioBridge;
  }
  const std::string& url() const noexcept { return m_url; }

private:
  void buffer_thread() noexcept;
  void close_file() noexcept;
  bool open_streams() noexcept;
  void close_streams() noexcept;
  void decode_audio_packet(AVPacket& packet) noexcept;
  void write_audio_frame() noexcept;
  void prepare_audio_bridge() noexcept;

  std::string m_url;
  std::map<std::string, std::string> m_options;

  // Audio decoding state
  AVStream* m_audioStream{};
  const AVCodec* m_audioCodec{};
  AVCodecContext* m_audioCodecContext{};
  AVFrame* m_audioFrame{};
  std::shared_ptr<ossia::audio_bridge> m_audioBridge;
  std::vector<float> m_audioScratch;
  bool m_audioBackPressure{};
  ossia::audio_bridge_config m_audioConfig{};
  double m_engineRate{48000.};
  int m_engineMaxBlock{8192};

  //! An unreachable stream must not wedge the caller
  static const constexpr auto probe_timeout = std::chrono::milliseconds(10000);

  LibavInterrupt m_interrupt;

  std::thread m_thread;
  std::atomic_bool m_running{};

  // Looping: -1 = infinite, 0 = no loop, >0 = N remaining loops.
  // Extracted from the "loop" key in options (not passed to FFmpeg).
  int m_loop{0};

  // True for file-based sources that need producer-side frame pacing.
  // False for real-time sources (network, devices, lavfi) where I/O naturally paces.
  bool m_needsPacing{false};
};

}
#endif
