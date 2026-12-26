#pragma once
#include <Process/LayerView.hpp>

#include <Dataset/DataView.hpp>

#include <score_plugin_dataset_export.h>

#include <QPointer>

#include <verdigris>

#include <cstdint>
#include <functional>

namespace Process
{
struct Context;
}
namespace Dataflow
{
class PortItem;
}
namespace score
{
class QGraphicsCombo;
}
class QGraphicsView;
class QGraphicsTextItem;
class QKeyEvent;
class QTimer;
namespace Dataset
{
class ProcessModel;
class CellEditor;
struct CellRange;

/**
 * @brief The columns that have an outlet, in a DataView, with its mode
 * switch: Curves, Strip, Changes or Rows.
 *
 * In a node, it shows the outlets itself: each at the middle of its column's
 * lane, the Row and Flags outlets under the lanes.
 *
 * In Rows, the cells can be edited as in a spreadsheet: a click selects a
 * cell, a shift-click or a drag a rectangle of them, the arrow keys move.
 * A double-click, Enter, F2 or typing edits the cell in place: Enter
 * commits and goes down, Tab and Shift+Tab right and left, Escape cancels.
 * Ctrl+C copies the cells as tab-separated text, Ctrl+V pastes such text
 * (or comma-separated) from the top-left cell, clipped to the table,
 * Ctrl+X cuts, Ctrl+D fills the first row of the selection down, Delete
 * makes the cells missing. Each is one command (EditCell); a referenced
 * table is embedded first once the user agrees, a streamed one is not
 * edited. While cells are selected the table stays where it is instead of
 * following the row playing, and keys go to the cells, not to the
 * shortcuts of the score (Delete does not remove the process).
 *
 * The row index and the time of a row are not edited here: changing a time
 * would reorder the rows. The editor shows the times.
 */
class SCORE_PLUGIN_DATASET_EXPORT LayerView final : public Process::LayerView
{
  W_OBJECT(LayerView)
public:
  //! Fills `out` with the x of the timeline's grid ticks from `left` to
  //! `right`, sorted, with one before and one after.
  using Grid = std::function<void(double left, double right, std::vector<double>& out)>;

  LayerView(const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent);
  ~LayerView() override;

  //! From the model's table, columns and range.
  void rebuild();

  //! Pixels per nanosecond of data time; periodPx > 0: the data repeats
  //! every periodPx pixels (Internal timing, looping).
  void setScale(double pxPerNs, double periodPx);
  void setGrid(Grid g);
  //! Shown instead of the lanes: loading, missing file, error. Empty: none.
  void setMessage(const QString& msg);

  std::size_t laneCount() const noexcept { return m_data.laneCount(); }
  //! Nanoseconds from the first row of the range to the last.
  int64_t dataNs() const noexcept { return m_data.dataNs(); }
  int64_t loopNs() const noexcept { return m_data.loopNs(); }
  double pxPerNs() const noexcept { return m_map.pxPerNs; }
  double periodPx() const noexcept { return m_map.periodPx; }
  const QString& message() const noexcept { return m_message; }

  const DataView& dataView() const noexcept { return m_data; }
  //! The calendar its rows were drawn on
  Calendar calendar() const noexcept { return m_data.calendar(); }
  DataView::Options options() const;
  DataView::Emit playback() const noexcept;
  DataView::Playhead playhead() const noexcept;
  DataView::TimeMap timeMap() const noexcept { return m_map; }
  DataView::Layout currentLayout() const;
  //! The part of the layer on screen, the whole of it outside a view: within
  //! the slot that clips it, which a start offset moves the layer in
  QRectF visibleRect() const;
  //! The grid ticks over [left, right]
  std::vector<double> grid(double left, double right) const;
  //! In a node: the outlets it shows, in the order of the process's.
  const std::vector<Dataflow::PortItem*>& outletItems() const noexcept { return m_ports; }
  bool inNode() const noexcept { return m_inNode; }
  //! Curves, Strip, Strip Δ, Rows: Reading::at of its value
  score::QGraphicsCombo* modeSwitch() const noexcept { return m_mode; }

  //! Rows: the cells selected; col0 < 0 when none is.
  const DataView::Options::Selection& cellSelection() const noexcept { return m_sel; }
  bool hasCellSelection() const noexcept { return m_sel.col0 >= 0; }
  //! Selects a cell of Rows: row of the table, column of Layout::columns.
  //! `extend`: from the current cell to it.
  void selectCell(int64_t row, int column, bool extend = false);
  void clearCellSelection();
  //! Rows: the middle of a cell shown, in the layer; null when not shown.
  QPointF cellCenter(int64_t row, int column) const;
  //! The text being typed in a cell; nullptr when none is edited.
  QGraphicsTextItem* cellEditor() const noexcept;
  //! Why the last edit was refused, for a few seconds in the header.
  const QString& notice() const noexcept { return m_notice; }
  //! Asked before a referenced table is embedded to edit it. By default a
  //! question to the user, as in the editor.
  void setEmbedConfirmation(std::function<bool()> f);

private:
  void paint_impl(QPainter*) const override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void heightChanged(qreal) override;
  void widthChanged(qreal) override;
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;

  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

  //! The cell of Rows at `pos`
  bool cellAt(QPointF pos, int64_t& row, int& column) const;
  //! Keys that go to the cells selected and not to the score's shortcuts
  bool handlesKey(const QKeyEvent& e) const noexcept;
  void cellKey(const QKeyEvent& e);
  void moveCell(int64_t rows, int columns, bool extend);
  //! Keeps `row` in the rows shown
  void reveal(int64_t row);
  void clampSelection();

  void startEdit(const QString* typed);
  enum class Finish
  {
    Cancel,
    Commit,
    //! The focus went elsewhere: committed, or dropped when it does not fit
    CommitOrDrop
  };
  void finishEdit(Finish how, int rows, int columns);
  void placeEditor();
  bool commitText(const QString& text);

  //! The cells of the rectangle [r0, r1] × [c0, c1] of Rows, as stored, and
  //! for each column of Layout::columns from c0 its block and float in it.
  bool rangeOf(
      int64_t r0, int64_t r1, int c0, int c1, CellRange& range,
      std::vector<std::pair<int, int>>& targets) const;
  bool submit(CellRange range);
  void copyCells();
  void pasteCells();
  void fillDown();
  void clearCells();
  void showNotice(const QString& s);

  void updateSwitches();
  //! Follows the scrolling of the view the layer is in: what stays in the
  //! visible part moves with it.
  void watchView() const;
  void rebuildPorts();
  void placePorts();
  //! In a node: where each outlet goes for layout @p l, at its lane while
  //! lanes leave score's port spacing between them, else in columns at that
  //! spacing; the number of columns.
  int portPositions(const DataView::Layout& l, std::vector<QPointF>& out) const;

  const ProcessModel& m_model;
  const Process::Context& m_context;
  DataView m_data;
  DataView::TimeMap m_map;
  Grid m_grid;
  mutable std::vector<double> m_gridScratch;
  score::QGraphicsCombo* m_mode{};
  std::vector<Dataflow::PortItem*> m_ports;
  //! The columns of outlets placePorts() made room for
  int m_portColumns{1};
  bool m_inNode{};
  mutable QPointer<QGraphicsView> m_view;

  QString m_message;

  DataView::Options::Selection m_sel;
  //! The row at the top of Rows while cells are selected
  int64_t m_top{-1};
  bool m_dragging{};
  CellEditor* m_editor{};
  QString m_notice;
  QTimer* m_noticeTimer{};
  std::function<bool()> m_confirmEmbed;
};
}
