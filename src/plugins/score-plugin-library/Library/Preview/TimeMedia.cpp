#include <Library/LocalMediaFile.hpp>
#include <Library/Preview/TimeMedia.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QPainter>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <utility>
#include <vector>


#if SCORE_DISCOVER_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#endif

namespace Library::Preview
{
namespace
{
Result blocked(const QString& reason)
{
  Result r;
  r.blocker = reason;
  return r;
}

Result cancelled()
{
  return blocked(QObject::tr("Preview cancelled."));
}


using Bytes = std::span<const quint8>;
bool vlq(Bytes& bytes, quint32& value)
{
  value = 0;
  for(int i = 0; i < 4 && !bytes.empty(); ++i)
  {
    const auto byte = bytes.front();
    bytes = bytes.subspan(1);
    value = (value << 7) | (byte & 127);
    if(byte < 128)
      return true;
  }
  return false;
}

struct Note
{
  quint64 start, end;
  int next;
  quint8 pitch, channel;
};
struct Tempo
{
  quint64 tick;
  double seconds, perTick;
};

struct Song
{
  std::vector<Note> notes;
  std::vector<Tempo> tempos;
  quint64 endTick{};
  int eventCount{};
  int ppqn{};

  double time(quint64 tick) const
  {
    const auto it = std::upper_bound(
        tempos.begin(), tempos.end(), tick,
        [](quint64 t, const Tempo& tempo) { return t < tempo.tick; });
    const auto& tempo = *(it - 1);
    return tempo.seconds + (tick - tempo.tick) * tempo.perTick;
  }

