#include "StepFields.hpp"

#include <QMenu>
#include <QObject>

#include <algorithm>
#include <cmath>

namespace Process
{
FieldRange fieldRange(StepField f) noexcept
{
  switch(f)
  {
    case StepField::Velocity:
    case StepField::VelocityRandom:
    case StepField::Chance:
    case StepField::Gate:
    case StepField::GateRandom:
      return {0.f, 1.f, 0.f};
    case StepField::Offset:
      return {-0.5f, 0.5f, 0.f};
    case StepField::OffsetRandom:
      return {0.f, 0.5f, 0.f};
    case StepField::Pace:
      return {-1.f, 1.f, 0.f};
    case StepField::Ratchet:
      return {1.f, 8.f, 1.f};
    case StepField::Pitch:
      return {-24.f, 24.f, 0.f};
    case StepField::PitchRandom:
      return {0.f, 24.f, 0.f};
  }
  return {0.f, 1.f, 0.f};
}

QString fieldName(StepField f, StepsOf of)
{
  const bool effects = of == StepsOf::Effects;
  switch(f)
  {
    case StepField::Velocity:
      return effects ? QObject::tr("Intensity") : QObject::tr("Velocity");
    case StepField::VelocityRandom:
      return effects ? QObject::tr("Intensity random") : QObject::tr("Velocity random");
    case StepField::Chance:
      return QObject::tr("Chance");
    case StepField::Offset:
      return QObject::tr("Timing");
    case StepField::OffsetRandom:
      return QObject::tr("Timing random");
    case StepField::Gate:
      return QObject::tr("Gate");
    case StepField::GateRandom:
      return QObject::tr("Gate random");
    case StepField::Ratchet:
      return QObject::tr("Ratchet");
    case StepField::Pace:
      return QObject::tr("Pace");
    case StepField::Pitch:
      return QObject::tr("Pitch");
    case StepField::PitchRandom:
      return QObject::tr("Pitch random");
  }
  return {};
}

float stepField(const StepTrig& p, StepField f) noexcept
{
  switch(f)
  {
    case StepField::Velocity:
      return p.velocity;
    case StepField::VelocityRandom:
      return p.velocityRandom;
    case StepField::Chance:
      return p.chance;
    case StepField::Offset:
      return p.offset;
    case StepField::OffsetRandom:
      return p.offsetRandom;
    case StepField::Gate:
      return p.gate;
    case StepField::GateRandom:
      return p.gateRandom;
    case StepField::Ratchet:
      return p.ratchet;
    case StepField::Pace:
      return p.pace;
    case StepField::Pitch:
    case StepField::PitchRandom:
      break;
  }
  return 0.f;
}

void setStepField(StepTrig& p, StepField f, float v) noexcept
{
  const auto r = fieldRange(f);
  v = std::clamp(v, r.min, r.max);
  switch(f)
  {
    case StepField::Velocity:
      p.velocity = v;
      break;
    case StepField::VelocityRandom:
      p.velocityRandom = v;
      break;
    case StepField::Chance:
      p.chance = v;
      break;
    case StepField::Offset:
      p.offset = v;
      break;
    case StepField::OffsetRandom:
      p.offsetRandom = v;
      break;
    case StepField::Gate:
      p.gate = v;
      break;
    case StepField::GateRandom:
      p.gateRandom = v;
      break;
    case StepField::Ratchet:
      p.ratchet = uint8_t(std::lround(v));
      break;
    case StepField::Pace:
      p.pace = v;
      break;
    case StepField::Pitch:
    case StepField::PitchRandom:
      break;
  }
}

QString fieldText(StepField f, float v)
{
  switch(f)
  {
    case StepField::Velocity:
    case StepField::Chance:
    case StepField::Gate:
      return QStringLiteral("%1%").arg(int(std::lround(v * 100.f)));
    case StepField::Offset:
      return QStringLiteral("%1%2%")
          .arg(v > 0 ? "+" : "")
          .arg(int(std::lround(v * 100.f)));
    case StepField::Ratchet:
      return QStringLiteral("x%1").arg(int(std::lround(v)));
    case StepField::Pace:
      return QStringLiteral("%1%2%")
          .arg(v > 0 ? "+" : "")
          .arg(int(std::lround(v * 100.f)));
    case StepField::Pitch:
      return QStringLiteral("%1%2").arg(v > 0 ? "+" : "").arg(int(std::lround(v)));
    case StepField::VelocityRandom:
    case StepField::OffsetRandom:
    case StepField::GateRandom:
      return QStringLiteral("±%1%").arg(int(std::lround(v * 100.f)));
    case StepField::PitchRandom:
      return QStringLiteral("±%1").arg(int(std::lround(v)));
  }
  return {};
}

float randomFieldValue(StepField f, std::mt19937& rng) noexcept
{
  std::uniform_real_distribution<float> unit{0.f, 1.f};
  switch(f)
  {
    case StepField::Velocity:
      return 0.4f + 0.6f * unit(rng);
    case StepField::VelocityRandom:
      // A light humanization on most steps.
      return unit(rng) < 0.3f ? 0.f : 0.05f + 0.2f * unit(rng);
    case StepField::Chance:
      // Most steps always play.
      return unit(rng) < 0.5f ? 1.f : 0.25f + 0.75f * unit(rng);
    case StepField::Offset:
      return std::normal_distribution<float>{0.f, 0.06f}(rng);
    case StepField::OffsetRandom:
      // A slight looseness on some steps.
      return unit(rng) < 0.6f ? 0.f : 0.02f + 0.08f * unit(rng);
    case StepField::Gate:
      return 0.2f + 0.8f * unit(rng);
    case StepField::GateRandom:
      // Some steps a little looser.
      return unit(rng) < 0.6f ? 0.f : 0.05f + 0.25f * unit(rng);
    case StepField::Ratchet: {
      const float r = unit(rng);
      return r < 0.75f ? 1.f : r < 0.9f ? 2.f : r < 0.97f ? 3.f : 4.f;
    }
    case StepField::Pitch: {
      // Octaves and fifths, around the lane's note.
      static constexpr int intervals[] = {0, 0, 0, 0, 12, -12, 7, -5, 5, 3};
      return intervals[std::uniform_int_distribution<int>{0, 9}(rng)];
    }
    case StepField::Pace:
      // Most rolls stay even.
      return unit(rng) < 0.6f ? 0.f : -0.8f + 1.6f * unit(rng);
    case StepField::PitchRandom:
      // Few steps wander, and not far.
      return unit(rng) < 0.7f ? 0.f : float(std::uniform_int_distribution<int>{1, 3}(rng));
  }
  return 0.f;
}

float anyFieldValue(StepField f, std::mt19937& rng) noexcept
{
  const auto r = fieldRange(f);
  switch(f)
  {
    case StepField::Ratchet:
    case StepField::Pitch:
    case StepField::PitchRandom:
      return float(std::uniform_int_distribution<int>{int(r.min), int(r.max)}(rng));
    default:
      return std::uniform_real_distribution<float>{r.min, r.max}(rng);
  }
}

void addConditions(
    QMenu& menu, const StepTrig& t, std::function<void(StepCondition, int, int)> set)
{
  using C = StepCondition;
  const auto add = [&](QMenu& m, const QString& text, C c, int a, int b) {
    auto act = m.addAction(text);
    act->setCheckable(true);
    act->setChecked(
        t.condition == c && (c != C::Cycle || (t.cycleA == a && t.cycleB == b)));
    QObject::connect(act, &QAction::triggered, act, [set, c, a, b] { set(c, a, b); });
  };
  add(menu, QObject::tr("Always"), C::Always, 1, 2);
  add(menu, QObject::tr("Only during a fill"), C::Fill, 1, 2);
  add(menu, QObject::tr("Except during a fill"), C::NotFill, 1, 2);
  add(menu, QObject::tr("Only the first time"), C::First, 1, 2);
  add(menu, QObject::tr("Except the first time"), C::NotFirst, 1, 2);
  auto cycles = menu.addMenu(QObject::tr("Every few passes"));
  for(int b = 2; b <= 8; b++)
  {
    auto sub = cycles->addMenu(QObject::tr("Out of %1").arg(b));
    for(int a = 1; a <= b; a++)
      add(*sub, QObject::tr("Pass %1 of %2").arg(a).arg(b), C::Cycle, a, b);
  }
}
}
