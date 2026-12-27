#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>

#include <score_plugin_scenario_export.h>

#include <cstdint>
#include <functional>
#include <vector>

class IdentifiedObjectAbstract;
class QColor;
class QObject;
class QPainter;
namespace Process
{
class Cable;
class Inlet;
class Outlet;
class ProcessModel;
}
namespace score
{
struct DocumentContext;
}

namespace Scenario
{
//! The processes of an interval, or those that a process hosts
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<const Process::ProcessModel*>
nodesOf(const IdentifiedObjectAbstract& parent);

//! A cable from one of these nodes to another one, or to something in it
struct NodeLink
{
  int from{};
  int to{};
  const Process::Cable& cable;
  const Process::Outlet& outlet;
  const Process::Inlet& inlet;
};
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<NodeLink> linksBetween(
    const std::vector<const Process::ProcessModel*>& nodes,
    const IdentifiedObjectAbstract& parent, const score::DocumentContext& ctx);

//! The type of its first outlet, else of its first inlet: its colour in the
//! small views of the nodes
SCORE_PLUGIN_SCENARIO_EXPORT
Process::PortType nodeType(const Process::ProcessModel& process) noexcept;

//! The line of a cable in the small views
SCORE_PLUGIN_SCENARIO_EXPORT
void paintSmallCable(QPainter& p, QPointF from, QPointF to, const QColor& color);

/**
 * @brief What a process is made of, as cells in rows: the steps of its lanes,
 * its pads. For the views where it is alone and too small for its own.
 */
struct SCORE_PLUGIN_SCENARIO_EXPORT CellGrid
{
  enum State : uint8_t
  {
    //! No cell there
    None,
    Off,
    On,
    //! On, with the one before
    Tied
  };
  struct Cell
  {
    State state{};
    //! Not muted
    bool enabled{true};
  };
  int columns{};
  //! Columns that are shaded together, such as the steps of a beat. 0: none.
  int group{};
  //! Row by row, from the top
  std::vector<Cell> cells;
  //! What can still be read, and what is large enough
  QSize smallest;
  QSize largest;

  int rows() const noexcept { return columns > 0 ? int(cells.size()) / columns : 0; }
  //! Of a cell, where there is this room, in pixels of a screen which has
  //! `ratio` of them for one. Empty if nothing could be read.
  QSize cellSize(QSizeF room, double ratio) const noexcept;
  //! At the origin of `p`, in these pixels. `ink` is what the content of `ground`
  //! is drawn with.
  void paint(
      QPainter& p, QSize cell, double ratio, const QColor& ground,
      const QColor& ink) const;
};

//! A process that can be drawn so
class SCORE_PLUGIN_SCENARIO_EXPORT CellGridSource
{
public:
  virtual ~CellGridSource();
  virtual CellGrid cellGrid() const = 0;
  //! `f` is called, as long as `context` lives, when it would not be the same.
  virtual void onCellGridChanged(QObject& context, std::function<void()> f) const = 0;
};

/**
 * @brief Nodes and the cables between them, to be drawn small.
 *
 * It refers to nothing of the document, and is only made again when what it
 * shows changes.
 */
struct SCORE_PLUGIN_SCENARIO_EXPORT NodeDiagram
{
  struct Node
  {
    QRectF rect;
    Process::PortType type{};
    //! Neither muted nor bypassed
    bool on{true};
  };
  struct Link
  {
    QPointF from;
    QPointF to;
    Process::PortType type{};
    bool on{true};
  };

  NodeDiagram() = default;
  NodeDiagram(
      const std::vector<const Process::ProcessModel*>& processes,
      const std::vector<NodeLink>& cables);

  std::vector<Node> nodes;
  std::vector<Link> links;
  QRectF bounds;
  //! The width and the height that no node is over
  QSizeF largest;

  //! In `rect`, whose proportions are those of `bounds`, over something of the
  //! colour `ground`
  void paint(QPainter& p, const QRectF& rect, const QColor& ground) const;
};
}
