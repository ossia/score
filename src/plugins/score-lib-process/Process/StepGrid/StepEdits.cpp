#include "StepEdits.hpp"

#include <Process/StepGrid/StepFields.hpp>

#include <QObject>

#include <bit>

namespace Process
{
static_assert(int(StepField::Pitch) == 8 && int(StepField::PitchRandom) == 9);

void StepEdits::compare(const StepTrig& a, const StepTrig& b) noexcept
{
  if(a == b)
    return;
  using enum StepField;
  for(auto f : {Velocity, VelocityRandom, Chance, Offset, OffsetRandom, Gate, GateRandom,
                Ratchet, Pace})
    fields |= uint32_t(stepField(a, f) != stepField(b, f)) << int(f);
  set(Condition, a.condition != b.condition || a.cycleA != b.cycleA || a.cycleB != b.cycleB);
}

QString StepEdits::text(StepsOf of) const
{
  // Drawing a block over others also gives it their settings
  const auto steps = what & (Drawn | Erased | Tied);
  const auto lane_or_pattern = what & ~(Drawn | Erased | Tied | Condition);
  if(lane_or_pattern)
  {
    switch(What(lane_or_pattern & -lane_or_pattern))
    {
      case PatternName:
        return QObject::tr("Rename a pattern");
      case PatternLength:
        return QObject::tr("Change the length of a pattern");
      case PatternRate:
        return QObject::tr("Change the step length of a pattern");
      case LaneAdded:
        return QObject::tr("Add a lane");
      case LaneRemoved:
        return QObject::tr("Remove a lane");
      case LaneMoved:
        return QObject::tr("Move a lane");
      case LaneNote:
        return QObject::tr("Change the note of a lane");
      case LaneMute:
        return QObject::tr("Mute a lane");
      case LaneSolo:
        return QObject::tr("Solo a lane");
      case LaneLength:
        return QObject::tr("Change the length of a lane");
      case LaneRate:
        return QObject::tr("Change the step length of a lane");
      case LaneVelocity:
        return QObject::tr("Change the velocity of a lane");
      case LaneRandom:
        return QObject::tr("Change the random of a lane");
      default:
        break;
    }
  }
  if(steps == Drawn)
    return QObject::tr("Draw steps");
  if(steps == Erased)
    return QObject::tr("Erase steps");
  if(steps)
    return QObject::tr("Change steps");
  if((what & Condition) && !fields)
    return QObject::tr("Change when steps play");
  if(!(what & Condition) && std::popcount(fields) == 1)
    return QObject::tr("Change steps: %1")
        .arg(fieldName(StepField(std::countr_zero(fields)), of));
  return QObject::tr("Change the settings of steps");
}

QString StepEdits::patternAdded()
{
  return QObject::tr("Add a pattern");
}
QString StepEdits::patternDuplicated()
{
  return QObject::tr("Duplicate a pattern");
}
QString StepEdits::patternRemoved()
{
  return QObject::tr("Remove a pattern");
}
QString StepEdits::patternsReplaced()
{
  return QObject::tr("Change the patterns");
}
}
