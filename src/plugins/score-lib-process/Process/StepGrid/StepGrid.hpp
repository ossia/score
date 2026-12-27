#pragma once
#include <score/model/Identifier.hpp>

#include <ossia/dataflow/step_grid.hpp>
#include <ossia/detail/json_fwd.hpp>
#include <ossia/network/value/value.hpp>

#include <QString>

#include <score_lib_process_export.h>

#include <memory>
#include <random>
#include <vector>

/**
 * The part of a pattern that every step sequencer shares: when its steps play.
 * What a step does (a note, an effect let in...) belongs to each sequencer.
 */
namespace Process
{
class ControlInlet;
class Port;
struct SceneFollow;
//! What the ids of patterns are of, whichever sequencer has them
struct StepPattern;

using StepCondition = ossia::step_condition;

//! When and how a step plays, each time it comes. The defaults always play it,
//! as written.
struct StepTrig
{
  //! 0 - 1, scaled by the Velocity input.
  float velocity{1.f};
  //! 0 - 1: each time the step plays, its velocity moves by up to this much
  //! either way.
  float velocityRandom{0.f};
  //! -0.5 - 0.5 of a step: early or late.
  float offset{0.f};
  //! 0 - 0.5 of a step: each time the step plays, its timing moves by up to
  //! this much either way.
  float offsetRandom{0.f};
  //! 0 - 1 of a step; a tie, or 1, goes on until the next step.
  float gate{1.f};
  //! 0 - 1: each time the step plays, its gate moves by up to this much
  //! either way.
  float gateRandom{0.f};
  //! -1 - 1: positive starts the ratchet's hits wide apart and tightens them,
  //! negative the other way round.
  float pace{0.f};
  //! 0 - 1, scaled by the Density input.
  float chance{1.f};
  StepCondition condition{StepCondition::Always};
  uint8_t cycleA{1};
  uint8_t cycleB{2};
  //! Hits within the step, 1 - 8.
  uint8_t ratchet{1};

  bool operator==(const StepTrig&) const noexcept = default;
};

//! Which random spreads each hit of a ratchet draws for itself, rather than
//! the whole step sharing one.
enum RandomPerHit : uint8_t
{
  VelocityPerHit = 1,
  PitchPerHit = 2,
  TimingPerHit = 4,
  GatePerHit = 8
};

//! How generated steps combine with those already written.
enum class StepCombine : uint8_t
{
  Replace,
  //! Keeps the written steps and adds the generated ones.
  Add,
  //! Keeps the written steps that fall on a generated one.
  Mask
};

//! The grid of a pattern, which its lanes follow unless they have their own.
struct StepGridShape
{
  static const constexpr int maxLength = 128;
  static const constexpr int maxLanes = ossia::max_step_lanes;
  //! Steps per whole note, at most.
  static const constexpr int maxDivision = ossia::max_step_division;

  int length{16};
  int division{16};
  //! Stays the same when the pattern is edited or moved. 0: none yet
  Id<StepPattern> id{};

  bool operator==(const StepGridShape&) const noexcept = default;
};

enum class StepState : uint8_t
{
  Off,
  //! A block starts here.
  On,
  //! Goes on with the block of the step before.
  Tie
};

//! What a lane plays in one pattern.
struct StepLane
{
  //! The lane, which all the patterns of the process share.
  int32_t lane{};
  //! Steps before the lane loops; 0 follows the pattern.
  int length{};
  //! Steps per whole note; 0 follows the pattern.
  int division{};
  std::vector<StepState> steps;
  //! Same size as `steps`. The one a block starts on decides whether the block
  //! plays, and how loud; each has its own ratchet and gate.
  std::vector<StepTrig> trigs;
  //! RandomPerHit
  uint8_t randomPerHit{};

  bool operator==(const StepLane&) const noexcept = default;
};

//! A pattern whose steps are on or off.
struct SCORE_LIB_PROCESS_EXPORT StepGrid : StepGridShape
{
  std::vector<StepLane> lanes;
  //! Optional, for the editor and for what looks a pattern up by name.
  QString name;

  bool operator==(const StepGrid&) const noexcept = default;

