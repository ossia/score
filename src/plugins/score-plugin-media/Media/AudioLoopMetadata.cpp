#include <Media/AudioLoopMetadata.hpp>

#include <ossia/math/safe_math.hpp>

namespace Media
{
bool AudioLoopMetadata::validTempo(double t) noexcept
{
  return ossia::safe_isfinite(t) && t >= 1. && t <= 1000.;
}

void AudioLoopMetadata::useTempo(
    std::optional<double> value, TempoSource source) noexcept
{
  tempo = value;
  tempoSource = source;
}

void AudioLoopMetadata::chooseTempo(uint64_t frames, uint32_t rate) noexcept
{
  if(beats && frames && rate)
  {
    const double counted = 60. * beats * rate / frames;
    if(validTempo(counted))
      countedTempo = counted;
  }

  const bool loops = loop == true;
  if(countedTempo && loops)
    useTempo(countedTempo, TempoSource::Beats);
  else if(storedTempo)
    useTempo(storedTempo, TempoSource::Stored);
  else if(ixmlTempo)
    useTempo(ixmlTempo, TempoSource::Ixml);
  else if(cueTempo && loops && tempoSync != false)
    useTempo(cueTempo, TempoSource::Cue);
}
}
