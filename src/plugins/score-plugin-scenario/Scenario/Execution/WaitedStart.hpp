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
  //! `rate`, `late`: as for the launches
  void ask(Scenario::IntervalModel& interval, double rate, double late);
  //! Does nothing if it is not asked
  void cancel(const Scenario::IntervalModel& interval);
  bool asked() const noexcept { return m_asked; }
  //! To be called often: what waits for the interval to start waits for nothing.
  bool isLost(const Scenario::IntervalModel& interval);

private:
  QElapsedTimer m_lost;
  bool m_asked{};
};
}
