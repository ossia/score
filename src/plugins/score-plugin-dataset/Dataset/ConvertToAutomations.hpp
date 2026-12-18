#pragma once
#include <Process/OfflineAction/OfflineAction.hpp>
#include <Process/TimeValue.hpp>

#include <Curve/Segment/CurveSegmentData.hpp>

#include <QString>
#include <QStringList>

#include <score_plugin_dataset_export.h>

#include <vector>

namespace score
{
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
}
namespace Dataset
{
class ProcessModel;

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

struct ConvertedAutomations
{
  std::vector<Process::ProcessModel*> created;
  QStringList skipped;
  QStringList empty;
  //! Why nothing was made, when it is not for lack of numeric columns.
  QString refused;
};

//! Why a process cannot be converted; empty when it can.
SCORE_PLUGIN_DATASET_EXPORT
QString cannotConvert(const ProcessModel& proc);

//! Makes the automations in the interval of the process, as one undo step.
SCORE_PLUGIN_DATASET_EXPORT
ConvertedAutomations
convertToAutomations(const ProcessModel& proc, const score::DocumentContext& ctx);

//! "Convert to automations" in the menu of a Dataset process.
class SCORE_PLUGIN_DATASET_EXPORT ConvertToAutomations final
    : public Process::OfflineAction
{
  SCORE_CONCRETE("6a01b87a-e775-468e-9e3e-9996bc13b34d")
public:
  QString title() const noexcept override;
  UuidKey<Process::ProcessModel> target() const noexcept override;
  void apply(Process::ProcessModel& proc, const score::DocumentContext& ctx) override;
};
}