  bool track(Bytes data, bool conductor, std::stop_token stop)
  {
    std::array<int, 16 * 128> head, tail;
    head.fill(-1);
    quint64 tick = 0;
    quint8 running = 0;
    const auto firstNote = notes.size();
    while(!data.empty())
    {
      if(++eventCount > 131072 || stop.stop_requested())
        return false;
      quint32 delta;
      if(!vlq(data, delta) || data.empty())
        return false;
      tick += delta;
      auto status = running;
      if(data.front() >= 128)
      {
        status = data.front();
        data = data.subspan(1);
        running = status < 0xf0 ? status : 0;
      }
      if(status == 0xff || status == 0xf0 || status == 0xf7)
      {
        int meta = -1;
        if(status == 0xff)
        {
          if(data.empty())
            return false;
          meta = data.front();
          data = data.subspan(1);
        }
        quint32 length;
        if(!vlq(data, length) || length > data.size())
          return false;
        if(meta == 0x2f)
        {
          if(length != 0 || !data.empty())
            return false;
          for(auto i = firstNote; i < notes.size(); ++i)
            if(notes[i].end == UINT64_MAX)
              notes[i].end = tick;
          endTick = std::max(tick, endTick);
          return true;
        }
        if(meta == 0x51)
        {
          if(length != 3)
            return false;
          const auto us = (data[0] << 16) | (data[1] << 8) | data[2];
          if(us == 0)
            return false;
          if(conductor && ppqn)
          {
            const auto& prev = tempos.back();
            const double perTick = us * 1.e-6 / ppqn;
            if(prev.tick == tick)
              tempos.back().perTick = perTick;
            else
              tempos.push_back({tick, prev.seconds + (tick - prev.tick) * prev.perTick, perTick});
          }
        }
        data = data.subspan(length);
        continue;
      }
      if(status < 0x80 || status >= 0xf0)
        return false;
      const auto event = status >> 4;
      const std::size_t count = event == 0xc || event == 0xd ? 1 : 2;
      if(data.size() < count || data[0] >= 128 || (count == 2 && data[1] >= 128))
        return false;
      if(event == 0x8 || event == 0x9)
      {
        const auto channel = quint8(status & 15);
        const int key = channel * 128 + data[0];
        if(event == 0x9 && data[1] != 0)
        {
          if(notes.size() == 32768)
            return false;
          const int idx = int(notes.size());
          notes.push_back({tick, UINT64_MAX, -1, data[0], channel});
          if(head[key] < 0)
            head[key] = idx;
          else
            notes[tail[key]].next = idx;
          tail[key] = idx;
        }
        else if(head[key] >= 0)
        {
          auto& note = notes[head[key]];
          note.end = tick;
          head[key] = note.next;
        }
      }
      data = data.subspan(count);
    }
    return false;
  }
};
}

Result inspectMidi(const QString& path, std::stop_token stop)
{
  if(stop.stop_requested())
    return cancelled();
  constexpr int byteLimit = 4 * 1024 * 1024;
  QFile file{path};
  if(!openLocalMedia(file, byteLimit) || file.size() == 0)
    return blocked(QObject::tr("MIDI preview requires a regular local file of at most 4 MiB."));
  const auto raw = file.read(std::min<qint64>(file.size(), byteLimit) + 1);
  if(raw.size() > byteLimit || raw.size() != file.size() || raw.size() < 14
     || !raw.startsWith("MThd"))
    return blocked(QObject::tr("Invalid Standard MIDI file."));
  Bytes bytes{reinterpret_cast<const quint8*>(raw.constData()), std::size_t(raw.size())};
  const auto headerSize = qFromBigEndian<quint32>(bytes.data() + 4);
  const auto format = qFromBigEndian<quint16>(bytes.data() + 8);
  const auto tracks = qFromBigEndian<quint16>(bytes.data() + 10);
  const auto division = qFromBigEndian<quint16>(bytes.data() + 12);
  if(headerSize < 6 || headerSize > bytes.size() - 8 || format > 1 || !tracks
     || tracks > 128 || (!format && tracks != 1) || !division)
    return blocked(QObject::tr("Unsupported MIDI header (expected SMF 0 or 1, up to 128 tracks)."));
  Song song;
  if(division & 0x8000)
  {
    const int fps = 256 - (division >> 8), sub = division & 255;
    if((fps != 24 && fps != 25 && fps != 29 && fps != 30) || !sub)
      return blocked(QObject::tr("Unsupported MIDI time division."));
    song.tempos.push_back({0, 0., 1. / ((fps == 29 ? 30000. / 1001. : fps) * sub)});
  }
  else
  {
    song.ppqn = division;
    song.tempos.push_back({0, 0., 0.5 / division});
  }
  bytes = bytes.subspan(8 + headerSize);
  for(int i = 0; i < tracks; ++i)
  {
    if(bytes.size() < 8 || std::memcmp(bytes.data(), "MTrk", 4) != 0)
      return blocked(QObject::tr("Missing MIDI track."));
    const auto length = qFromBigEndian<quint32>(bytes.data() + 4);
    bytes = bytes.subspan(8);
    if(length > bytes.size() || !song.track(bytes.first(length), i == 0, stop))
      return stop.stop_requested() ? cancelled() : blocked(QObject::tr("Invalid MIDI track or preview event limit reached."));
    bytes = bytes.subspan(length);
  }
  const double duration = song.time(song.endTick);
  Result r;
  r.description = QObject::tr("MIDI: %1, %2 s, %3")
                      .arg(tracks == 1 ? QObject::tr("1 track") : QObject::tr("%1 tracks").arg(tracks))
                      .arg(duration, 0, 'f', 3)
                      .arg(song.notes.size() == 1 ? QObject::tr("1 note") : QObject::tr("%1 notes").arg(song.notes.size()));
  if(song.notes.empty())
  {
    r.blocker = QObject::tr("No MIDI notes to display.");
    return r;
  }
  const auto [low, high] = std::minmax_element(song.notes.begin(), song.notes.end(),
      [](const Note& a, const Note& b) { return a.pitch < b.pitch; });
  const int range = high->pitch - low->pitch + 1;
  r.image = QImage(320, 112, QImage::Format_RGB32);
  r.image.fill(QColor(28, 32, 36));
  {
    QPainter p{&r.image};
    const auto x = [&](quint64 tick) { return duration > 0. ? int(311 * song.time(tick) / duration) : 0; };
    for(const auto& note : song.notes)
    {
      if(stop.stop_requested())
        return cancelled();
      const int start = x(note.start);
      const int y = 56 + (int(high->pitch + low->pitch) - 2 * note.pitch) * 49 / range;
      p.fillRect(4 + start, y - 1, std::max(1, x(note.end) - start), std::clamp(98 / range, 1, 4),
                 QColor::fromHsv((170 + 31 * note.channel) % 360, 150, 234));
    }
  }
  return r;
}

#if SCORE_DISCOVER_FFMPEG
namespace
{
using Clock = std::chrono::steady_clock;
constexpr qint64 videoFileLimit = 64 * 1024 * 1024;
constexpr qint64 videoReadLimit = 16 * 1024 * 1024;
constexpr int pixelLimit = 2048 * 1152;
constexpr int excerptFrames = 8;
constexpr int frameMs = 250;

struct Video
{
  QFile file;
  std::stop_token stop;
  Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(1500);
  qint64 readLeft = videoReadLimit, size{};
  int seeks{};
  AVIOContext* io{};
  AVFormatContext* format{};
  AVCodecContext* codec{};
  AVPacket* packet{};
  AVFrame* current{};
  AVFrame* held{};
  SwsContext* scale{};

