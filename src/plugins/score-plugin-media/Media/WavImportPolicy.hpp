#pragma once
#include <QString>

#include <cstdint>

namespace Media
{
class WavMetadata;

enum class WavWriter : uint8_t
{
  Other,
  Edison,
  FLStudio10,
  FLStudio20
};

struct WavSource
{
  uint64_t frames{};
  uint32_t rate{};
  WavWriter writer{};
  bool hasBeatMap{};
  bool hasAppleWaveform{};
};

//! Derives the clip defaults from the tags already read into the metadata.
void resolveWavImport(WavMetadata& meta, const WavSource& source, const QString& path);
}
