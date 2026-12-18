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
namespace Dataset
{
class ProcessModel;

/**
 * @brief The columns that have an outlet, in a DataView, with its mode
 * switch.
 *
 * In a node, it shows the outlets itself: each at the middle of its column's
 * lane, the Row and Flags outlets under the lanes.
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
  DataView::Options options() const;
  DataView::Emit playback() const noexcept;
  DataView::Playhead playhead() const noexcept;
  DataView::TimeMap timeMap() const noexcept { return m_map; }
  DataView::Layout currentLayout() const;
  //! The part of the layer on screen, the whole of it outside a view
  QRectF visibleRect() const;
  //! The grid ticks over [left, right]
  std::vector<double> grid(double left, double right) const;
  //! In a node: the outlets it shows, in the order of the process's.
  const std::vector<Dataflow::PortItem*>& outletItems() const noexcept { return m_ports; }
  bool inNode() const noexcept { return m_inNode; }
  score::QGraphicsCombo* modeSwitch() const noexcept { return m_mode; }
  score::QGraphicsCombo* deltaSwitch() const noexcept { return m_delta; }

private:
  void paint_impl(QPainter*) const override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void heightChanged(qreal) override;
  void widthChanged(qreal) override;

  void updateSwitches();
  //! Follows the scrolling of the view the layer is in: what stays in the
  //! visible part moves with it.
  void watchView() const;
  void rebuildPorts();
  void placePorts();

  const ProcessModel& m_model;
  const Process::Context& m_context;
  DataView m_data;
  DataView::TimeMap m_map;
  Grid m_grid;
  mutable std::vector<double> m_gridScratch;
  score::QGraphicsCombo* m_mode{};
  score::QGraphicsCombo* m_delta{};
  std::vector<Dataflow::PortItem*> m_ports;
  bool m_inNode{};
  mutable QPointer<QGraphicsView> m_view;

  QString m_message;
};
}
