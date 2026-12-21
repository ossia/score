#include "Audition.hpp"

#include <ossia/detail/libav.hpp>

#include <algorithm>

namespace Freesound
{
namespace
{
struct DecodeBuffers
{
  AVPacket* packet{av_packet_alloc()};
  AVFrame* frame{av_frame_alloc()};
  ~DecodeBuffers()
  {
    av_frame_free(&frame);
    av_packet_free(&packet);
  }
};
}
ossia::audio_handle decodeAudition(const QString& path, int rate, std::stop_token stop)
{
  if(rate < 8000 || rate > 384000 || stop.stop_requested())
    return {};
  ossia::libav_handle stream;
  stream.open(path.toStdString(), 0, rate);
  if(!stream
     || (stream.codec->codec_id != AV_CODEC_ID_VORBIS
         && stream.codec->codec_id != AV_CODEC_ID_OPUS)
     || stream.channels() < 1 || stream.channels() > 2 || stream.rate() < 8000
     || stream.rate() > 192000)
    return {};
  DecodeBuffers buf;
  if(!buf.frame || !buf.packet)
    return {};
  const int channels = stream.channels(), limit = 30 * rate;
  auto sound = std::make_shared<ossia::audio_data>();
  sound->rate = rate;
  sound->data.resize(channels);
  const auto hinted = av_rescale_q(
      stream.stream->duration, stream.stream->time_base, AVRational{1, rate});
  for(auto& channel : sound->data)
    channel.reserve(std::clamp<int64_t>(hinted, 0, limit));
  ossia::pod_vector<float> block;
  int frames{};
  const auto convert = [&](const uint8_t** input, int n) {
    const int capacity = std::min(limit - frames, stream.out_capacity_for(n));
    if(capacity <= 0)
      return 0;
    block.resize(capacity * channels, boost::container::default_init);
    auto* dest = reinterpret_cast<uint8_t*>(block.data());
    const int got = swr_convert(stream.resample, &dest, capacity, input, n);
    if(got > 0)
    {
      for(int ch = 0; ch < channels; ++ch)
      {
        auto& channel = sound->data[ch];
        channel.resize(frames + got, boost::container::default_init);
        for(int i = 0; i < got; ++i)
          channel[frames + i] = block[i * channels + ch];
      }
      frames += got;
    }
    return got;
  };
  bool drained{};
  while(frames < limit && !stop.stop_requested())
  {
    const int r = avcodec_receive_frame(stream.codec, buf.frame);
    if(r == 0)
    {
      if(convert(
             const_cast<const uint8_t**>(buf.frame->extended_data),
             buf.frame->nb_samples)
         < 0)
        return {};
      av_frame_unref(buf.frame);
    }
    else if(r == AVERROR_EOF)
    {
      if(convert(nullptr, 0) <= 0)
        break;
    }
    else if(r == AVERROR(EAGAIN) && !drained)
    {
      const auto read = av_read_frame(stream.format, buf.packet);
      if(read == AVERROR_EOF)
      {
        drained = true;
        if(avcodec_send_packet(stream.codec, nullptr) < 0)
          return {};
      }
      else if(read < 0)
        return {};
      else
      {
        const auto sent = buf.packet->stream_index == stream.stream->index
                              ? avcodec_send_packet(stream.codec, buf.packet)
                              : 0;
        av_packet_unref(buf.packet);
        if(sent < 0)
          return {};
      }
    }
    else
      return {};
  }
  return stop.stop_requested() || frames == 0 ? ossia::audio_handle{} : sound;
}
}
