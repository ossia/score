#pragma once
#include <score/graphics/Envelope.hpp>

#include <QColor>
#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QString>

#include <Dataset/Playback.hpp>
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

class QPainter;
namespace Dataset
{
/**
 * @brief The columns of a table in one of three readings, painted with a
 * QPainter: by the layer, the node and the editor.
 *
 * - Curves: a lane per column along data time; a vecN column has a sub-lane
 *   per float, each on its own scale. Text columns are runs of equal values,
 *   missing cells hatched gaps. Lanes lower than minLaneHeight are not
 *   squashed: the lanes are painted as Strip instead.
 * - Strip: a row of cells per lane, one cell per tick of the timeline's grid,
 *   each the value the outlet emits at that tick (Playback::sample and
 *   heldRow, with the process's interpolation and missing policy).
 * - Rows: the rows as a table, the row playing on a line at a third of the
 *   height and the rows of the last tick that played some highlighted.
 *
 * build() does the work that depends on the rows: a paint of Curves costs
 * O(pixels log rows) per lane, a paint of Strip O(cells log rows), of Rows
 * O(cells shown). A streamed table is drawn from its overview.
 */
class SCORE_PLUGIN_DATASET_EXPORT DataView
{
public:
  static constexpr double headerHeight = 18.;
  static constexpr double minLaneHeight = 28.;
  static constexpr double minSubLaneHeight = 20.;
  //! Lanes from this height show the unit and the range under their name
  static constexpr double detailHeight = 40.;
  static constexpr double rowHeight = 13.;
  //! Width of the column of outlets in a node
  static constexpr double portColumn = 12.;
  //! Height of an outlet below the lanes: Row, Flags
  static constexpr double extraOutletHeight = 10.;

  struct Source
  {
    TablePtr table;
    //! A table played from its file: drawn from its overview
    StreamPtr stream;
    RowRange range;
    //! Index in the table of each lane's column
    std::vector<int> columns;

    //! Columns shown as one lane, a sub-lane each, where the first of them
    //! is in `columns`; the others are not lanes of their own.
    struct Group
    {
      std::vector<int> columns;
      QString name;
      //! As shown: "Position (x y z)", "vec3"
      QString unit;
    };
    std::vector<Group> groups;
  };

  //! What the outlets emit between and over the rows
  struct Emit
  {
    Interpolation interpolation{Interpolation::Step};
    MissingPolicy missing{MissingPolicy::Hold};
  };

  //! Where data time is along x: x = left + ns × pxPerNs, again every
  //! periodPx > 0 pixels (Internal timing, looping).
  struct TimeMap
  {
    double pxPerNs{};
    double periodPx{};
  };

  struct Options
  {
    ViewMode mode{ViewMode::Curves};
    //! Strip: changes since the cell before
    bool delta{};
    //! Room left at the start of the header, from the left of the visible
    //! part, for the mode switch
    double chipWidth{};
    //! The part of the bounds on screen: the labels, the ticks and the Rows
    //! table stay in it while the timeline scrolls. Empty: all of the bounds.
    QRectF visible;
    //! Room left at the right for outlets
    double rightMargin{};
    //! Outlets under the lanes, past a separator
    int extraOutlets{};
    //! Room left empty at the bottom, under the lanes and those outlets: in
    //! a node, its resize corner
    double bottomMargin{};
    //! Shown in the header
    QString name;
    int64_t misses{};
  };

  struct Playhead
  {
    //! The row playing; -1 stopped
    int64_t row{-1};
    //! The rows of the last tick that played some
    int64_t groupFirst{-1};
    int64_t groupLast{-1};
    //! Stopped: the row the table follows
    int64_t lastRow{-1};
  };

  struct LaneBox
  {
    //! The lane, then one rect per float for a vecN column
    QRectF rect;
    std::vector<QRectF> sub;
  };
  //! Rows: a column of the table
  struct RowColumn
  {
    int lane{};
    int component{};
    QRectF rect;
  };
  struct Layout
  {
    QRectF header;
    QRectF body;
    //! The extra outlets
    QRectF footer;
    //! The bounds, across the visible part only
    QRectF visible;
    //! What is painted: Curves becomes Strip when the lanes do not fit
    ViewMode shown{ViewMode::Curves};
    bool collapsed{};
    std::vector<LaneBox> lanes;
    std::vector<RowColumn> columns;
    //! Rows: the "now" line
    double nowY{};
  };

