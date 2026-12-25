#pragma once
#include <Process/OfflineAction/OfflineAction.hpp>
#include <Process/TimeValue.hpp>

#include <Curve/Segment/CurveSegmentData.hpp>

#include <QString>
#include <QStringList>

#include <Dataset/Calendar.hpp>
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <functional>
#include <optional>
#include <vector>

namespace score
{
struct DocumentContext;
struct Dispatcher;
}
namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
}
namespace Dataset
{
class ProcessModel;
struct Progress;

//! One automation to make: a float of a numeric column, over the rows played.
struct AutomationCurve
{
  QString name;
  int column{};
  int component{};
  double min{}, max{};
  //! x: the row's time over the rows played, y: its value over [min, max].
  std::vector<Curve::SegmentData> segments;
};

struct AutomationCurves
{
  std::vector<AutomationCurve> curves;
  //! The columns that have no automation: lists of any length, other values.
  QStringList skipped;
  //! The numbers that have no value in the rows played: no automation either.
  QStringList empty;
  //! FollowsParent: the process's. Internal: the rows' span at the speed.
  TimeVal duration;
  //! Cubic: the curves go in lines from row to row, as they have no cubic
  //! segment
  bool linear{};
};

/**
 * @brief The automations the columns with an outlet make.
 *
 * One per numeric scalar column, one per float of a vecN or fixed-width list
 * column. A missing cell is no point: the curve goes from the cell before to
 * the cell after it. The rows are where their times put them, so that
 * irregular timing stays; with Internal timing looping is not unrolled. With
 * Step interpolation each value plays from its row until the next one: the
 * curve is stairs, each jump one step of x before its row so that the
 * automation plays the row's value at the row's time, the last row included;
 * otherwise it is lines from row to row.
 */
SCORE_PLUGIN_DATASET_EXPORT
AutomationCurves automationCurves(const ProcessModel& proc);

//! What automationCurves() reads of a process: taken on the GUI thread, it
//! is read on a worker.
struct SCORE_PLUGIN_DATASET_EXPORT AutomationSource
{
  TablePtr table;
  Calendar calendar{};
  RowRange range;
  Timing timing{};
  float speed{1.f};
  double timeScale{1.};
  Interpolation interpolation{};
  std::vector<int> columns;
  TimeVal duration;
  //! The automations made start there too
  TimeVal startOffset;

  static AutomationSource of(const ProcessModel& proc);
  bool operator==(const AutomationSource&) const noexcept = default;
};
//! The automations of @p source; with @p progress, the curves made and the
//! curves to make, and nothing once it is cancelled.
SCORE_PLUGIN_DATASET_EXPORT
AutomationCurves automationCurves(const AutomationSource& source, Progress* progress = nullptr);

//! An automation made for @p c: its curve, its range, and @p duration, as
//! commands through @p disp. Convert to automations and a file dropped as
//! automations do it so.
SCORE_PLUGIN_DATASET_EXPORT
void setupAutomation(
    Process::ProcessModel& automation, AutomationCurve c, const TimeVal& duration,
    score::Dispatcher& disp);

//! Gives @p automation, a process of @p interval, its layer as @p slots
//! says, through @p disp: a slot of its own, out of a slot it shares; or the
//! slot @p shared of those placed before it, which the first one sets. A
//! layer already in a slot stays there for One. Convert to automations and
//! a file dropped as automations place them so.
SCORE_PLUGIN_DATASET_EXPORT
void placeAutomation(
    const Scenario::IntervalModel& interval, const Process::ProcessModel& automation,
    AutomationSlots slots, std::optional<int>& shared, score::Dispatcher& disp);

struct ConvertedAutomations
{
  std::vector<Process::ProcessModel*> created;
  QStringList skipped;
  QStringList empty;
  //! Why nothing was made, when it is not for lack of numeric columns.
  QString refused;
  //! As AutomationCurves::linear
  bool linear{};
};

//! Why a process cannot be converted; empty when it can.
SCORE_PLUGIN_DATASET_EXPORT
QString cannotConvert(const ProcessModel& proc);

//! Makes the automations in the interval of the process, as one undo step,
//! each in a slot of its own.
SCORE_PLUGIN_DATASET_EXPORT
ConvertedAutomations
convertToAutomations(const ProcessModel& proc, const score::DocumentContext& ctx);

//! The same, the curves made on a worker while the GUI goes on, with a
//! progress dialog that can cancel it. The automations are made when the
//! curves are, as one undo step, unless the process changed meanwhile;
//! @p done then gets what was made, or nothing when cancelled or changed.
//! GUI thread.
SCORE_PLUGIN_DATASET_EXPORT
void convertToAutomationsOnWorker(
    ProcessModel& proc, const score::DocumentContext& ctx,
    std::function<void(const ConvertedAutomations&)> done);

//! "Convert to automations" in the menu of a Dataset process.
class SCORE_PLUGIN_DATASET_EXPORT ConvertToAutomations final
    : public Process::OfflineAction
{
  SCORE_CONCRETE("6a01b87a-e775-468e-9e3e-9996bc13b34d")
public:
  QString title() const noexcept override;
  UuidKey<Process::ProcessModel> target() const noexcept override;
  //! The automations are made on a worker: this returns at once
  void apply(Process::ProcessModel& proc, const score::DocumentContext& ctx) override;

private:
  void report(const ConvertedAutomations& res) const;
};
}