  Video(const QString& path, std::stop_token token) : file{path}, stop{token} { }
  ~Video()
  {
    sws_freeContext(scale);
    av_frame_free(&held);
    av_frame_free(&current);
    av_packet_free(&packet);
    avcodec_free_context(&codec);
    avformat_close_input(&format);
    if(io)
    {
      av_freep(&io->buffer);
      avio_context_free(&io);
    }
  }
  bool interrupted() const { return stop.stop_requested() || Clock::now() >= deadline; }
  static int interrupt(void* opaque) { return static_cast<Video*>(opaque)->interrupted(); }
  static int read(void* opaque, uint8_t* dst, int count)
  {
    auto& v = *static_cast<Video*>(opaque);
    if(v.interrupted())
      return AVERROR_EXIT;
    if(v.file.pos() >= v.size)
      return AVERROR_EOF;
    if(v.readLeft <= 0)
      return AVERROR(EFBIG);
    const auto n = v.file.read(reinterpret_cast<char*>(dst),
        std::min({v.readLeft, qint64(count), v.size - v.file.pos()}));
    if(n <= 0)
      return AVERROR(EIO);
    v.readLeft -= n;
    return int(n);
  }
  static int64_t seek(void* opaque, int64_t offset, int whence)
  {
    auto& v = *static_cast<Video*>(opaque);
    if(v.interrupted() || ++v.seeks > 256)
      return AVERROR_EXIT;
    whence &= ~AVSEEK_FORCE;
    if(whence == AVSEEK_SIZE)
      return v.size;
    qint64 base = 0;
    if(whence == SEEK_CUR)
      base = v.file.pos();
    else if(whence == SEEK_END)
      base = v.size;
    else if(whence != SEEK_SET)
      return AVERROR(EINVAL);
    if(offset < -base || offset > v.size - base || !v.file.seek(base + offset))
      return AVERROR(EINVAL);
    return base + offset;
  }

  bool open(const char* name)
  {
    size = file.size();
    if(size <= 0 || size > videoFileLimit)
      return false;
    const auto* demuxer = av_find_input_format(name);
    format = avformat_alloc_context();
    if(!demuxer || !format)
      return false;
    auto* buf = static_cast<unsigned char*>(av_malloc(32768));
    if(!buf)
      return false;
    io = avio_alloc_context(buf, 32768, 0, this, read, nullptr, seek);
    if(!io)
    {
      av_free(buf);
      return false;
    }
    format->pb = io;
    format->flags |= AVFMT_FLAG_CUSTOM_IO;
    format->max_streams = 16;
    format->max_index_size = 1024 * 1024;
    format->probesize = 32768;
    format->max_probe_packets = 16;
    format->interrupt_callback = {interrupt, this};
    format->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
      return AVERROR(EPERM);
    };
    AVDictionary* opts{};
    av_dict_set(&opts, "protocol_whitelist", "none", 0);
    av_dict_set(&opts, "format_whitelist", demuxer->name, 0);
    const int err = avformat_open_input(&format, nullptr, demuxer, &opts);
    av_dict_free(&opts);
    return err >= 0;
  }

