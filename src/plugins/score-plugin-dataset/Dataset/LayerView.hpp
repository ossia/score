#pragma once
#include <Process/LayerView.hpp>

#include <score/graphics/Envelope.hpp>

#include <QLineF>
#include <QPointF>

#include <Dataset/Playback.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

#include <cstdint>
#include <utility>
#include <vector>

namespace Process
{
struct Context;
}
namespace Dataset
{
class ProcessModel;

/**
 * @brief One lane per column that has an outlet.
 *
 * Numeric columns are drawn as their min / max envelope, one line per pixel
 * column once there are more rows than pixels; each float of a vecN column is
 * its own line. A ragged column is drawn as the mean of each row's list.
 * Other columns are ticks, with the value when there is room.
 *
 * Everything a paint needs is built in rebuild(), when the table, the columns
 * or the range change: a paint costs O(pixels log rows) per lane.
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
  //! Data time of the row playing; < 0: none.
  void setPlayhead(double ns);
  //! Shown instead of the lanes: loading, missing file, error. Empty: none.
  void setMessage(const QString& msg);

  std::size_t laneCount() const noexcept { return m_lanes.size(); }
  //! Nanoseconds from the first row of the range to the last.
  int64_t dataNs() const noexcept { return m_span.dataNs; }
  int64_t loopNs() const noexcept { return m_span.loopNs; }
  double pxPerNs() const noexcept { return m_pxPerNs; }
  double periodPx() const noexcept { return m_periodPx; }
  const QString& message() const noexcept { return m_message; }

private:
  struct Series
  {
    score::MinMaxPyramid pyramid;
    //! Runs of finite values, [begin, end) in the rows of the span: a
    //! missing cell is a hole in the line.
    std::vector<std::pair<uint32_t, uint32_t>> chains;
  };
  struct Lane
  {
    int column{};
    Storage storage{};
    QString name;
    QString detail;
    float lo{}, hi{};
    std::vector<Series> series;
    //! Generic: present[i] cells are not missing before row i of the span.
    std::vector<uint32_t> present;
  };

  void paint_impl(QPainter*) const override;
  void buildLane(Lane& lane, int column);
  void drawSeries(
      QPainter& p, const Series& s, const Lane& lane, QRectF rect, double offsetPx,
      double left, double right, double device, bool columns) const;
  void drawTicks(
      QPainter& p, const Lane& lane, QRectF rect, double offsetPx, double left,
      double right, double device) const;
  void drawLabel(QPainter& p, const Lane& lane, QRectF rect) const;

  const ProcessModel& m_model;
  TablePtr m_table;
  Playback::Span m_span;
  //! Data time of each row of the span, from its first row.
  std::vector<double> m_ns;
  std::vector<Lane> m_lanes;

  double m_pxPerNs{};
  double m_periodPx{};
  double m_playheadNs{-1.};
  QString m_message;

  mutable std::vector<QLineF> m_lines;
  mutable std::vector<QPointF> m_points;
};
}
