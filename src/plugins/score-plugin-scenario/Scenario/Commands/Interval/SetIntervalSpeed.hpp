#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>

namespace Scenario::Command
{
class SetIntervalSpeed final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), SetIntervalSpeed, "Set the speed of an interval")
public:
  SetIntervalSpeed(const IntervalModel& interval, double speed)
      : m_path{interval}
      , m_old{interval.duration.speed()}
      , m_new{speed}
  {
  }

  void update(const IntervalModel&, double speed) { m_new = speed; }

  void undo(const score::DocumentContext& ctx) const override
  {
    m_path.find(ctx).duration.setSpeed(m_old);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    m_path.find(ctx).duration.setSpeed(m_new);
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_path << m_old << m_new;
  }

  void deserializeImpl(DataStreamOutput& s) override { s >> m_path >> m_old >> m_new; }

private:
  Path<IntervalModel> m_path;
  double m_old{}, m_new{};
};
}