  static bool dimensions(int w, int h)
  {
    return w > 0 && h > 0 && w <= 4096 && h <= 4096 && qint64(w) * h <= pixelLimit;
  }
  QImage image(const AVFrame* f)
  {
    const QSize src{f->width, f->height};
    const QSize fit = src.scaled(320, 180, Qt::KeepAspectRatio);
    const QSize out{std::clamp(fit.width(), 1, src.width()), std::clamp(fit.height(), 1, src.height())};
    scale = sws_getCachedContext(scale, src.width(), src.height(), AVPixelFormat(f->format),
        out.width(), out.height(), AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    QImage img(out, QImage::Format_RGBA8888);
    if(!scale || img.isNull())
      return {};
    uint8_t* planes[4]{img.bits()};
    int strides[4]{int(img.bytesPerLine())};
    if(sws_scale(scale, f->data, f->linesize, 0, src.height(), planes, strides) != out.height())
      return {};
    return img;
  }
};

const char* demuxerFor(const QString& suffix)
{
  if(suffix == "mp4" || suffix == "mov" || suffix == "m4v") return "mov";
  if(suffix == "mkv" || suffix == "webm") return "matroska";
  if(suffix == "avi") return "avi";
  if(suffix == "y4m") return "yuv4mpegpipe";
  return nullptr;
}

bool permittedCodec(AVCodecID id)
{
  switch(id)
  {
    case AV_CODEC_ID_H264: case AV_CODEC_ID_HEVC: case AV_CODEC_ID_VP8:
    case AV_CODEC_ID_VP9: case AV_CODEC_ID_AV1: case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_MPEG2VIDEO: case AV_CODEC_ID_MJPEG: case AV_CODEC_ID_RAWVIDEO:
      return true;
    default: return false;
  }
}
}
#endif

Result inspectVideo(const QString& path, bool excerpt, std::stop_token stop)
{
  if(stop.stop_requested())
    return cancelled();
#if !SCORE_DISCOVER_FFMPEG
  Q_UNUSED(path);
  Q_UNUSED(excerpt);
  return blocked(QObject::tr("Local video preview is unavailable: this build has no FFmpeg decoder."));
#else
  const char* name = demuxerFor(QFileInfo(path).suffix().toLower());
  if(!name)
    return blocked(QObject::tr("Unsupported local video container."));
  Video v{path, stop};
  if(!openLocalMedia(v.file, videoFileLimit) || v.file.size() == 0)
    return blocked(QObject::tr("Video preview requires a regular local file of at most 64 MiB."));
  if(!v.open(name))
    return blocked(QObject::tr("Invalid, unsupported, or over-budget video header."));
  int stream = -1;
  for(unsigned i = 0; i < v.format->nb_streams; ++i)
  {
    const auto* s = v.format->streams[i];
    if(s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(s->disposition & AV_DISPOSITION_ATTACHED_PIC))
    {
      stream = int(i);
      break;
    }
  }
  if(stream < 0)
    return blocked(QObject::tr("No video stream in this file."));
  auto* s = v.format->streams[stream];
  const auto* par = s->codecpar;
  const auto* decoder = permittedCodec(par->codec_id) ? avcodec_find_decoder(par->codec_id) : nullptr;
  if(!decoder || ((par->width || par->height) && !Video::dimensions(par->width, par->height)))
    return blocked(QObject::tr("No permitted decoder or video dimensions exceed the preview limit."));
  v.codec = avcodec_alloc_context3(decoder);
  if(!v.codec || avcodec_parameters_to_context(v.codec, par) < 0)
    return blocked(QObject::tr("Could not initialize the video decoder."));
  v.codec->pkt_timebase = s->time_base;
  v.codec->max_pixels = pixelLimit;
  v.codec->thread_count = 1;
  v.codec->thread_type = 0;
  v.codec->get_buffer2 = [](AVCodecContext* ctx, AVFrame* frame, int flags) {
    return Video::dimensions(frame->width, frame->height)
               ? avcodec_default_get_buffer2(ctx, frame, flags) : AVERROR(EINVAL);
  };
  v.codec->get_format = [](AVCodecContext*, const AVPixelFormat* formats) {
    for(; *formats != AV_PIX_FMT_NONE; ++formats)
    {
      const auto* desc = av_pix_fmt_desc_get(*formats);
      if(desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL) && sws_isSupportedInput(*formats))
        return *formats;
    }
    return AV_PIX_FMT_NONE;
  };
  if(avcodec_open2(v.codec, decoder, nullptr) < 0)
    return blocked(QObject::tr("Could not open the video decoder."));
  v.current = av_frame_alloc();
  v.held = av_frame_alloc();
  v.packet = av_packet_alloc();
  if(!v.current || !v.held || !v.packet)
    return blocked(QObject::tr("Insufficient memory for video preview."));

