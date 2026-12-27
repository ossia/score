#pragma once
#include <Process/StepGrid/StepGrid.hpp>

#include <functional>
#include <random>

class QMenu;

namespace Process
{
//! The step parameters that the editors of the sequencers draw as bars.
enum class StepField : uint8_t
{
  Velocity,
  VelocityRandom,
  Chance,
  Offset,
  OffsetRandom,
  Gate,
  Ratchet,
  Pace,
  //! For the steps that are notes.
  Pitch,
  PitchRandom,
  GateRandom
};

struct FieldRange
{
  float min, max;
  //! Bars start from this value: 0 for most, the middle for offsets and pitch.
  float origin;
};
SCORE_LIB_PROCESS_EXPORT FieldRange fieldRange(StepField f) noexcept;
//! What the steps play: what a note calls its velocity is, for an effect, how
//! much of it there is.
enum class StepsOf : int8_t
{
  Notes,
  Effects
};
SCORE_LIB_PROCESS_EXPORT QString fieldName(StepField f, StepsOf of = StepsOf::Notes);
SCORE_LIB_PROCESS_EXPORT float stepField(const StepTrig& p, StepField f) noexcept;
SCORE_LIB_PROCESS_EXPORT void setStepField(StepTrig& p, StepField f, float v) noexcept;
//! The value as the editor writes it next to its bar.
SCORE_LIB_PROCESS_EXPORT QString fieldText(StepField f, float v);
//! A random value in a musical range: humanized velocities and timings, mostly
//! single hits with a few ratchets.
SCORE_LIB_PROCESS_EXPORT float randomFieldValue(StepField f, std::mt19937& rng) noexcept;
//! A random value anywhere in a parameter's range: what an Alt-drag in the
//! parameter bars heads for when dragged all the way.
SCORE_LIB_PROCESS_EXPORT float anyFieldValue(StepField f, std::mt19937& rng) noexcept;

//! Every condition a step can have, the one of `t` checked.
SCORE_LIB_PROCESS_EXPORT void addConditions(
    QMenu& menu, const StepTrig& t,
    std::function<void(StepCondition c, int cycleA, int cycleB)> set);
}
