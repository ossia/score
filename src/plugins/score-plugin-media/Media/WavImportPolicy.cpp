#include <Media/PathHints.hpp>
#include <Media/WavImportPolicy.hpp>
#include <Media/WavMetadata.hpp>

#include <cmath>

#include <algorithm>
#include <climits>
#include <cstring>

namespace Media
{
namespace
{
double gridFrames(double beats, double bpm, uint32_t rate) noexcept
{
  return 60. * beats * rate / bpm;
}

bool isWholeFileForward(const drwav_smpl_loop& l, uint64_t frames) noexcept
{
  return l.type == drwav_smpl_loop_type_forward && !l.firstSampleOffset
         && uint64_t(l.lastSampleOffset) + 1 == frames;
}

// Some writers use -1 for absent points; FL Studio also emits mode
// 1024 over the whole file. Neither describes a playable sampler region.
bool placeholderLoop(const drwav_smpl_loop& l, uint64_t end, uint64_t frames) noexcept
{
  switch(l.type)
  {
    case drwav_smpl_loop_type_forward:
      return l.lastSampleOffset == UINT32_MAX
             && (!l.firstSampleOffset || l.firstSampleOffset == UINT32_MAX);
    case 255:
      return !l.firstSampleOffset && l.lastSampleOffset == UINT32_MAX;
    case 1024:
      return !l.firstSampleOffset && end == frames;
    default:
      return false;
  }
}

struct WavImport
{
  static constexpr uint32_t flStudioCue = 0x20000;

  WavMetadata& meta;
  const QString& path;
  const uint64_t frames{};
  const uint32_t rate{};
  const WavWriter writer{};
  const bool hasBeatMap{};
  const bool hasAppleWaveform{};

  void resolve()
  {
    applyAcid();
    if(hasDefaultGrid())
    {
      if(writer == WavWriter::Edison)
        applyEdisonGrid();
      else if(writer == WavWriter::FLStudio20)
        applyFLStudio20Render();
    }
    applySampler();
    applyBeatMap();
    applyIxml();
    applyCollection();
    const auto phraseTempo = applyApplePhrase();

    // ACID bit 2 is a stretch flag, not a stored-tempo priority flag.
    meta.chooseTempo(meta.renderTailStart.value_or(frames), rate);

    if(phraseTempo)
    {
      meta.tempo = phraseTempo;
      meta.tempoSource = AudioLoopMetadata::TempoSource::Filename;
    }
    else if(isShortHit())
    {
      meta.loop = false;
      useStoredTempo();
    }
    if(hasRoundedBeats() && (writtenByLooper() || writtenByRecorder()))
      useStoredTempo();
  }

  bool validLength() const noexcept
  {
    return rate && rate <= INT_MAX && frames && frames <= INT64_MAX;
  }

  bool hasSamplerLoops() const noexcept
  {
    return meta.sampler && meta.sampler->sampleLoopCount;
  }

  bool inFourFour() const noexcept
  {
    return meta.numerator == 4 && meta.denominator == 4;
  }

  void setGrid(uint32_t beats)
  {
    meta.beats = beats;
    meta.loop = true;
  }

  void setRange(uint64_t first, uint64_t end)
  {
    meta.range = Process::MediaRange{
        .start = double(first) / rate, .duration = double(end - first) / rate};
  }

  void useStoredTempo()
  {
    meta.tempo = meta.storedTempo;
    meta.tempoSource = AudioLoopMetadata::TempoSource::Stored;
  }

  uint32_t beatsAt(double bpm) const noexcept
  {
    const double beats = bpm * frames / (60. * rate);
    const double nearest = std::round(beats);
    if(nearest < 2. || nearest > UINT32_MAX || std::abs(nearest - beats) > 0.01)
      return 0;
    return uint32_t(nearest);
  }

  uint32_t namedGrid() const
  {
    if(!validLength())
      return 0;
    const auto bpm = estimateTempo(path, int64_t(frames), int(rate));
    return bpm ? beatsAt(*bpm) : 0;
  }

