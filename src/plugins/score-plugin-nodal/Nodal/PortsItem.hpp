#pragma once
#include <Process/Dataflow/PortItem.hpp>

namespace Process
{
struct Context;
}
#include <Scenario/Document/Interval/FullView/NodeBlock.hpp>

namespace Nodal
{
class Model;
class PortsModel;

//! In the node of the inputs or of the outputs of what has some: a cable dropped
//! there gets a port of its type, and a click offers what can be added. All the
//! lanes of an effect sequencer get the port, once for each type.
class NewPortItem final : public Dataflow::CableDropItem
{
public:
  NewPortItem(
      const PortsModel& node, const Process::Context& ctx, QGraphicsItem* parent);

  //! Even, as that of the ports: both are centered on the same half of a pixel
  static constexpr double size = 14.;
  bool acceptsCable(Process::PortType type, bool toInlet) const override;
  QPointF cableEnd() const override;
  void dropCable(
      const Process::Port& port, std::span<Process::Cable* const> moved) override;

  QRectF boundingRect() const override;
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;

private:
  void mousePressEvent(QGraphicsSceneMouseEvent*) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent*) override;
  void hoverEnterEvent(QGraphicsSceneHoverEvent*) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent*) override;

  const PortsModel& m_node;
  //! Null when the node is not in a graph
  const Model* m_graph{};
  const Process::Context& m_context;
  bool m_hover{};
};

//! The inputs or the outputs of a graph, of a lane, of a pad or of a clip which has
//! none yet: their node without any port, only with its "+".
class EmptyPortsFactory final : public Scenario::NodeBlockFactory
{
  SCORE_CONCRETE("a0b8f0c5-5d3e-4a0e-8a53-1f1d9f3a7c26")
public:
  score::EmptyRectItem*
  make(const IdentifiedObjectAbstract& host, bool inputs, const Process::Context& ctx,
       QGraphicsItem* nodes) const override;
};
}
