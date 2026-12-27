#pragma once
#include <QGraphicsItem>
#include <QObject>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <Process/Dataflow/PortType.hpp>

#include <array>

namespace Dataflow
{
class PortItem;
}
namespace Process
{
struct Context;
class Port;
}
namespace Scenario
{
class IntervalModel;

//! Whether it has cables, an address, or what goes through it stays there
SCORE_PLUGIN_SCENARIO_EXPORT bool isUsed(const Process::Port& port) noexcept;

//! The ports of this type are shown: something in the interval has some, or they are used
SCORE_PLUGIN_SCENARIO_EXPORT
bool showsPorts(const IntervalModel& interval, Process::PortType type);

//! The inputs of an interval, in the header of the slot that has its nodes, or its
//! outputs in the footer at `x`: as the slot of a layer has those of its process
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT IntervalPorts final
    : public QObject
    , public QGraphicsItem
{
public:
  static IntervalPorts* inHeader(
      const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* header);
  static IntervalPorts* inFooter(
      const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* footer, double x);

  QRectF boundingRect() const override { return {}; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }

private:
  IntervalPorts(
      const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* parent,
      bool inputs, QPointF pos);
  template <typename Port>
  Dataflow::PortItem* add(const Port& port);
  void update();

  QPointer<const IntervalModel> m_interval;
  const Process::Context& m_context;
  std::array<Dataflow::PortItem*, 3> m_others{};
  QPointF m_pos;
  bool m_inputs{};
  bool m_pending{};
};
}
