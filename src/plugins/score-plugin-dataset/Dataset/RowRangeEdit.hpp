#pragma once
#include <QWidget>

#include <Dataset/PlaybackTypes.hpp>

#include <score_plugin_dataset_export.h>

#include <functional>

class QSpinBox;

namespace Dataset
{
/**
 * @brief "Rows [from] to [to]": a RowRange, counted from 1 as the preview
 * and the editor count them.
 *
 * The import dialog's and the Source tab's. The rows are those played, in
 * their order: in time order for By time. Up to the last row is the range's
 * end (RowRange::last = -1): "to" shows the count of rows and follows it
 * until another row is chosen. The children are named "rowFrom" and "rowTo".
 */
class SCORE_PLUGIN_DATASET_EXPORT RowRangeEdit final : public QWidget
{
public:
  explicit RowRangeEdit(QWidget* parent = nullptr);

  //! The rows there are, to choose from; -1: not known. estimated: a count
  //! that may be off, a row up to it is not taken for the last
  void setRows(int64_t rows, bool estimated = false);
  int64_t rows() const noexcept { return m_rows; }

  RowRange value() const noexcept;
  //! Shows @p r; neither callback is called.
  void setValue(RowRange r);

  //! Each change shown, as the user makes it
  std::function<void(RowRange)> onEdited;
  //! A change done: a number entered or left. An arrow or wheel gesture is
  //! one change, done when the field is left.
  std::function<void(RowRange)> onCommitted;

private:
  //! Shows m_wanted, as far as the rows known allow
  void showRange();
  void edited();
  void committed();

  QSpinBox* m_from{};
  QSpinBox* m_to{};
  int64_t m_rows{-1};
  bool m_estimated{};
  //! As chosen: a count of rows not known yet, or estimated, changes nothing
  //! to it
  RowRange m_wanted;
  RowRange m_committed;
};
}