  //! A cell of Strip, also the value under the mouse
  struct Cell
  {
    double x0{}, x1{};
    //! Data time of the cell: its left edge
    double ns{};
    bool valid{};
    float value{};
    bool hasDelta{};
    float delta{};
    //! The rows it comes from: [row, next]; next = row for a step
    int64_t row{-1};
    int64_t next{-1};
    //! A non-numeric column: the value's text, and its category (-1: none)
    QString text;
    int category{-1};
    //! From the overview of a streamed table: the middle of its bucket
    bool approximate{};
  };

  DataView();
  ~DataView();

  void build(const Source& src);
  void clear();

  std::size_t laneCount() const noexcept { return m_lanes.size(); }
  //! Sub-lanes of a lane: the floats of a vecN column, else 1
  int components(std::size_t lane) const noexcept;
  //! Runs of equal values of a non-numeric lane
  std::size_t runCount(std::size_t lane) const noexcept;
  //! Missing cells of a lane in the rows shown
  int64_t missingCount(std::size_t lane) const noexcept;
  int column(std::size_t lane) const noexcept { return m_lanes[lane].column; }
  QColor color(std::size_t lane, int component = 0) const noexcept;
  const Playback::Span& span() const noexcept { return m_span; }
  int64_t dataNs() const noexcept { return m_span.dataNs; }
  int64_t loopNs() const noexcept { return m_span.loopNs; }
  bool hasRows() const noexcept { return (m_table || m_stream) && !m_span.empty(); }
  const TablePtr& table() const noexcept { return m_table; }
  const StreamPtr& stream() const noexcept { return m_stream; }
  //! The rows of the table, or the times of the stream (no cells)
  Rows rows() const noexcept;

  //! How the lanes go in `bounds`.
  Layout layout(QRectF bounds, const Options& o) const;
  //! The units of height the lanes share: one per float, one per other lane.
  int heightUnits() const noexcept;

  /**
   * @brief Paints where `exposed` meets `bounds`.
   *
   * @p grid: the x of the timeline's grid ticks over the exposed part, sorted,
   * with one before and one after it: the cells of Strip.
   */
  void paint(
      QPainter& p, QRectF bounds, QRectF exposed, const Options& o, const TimeMap& map,
      const Emit& em, std::span<const double> grid, const Playhead& ph) const;

  //! The cells of a lane's float between consecutive ticks of `grid`, as Strip
  //! shows them; x relative to the data start at `left`.
  void stripCells(
      std::size_t lane, int component, double left, std::span<const double> grid,
      const TimeMap& map, const Emit& em, bool delta, std::vector<Cell>& out) const;

  //! What is under `pos`, as a tooltip; empty for nothing.
  QString describe(
      QPointF pos, QRectF bounds, const Options& o, const TimeMap& map, const Emit& em,
      std::span<const double> grid, const Playhead& ph) const;

  //! Rows: the row at the top of the table and how many rows it shows
  std::pair<int64_t, int> rowsShown(const Layout& l, const Playhead& ph) const noexcept;

  //! Where a lane's name is painted, on an opaque background.
  QRectF nameRect(const Layout& l, std::size_t lane, QRectF bounds) const;

  //! The colour of the n-th distinct value of a text column: the first
  //! eight far apart in hue, then the same hues darker.
  static QColor categoryColor(int index) noexcept;
  //! The category of a value of a lane, in the order they first appear;
  //! -1 past the first maxCategories values.
  int category(std::size_t lane, const ossia::value& v) const noexcept;
  static constexpr int maxCategories = 16;

  //! Strip: the width of the column of names at the left of the visible part
  double labelGutter(const Layout& l) const;

  //! Rows: where the text of a column is, at the line starting at y; the
  //! header and the cells share it.
  static QRectF rowTextRect(const RowColumn& col, double y) noexcept;
  //! Rows: how the text of a lane is aligned, in its header and its cells
  Qt::Alignment rowAlignment(std::size_t lane) const noexcept;

  //! The header line: file, rows, times, streaming.
  QString status(const Options& o, bool collapsed) const;

