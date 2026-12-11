#include "SoundLibraryHandler.hpp"
#include <Library/LocalMediaFile.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioPreviewExecutor.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <ossia/audio/audio_engine.hpp>

#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPromise>
#include <QPushButton>
#include <QScopeGuard>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

#if __has_include(<sndfile.h>)
#include <sndfile.h>
#endif

#include <Media/Libav.hpp>
#if SCORE_HAS_LIBAV
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}
#endif

namespace Media::Sound
{
namespace
{
constexpr int maxSeconds = 60;
constexpr qint64 maxSamples = 16 * 1024 * 1024;
constexpr qint64 maxRead = 128 * 1024 * 1024;

struct Audition
{
  QString info;
  QImage wave;
  ossia::audio_handle audio;
  bool supported{};
};

struct Decoded
{
  std::vector<float> samples;
  int channels{};
  int rate{};
  qint64 frames{};
};

bool plausible(const Decoded& d)
{
  return d.rate >= 8000 && d.rate <= 192000 && d.channels >= 1 && d.channels <= 64;
}

qint64 frameCap(const Decoded& d)
{
  return std::min<qint64>(qint64(maxSeconds) * d.rate, maxSamples / d.channels);
}

#if __has_include(<sndfile.h>)
std::optional<Decoded> decodeSndfile(QFile& file, std::stop_token stop, bool decode)
{
  struct Input { QFile& file; qint64 left; std::stop_token stop; int seeks{}; } in{file, maxRead, stop};
  SF_VIRTUAL_IO io{
      [](void* u) -> sf_count_t { return static_cast<Input*>(u)->file.size(); },
      [](sf_count_t n, int whence, void* u) -> sf_count_t {
        auto& in = *static_cast<Input*>(u);
        const auto pos = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? in.file.pos() : in.file.size();
        if(++in.seeks > 1024 || in.stop.stop_requested() || n < -pos || n > in.file.size() - pos || !in.file.seek(pos + n))
          return -1;
        return in.file.pos();
      },
      [](void* data, sf_count_t n, void* u) -> sf_count_t {
        auto& in = *static_cast<Input*>(u);
        if(in.stop.stop_requested() || n <= 0 || in.left <= 0) return 0;
        const auto got = in.file.read(static_cast<char*>(data), std::min<qint64>(n, in.left));
        if(got <= 0) return 0;
        in.left -= got;
        return got;
      },
      [](const void*, sf_count_t, void*) -> sf_count_t { return 0; },
      [](void* u) -> sf_count_t { return static_cast<Input*>(u)->file.pos(); }};
  if(!file.seek(0))
    return {};
  SF_INFO meta{};
  std::unique_ptr<SNDFILE, decltype(&sf_close)> sf{sf_open_virtual(&io, SFM_READ, &meta, &in), sf_close};
  Decoded d{{}, meta.channels, meta.samplerate, meta.frames};
  if(!sf || !plausible(d) || meta.frames <= 0)
    return {};
  if(!decode)
    return d;
  const auto cap = std::min<qint64>(meta.frames, frameCap(d));
  d.samples.resize(size_t(cap) * d.channels);
  qint64 count{};
  while(count < cap && !stop.stop_requested())
  {
    const auto n = sf_readf_float(sf.get(), d.samples.data() + count * d.channels, std::min<qint64>(4096, cap - count));
    if(n <= 0) break;
    count += n;
  }
  if(sf_error(sf.get()))
    return {};
  d.samples.resize(size_t(count) * d.channels);
  return d;
}
#endif

#if SCORE_HAS_LIBAV
template <typename T>
int channelCount(const T& x)
{
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 24, 100)
  return x.ch_layout.nb_channels;
#else
  return x.channels;
#endif
}

float sampleAt(const AVFrame& f, int ch, int i, int channels)
{
  const auto fmt = AVSampleFormat(f.format);
  const bool planar = av_sample_fmt_is_planar(fmt);
  const uint8_t* base = f.extended_data[planar ? ch : 0];
  const int idx = planar ? i : i * channels + ch;
  switch(av_get_packed_sample_fmt(fmt))
  {
    case AV_SAMPLE_FMT_U8: return (reinterpret_cast<const uint8_t*>(base)[idx] - 128) / 128.f;
    case AV_SAMPLE_FMT_S16: return reinterpret_cast<const int16_t*>(base)[idx] / 32768.f;
    case AV_SAMPLE_FMT_S32: return reinterpret_cast<const int32_t*>(base)[idx] / 2147483648.f;
    case AV_SAMPLE_FMT_S64: return float(reinterpret_cast<const int64_t*>(base)[idx] / 9223372036854775808.);
    case AV_SAMPLE_FMT_FLT: return reinterpret_cast<const float*>(base)[idx];
    case AV_SAMPLE_FMT_DBL: return float(reinterpret_cast<const double*>(base)[idx]);
    default: return 0.f;
  }
}

const char* demuxerFor(const QString& suffix)
{
  static const std::pair<QLatin1StringView, const char*> map[]{
      {QLatin1StringView{"wav"}, "wav"},   {QLatin1StringView{"w64"}, "w64"},
      {QLatin1StringView{"mp3"}, "mp3"},   {QLatin1StringView{"m4a"}, "mov"},
      {QLatin1StringView{"aac"}, "aac"},   {QLatin1StringView{"ogg"}, "ogg"},
      {QLatin1StringView{"opus"}, "ogg"},  {QLatin1StringView{"flac"}, "flac"},
      {QLatin1StringView{"aif"}, "aiff"},  {QLatin1StringView{"aiff"}, "aiff"},
      {QLatin1StringView{"aifc"}, "aiff"}, {QLatin1StringView{"caf"}, "caf"},
      {QLatin1StringView{"ape"}, "ape"},   {QLatin1StringView{"wv"}, "wv"},
      {QLatin1StringView{"wma"}, "asf"},   {QLatin1StringView{"ac3"}, "ac3"},
      {QLatin1StringView{"dts"}, "dts"},   {QLatin1StringView{"dtshd"}, "dtshd"}};
  for(const auto& [ext, name] : map)
    if(suffix.compare(ext, Qt::CaseInsensitive) == 0)
      return name;
  return nullptr;
}

std::optional<Decoded>
decodeLibav(QFile& file, const char* demuxerName, std::stop_token stop, bool decode)
{
  struct Input
  {
    QFile& file;
    qint64 left;
    std::stop_token stop;
    int seeks{};
    static int read(void* u, uint8_t* dst, int n)
    {
      auto& in = *static_cast<Input*>(u);
      if(in.stop.stop_requested()) return AVERROR_EXIT;
      if(in.file.atEnd()) return AVERROR_EOF;
      if(in.left <= 0) return AVERROR(EFBIG);
      const auto got = in.file.read(reinterpret_cast<char*>(dst), std::min<qint64>(n, in.left));
      if(got <= 0) return AVERROR(EIO);
      in.left -= got;
      return int(got);
    }
    static int64_t seek(void* u, int64_t offset, int whence)
    {
      auto& in = *static_cast<Input*>(u);
      if(in.stop.stop_requested() || ++in.seeks > 1024) return AVERROR_EXIT;
      whence &= ~AVSEEK_FORCE;
      const qint64 size = in.file.size();
      if(whence == AVSEEK_SIZE) return size;
      const qint64 base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? in.file.pos() : whence == SEEK_END ? size : -1;
      if(base < 0 || offset < -base || offset > size - base || !in.file.seek(base + offset))
        return AVERROR(EINVAL);
      return base + offset;
    }
    static int interrupt(void* u) { return static_cast<Input*>(u)->stop.stop_requested(); }
  } in{file, maxRead, stop};

  const auto* demuxer = av_find_input_format(demuxerName);
  if(!demuxer || !file.seek(0))
    return {};
  auto* buf = static_cast<unsigned char*>(av_malloc(32768));
  AVIOContext* io = buf ? avio_alloc_context(buf, 32768, 0, &in, Input::read, nullptr, Input::seek) : nullptr;
  if(!io)
  {
    av_free(buf);
    return {};
  }
  const auto freeIo = qScopeGuard([&] {
    av_freep(&io->buffer);
    avio_context_free(&io);
  });

  AVFormatContext* fmt = avformat_alloc_context();
  if(!fmt)
    return {};
  fmt->pb = io;
  fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
  fmt->max_streams = 16;
  fmt->interrupt_callback = {Input::interrupt, &in};
  fmt->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
    return AVERROR(EPERM);
  };
  AVDictionary* opts{};
  av_dict_set(&opts, "protocol_whitelist", "none", 0);
  av_dict_set(&opts, "format_whitelist", demuxer->name, 0);
  const int err = avformat_open_input(&fmt, nullptr, demuxer, &opts);
  av_dict_free(&opts);
  if(err < 0)
    return {};
  const auto closeInput = [](AVFormatContext* f) { avformat_close_input(&f); };
  std::unique_ptr<AVFormatContext, decltype(closeInput)> format{fmt, closeInput};