  //! Null when the pattern says nothing of this lane: all its steps are off.
  const StepLane* find(int32_t lane) const noexcept;
  StepLane* find(int32_t lane) noexcept;
  //! Adds it, with every step off, if it is not there.
  StepLane& lane(int32_t lane);
};

//! Whatever has a pattern's length and division, or a lane's own.
template <typename Pattern, typename Lane>
int laneLength(const Pattern& p, const Lane& l) noexcept
{
  return l.length > 0 ? l.length : p.length;
}
template <typename Pattern, typename Lane>
int laneDivision(const Pattern& p, const Lane& l) noexcept
{
  return l.division > 0 ? l.division : p.division;
}

//! Into the range the editors and the engine rely on: documents and pastes can
//! carry anything, NaN included.
SCORE_LIB_PROCESS_EXPORT void normalize(StepTrig& s) noexcept;
SCORE_LIB_PROCESS_EXPORT void normalize(StepGridShape& s) noexcept;
//! Every lane gets at least `length` steps. Steps past it are kept, so that
//! shortening a pattern then lengthening it again gives the same steps back.
SCORE_LIB_PROCESS_EXPORT void normalize(StepGrid& p) noexcept;

//! The steps a lane plays, its own or the pattern's.
SCORE_LIB_PROCESS_EXPORT
StepState stepState(const StepGrid& p, const StepLane& l, int step) noexcept;

//! What the step that starts a block decides for all of it: whether it plays, and
//! how loud. The rest belongs to each step.
SCORE_LIB_PROCESS_EXPORT
void copyBlockSettings(StepTrig& to, const StepTrig& from) noexcept;

/**
 * Edits of the blocks of a lane, a block being a step that is On and the Ties
 * after it, up to the end of the loop. Each leaves the other blocks whole or
 * shortened, never merged. False when nothing changed.
 */
//! The first step of the block `step` is in, or -1.
SCORE_LIB_PROCESS_EXPORT
int blockStart(const StepGrid& p, const StepLane& l, int step) noexcept;
//! How many steps the block that starts at `start` lasts, 0 when none does.
SCORE_LIB_PROCESS_EXPORT
int blockLength(const StepGrid& p, const StepLane& l, int start) noexcept;
//! A block over [from; to], in either order, in place of what was there.
SCORE_LIB_PROCESS_EXPORT
bool drawBlock(const StepGrid& p, StepLane& l, int from, int to) noexcept;
SCORE_LIB_PROCESS_EXPORT
bool eraseSteps(const StepGrid& p, StepLane& l, int from, int to) noexcept;
//! One step, as it is drawn: a tie goes on with the step before when that one is
//! lit, else a block starts there. Its settings stay, for when it is lit again.
SCORE_LIB_PROCESS_EXPORT
bool setStep(const StepGrid& p, StepLane& l, int step, StepState s) noexcept;
//! A new block starts at `step`, in the middle of the one it is in.
SCORE_LIB_PROCESS_EXPORT
bool splitBlock(const StepGrid& p, StepLane& l, int step) noexcept;
//! The block that starts right where another ends becomes the end of it.
SCORE_LIB_PROCESS_EXPORT
bool joinBlock(const StepGrid& p, StepLane& l, int start) noexcept;
//! `pulses` blocks of a step spread as evenly as possible.
SCORE_LIB_PROCESS_EXPORT
bool euclideanSteps(
    const StepGrid& p, StepLane& l, int pulses, int rotation,
    StepCombine c = StepCombine::Replace) noexcept;
//! Moves the steps a lane plays by `by`, wrapping around; positive moves them
//! later.
SCORE_LIB_PROCESS_EXPORT
bool rotateSteps(const StepGrid& p, StepLane& l, int by) noexcept;
//! Blocks at random, more of them on the beats.
SCORE_LIB_PROCESS_EXPORT
void randomSteps(const StepGrid& p, StepLane& l, std::mt19937& rng) noexcept;

//! Consecutive steps of a lane, up to a whole loop from `from` on.
SCORE_LIB_PROCESS_EXPORT
StepLane copySteps(const StepGrid& p, const StepLane& l, int from, int count);
//! Writes them from `from` on, looping over the lane, a loop at most. A block
//! cut by an end of what is written stays whole or stands alone.
SCORE_LIB_PROCESS_EXPORT
bool pasteSteps(const StepGrid& p, StepLane& l, const StepLane& steps, int from) noexcept;

//! A pattern, for what refers to it from outside
struct PatternRef
{
  Id<StepPattern> id;
  QString name;
};

template <typename Pattern>
std::vector<PatternRef> patternRefs(const std::vector<Pattern>& patterns)
{
  std::vector<PatternRef> res;
  res.reserve(patterns.size());
  for(const auto& p : patterns)
    res.push_back({p.id, p.name});
  return res;
}

/**
 * The ids of patterns after an edit: those of `edited` that `before` has, once
 * each. What replaces one keeps its id, what is new gets one that neither
 * `before` nor the scenes of `follow` know.
 */
SCORE_LIB_PROCESS_EXPORT std::vector<Id<StepPattern>> editedPatternIds(
    const std::vector<PatternRef>& edited, const std::vector<PatternRef>& before,
    const SceneFollow* follow);
//! The ids of patterns that are loaded: what is saved, without duplicates.
SCORE_LIB_PROCESS_EXPORT std::vector<Id<StepPattern>> loadedPatternIds(
    const std::vector<PatternRef>& loaded, const SceneFollow* follow);
//! The ids of the patterns of a preset. Those that it has if the scenes of
//! `follow` know some of them, else the ones of `before` in order.
SCORE_LIB_PROCESS_EXPORT std::vector<Id<StepPattern>> presetPatternIds(
    const std::vector<PatternRef>& preset, const std::vector<PatternRef>& before,
    const SceneFollow* follow);

template <typename Pattern>
void setPatternIds(std::vector<Pattern>& patterns, const std::vector<Id<StepPattern>>& ids)
{
  for(std::size_t i = 0; i < ids.size(); i++)
    patterns[i].id = ids[i];
}

//! The inputs every step sequencer has, by the same names.
struct SCORE_LIB_PROCESS_EXPORT StepGridInlets
{
  static constexpr int maxPatterns = 128;
  //! The index of the pattern.
  static std::unique_ptr<ControlInlet> makePattern(const Id<Port>& id, QObject* parent);
  //! Where the pattern changes: an ossia::token_request rate.
  static std::unique_ptr<ControlInlet>
  makeQuantization(const Id<Port>& id, QObject* parent);
  static std::unique_ptr<ControlInlet> makeFill(const Id<Port>& id, QObject* parent);
  static std::unique_ptr<ControlInlet> makeDensity(const Id<Port>& id, QObject* parent);
  //! Same, set by the scenes when there are some around: for new sequencers
  static std::unique_ptr<ControlInlet>
  makeFollowingPattern(const Id<Port>& id, QObject* parent);
  static std::unique_ptr<ControlInlet> makeVelocity(const Id<Port>& id, QObject* parent);
  static std::unique_ptr<ControlInlet> makeSwing(const Id<Port>& id, QObject* parent);
  //! Multiplies the ratchet of every step.
  static std::unique_ptr<ControlInlet> makeRatchet(const Id<Port>& id, QObject* parent);
  //! Added to the pace of every step.
  static std::unique_ptr<ControlInlet> makePace(const Id<Port>& id, QObject* parent);
  //! When set, the interval the steps that ratchet repeat at.
  static std::unique_ptr<ControlInlet>
  makeRepeatTime(const Id<Port>& id, QObject* parent);


  //! What the Pattern input chooses
  static std::vector<std::pair<QString, ossia::value>>
  patternNames(const std::vector<PatternRef>& patterns);
};
}

class JSONReader;
namespace Process
{
//! The members that differ from the defaults, in an object being written.
SCORE_LIB_PROCESS_EXPORT void writeStep(JSONReader& s, const StepTrig& t);
//! Those that are there, within their range.
SCORE_LIB_PROCESS_EXPORT void readStep(const rapidjson::Value& obj, StepTrig& t) noexcept;
}
