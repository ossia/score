#pragma once
#include <Process/LayerView.hpp>

#include <Dataset/Plot.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

#include <cstdint>

namespace Process
{
struct Context;
}
namespace Dataset
{
class ProcessModel;

/**
 * @brief One lane per column that has an outlet, drawn by a LanePlot.
 *
 * The lanes are built in rebuild(), when the table, the columns or the range
 * change.
 */
class SCORE_PLUGIN_DATASET_EXPORT LayerView final : public Process::LayerView
{
  W_OBJECT(LayerView)
public:
  LayerView(const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent);
  ~LayerView() override;

  //! From the model's table, columns and range.
  void rebuild();

  //! Pixels per nanosecond of data time; periodPx > 0: the data repeats
  //! every periodPx pixels (Internal timing, looping).
  void setScale(double pxPerNs, double periodPx);
  //! Data time of the row playing; < 0: none. When the data repeats, drawn
  //! in `repetition` only.
  void setPlayhead(double ns, int64_t repetition = 0);
  //! Shown instead of the lanes: loading, missing file, error. Empty: none.
  void setMessage(const QString& msg);

  std::size_t laneCount() const noexcept { return m_plot.laneCount(); }
  //! Nanoseconds from the first row of the range to the last.
  int64_t dataNs() const noexcept { return m_plot.dataNs(); }
  int64_t loopNs() const noexcept { return m_plot.loopNs(); }
  double pxPerNs() const noexcept { return m_pxPerNs; }
  double periodPx() const noexcept { return m_periodPx; }
  const QString& message() const noexcept { return m_message; }

private:
  void paint_impl(QPainter*) const override;

  const ProcessModel& m_model;
  LanePlot m_plot;

  double m_pxPerNs{};
  double m_periodPx{};
  double m_playheadNs{-1.};
  int64_t m_playheadRepetition{};
  QString m_message;
};
}
