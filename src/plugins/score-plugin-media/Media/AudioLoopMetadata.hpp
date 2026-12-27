#pragma once
#include <Process/MediaRange.hpp>

#include <QStringList>

#include <score_plugin_media_export.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace Media
{
// Interpreted clip defaults. Raw, format-specific fields stay in the derived probe.
struct SCORE_PLUGIN_MEDIA_EXPORT AudioLoopMetadata
{
  enum class TempoSource : uint8_t
  {
    Unspecified,
    Beats,
    Stored,
    Cue,
    Ixml,
    Filename
  };

  std::vector<uint64_t> transients;
  QString instrumentName;
  QString instrumentCategory;
  QString genre;
  QString collection;
  QStringList descriptors;

  std::optional<Process::MediaRange> range;
  std::optional<double> tempo;
  std::optional<double> countedTempo;
  std::optional<double> storedTempo;
  std::optional<double> cueTempo;
  std::optional<double> ixmlTempo;

  uint32_t beats{};
  uint16_t numerator{};
  uint16_t denominator{};

  // Effective import policy, not the source application's raw flags.
  std::optional<bool> loop;
  std::optional<bool> tempoSync;
  TempoSource tempoSource{};

  static bool validTempo(double t) noexcept;

  // Beat metadata refers to the whole asset, not the sustain loop. Do not
  // rescale by the often-swapped meter or infer powers of two from duration.
  void chooseTempo(uint64_t frames, uint32_t rate) noexcept;

private:
  void useTempo(std::optional<double> value, TempoSource source) noexcept;
};
}