  if(avformat_find_stream_info(format.get(), nullptr) < 0)
    return {};
  const int index = av_find_best_stream(format.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if(index < 0)
    return {};
  const AVStream* stream = format->streams[index];
  const auto* codec = avcodec_find_decoder(stream->codecpar->codec_id);
  if(!codec)
    return {};
  const auto freeCodec = [](AVCodecContext* c) { avcodec_free_context(&c); };
  std::unique_ptr<AVCodecContext, decltype(freeCodec)> ctx{avcodec_alloc_context3(codec), freeCodec};
  if(!ctx || avcodec_parameters_to_context(ctx.get(), stream->codecpar) < 0
     || avcodec_open2(ctx.get(), codec, nullptr) < 0)
    return {};

  Decoded d{{}, channelCount(*ctx), ctx->sample_rate, 0};
  if(!plausible(d))
    return {};
  if(stream->duration > 0)
    d.frames = av_rescale_q(stream->duration, stream->time_base, AVRational{1, d.rate});
  else if(format->duration > 0)
    d.frames = av_rescale(format->duration, d.rate, AV_TIME_BASE);
  if(!decode)
    return d;

  const qint64 cap = frameCap(d);
  d.samples.reserve(size_t(std::min<qint64>(d.frames > 0 ? d.frames : cap, cap)) * d.channels);
  const auto freeFrame = [](AVFrame* f) { av_frame_free(&f); };
  const auto freePacket = [](AVPacket* p) { av_packet_free(&p); };
  std::unique_ptr<AVFrame, decltype(freeFrame)> frame{av_frame_alloc(), freeFrame};
  std::unique_ptr<AVPacket, decltype(freePacket)> packet{av_packet_alloc(), freePacket};
  if(!frame || !packet)
    return {};

  const auto full = [&] { return qint64(d.samples.size()) >= cap * d.channels; };
  const auto drain = [&] {
    while(!full() && avcodec_receive_frame(ctx.get(), frame.get()) == 0)
    {
      if(channelCount(*frame) == d.channels)
      {
        const int n = int(std::min<qint64>(frame->nb_samples, cap - qint64(d.samples.size()) / d.channels));
        for(int i = 0; i < n; ++i)
          for(int ch = 0; ch < d.channels; ++ch)
            d.samples.push_back(sampleAt(*frame, ch, i, d.channels));
      }
      av_frame_unref(frame.get());
    }
  };
  while(!full() && !stop.stop_requested() && av_read_frame(format.get(), packet.get()) >= 0)
  {
    if(packet->stream_index == index && avcodec_send_packet(ctx.get(), packet.get()) >= 0)
      drain();
    av_packet_unref(packet.get());
  }
  if(!full() && !stop.stop_requested() && avcodec_send_packet(ctx.get(), nullptr) >= 0)
    drain();
  if(d.frames <= 0)
    d.frames = qint64(d.samples.size()) / d.channels;
  return d;
}
#endif

Audition probe(const QString& path, int rate, std::stop_token stop)
{
  QFile file{path};
  if(stop.stop_requested() || !Library::openLocalMedia(file, 512LL * 1024 * 1024))
    return {QObject::tr("Cannot preview this local file (512 MiB input limit).")};
  const bool decode = rate != 0;
  if(decode && (rate < 8000 || rate > 384000))
    return {QObject::tr("Unsupported output sample rate.")};

  std::optional<Decoded> d;
#if __has_include(<sndfile.h>)
  d = decodeSndfile(file, stop, decode);
#endif
#if SCORE_HAS_LIBAV
  if(!d && !stop.stop_requested())
    if(const char* demuxer = demuxerFor(QFileInfo{path}.suffix()))
      d = decodeLibav(file, demuxer, stop, decode);
#endif
  if(stop.stop_requested())
    return {};
  if(!d)
    return {QObject::tr("No audio decoder for this file.")};

  const QString layout = d->channels == 1   ? QObject::tr("mono")
                         : d->channels == 2 ? QObject::tr("stereo")
                                            : QObject::tr("%1 channels").arg(d->channels);
  Audition out{
      d->frames > 0 ? QObject::tr("%1 s, %2 Hz, %3")
                          .arg(double(d->frames) / d->rate, 0, 'f', 2)
                          .arg(d->rate)
                          .arg(layout)
                    : QObject::tr("%1 Hz, %2").arg(d->rate).arg(layout),
      {}, {}, true};
  if(!decode)
    return out;

  const int count = int(d->samples.size() / d->channels);
  if(!count)
    return {QObject::tr("Could not decode the local audio excerpt.")};
  const auto frames = int(qint64(count) * rate / d->rate);
  if(!frames)
    return {QObject::tr("No audio samples available.")};

  const int outputs = std::min(d->channels, 2);
  const auto input = [&](int frame, int out) {
    float sum{};
    int n{};
    for(int ch = out; ch < d->channels; ch += outputs, ++n)
      sum += d->samples[size_t(frame) * d->channels + ch];
    return sum / n;
  };
  auto sound = std::make_shared<ossia::audio_data>();
  sound->rate = rate;
  sound->data.resize(outputs);
  for(int ch = 0; ch < outputs; ++ch)
  {
    auto& channel = sound->data[ch];
    channel.resize(frames, boost::container::default_init);
    for(int i = 0; i < frames; ++i)
    {
      if(!(i % 4096) && stop.stop_requested()) return {};
      const qint64 pos = qint64(i) * d->rate;
      const int j = int(pos / rate);
      const float a = input(j, ch);
      const float b = input(std::min(count - 1, j + 1), ch);
      const float v = std::lerp(a, b, float(pos % rate) / rate);
      channel[i] = std::isfinite(v) ? std::clamp(v, -1.f, 1.f) : 0.f;
    }
  }
  out.wave = QImage{240, 44, QImage::Format_RGB32};
  out.wave.fill(0xff24272b);
  QPainter painter{&out.wave};
  painter.setPen(QColor{105, 207, 177});
  for(int x = 0; x < out.wave.width(); ++x)
  {
    const int start = int(qint64(x) * frames / out.wave.width());
    const int end = int(qint64(x + 1) * frames / out.wave.width());
    float peak{};
    for(const auto& channel : sound->data)
      for(int i = start; i < end; ++i) peak = std::max(peak, std::abs(channel[i]));
    painter.drawLine(x, 22 - int(21 * peak), x, 22 + int(21 * peak));
  }
  out.audio = std::move(sound);
  return out;
}

class AudioPreview final : public QWidget
{
public:
  AudioPreview(QString path, QWidget* parent)
      : QWidget{parent}, file{std::move(path)}, engine{score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>()}
  {
    auto* layout = new QVBoxLayout{this};
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(&status);
    layout->addWidget(&wave);
    layout->addWidget(&play, 0, Qt::AlignLeft);
    play.setObjectName(QStringLiteral("localAudioListen"));
    status.setObjectName(QStringLiteral("localAudioStatus"));
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    play.setEnabled(false);
    wave.hide();
    connect(&play, &QPushButton::clicked, this, [this] {
      if(playing) { halt(); return; }
      if(!engine.audio || !engine.audio->running() || engine.audio->effective_outputs < 2)
      {
        status.setText(tr("Open a score with a running stereo output to listen."));
        return;
      }
      launch(engine.audio->effective_sample_rate);
    });
    connect(&engine, &Audio::ApplicationPlugin::engineAboutToChange, this, [this] { halt(); });
    end.setSingleShot(true);
    connect(&end, &QTimer::timeout, this, [this] { playing = false; play.setText(tr("Listen")); });
    debounce.setSingleShot(true);
    connect(&debounce, &QTimer::timeout, this, [this] { launch(0); });
  }
  ~AudioPreview() override { halt(); }
private:
  void showEvent(QShowEvent*) override { debounce.start(70); }
  void hideEvent(QHideEvent*) override { halt(); }
  void halt()
  {
    debounce.stop(); end.stop(); stop.request_stop();
    if(playing) Audio::AudioPreviewExecutor::instance().queue.enqueue({});
    playing = false;
    play.setEnabled(ready);
    play.setText(tr("Listen"));
  }
  void launch(int rate)
  {
    halt();
    play.setEnabled(false);
    stop = {};
    const auto token = stop.get_token();
    auto* watcher = new QFutureWatcher<Audition>{this};
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, token, rate] {
      watcher->deleteLater();
      if(token.stop_requested() || !isVisible() || !watcher->future().resultCount()) return;
      auto r = watcher->result();
      status.setText(r.info);
      ready = r.supported;
      play.setEnabled(ready);
      if(!r.audio) return;
      wave.setPixmap(QPixmap::fromImage(r.wave));
      wave.show();
      if(!engine.audio || !engine.audio->running() || engine.audio->effective_outputs < 2 || engine.audio->effective_sample_rate != rate)
      {
        status.setText(tr("Audio output changed; the preview was not played."));
        return;
      }
      const int duration = int(1000LL * (r.audio->data.front().size() + engine.audio->effective_buffer_size) / rate) + 1;
      const int channels = r.audio->data.size();
      Audio::AudioPreviewExecutor::instance().queue.enqueue({std::move(r.audio), channels, rate});
      playing = true; play.setText(tr("Stop")); end.start(duration);
    });
    QPromise<Audition> promise;
    watcher->setFuture(promise.future());
    struct Pool : QThreadPool { Pool() { setMaxThreadCount(1); } };
    static Pool pool;
    pool.start([p = std::move(promise), path = file, token, rate]() mutable {
      p.start(); if(!token.stop_requested()) p.addResult(probe(path, rate, token)); p.finish();
    });
  }
  QString file;
  Audio::ApplicationPlugin& engine;
  QLabel status{this}, wave{this};
  QPushButton play{tr("Listen"), this};
  QTimer debounce, end;
  std::stop_source stop;
  bool ready{}, playing{};
};
}
QWidget* LibraryHandler::previewWidget(const QString& path, QWidget* parent) const noexcept
{
  return new AudioPreview{path, parent};
}
}
