#pragma once
#include <QGraphicsItem>
#include <QObject>

#include <score_plugin_scenario_export.h>

namespace Process
{
struct Context;
}
namespace Scenario
{
class IntervalModel;

//! The audio input of an interval, in the header of the slot that has its nodes, or
//! its output in the footer at `x`: as the slot of a layer has those of its process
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
  explicit IntervalPorts(QGraphicsItem* parent);
  template <typename Port>
  void add(const Port& port, const Process::Context& ctx, QPointF pos);
};
}