  uint32_t editorGrid(uint32_t editorBeats) const
  {
    if(!validLength())
      return 0;

    const auto bpm = estimateTempo(path);
    if(!bpm)
      return 0;

    const auto beats = beatsAt(*bpm);
    if(!beats || beats % 4 || bpm != localLoopTempo(path))
      return 0;
    if(inLoopsFolder(path))
      return beats;

    // Outside loop collections require a keyed phrase, a grid accurate
    // to two source frames and the editor's rounded 120 BPM project count.
    const bool accurate = std::abs(gridFrames(beats, *bpm, rate) - frames) <= 2.;
    const bool projectCount = std::round(2. * frames / rate) == editorBeats;
    if(beats < 16 || !accurate || !projectCount || !keyedPhrase(path))
      return 0;
    return beats;
  }

  void applyAcid()
  {
    const auto* acid = meta.acid;
    if(!acid)
      return;

    meta.loop = !(acid->flags & drwav_acid_flag_one_shot);
    meta.beats = acid->numBeats;
    meta.numerator = acid->meterNumerator;
    meta.denominator = acid->meterDenominator;
    if(AudioLoopMetadata::validTempo(acid->tempo))
      meta.storedTempo = acid->tempo;
  }

  // Some Apple waveform exports stamp every stem as a four-beat hit.
  // Require two matching labels and a full phrase at the stored pulse.
  // AFAn alone is a waveform preview, not evidence of loop intent.
  std::optional<double> applyApplePhrase()
  {
    const auto* acid = meta.acid;
    if(!hasAppleWaveform || !acid || acid->flags != drwav_acid_flag_one_shot
       || acid->midiUnityNote != 48 || acid->reserved1 != 0x8000
       || acid->reserved2 != 0.f || meta.beats != 4 || !meta.storedTempo
       || !validLength() || hasSamplerLoops() || meta.cueTempo || meta.ixmlTempo
       || hasBeatMap)
      return {};

    const auto bpm = matchingPhraseTempo(path);
    if(!bpm)
      return {};
    const double stored = *meta.storedTempo;
    auto beats = beatsAt(stored);
    if(inFourFour())
    {
      if(stored == 2. * *bpm && beats % 2 == 0)
        beats /= 2;
      else if(stored != *bpm)
        return {};
    }
    else
    {
      // These exports write 3/4 with reversed meter fields. The named
      // pulse is two thirds of the stored pulse, rounded to whole BPM.
      if(meta.numerator != 4 || meta.denominator != 3 || beats % 3
         || std::round(stored * 2. / 3.) != *bpm)
        return {};
      beats = beats / 3 * 2;
      // Do not let rounding accumulate beyond a sixteenth of a beat.
      if(std::abs(*bpm * frames / (60. * rate) - beats) > 1. / 16.)
        return {};
    }
    if(beats < 8 || beats % 4)
      return {};
    setGrid(beats);
    return bpm;
  }

  bool hasDefaultGrid() const noexcept
  {
    const auto* acid = meta.acid;
    if(!acid || meta.ixmlTempo || meta.cueTempo || hasBeatMap)
      return false;
    return acid->midiUnityNote == 60 && acid->reserved1 == 0x80 && acid->reserved2 == 0.f
           && acid->tempo == 0.f && inFourFour();
  }

  // Edison writes one-shot ACID defaults with a beat count at the editor's
  // project tempo. Keep the source tag intact; derive the clip grid separately.
  void applyEdisonGrid()
  {
    const auto flags = meta.acid->flags & ~uint32_t(drwav_acid_flag_stretch);
    if(flags != drwav_acid_flag_one_shot || hasSamplerLoops())
      return;
    if(const auto grid = editorGrid(meta.beats))
      setGrid(grid);
  }

  // FL Studio 20 may tag a rendered phrase as a hit. For a full forward
  // region, accept two corroborated interpretations only on long phrases.
  // With no region, require a long render in a loop folder and exact agreement.
  void applyFLStudio20Render()
  {
    const auto beats = meta.beats;
    if(meta.acid->flags != drwav_acid_flag_one_shot || beats < 8 || beats % 4
       || !validLength())
      return;

    const auto bpm = estimateTempo(path);
    if(!bpm || bpm != localLoopTempo(path))
      return;

    const bool exact = std::abs(gridFrames(beats, *bpm, rate) - frames) <= 1.;
    if(!hasSamplerLoops())
    {
      meta.loop = exact && beats >= 32 && inLoopsFolder(path);
      return;
    }

    if(meta.sampler->sampleLoopCount != 1)
      return;

    const auto& l = meta.sampler->pLoops[0];
    if(isWholeFileForward(l, frames) && l.cuePointId == flStudioCue && !l.playCount
       && !l.sampleFraction)
      meta.loop = exact || filenameOctave(path, frames, rate, beats, 16);
  }