  //! Data time at `x` pixels from the data start; -1 before it.
  double dataTimeAt(double x, const TimeMap& map) const noexcept;

private:
  struct Series
  {
    score::MinMaxPyramid pyramid;
    //! Runs of finite values, [begin, end) in the points
    std::vector<std::pair<uint32_t, uint32_t>> chains;
    float lo{}, hi{};
  };
  struct Run
  {
    //! First row of the run, relative to the span
    uint32_t first{};
    //! One past its last row
    uint32_t end{};
    //! Text columns: the category of its value, -1 for none
    int category{-1};
  };
  struct Lane
  {
    int column{};
    //! A group: its columns, one per sub-lane, and their names there
    std::vector<int> members;
    std::vector<QString> parts;
    Storage storage{};
    int width{1};
    QString name;
    QString unit;
    std::vector<Series> series;
    //! Non-numeric: the runs of equal values
    std::vector<Run> runs;
    //! The runs of missing cells
    std::vector<Run> missing;
    int64_t missingCount{};
    //! The distinct values, in the order they appear, at most maxCategories
    std::vector<ossia::value> categories;
    //! Streamed and not numeric: nothing to draw
    bool unknown{};
  };

  void buildTableLane(Lane& lane, int column);
  void buildOverviewLane(Lane& lane, int column, int64_t b0, int64_t b1);
  void buildLanes(const Source& src, int64_t b0, int64_t b1);
  void buildGroupLane(Lane& lane, const Source::Group& g, int64_t b0, int64_t b1);
  //! The column and the float in it of sub-lane k
  static int sourceColumn(const Lane& l, int k) noexcept
  {
    return l.members.empty() ? l.column : l.members[std::min<std::size_t>(k, l.members.size() - 1)];
  }
  static int sourceComponent(const Lane& l, int k) noexcept
  {
    return l.members.empty() ? k : 0;
  }
  //! The name of sub-lane k: x y z w, or the column's in a group
  static QString partName(const Lane& l, int k);

  //! x of the data time ns, in copy k of the loop
  double xOf(double ns, double left, const TimeMap& map, int k) const noexcept
  {
    return left + ns * map.pxPerNs + k * map.periodPx;
  }
  //! Data time of point i of the series (a row, or a bucket edge)
  double pointNs(std::size_t i) const noexcept { return m_ns[i]; }
  //! Data time of the start of row `first + r` of the span
  double rowNs(int64_t r) const noexcept;

  void paintHeader(QPainter& p, const Layout& l, const Options& o) const;
  void paintCurves(
      QPainter& p, const Layout& l, QRectF bounds, QRectF exposed, const TimeMap& map) const;
  void paintSeries(
      QPainter& p, const Series& s, QRectF rect, double left, double right, double offset,
      const TimeMap& map, double device, bool columns) const;
  void paintRuns(
      QPainter& p, const Lane& lane, QRectF rect, QRectF vis, double left, double right,
      double offset, const TimeMap& map) const;
  void paintMissing(
      QPainter& p, const Lane& lane, QRectF rect, double left, double right, double offset,
      const TimeMap& map) const;
  void paintLaneLabels(
      QPainter& p, const Lane& lane, std::size_t li, const LaneBox& box, QRectF vis,
      double tickRight) const;
  void paintStrip(
      QPainter& p, const Layout& l, QRectF bounds, QRectF exposed, const Options& o,
      const TimeMap& map, const Emit& em, std::span<const double> grid) const;
  void paintRows(QPainter& p, const Layout& l, const Playhead& ph) const;
  //! Returns its width; elided to maxWidth when it is > 0
  double paintPill(
      QPainter& p, QPointF at, const QString& text, QColor color, QColor background,
      double maxWidth = 0.) const;

  TablePtr m_table;
  StreamPtr m_stream;
  Playback::Span m_span;
  //! Data time of each point of the series: a row, or the edges of the
  //! buckets of an overview
  std::vector<double> m_ns;
  //! Overview: rows per bucket and the first bucket
  int64_t m_bucketRows{};
  int64_t m_firstBucket{};
  std::vector<Lane> m_lanes;

  mutable std::vector<QLineF> m_lines;
  mutable std::vector<QPointF> m_points;
  mutable std::vector<Cell> m_cells;
  mutable std::vector<QRectF> m_rects;
  mutable std::vector<float> m_scratch;
};

//! The text of a value of a cell, shorter than ~32 characters
SCORE_PLUGIN_DATASET_EXPORT
QString shortText(const ossia::value& v);

class ProcessModel;
//! The lanes of the outlets of a process: its columns played, its groups.
SCORE_PLUGIN_DATASET_EXPORT
DataView::Source viewSource(const ProcessModel& p);
}
