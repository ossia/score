#pragma once
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <QElapsedTimer>

#include <score_plugin_scenario_export.h>

namespace Execution
{
//! For what is asked of an interval that is over: it starts again for that.
class SCORE_PLUGIN_SCENARIO_EXPORT WaitedStart
{
public:
  WaitedStart() = default;
  WaitedStart(const WaitedStart&) = delete;
  WaitedStart& operator=(const WaitedStart&) = delete;
  ~WaitedStart();

  //! `rate`, `late`: as for the launches
  void ask(Scenario::IntervalModel& interval, double rate, double late);
  //! The interval does not start any more, unless something else was asked of it.
  void cancel(const Scenario::IntervalModel& interval);
  //! To be called often: what waits for the interval to start waits for nothing.
  bool isLost(const Scenario::IntervalModel& interval);

private:
  void forget();

  QElapsedTimer m_lost;
  const Scenario::IntervalModel* m_asked{};
};
}
