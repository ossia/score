#pragma once
#include <Process/TimeValue.hpp>

#include <ossia/editor/scenario/time_signature.hpp>

#include <QObject>

#include <score_plugin_scenario_export.h>

#include <utility>
#include <vector>
#include <verdigris>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
//! The bar grid a process plays on, in the time base of the interval whose
//! musical positions the engine reads: the closest one, from the layer's own
//! upwards, with a time signature or a tempo curve.
struct TimeGrid
{
  //! Date of the layer's left edge.
  TimeVal origin{};
  //! Date the process starts playing at. The steps count from the bar line at
  //! or before `origin`, where its content starts.
  TimeVal playStart{};
  //! Sorted by date. Empty, or before the first entry, is 4/4 from 0.
  std::vector<std::pair<TimeVal, ossia::time_signature>> signatures;

  bool operator==(const TimeGrid&) const noexcept = default;
};

//! The signature in effect at `date`.
SCORE_PLUGIN_SCENARIO_EXPORT
ossia::time_signature signatureAt(const TimeGrid& grid, TimeVal date) noexcept;
}

Q_DECLARE_METATYPE(Scenario::TimeGrid)
W_REGISTER_ARGTYPE(Scenario::TimeGrid)

namespace Scenario
{
/**
 * Follows the bar grid a process plays on: the time signatures and start date
 * of the closest interval, from the process's own upwards, with a signature
 * or a tempo curve, which is where the engine reads its musical positions.
 *
 * Only the process is told that the start date or the tempo of an ancestor
 * changed: it has to call update() then.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT TimeGridWatcher final : public QObject
{
  W_OBJECT(TimeGridWatcher)
public:
  TimeGridWatcher(const Process::ProcessModel& proc, QObject* parent);

  const TimeGrid& grid() const noexcept { return m_grid; }
  void update();

  void changed(const Scenario::TimeGrid& g)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, changed, g)

private:
  const Process::ProcessModel& m_process;
  TimeGrid m_grid;
  std::vector<QMetaObject::Connection> m_connections;
};
}
