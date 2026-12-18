#pragma once
#include <score/graphics/Envelope.hpp>

#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QString>

#include <Dataset/Playback.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

class QPainter;
namespace Dataset
{
/**
 * @brief Columns of a table drawn as lanes stacked from top to bottom.
 *
 * Numeric columns are drawn as their min / max envelope, one line per pixel
 * column once there are more rows than pixels; each float of a vecN column is
 * its own line. A ragged column is drawn as the mean of each row's list.
 * Other columns are ticks, with the value when there is room.
 *
 * Everything a paint needs is built in build(): a paint costs
 * O(pixels log rows) per lane. Used by the layer and the editor.
 *
 * A streamed table is drawn from its overview: each bucket of rows is its
 * lowest and highest value at the time of its first row. Generic columns of
 * a streamed table have no ticks.
 */
class SCORE_PLUGIN_DATASET_EXPORT LanePlot
{
public:
  LanePlot();
  ~LanePlot();

  //! The rows of `range` of these columns.
  void build(TablePtr table, RowRange range, std::span<const int> columns);
  //! The overview of a streamed table.
  void build(StreamPtr stream, RowRange range, std::span<const int> columns);
  void clear();

  //! Lanes in `bounds`, painted where they meet `exposed`. pxPerNs: pixels
  //! per nanosecond of data time from the first row; periodPx > 0: the data
  //! repeats every periodPx pixels. playheadNs >= 0: a line there, in the
  //! repetition `playheadRepetition` when the data repeats.
  void paint(
      QPainter& p, QRectF bounds, QRectF exposed, double pxPerNs, double periodPx,
      double playheadNs, int64_t playheadRepetition = 0) const;

  std::size_t laneCount() const noexcept { return m_lanes.size(); }
  const TablePtr& table() const noexcept { return m_table; }
  const StreamPtr& stream() const noexcept { return m_stream; }
  //! What is drawn has rows.
  bool hasRows() const noexcept { return m_table || m_stream; }
  //! The rows drawn, for their times; no cells for a stream.
  Rows rows() const noexcept;
  const Playback::Span& span() const noexcept { return m_span; }
  int64_t dataNs() const noexcept { return m_span.dataNs; }
  int64_t loopNs() const noexcept { return m_span.loopNs; }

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

  void buildLane(Lane& lane, int column);
  void buildOverviewLane(Lane& lane, int column, int64_t b0, int64_t b1);
  void describe(Lane& lane, const ColumnInfo& info) const;
  void drawSeries(
      QPainter& p, const Series& s, const Lane& lane, QRectF rect, double pxPerNs,
      double offsetPx, double left, double right, double device, bool columns) const;
  void drawTicks(
      QPainter& p, const Lane& lane, QRectF rect, double pxPerNs, double offsetPx,
      double left, double right, double device) const;
  void drawLabel(QPainter& p, const Lane& lane, QRectF rect) const;

  TablePtr m_table;
  StreamPtr m_stream;
  Playback::Span m_span;
  //! Data time of each row of the span, from its first row.
  std::vector<double> m_ns;
  std::vector<Lane> m_lanes;

  mutable std::vector<QLineF> m_lines;
  mutable std::vector<QPointF> m_points;
};
}
