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

//! The audio input and output of an interval, in the header of the slot that has its
//! nodes, as the header of a layer has those of its process
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT IntervalPorts final
    : public QObject
    , public QGraphicsItem
{
public:
  IntervalPorts(
      const IntervalModel& interval, const Process::Context& ctx, QGraphicsItem* header);

  QRectF boundingRect() const override { return {}; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }
};
}
