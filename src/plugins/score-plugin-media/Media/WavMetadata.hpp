#pragma once
#include <Media/AudioLoopMetadata.hpp>

#include <ossia/audio/chunks/wav.h>
#include <ossia/audio/drwav_handle.hpp>

#include <score_plugin_media_export.h>

#include <array>

namespace Media
{
struct WavSource;

struct WavProbeExtras
{
  using SamplerRecord = std::array<uint8_t, 84>;

  std::optional<drwav_inst> instrument;
  // Some writers include the loop record in cbSamplerData. Preserve all bytes.
  std::optional<SamplerRecord> sampler84;
};

//! Owns the dr_wav metadata allocation and any recovered sampler record.
//! No pointer into the mapping or a playback cursor survives the probe.
class SCORE_PLUGIN_MEDIA_EXPORT WavMetadata final : public AudioLoopMetadata
{
public:
  // Only position is validated as a frame. The secondary value may exceed EOF.
  struct BeatMarker
  {
    uint64_t position{};
    uint64_t position2{};
    float value{};
  };

  struct BeatPoint
  {
    double beat{};
    double seconds{};
  };

  //! Observed STRC records contain two frame positions, not beat numbers.
  struct Marker
  {
    uint64_t position{};
    uint64_t position2{};
    uint32_t type{};
  };

  explicit WavMetadata(drwav& wav, const WavProbeExtras& extras, const QString& path);
  ~WavMetadata();
  WavMetadata(const WavMetadata&) = delete;
  WavMetadata& operator=(const WavMetadata&) = delete;

  decltype(ossia::wav_metadata_views(nullptr)) chunks;
  std::vector<Marker> markers;
  std::vector<BeatMarker> beatMarkers;
  std::vector<BeatPoint> bitwigBeatMap;
  std::vector<float> transientValues;

  const drwav_acid* acid{};
  const ossia::wav_sampler_view* sampler{};
  //! A single forward, infinite region score can reproduce, inclusive endpoints.
  const drwav_smpl_loop* region{};

  uint64_t dataOffset{};
  uint64_t dataSize{};
  // Exclusive frame boundary of a verified grid followed by an effect tail.
  // Ordinary sampler regions do not shorten the initial clip.
  std::optional<uint64_t> renderTailStart;
  std::optional<double> ixmlUpbeat;
  std::optional<uint32_t> ixmlBeats;

  drwav_fmt format;
  std::optional<drwav_inst> instrument;
  std::optional<WavProbeExtras::SamplerRecord> sampler84;
  // Private Steinberg field, not a standardized one-shot or stretch veto.
  std::optional<bool> ixmlTempoSync;

private:
  void readChunk(const drwav_metadata& chunk, WavSource& source);
  void recoverSampler();

  drwav_metadata* m_storage{};
  drwav_allocation_callbacks m_allocator;
  ossia::wav_sampler_view m_sampler{};
  drwav_smpl_loop m_recoveredLoop{};
};
}