  Result r;
  int packets = 0, decoded = 0;
  int64_t firstPts = AV_NOPTS_VALUE;
  double lastMs = 0.;
  QImage heldImage;
  bool draining = false, finished = false;
  auto sampleBefore = [&](double ms) {
    while(r.excerpt.size() < excerptFrames && r.excerpt.size() * frameMs < ms)
    {
      if(heldImage.isNull())
        heldImage = v.image(v.held);
      if(heldImage.isNull())
        return false;
      r.excerpt.push_back(heldImage);
    }
    return true;
  };
  auto failure = [&](QString message) {
    r.excerpt.clear();
    r.blocker = std::move(message);
    return std::move(r);
  };
  while(decoded < 128 && !v.interrupted())
  {
    const int ret = avcodec_receive_frame(v.codec, v.current);
    if(ret == AVERROR_EOF)
    {
      if(excerpt && v.held->buf[0])
      {
#if LIBAVUTIL_VERSION_MAJOR >= 58
        const auto duration = v.held->duration;
#else
        const auto duration = v.held->pkt_duration;
#endif
        double ms = duration > 0 ? duration * av_q2d(s->time_base) * 1000. : 0.;
        if(ms <= 0. && s->avg_frame_rate.num > 0 && s->avg_frame_rate.den > 0)
          ms = 1000. / av_q2d(s->avg_frame_rate);
        if(!sampleBefore(lastMs + ms))
          break;
      }
      finished = true;
      break;
    }
    if(ret == AVERROR(EAGAIN))
    {
      if(draining || ++packets > 256)
        break;
      const int read = av_read_frame(v.format, v.packet);
      draining = read == AVERROR_EOF;
      if(!draining && (read < 0 || v.packet->size > 4 * 1024 * 1024))
        break;
      const bool send = draining || v.packet->stream_index == stream;
      const int err = send ? avcodec_send_packet(v.codec, draining ? nullptr : v.packet) : 0;
      av_packet_unref(v.packet);
      if(err < 0)
        break;
      continue;
    }
    if(ret < 0 || !Video::dimensions(v.current->width, v.current->height))
      break;
    if(++decoded == 1)
    {
      r.image = v.image(v.current);
      if(r.image.isNull())
        break;
      r.description = QObject::tr("Video: %1 × %2 (%3)")
                          .arg(v.current->width).arg(v.current->height).arg(QString::fromLatin1(decoder->name));
      if(!excerpt)
      {
        if(stop.stop_requested())
          return cancelled();
        if(v.interrupted())
          return blocked(QObject::tr("Video preview exceeded the time limit."));
        return r;
      }
      heldImage = r.image;
      r.excerpt.push_back(r.image);
      firstPts = v.current->best_effort_timestamp;
    }
    else
    {
      const auto pts = v.current->best_effort_timestamp;
      double ms;
      if(pts != AV_NOPTS_VALUE && firstPts != AV_NOPTS_VALUE && s->time_base.num > 0 && s->time_base.den > 0)
        ms = (double(pts) - double(firstPts)) * av_q2d(s->time_base) * 1000.;
      else if(s->avg_frame_rate.num > 0 && s->avg_frame_rate.den > 0)
        ms = 1000. * (decoded - 1) / av_q2d(s->avg_frame_rate);
      else
        return failure(QObject::tr("No video frame timing for a muted excerpt."));
      if(ms < lastMs || !std::isfinite(ms) || !sampleBefore(ms))
        break;
      if(r.excerpt.size() == excerptFrames)
      {
        finished = true;
        break;
      }
      lastMs = ms;
      heldImage = {};
    }
    av_frame_unref(v.held);
    av_frame_move_ref(v.held, v.current);
  }
  if(stop.stop_requested())
    return cancelled();
  if(!finished || v.interrupted() || r.image.isNull())
    return failure(QObject::tr("Video could not be decoded within the preview limits."));
  if(excerpt && r.excerpt.size() < 2)
    return failure(QObject::tr("Video is too short for a muted excerpt."));
  return r;
#endif
}
}
