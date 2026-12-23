#pragma once
#include <Process/TimeValue.hpp>

#include <QString>

#include <score_plugin_media_export.h>

#include <cstdint>
#include <memory>
#include <optional>

namespace Media
{
class WavMetadata;
struct AiffMetadata;
struct AudioLoopMetadata;

struct SCORE_PLUGIN_MEDIA_EXPORT AudioInfo
{
  enum Flag : int32_t
  {
    DrwavCanDecode = (1 << 0),
    SndfileCanDecode = (1 << 1),
    LibavCanDecode = (1 << 2),
  };

  int32_t flags{};
  int32_t audioStream{-1};
  int32_t fileRate{};
  int32_t convertedRate{};
  int64_t channels{};
  int64_t fileLength{};
  int64_t convertedLength{};
  int64_t max_arr_length{};
  std::optional<double> tempo;

  TimeVal physicalDuration() const noexcept;
  TimeVal duration() const noexcept;
};

struct SCORE_PLUGIN_MEDIA_EXPORT AudioProbe : AudioInfo
{
  std::shared_ptr<const WavMetadata> wav;
  std::shared_ptr<const AiffMetadata> aiff;
  // Container information exposed by a decoder without a native chunk view.
  std::shared_ptr<const AudioLoopMetadata> fallback;
  // Clip defaults are resolved at import. A shared probe never owns UI settings.
  std::optional<double> filenameTempo;

  const AudioLoopMetadata* musicalMetadata() const noexcept;
  void resolveImportMetadata(const QString& path);

  std::optional<double>
  importTempo(bool preferStored, bool preferFilename = false) const noexcept;
  int64_t importFrames() const noexcept;
  TimeVal
  timelineDuration(bool preferStored, bool preferFilename = false) const noexcept;
};

SCORE_PLUGIN_MEDIA_EXPORT std::optional<AudioProbe> probe(const QString& path);
}