  void applySampler()
  {
    if(meta.loop == false || !hasSamplerLoops())
      return;

    const auto& l = meta.sampler->pLoops[0];
    // Unknown vendor modes can leave an explicit whole-file ACID loop intact.
    // Never simulate a known alternating, reverse, finite or multi-region loop.
    const bool simple
        = meta.sampler->sampleLoopCount == 1 && !l.playCount && !l.sampleFraction;
    const bool vendorMode = l.type > drwav_smpl_loop_type_backward;
    meta.loop = simple && vendorMode && meta.loop == true;
    if(!simple)
      return;

    // Normalize the exclusive-at-EOF convention without rounding any other
    // out-of-range value down or changing the source record.
    const uint64_t end
        = l.lastSampleOffset == frames ? frames : uint64_t(l.lastSampleOffset) + 1;
    if(l.type == drwav_smpl_loop_type_forward && l.firstSampleOffset < end
       && end <= frames && rate)
    {
      meta.region = &l;
      meta.loop = true;
      setRange(l.firstSampleOffset, end);
      return;
    }

    if(meta.acid || meta.ixmlTempo || meta.cueTempo || hasBeatMap)
      return;
    if(placeholderLoop(l, end, frames))
      applyPlaceholder();
    else if(writer == WavWriter::FLStudio10)
      applyFLStudio10Tail(l, end);
  }

  void applyPlaceholder()
  {
    if(const auto grid = namedGrid())
      setGrid(grid);
    else if(namedLoopCollection(path, frames, rate))
      meta.loop = true;
  }

  // FL Studio 10 can leave an effects tail after the rendered bars.
  // Mode 1024 alone does not establish a forward sampler program.
  void applyFLStudio10Tail(const drwav_smpl_loop& l, uint64_t end)
  {
    if(l.type != 1024 || l.cuePointId != flStudioCue || l.firstSampleOffset
       || end >= frames || !rate)
      return;

    const auto bpm = localLoopTempo(path);
    if(!bpm)
      return;

    const double bars = std::round(*bpm * end / (240. * rate));
    if(bars < 1. || bars > UINT32_MAX / 4
       || std::abs(gridFrames(4. * bars, *bpm, rate) - end) > 1.)
      return;

    setGrid(uint32_t(bars) * 4);
    setRange(0, end);
    meta.renderTailStart = end;
  }

  // A beat map can describe a pickup, a vocal fragment or changing tempo. Only
  // two anchors spanning the whole source justify a single constant loop tempo.
  uint32_t wholeMapBeats() const
  {
    const auto& map = meta.bitwigBeatMap;
    if(map.size() != 2 || !frames || !rate)
      return 0;
    if(map.front().beat != 0. || map.front().seconds != 0.)
      return 0;

    const auto [beat, seconds] = map.back();
    const double nearest = std::round(beat);
    if(nearest < 4. || nearest > UINT32_MAX || std::abs(nearest - beat) > 0.001)
      return 0;

    const bool spansSource = seconds <= (double(frames) + 1.) / rate
                             && std::abs(seconds * rate - frames) <= 1.;
    if(!spansSource || !AudioLoopMetadata::validTempo(60. * nearest * rate / frames))
      return 0;
    return uint32_t(nearest);
  }

  void applyBeatMap()
  {
    if(meta.acid || meta.ixmlTempo || meta.cueTempo || meta.loop.has_value())
      return;
    if(const auto grid = wholeMapBeats())
      setGrid(grid);
  }

  // A Cubase tempo definition can describe the project, even for an effect.
  // Require a grid that fits the PCM AND separate evidence of musical use.
  // Never reinterpret an explicit one-shot or an unsupported sampler program.
  void applyIxml()
  {
    if(meta.acid || meta.loop == false || !meta.ixmlTempo)
      return;

    if(meta.ixmlBeats && rate && frames)
    {
      const auto beats = *meta.ixmlBeats;
      const double expected = gridFrames(beats, *meta.ixmlTempo, rate);
      if(std::abs(expected - frames) <= std::max(2., expected * 0.001))
      {
        if(musicalIxml())
          setGrid(beats);
      }
      else if(countsFinalBoundary(beats))
      {
        setGrid(beats - 1);
      }
    }
    meta.tempoSync = meta.beats != 0;
  }

