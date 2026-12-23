#pragma once
#include <Media/AudioArray.hpp>
#include <Media/AudioProbe.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/detail/optional.hpp>

#include <QThread>

#include <score_plugin_media_export.h>

#include <atomic>
#include <memory>
#include <vector>
#include <verdigris>

struct AVFrame;
struct SwrContext;

namespace Media
{
class SCORE_PLUGIN_MEDIA_EXPORT AudioDecoder : public QObject
{
  W_OBJECT(AudioDecoder)

public:
  AudioDecoder(int rate);
  ~AudioDecoder();
  static std::optional<AudioProbe> do_probe(const QString& path);
  void decode(const QString& path, int track, audio_handle hdl);

  static std::optional<std::pair<AudioInfo, audio_array>>
  decode_synchronous(const QString& path, int rate);

  //! What probing a file found, by path. The threads that decode read and
  //! write it concurrently; the audio thread never does.
  static std::optional<AudioProbe> find_info(const QString& path);

  int32_t fileSampleRate{};
  int32_t convertedSampleRate{};
  int32_t channels{};
  int32_t track{-1};
  //! Written by the decode thread once the samples below it are in place,
  //! read by the owner (newData / finishedDecoding handlers, playback) while
  //! decoding goes on.
  std::atomic<std::size_t> decoded{};
  //! Final PCM length used by synchronous decoding to trim its allocation.
  std::size_t produced{};

public:
  void newData() W_SIGNAL(newData);
  void finishedDecoding(audio_handle hdl) W_SIGNAL(finishedDecoding, hdl);

  void startDecode(QString str, audio_handle hdl) W_SIGNAL(startDecode, str, hdl);

public:
  void on_startDecode(QString, audio_handle hdl);
  W_SLOT(on_startDecode);

private:
  static double read_length(const QString& path);

  QThread* m_baseThread{};
  QThread m_decodeThread;

  template <typename Decoder>
  void decodeFrame(Decoder dec, audio_array& data, AVFrame& frame);

  template <typename Decoder>
  void decodeRemaining(Decoder dec, audio_array& data, AVFrame& frame);
  std::vector<SwrContext*> resampler;
  void initResample();
};
}
