#pragma once
#include <QWidget>

#include <Dataset/PlaybackTypes.hpp>

#include <score_plugin_dataset_export.h>

#include <functional>
#include <optional>

class QCheckBox;
class QComboBox;
class QSpinBox;

namespace Dataset
{
/**
 * @brief "[N] [unit] of data → [M] [unit] in score": a TimeScale.
 *
 * The import dialog's and the Source tab's. The children are named
 * "scaleData", "scaleDataUnit", "scaleScore", "scaleScoreUnit", and
 * "scaleCalendar": shown for months and years of data, to count them on the
 * calendar (TimeScale::calendar).
 */
class SCORE_PLUGIN_DATASET_EXPORT TimeScaleEdit final : public QWidget
{
public:
  explicit TimeScaleEdit(QWidget* parent = nullptr);

  TimeScale value() const noexcept;
  //! Shows @p s; neither callback is called.
  void setValue(const TimeScale& s);
  //! Whether the times are dates: only those can be counted on the calendar
  void setCalendarAvailable(bool dates);

  //! Each change shown, as the user makes it: for what depends on it
  std::function<void(const TimeScale&)> onEdited;
  //! A change done: a unit chosen, a number entered or left. A wheel or
  //! arrow gesture on a number is one change, done when the field is left.
  std::function<void(const TimeScale&)> onCommitted;

private:
  void updateUnitNames();
  void edited();
  void committed();

  QSpinBox* m_data{};
  QComboBox* m_dataUnit{};
  QSpinBox* m_score{};
  QComboBox* m_scoreUnit{};
  QCheckBox* m_calendar{};
  TimeScale m_committed;
};

//! A unit of a TimeScale, singular or plural: "day", "days".
SCORE_PLUGIN_DATASET_EXPORT
QString scaleUnitName(ScaleUnit u, bool plural);

//! The unit data lasting @p dataNs is best counted in: the largest of year,
//! day, hour, minute, second and millisecond that it lasts at least twice.
SCORE_PLUGIN_DATASET_EXPORT
ScaleUnit naturalScaleUnit(int64_t dataNs) noexcept;

//! A duration as the import dialog and the Source tab write it: "45 s",
//! "1 min 30 s", "3 h 12 min", "31 d 4 h", "2 years 12 d".
SCORE_PLUGIN_DATASET_EXPORT
QString durationText(double seconds);
}
