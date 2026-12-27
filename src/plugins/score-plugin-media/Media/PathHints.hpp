#pragma once
#include <QString>

#include <score_plugin_media_export.h>

#include <cstdint>
#include <optional>

namespace Media
{
struct AudioLoopMetadata;

// Without a frame count, only consider evidence from the basename itself.
SCORE_PLUGIN_MEDIA_EXPORT std::optional<double>
estimateTempo(const QString& path, int64_t frames = 0, int rate = 0);

// Only untagged imports can use bare stem numbers as a last resort.
enum class StemEvidence : uint8_t
{
  None,
  Untagged,
  EmptySampler
};
std::optional<double>
estimatePathTempo(const QString& path, int64_t frames, int rate, StemEvidence evidence);

// Only explicit BPM labels on the file or a nearby folder qualify an
// otherwise ambiguous render marker. Never infer them from take numbers.
std::optional<double> localLoopTempo(const QString& path);

// Both the file and its immediate parent must explicitly agree.
std::optional<double> matchingPhraseTempo(const QString& path);

bool keyedPhrase(const QString& path);

std::optional<double> filenameOctave(
    const QString& path, int64_t frames, int rate, uint32_t beats, uint32_t minimum);

bool inLoopsFolder(const QString& path);
// A loop folder explicitly naming the expected BPM.
bool inLoopsFolder(const QString& path, double expected);

// Independent collection labels on the file and folder, or a direct Loops category.
SCORE_PLUGIN_MEDIA_TEST_EXPORT bool
namedLoopCollection(const QString& path, int64_t frames, int rate);

enum class StretchCharacter : uint8_t
{
  Rhythm,
  Melody
};
SCORE_PLUGIN_MEDIA_EXPORT StretchCharacter
stretchCharacter(const AudioLoopMetadata* tags, const QString& path);
}
