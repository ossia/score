#include <Media/AiffMetadata.hpp>
#include <Media/AudioDecoder.hpp>
#include <Media/AudioProbe.hpp>
#include <Media/AudioProbeCache.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/PathHints.hpp>
#include <Media/SndfileDecoder.hpp>
#include <Media/WavMetadata.hpp>

#include <ossia/detail/flicks.hpp>

#include <QFileInfo>

#include <cmath>

namespace Media
{
namespace
{
// Keep both readings on the probe. Never reinterpret a sustain region,
// a pickup, a variable grid or a beat count repaired from a path label.
bool hasUntouchedGrid(const AudioProbe& probe, const AudioLoopMetadata& tags)
{
  using Source = AudioLoopMetadata::TempoSource;
  if(tags.tempoSource != Source::Beats
     && !(tags.tempoSource == Source::Stored && !tags.beats))
    return false;
  if(tags.loop != true || tags.tempoSync == false || tags.cueTempo || tags.ixmlTempo)
    return false;
  if(tags.numerator != 4 || tags.denominator != 4)
    return false;

  if(const auto& range = tags.range)
  {
    const double seconds = double(probe.fileLength) / probe.fileRate;
    if(range->start != 0. || range->duration != seconds)
      return false;
  }

  if(probe.aiff)
    return true;

  const auto& wav = probe.wav;
  return wav && wav->acid && wav->acid->numBeats == tags.beats && !wav->ixmlUpbeat
         && !wav->renderTailStart && wav->bitwigBeatMap.empty();
}

// A rounded label may describe the same grid. Replacing a different or
// missing count requires whole bars and agreement to a source frame.
std::optional<double>
wavFilenameTempo(const QString& path, const AudioProbe& probe, uint32_t beats)
{
  const auto bpm = estimateTempo(path);
  if(!bpm || bpm != localLoopTempo(path))
    return {};
  const double named = *bpm * probe.fileLength / (60. * probe.fileRate);
  const double nearest = std::round(named);
  if(nearest < 4. || std::fmod(nearest, 4.) != 0.)
    return {};
  if(nearest == beats)
    return std::abs(named - nearest) <= 1. / 16. ? bpm : std::nullopt;
  if(nearest < 8. || (beats && (beats < 8 || beats % 4)))
    return {};
  if(std::abs(60. * nearest * probe.fileRate / *bpm - probe.fileLength) <= 1.)
    return bpm;
  return {};
}

StemEvidence stemEvidence(const AudioProbe& probe, const AudioLoopMetadata* tags)
{
  if(tags && (tags->loop || tags->cueTempo || tags->beats))
    return StemEvidence::None;

  const auto& wav = probe.wav;
  if(!wav)
    return StemEvidence::Untagged;
  if(!wav->bitwigBeatMap.empty())
    return StemEvidence::None;
  if(wav->sampler && !wav->sampler->sampleLoopCount)
    return StemEvidence::EmptySampler;
  return StemEvidence::Untagged;
}
}

TimeVal AudioInfo::physicalDuration() const noexcept
{
  if(fileRate <= 0 || fileLength <= 0)
    return TimeVal::zero();
  return TimeVal::fromMsecs(1000. * (double(fileLength) / fileRate));
}

TimeVal AudioInfo::duration() const noexcept
{
  if(!tempo || fileRate <= 0 || fileLength <= 0)
    return physicalDuration();

  // Round only once, after scaling: 2,000 model ms is one bar of 4/4.
  return TimeVal::fromMsecs(
      1000. * (double(fileLength) / fileRate) * (*tempo / ossia::root_tempo));
}

const AudioLoopMetadata* AudioProbe::musicalMetadata() const noexcept
{
  if(wav)
    return wav.get();
  if(aiff)
    return aiff.get();
  return fallback.get();
}

void AudioProbe::resolveImportMetadata(const QString& path)
{
  filenameTempo.reset();
  if(fileLength <= 0 || fileRate <= 0)
    return;

  const auto* tags = musicalMetadata();
  if(tags)
  {
    tempo = tags->tempo;
    if(tags->tempoSource == AudioLoopMetadata::TempoSource::Filename)
    {
      filenameTempo = tags->tempo;
      tempo = tags->countedTempo;
    }
    else if(hasUntouchedGrid(*this, *tags))
    {
      if(wav)
        filenameTempo = wavFilenameTempo(path, *this, tags->beats);
      if(!filenameTempo)
        filenameTempo = filenameOctave(path, fileLength, fileRate, tags->beats, 8);
    }
  }
  else if(namedLoopCollection(path, fileLength, fileRate))
  {
    auto inferred = std::make_shared<AudioLoopMetadata>();
    inferred->loop = true;
    fallback = std::move(inferred);
  }

  const bool musical = !tags || (tags->loop != false && tags->tempoSync != false);
  if(!tempo && musical)
    tempo = estimatePathTempo(path, fileLength, fileRate, stemEvidence(*this, tags));
}

std::optional<double>
AudioProbe::importTempo(bool preferStored, bool preferFilename) const noexcept
{
  const auto* tags = musicalMetadata();
  if(preferStored && tags && tags->storedTempo
     && AudioLoopMetadata::validTempo(*tags->storedTempo))
    return tags->storedTempo;
  if(preferFilename && filenameTempo)
    return filenameTempo;
  return tempo;
}

int64_t AudioProbe::importFrames() const noexcept
{
  if(wav && wav->renderTailStart && *wav->renderTailStart < uint64_t(fileLength))
    return int64_t(*wav->renderTailStart);
  return fileLength;
}

TimeVal
AudioProbe::timelineDuration(bool preferStored, bool preferFilename) const noexcept
{
  const auto* tags = musicalMetadata();
  if(tags && (tags->loop == false || tags->tempoSync == false))
    return physicalDuration();

  AudioInfo clip = *this;
  clip.fileLength = importFrames();
  clip.tempo = importTempo(preferStored, preferFilename);
  return clip.duration();
}

std::optional<AudioProbe> probe(const QString& path)
{
  const QFileInfo file{path};
  if(!file.isFile() || !file.isReadable())
    return {};

  const detail::ProbeRead read{file};
  if(auto cached = read.cached())
    return cached;

  const auto suffix = file.suffix().toLower();
  const bool wave = suffix == "wav" || suffix == "w64";
  const bool sndfile = wave || suffix == "aif" || suffix == "aiff" || suffix == "aifc"
                       || suffix == "caf";

  std::optional<AudioProbe> result;
  if(wave)
    result = probe_drwav(file);
  if(!result && sndfile)
    result = SndfileDecoder::do_probe(path);
  if(!result)
    result = AudioDecoder::do_probe(path);

  if(result)
    read.publish(*result);
  return result;
}
}
