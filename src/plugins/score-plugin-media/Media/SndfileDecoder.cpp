#include <Media/AiffMetadata.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/SndfileDecoder.hpp>

#include <QDebug>

#include <new>

#if __has_include(<sndfile.h>)
#include <sndfile.h>
namespace Media
{

SndfileDecoder::SndfileDecoder() { }

struct sndfile_deleter
{
  void operator()(SNDFILE* ptr)
  {
    if(ptr)
      sf_close(ptr);
  }
};

using sndfile_ptr = std::unique_ptr<SNDFILE, sndfile_deleter>;
void SndfileDecoder::decode(const QString& path, audio_handle hdl)
{
  auto p = path.toStdString();

  SF_INFO info;
  auto sf = sndfile_ptr{sf_open(p.c_str(), SFM_READ, &info)};
  if(!sf)
  {
    qDebug() << "Could not open sound file: " << sf_strerror(nullptr);
    return;
  }

  // Read the data
  switch(info.channels)
  {
    case 0: {
      return;
    }
    case 1: {
      hdl->data.resize(1);
      hdl->data[0].resize(info.frames);
      sf_readf_float(sf.get(), hdl->data[0].data(), info.frames);
      break;
    }
    default: {
      auto buf = new(std::nothrow) float[info.channels * info.frames];
      if(!buf)
      {
        qDebug() << "Could not allocate memory for soundfile";
        return;
      }
      std::unique_ptr<float[]> memory_holder{buf}; // just for deletion

      sf_readf_float(sf.get(), buf, info.frames);

      // Allocate memory
      hdl->data.resize(info.channels);
      for(auto& channel : hdl->data)
        channel.resize(info.frames);

      // Copy by deinterleaving
      auto& res = hdl->data;
      std::size_t frame = 0;
      for(std::size_t i = 0, N = info.frames * info.channels; i < N; i += info.channels)
      {

        for(int s = 0; s < info.channels; ++s)
          res[s][frame] = buf[i + s];

        frame++;
      }
      break;
    }
  }

  fileSampleRate = info.samplerate;
  convertedSampleRate = fileSampleRate;
  channels = info.channels;
  decoded = info.frames;
}

// sndfile maps Apple type 1 to SF_LOOP_NONE and collapses the other types
// into SF_LOOP_FORWARD. Recover the actual type from the open audio handle.
static std::optional<uint16_t> appleLoopType(SNDFILE* sf)
{
  SF_CHUNK_INFO chunk{"basc", 4, 0, nullptr};
  const auto* it = sf_get_chunk_iterator(sf, &chunk);
  ossia_aiff_basc18 header{};
  if(!it || sf_get_chunk_size(it, &chunk) != SF_ERR_NO_ERROR
     || chunk.datalen < sizeof(header))
    return {};
  chunk.datalen = sizeof(header);
  chunk.data = &header;
  if(sf_get_chunk_data(it, &chunk) != SF_ERR_NO_ERROR || chunk.datalen < sizeof(header))
    return {};
  return ossia_read_be16(header.type);
}

static std::optional<SF_LOOP_INFO> readLoopInfo(SNDFILE* sf)
{
  SF_LOOP_INFO loop{};
  if(sf_command(sf, SFC_GET_LOOP_INFO, &loop, sizeof(loop)) != SF_TRUE)
    return {};
  return loop;
}

static std::shared_ptr<AudioLoopMetadata> makeTags(const SF_LOOP_INFO& loop)
{
  auto tags = std::make_shared<AudioLoopMetadata>();
  tags->numerator = loop.time_sig_num;
  tags->denominator = loop.time_sig_den;
  if(loop.num_beats > 0)
    tags->beats = loop.num_beats;
  return tags;
}

static std::shared_ptr<AudioLoopMetadata> readWaveTags(SNDFILE* sf, const SF_INFO& info)
{
  const auto loop = readLoopInfo(sf);
  if(!loop)
    return {};

  auto tags = makeTags(*loop);
  tags->loop = loop->loop_mode != SF_LOOP_NONE;
  // libsndfile scales Apple loop BPM by the meter denominator. Only
  // WAV carries an independent stored tempo to fall back to.
  if(AudioLoopMetadata::validTempo(loop->bpm))
    tags->storedTempo = loop->bpm;
  tags->chooseTempo(info.frames, info.samplerate);
  return tags;
}

static std::shared_ptr<AudioLoopMetadata> readAppleTags(SNDFILE* sf, const SF_INFO& info)
{
  const auto loop = readLoopInfo(sf);
  if(!loop)
    return {};

  auto tags = makeTags(*loop);
  // Without a readable type we cannot rule out an explicit one-shot.
  const auto type = appleLoopType(sf);
  if(!type || *type == 2)
    tags->loop = false;
  else if(tags->beats)
    tags->loop = true;
  tags->chooseTempo(info.frames, info.samplerate);
  return tags;
}

std::optional<AudioProbe> SndfileDecoder::do_probe(const QString& path)
{
  auto p = path.toStdString();

  SF_INFO info{};
  auto sf = sndfile_ptr{sf_open(p.c_str(), SFM_READ, &info)};
  if(!sf)
  {
    qDebug() << "Could not open sound file: " << sf_strerror(nullptr);
    return std::nullopt;
  }

  if(info.frames <= 0 || info.frames >= std::numeric_limits<int32_t>::max()
     || info.samplerate <= 0 || info.channels <= 0)
    return {};

  AudioProbe ret;
  ret.flags = AudioInfo::SndfileCanDecode | AudioInfo::LibavCanDecode;
  ret.audioStream = 0;
  ret.channels = info.channels;
  ret.fileLength = info.frames;
  ret.max_arr_length = info.frames;
  ret.fileRate = info.samplerate;

  switch(info.format & SF_FORMAT_TYPEMASK)
  {
    case SF_FORMAT_AIFF:
      ret.aiff = AiffMetadata::read(path, info.frames, info.samplerate);
      if(!ret.aiff)
        ret.fallback = readAppleTags(sf.get(), info);
      break;
    case SF_FORMAT_WAV:
    case SF_FORMAT_WAVEX:
    case SF_FORMAT_RF64:
    case SF_FORMAT_W64:
      ret.fallback = readWaveTags(sf.get(), info);
      break;
    default:
      if(const auto loop = readLoopInfo(sf.get()))
        if(AudioLoopMetadata::validTempo(loop->bpm))
          ret.tempo = loop->bpm;
      break;
  }

  ret.resolveImportMetadata(path);
  return ret;
}

}
#else

namespace Media
{
SndfileDecoder::SndfileDecoder() { }

void SndfileDecoder::decode(const QString& path, audio_handle hdl) { }

std::optional<AudioProbe> SndfileDecoder::do_probe(const QString& path)
{
  return {};
}
}
#endif
