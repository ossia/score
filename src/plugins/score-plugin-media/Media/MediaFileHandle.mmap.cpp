#include <Media/MediaFileHandle.hpp>
#include <Media/RMSData.hpp>
#include <Media/WavMetadata.hpp>

#include <ossia/audio/drwav_handle.hpp>
#include <ossia/detail/thread.hpp>

#include <QDebug>
#include <QFileInfo>
#include <QStorageInfo>

#include <cstring>
#include <string_view>
#include <thread>

namespace Media
{
void AudioFile::load_drwav()
{
  qDebug() << "AudioFileHandle::load_drwav(): " << m_file;

  // Loading with drwav is done when the file can be
  // mmapped directly in to memory.

  // Each of these has to return: what follows divides by the sample rate.
  const auto fail = [this] {
    qDebug() << "Cannot open file" << m_file;
    m_impl = Handle{};
    m_fullyDecoded.store(true, std::memory_order_release);
    on_mediaChanged();
    on_finishedDecoding();
  };

  MmapReader r;
  r.file = std::make_shared<QFile>();
  r.file->setFileName(m_file);

  bool ok = r.file->open(QIODevice::ReadOnly);
  if(!ok)
  {
    fail();
    return;
  }

  r.data = r.file->map(0, r.file->size());
  if(!r.data)
  {
    fail();
    return;
  }
  // The audio thread reads the samples straight from this mapping: read the
  // file in now, as a sampler loads its samples, so that playback does not
  // wait for the disk. With "Lock memory" on, the pages then stay resident,
  // as the decoded formats do. The thread keeps the file, hence the mapping,
  // alive until it is done.
#if !defined(__EMSCRIPTEN__)
  // (On WebAssembly the files are in memory already.)
  std::thread{[file = r.file, data = r.data, size = r.file->size()] {
    ossia::set_thread_name("ossia preload");
    ossia::preload_memory(data, size);
  }}.detach();
#endif
  r.wav.open_audio(r.data, r.file->size());
  if(!r.wav || r.wav.channels() == 0 || r.wav.sampleRate() == 0)
  {
    fail();
    return;
  }

  m_rms->load(
      m_file, r.wav.channels(), r.wav.sampleRate(),
      TimeVal::fromMsecs(1000. * r.wav.totalPCMFrameCount() / r.wav.sampleRate()));

  if(!m_rms->exists())
  {
    m_rms->decode(r.wav);
  }

  QFileInfo fi{*r.file};
  m_fileName = fi.fileName();
  m_sampleRate = r.wav.sampleRate();

  m_impl = std::move(r);

  m_fullyDecoded.store(true, std::memory_order_release);
  on_mediaChanged();
  on_finishedDecoding();
  qDebug() << "AudioFileHandle::on_mediaChanged(): " << m_file;
}

namespace
{
template <typename Record>
drwav_uint64 readRecord(drwav_read_proc read, void* stream, std::optional<Record>& out)
{
  Record record{};
  const auto count = read(stream, &record, sizeof(record));
  if(count == sizeof(record))
    out = record;
  return count;
}

// dr_wav skips padded inst and smpl with an overstated tail rather than
// returning them as unknown extensions. Capture both during the same walk.
drwav_uint64 readExtraRecord(
    void* context, drwav_read_proc read, drwav_seek_proc, void* stream,
    const drwav_chunk_header* chunk, drwav_container, const drwav_fmt*) noexcept
{
  static_assert(sizeof(drwav_inst) == sizeof(ossia_wav_inst));

  auto& extra = *static_cast<WavProbeExtras*>(context);
  const std::string_view id{reinterpret_cast<const char*>(chunk->id.fourcc), 4};
  if(id == "inst" && chunk->sizeInBytes == sizeof(ossia_wav_inst8))
    return readRecord(read, stream, extra.instrument);
  if(id == "smpl" && chunk->sizeInBytes == sizeof(WavProbeExtras::SamplerRecord))
    return readRecord(read, stream, extra.sampler84);
  return 0;
}

void resetExtraRecords(void* context)
{
  *static_cast<WavProbeExtras*>(context) = {};
}
}

std::optional<AudioProbe> probe_drwav(const QFileInfo& fi)
{
  QFile f{fi.absoluteFilePath()};
  // Probe the mapped file once, including metadata after the audio.
  if(f.open(QIODevice::ReadOnly))
  {
    if(auto data = f.map(0, f.size()))
    {
      ossia::drwav_handle h;
      WavProbeExtras extras;
      if(!h.open_metadata(data, f.size(), readExtraRecord, &extras, resetExtraRecords))
        extras = {};

      // The handle is empty for the wav containers dr_wav cannot read (mp3,
      // wma, gsm...).
      if(!h || h.sampleRate() == 0 || h.channels() == 0 || h.totalPCMFrameCount() == 0)
        return std::nullopt;

      // Skip DTS in WAV, dr_wav does not decode them
      if(h.wav())
      {
        auto tag = h.wav()->fmt.formatTag;
        if (tag == 0x2001 || tag == 0x0008)
        {
          return std::nullopt;
        }
        else if (tag == 0x0092)
        {
          return std::nullopt;
        }
        else if (tag == DR_WAVE_FORMAT_EXTENSIBLE) {
          uint8_t guid_dts_0008[16] = {
              0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
              0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
          };

          uint8_t guid_dts_2001[16] = {
              0x01, 0x20, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
              0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
          };

          if (memcmp(h.wav()->fmt.subFormat, guid_dts_0008, 16) == 0 ||
             memcmp(h.wav()->fmt.subFormat, guid_dts_2001, 16) == 0) {
            return std::nullopt;
          }
        }
      }

      AudioProbe info;
      info.flags = AudioInfo::DrwavCanDecode | AudioInfo::SndfileCanDecode
                   | AudioInfo::LibavCanDecode;
      info.audioStream = 0;
      info.fileRate = h.sampleRate();
      info.channels = h.channels();
      info.fileLength = h.totalPCMFrameCount();
      info.max_arr_length = h.totalPCMFrameCount();

      info.wav = std::make_shared<WavMetadata>(*h.wav(), extras, f.fileName());
      info.resolveImportMetadata(f.fileName());

      return info;
    }
  }

  return std::nullopt;
}

void writeAudioArrayToFile(const QString& path, const ossia::audio_array& arr, int fs)
{
  if(arr.empty())
  {
    qDebug() << "Not writing" << path << ": no data to write.";
    return;
  }

  QFile f{path};
  if(!f.open(QIODevice::WriteOnly))
  {
    qDebug() << "Not writing" << path << ": cannot open file for writing.";
    return;
  }

  const int channels = std::ssize(arr);
  const int64_t frames = arr[0].size();
  const int64_t samples = frames * channels;
  const int64_t data_bytes = samples * sizeof(float);
  const int64_t header_bytes = 44;

  // Let's try to not fill the hard drive
  const int64_t minimum_disk_space = 2 * (header_bytes + data_bytes);
  if(QStorageInfo(path).bytesAvailable() < minimum_disk_space)
  {
    qDebug() << "Not writing" << path << ": not enough disk space.";
    return;
  }

  drwav_data_format format;
  drwav wav;

  format.container = drwav_container_riff;
  format.format = DR_WAVE_FORMAT_IEEE_FLOAT;
  format.channels = arr.size();
  format.sampleRate = fs;
  format.bitsPerSample = 32;

  auto onWrite = [](void* pUserData, const void* pData, size_t bytesToWrite) -> size_t {
    auto& file = *(QFile*)pUserData;
    return file.write(reinterpret_cast<const char*>(pData), bytesToWrite);
  };

  if(!drwav_init_write_sequential(
         &wav, &format, samples, onWrite, &f, &ossia::drwav_handle::drwav_allocs))
  {
    qDebug() << "Not writing" << path << ": could not initialize writer.";
    return;
  }

  auto buffer = std::make_unique<float[]>(samples);
  for(int64_t i = 0; i < frames; i++)
  {
    for(int c = 0; c < channels; c++)
    {
      buffer[i * channels + c] = arr[c][i];
    }
  }

  drwav_write_pcm_frames(&wav, frames, buffer.get());
  drwav_uninit(&wav);
  f.flush();
}
}