  bool musicalIxml() const
  {
    if(meta.loop == true || meta.ixmlTempoSync == true)
      return true;

    const double tempo = *meta.ixmlTempo;
    if(const auto named = estimateTempo(path))
      return std::abs(*named - tempo) <= std::max(0.1, tempo * 0.001);
    return inLoopsFolder(path, tempo);
  }

  // Some exports count the boundary after the last complete bar. Only
  // remove that beat if the shorter grid fits to one frame and a local
  // loop folder independently names this tempo. Preserve the source count.
  bool countsFinalBoundary(uint32_t beats) const
  {
    if(meta.loop.has_value() || !inFourFour() || meta.ixmlUpbeat != 0.)
      return false;
    if(beats <= 4 || beats % 4 != 1)
      return false;
    return std::abs(gridFrames(beats - 1, *meta.ixmlTempo, rate) - frames) <= 1.
           && inLoopsFolder(path, *meta.ixmlTempo);
  }

  void applyCollection()
  {
    if(meta.loop.has_value() || meta.ixmlTempo || hasBeatMap
       || !namedLoopCollection(path, frames, rate))
      return;

    meta.loop = true;
    if(!meta.cueTempo)
      return;

    // Collection labels can justify repetition, not an off-grid cue tempo.
    const double beats = *meta.cueTempo * frames / (60. * rate);
    if(beats < 1. || std::abs(beats - std::round(beats)) > 0.01)
      meta.tempoSync = false;
  }

  // A default four-beat tag on a short drum hit can imply >600 BPM,
  // even though the entire PCM fits inside one beat at its stored tempo.
  // Retain both measurements, but don't stretch the hit into a bar.
  bool isShortHit() const
  {
    if(!meta.acid || meta.acid->flags || meta.beats != 4 || !inFourFour())
      return false;
    if(meta.region || meta.loop != true || !meta.storedTempo || !frames)
      return false;

    const bool implausible = 240. * rate > 600. * frames;
    const bool insideBeat = *meta.storedTempo * frames < 60. * rate;
    return implausible && insideBeat && !estimateTempo(path);
  }

  // Older score writers rounded fractional quarters. Restrict compatibility
  // to their two layouts, not arbitrary conflicting ACID tags from loop packs.
  bool hasRoundedBeats() const
  {
    const auto* acid = meta.acid;
    if(!acid || acid->flags != drwav_acid_flag_stretch || acid->midiUnityNote != 60)
      return false;
    if(!meta.storedTempo || !meta.countedTempo
       || meta.tempoSource != AudioLoopMetadata::TempoSource::Beats)
      return false;

    const double stored = *meta.storedTempo;
    return std::round(stored * frames / (60. * rate)) == meta.beats
           && std::abs(gridFrames(meta.beats, stored, rate) - frames) > .5;
  }

  bool writtenByLooper() const
  {
    return meta.acid->reserved1 == 0x80
           && meta.format.formatTag == DR_WAVE_FORMAT_IEEE_FLOAT
           && meta.format.bitsPerSample == 32 && meta.chunks.size() == 2 && meta.region
           && isWholeFileForward(*meta.region, frames)
           && meta.sampler->midiUnityNote == 60;
  }

  // RIFF, 28-byte RF64 reservation, fmt (16 or 40), ACID, data.
  bool writtenByRecorder() const
  {
    if(meta.acid->reserved1 != 0x8000 || meta.chunks.size() != 2)
      return false;
    if(meta.dataOffset != 112 && meta.dataOffset != 136)
      return false;

    const auto& junk = meta.chunks[0];
    return junk.type == drwav_metadata_type_unknown
           && junk.data.unknown.dataSizeInBytes == 28
           && !std::memcmp(junk.data.unknown.id, "JUNK", 4);
  }
};
}

void resolveWavImport(WavMetadata& meta, const WavSource& source, const QString& path)
{
  WavImport{
      .meta = meta,
      .path = path,
      .frames = source.frames,
      .rate = source.rate,
      .writer = source.writer,
      .hasBeatMap = source.hasBeatMap,
      .hasAppleWaveform = source.hasAppleWaveform}
      .resolve();
}
}
