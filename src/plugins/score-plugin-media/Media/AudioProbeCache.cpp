#include <Media/AiffMetadata.hpp>
#include <Media/AudioProbeCache.hpp>
#include <Media/WavMetadata.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/mutex.hpp>

#include <QDateTime>
#include <QFileInfo>

#include <algorithm>
#include <atomic>

namespace Media::detail
{
namespace
{
template <typename T>
std::size_t allocatedBytes(const std::vector<T>& vec) noexcept
{
  return vec.capacity() * sizeof(T);
}

std::size_t payload(const ossia::wav_metadata_view& chunk) noexcept
{
  const auto& data = chunk.data;
  switch(chunk.type)
  {
    case drwav_metadata_type_unknown:
      return data.unknown.dataSizeInBytes;
    case drwav_metadata_type_cue:
      return data.cue.cuePointCount * sizeof(drwav_cue_point);
    case drwav_metadata_type_smpl:
      return data.smpl.sampleLoopCount * sizeof(drwav_smpl_loop)
             + data.smpl.samplerSpecificDataSizeInBytes;
    case drwav_metadata_type_bext:
      return data.bext.codingHistorySize;
    case drwav_metadata_type_list_label:
    case drwav_metadata_type_list_note:
      return data.labelOrNote.stringLength;
    case drwav_metadata_type_list_labelled_cue_region:
      return data.labelledCueRegion.stringLength;
    default:
      if(chunk.type & drwav_metadata_type_list_all_info_strings)
        return data.infoText.stringLength;
      return 0;
  }
}

std::size_t payload(const WavMetadata& wav) noexcept
{
  std::size_t bytes = allocatedBytes(wav.markers) + allocatedBytes(wav.beatMarkers)
                      + allocatedBytes(wav.transientValues);
  for(const auto& chunk : wav.chunks)
    bytes += sizeof(drwav_metadata) + payload(chunk);
  return bytes;
}

std::size_t payload(const AiffMetadata& aiff) noexcept
{
  std::size_t bytes = allocatedBytes(aiff.markers);
  for(const auto& marker : aiff.markers)
    bytes += marker.name.size() * sizeof(QChar);
  return bytes;
}

// Charge variable-size payloads separately from the entry count. In particular,
// dr_wav retains even unknown chunks (padding, artwork, XML) in its allocation.
std::size_t payload(const AudioProbe& info) noexcept
{
  std::size_t bytes{};
  if(info.wav)
    bytes += payload(*info.wav);
  if(info.aiff)
    bytes += payload(*info.aiff);
  if(const auto* tags = info.musicalMetadata())
    bytes += allocatedBytes(tags->transients);
  return bytes;
}

struct CachedProbe
{
  AudioFileGeneration generation;
  AudioProbe info;
  quint64 ticket{};
  quint64 lastUse{};
  std::size_t bytes{};
};

class ProbeCache
{
public:
  static ProbeCache& instance()
  {
    static ProbeCache cache;
    return cache;
  }

  quint64 nextTicket() noexcept { return ++m_sequence; }

  std::optional<AudioProbe>
  find(const QString& name, const AudioFileGeneration& generation)
  {
    ossia::lock_t lock{m_mutex};
    const auto it = m_entries.find(name);
    if(it == m_entries.end() || it->second.generation != generation)
      return {};

    it->second.lastUse = ++m_clock;
    return it->second.info;
  }

  void insert(const QString& name, CachedProbe probe)
  {
    ossia::lock_t lock{m_mutex};
    if(probe.ticket <= m_invalidated)
      return;

    if(const auto it = m_entries.find(name); it != m_entries.end())
    {
      if(it->second.ticket > probe.ticket)
        return;
      erase(it);
    }

    if(probe.bytes > budget)
      return;
    while(m_entries.size() >= capacity || m_used + probe.bytes > budget)
      evictOldest();

    m_used += probe.bytes;
    probe.lastUse = ++m_clock;
    m_entries.emplace(name, std::move(probe));
  }

  void invalidate(const InvalidatedFile& file)
  {
    ossia::lock_t lock{m_mutex};
    m_invalidated = ++m_sequence;
    for(auto it = m_entries.begin(); it != m_entries.end();)
    {
      if(file.matches(it->first, it->second.generation))
        it = erase(it);
      else
        ++it;
    }
  }

private:
  using Entries = ossia::hash_map<QString, CachedProbe>;
  static constexpr std::size_t capacity = 256;
  static constexpr std::size_t budget = 8 * 1024 * 1024;

  ProbeCache() { m_entries.reserve(capacity); }

  Entries::iterator erase(Entries::iterator it)
  {
    m_used -= it->second.bytes;
    return m_entries.erase(it);
  }

  void evictOldest()
  {
    erase(
        std::min_element(
            m_entries.begin(), m_entries.end(), [](const auto& lhs, const auto& rhs) {
      return lhs.second.lastUse < rhs.second.lastUse;
    }));
  }

  // Import and decoder threads only. Keep filesystem and chunk reads outside
  // the lock; publication, eviction and invalidation must be ordered together.
  ossia::mutex_t m_mutex;
  Entries m_entries;
  std::size_t m_used{};
  quint64 m_clock{};
  // Invalidation fences pending reads without keeping per-path tombstones.
  // Other files' existing entries stay usable.
  quint64 m_invalidated{};
  std::atomic<quint64> m_sequence{};
};
}

AudioFileGeneration::AudioFileGeneration(const QFileInfo& file)
    : target{file.canonicalFilePath()}
    , size{file.exists() ? file.size() : -1}
    , modified{file.exists() ? file.lastModified().toMSecsSinceEpoch() : -1}
{
}

InvalidatedFile::InvalidatedFile(const QFileInfo& file)
    : name{file.absoluteFilePath()}
    , target{file.canonicalFilePath()}
{
}

bool InvalidatedFile::matches(
    const QString& key, const AudioFileGeneration& generation) const
{
  if(key == name || generation.target == name)
    return true;
  return !target.isEmpty() && generation.target == target;
}

ProbeRead::ProbeRead(const QFileInfo& file)
    : m_ticket{ProbeCache::instance().nextTicket()}
    , m_name{file.absoluteFilePath()}
    , m_generation{file}
{
}

std::optional<AudioProbe> ProbeRead::cached() const
{
  return ProbeCache::instance().find(m_name, m_generation);
}

void ProbeRead::publish(const AudioProbe& info) const
{
  if(m_generation != AudioFileGeneration{QFileInfo{m_name}})
    return;

  ProbeCache::instance().insert(
      m_name, CachedProbe{
                  .generation = m_generation,
                  .info = info,
                  .ticket = m_ticket,
                  .bytes = payload(info)});
}

void invalidateProbes(const InvalidatedFile& file)
{
  ProbeCache::instance().invalidate(file);
}
}
