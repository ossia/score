#pragma once
#include <Process/StepGrid/StepFields.hpp>

#include <Patternist/PatternModel.hpp>

#include <score_plugin_midi_export.h>

#include <algorithm>
#include <optional>
#include <random>
#include <span>

class QMimeData;
namespace Patternist
{
//! Operations on one pattern, shared by the layer and the editor. They work on
//! a copy that the caller then commits with UpdatePattern.

//! The state a click on a step gives it: a note on a rest, a rest otherwise.
SCORE_PLUGIN_MIDI_TEST_EXPORT Note toggledNote(Note current) noexcept;

SCORE_PLUGIN_MIDI_TEST_EXPORT bool setStep(Pattern& p, int lane, int step, Note n) noexcept;

SCORE_PLUGIN_MIDI_TEST_EXPORT void clear(Pattern& p) noexcept;

//! Moves the first `length` steps of every lane by `steps`, wrapping around;
//! positive moves them later.
SCORE_PLUGIN_MIDI_TEST_EXPORT void rotate(Pattern& p, int steps) noexcept;

//! Fills lane `lane`, or every lane when it is -1, with notes at random, more
//! of them on the beats.
SCORE_PLUGIN_MIDI_TEST_EXPORT void
randomize(Pattern& p, std::mt19937& rng, int lane = -1) noexcept;

using Combine = Process::StepCombine;

//! Writes `hits` notes spread as evenly as possible over the steps the lane
//! plays, turned `rotation` steps later.
SCORE_PLUGIN_MIDI_TEST_EXPORT void euclidean(
    const Pattern& p, Lane& l, int hits, int rotation, Combine c = Combine::Replace) noexcept;

//! Moves the note of every lane by `semitones`, within the MIDI range; the
//! accent and slide lanes stay. False when nothing could move.
SCORE_PLUGIN_MIDI_TEST_EXPORT bool transpose(Pattern& p, int semitones) noexcept;

//! An empty lane under lane `after`, or under the last note lane when `after`
//! is not a lane. It gets the nearest note under its neighbour's that no lane
//! plays. Its index, or -1 when the pattern is full.
SCORE_PLUGIN_MIDI_TEST_EXPORT int addLane(Pattern& p, int after = -1);
//! Moves a lane `delta` lanes down, up when negative, as far as the list goes.
//! Its new index, or -1 when it stays where it is.
SCORE_PLUGIN_MIDI_TEST_EXPORT int moveLane(Pattern& p, int lane, int delta) noexcept;
//! The accent or slide lane, at the bottom: false when the pattern has it.
SCORE_PLUGIN_MIDI_TEST_EXPORT bool addControlLane(Pattern& p, uint8_t note) noexcept;
SCORE_PLUGIN_MIDI_TEST_EXPORT bool hasLane(const Pattern& p, uint8_t note) noexcept;
//! A lane under it with the same steps, and a note of its own. Its index, or -1:
//! there is one accent and one slide lane at most.
SCORE_PLUGIN_MIDI_TEST_EXPORT int duplicateLane(Pattern& p, int lane);
SCORE_PLUGIN_MIDI_TEST_EXPORT void removeLane(Pattern& p, int lane);
//! In increasing order. A pattern has one lane at least: when these are all of
//! them, they are only cleared.
SCORE_PLUGIN_MIDI_TEST_EXPORT void removeLanes(Pattern& p, const std::vector<int>& lanes);
SCORE_PLUGIN_MIDI_TEST_EXPORT void setLength(Pattern& p, int length);

SCORE_PLUGIN_MIDI_TEST_EXPORT
QMimeData* patternToMime(const Pattern& p);
SCORE_PLUGIN_MIDI_TEST_EXPORT
std::optional<Pattern> patternFromMime(const QMimeData& mime);

//! Steps picked in consecutive lanes from `lane0` on, each lane's in the order
//! they play.
struct StepSelection
{
  int lane0{-1};
  std::vector<std::vector<int>> steps;

  bool valid() const noexcept { return lane0 >= 0 && !steps.empty(); }
  bool contains(int lane, int step) const noexcept
  {
    if(lane < lane0 || lane >= lane0 + int(steps.size()))
      return false;
    const auto& s = steps[lane - lane0];
    return std::find(s.begin(), s.end(), step) != s.end();
  }
  bool operator==(const StepSelection&) const noexcept = default;
};

//! The selected steps, notes and parameters, as a pattern with a lane for each
//! selected one, as long as its selection; their notes are left at 0.
SCORE_PLUGIN_MIDI_TEST_EXPORT Pattern copySteps(const Pattern& p, const StepSelection& s);
//! Writes copied steps on consecutive lanes from `lane`, each from its step in
//! `starts` and looping over the lane, a loop at most; lanes past the last are
//! dropped.
SCORE_PLUGIN_MIDI_TEST_EXPORT void
pasteSteps(Pattern& p, const Pattern& steps, int lane, const std::vector<int>& starts);
SCORE_PLUGIN_MIDI_TEST_EXPORT void clearSteps(Pattern& p, const StepSelection& s) noexcept;
SCORE_PLUGIN_MIDI_TEST_EXPORT QMimeData* stepsToMime(const Pattern& steps);
SCORE_PLUGIN_MIDI_TEST_EXPORT std::optional<Pattern> stepsFromMime(const QMimeData& mime);

//! Whole lanes, in the order given: what they play, without the note.
SCORE_PLUGIN_MIDI_TEST_EXPORT Pattern copyLanes(const Pattern& p, const std::vector<int>& lanes);
//! Writes copied lanes over `targets`, in order, as far as both go; each
//! target keeps its note, mute, solo and velocity. False when nothing changed.
SCORE_PLUGIN_MIDI_TEST_EXPORT bool
pasteLanes(Pattern& p, const Pattern& lanes, const std::vector<int>& targets);
//! Rests on every step of `lanes`, with the default parameters.
SCORE_PLUGIN_MIDI_TEST_EXPORT void clearLanes(Pattern& p, const std::vector<int>& lanes);
SCORE_PLUGIN_MIDI_EXPORT QMimeData* lanesToMime(const Pattern& lanes);
SCORE_PLUGIN_MIDI_EXPORT std::optional<Pattern> lanesFromMime(const QMimeData& mime);

using Process::anyFieldValue;
using Process::fieldName;
using Process::fieldRange;
using Process::FieldRange;
using Process::fieldText;
using Process::randomFieldValue;
using Process::StepField;
SCORE_PLUGIN_MIDI_TEST_EXPORT float stepField(const StepParams& p, StepField f) noexcept;
SCORE_PLUGIN_MIDI_TEST_EXPORT void setStepField(StepParams& p, StepField f, float v) noexcept;

//! Sets one parameter of the steps of `lane`, or of every lane when it is -1,
//! to random values in a musical range: humanized velocities and timings,
//! mostly single hits with a few ratchets. With @p steps, only those.
SCORE_PLUGIN_MIDI_TEST_EXPORT void
randomizeField(
    Pattern& p, std::mt19937& rng, StepField f, int lane = -1,
    std::span<const int> steps = {}) noexcept;
//! Puts one parameter back to its default.
SCORE_PLUGIN_MIDI_TEST_EXPORT void
resetField(Pattern& p, StepField f, int lane = -1, std::span<const int> steps = {}) noexcept;

//! What a lane header shows for a note.
SCORE_PLUGIN_MIDI_TEST_EXPORT QString laneLabel(int note, LaneLabels mode);
}
