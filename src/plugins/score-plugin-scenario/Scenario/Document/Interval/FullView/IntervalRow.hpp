#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/ZoomHelper.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QGraphicsItem>
#include <QObject>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace Scenario
{
class IntervalModel;

//! In the ruler of an interval in its own view, right over its line: how what holds
//! this interval plays it.
class SCORE_PLUGIN_SCENARIO_EXPORT IntervalRow
    : public QObject
    , public QGraphicsItem
{
public:
  static constexpr double Height = 14.;

  explicit IntervalRow(QGraphicsItem* parent);
  ~IntervalRow() override;

  //! In the dates of the interval
  virtual void setZoomRatio(ZoomRatio ratio) = 0;
  virtual void setWidth(double width) = 0;
  //! It is over something else than the ruler: once the slots are scrolled, or over
  //! the nodes, where it also stands for the line.
  virtual void setFloating(bool floating) = 0;
  //! In the dates of the interval too: up to where it is played
  [[nodiscard]] virtual TimeVal lastDate() const = 0;

  //! What is under the row, in the coordinates of its parent
  struct SlotArea
  {
    QRectF rect;
    //! The one in front. None for the nodes, over which nothing is drawn.
    QPointer<Process::LayerPresenter> layer;
  };
  virtual void setSlots(std::vector<SlotArea> areas);
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalRowFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(IntervalRowFactory, "6f1f4c5e-0f0c-4d0c-8f7e-3f3c0a7c2b1d")
public:
  ~IntervalRowFactory() override;
  //! Null if there is nothing to show for it
  [[nodiscard]] virtual IntervalRow*
  make(const IntervalModel& interval, QGraphicsItem* parent) const = 0;
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalRowFactoryList final
    : public score::InterfaceList<IntervalRowFactory>
{
public:
  ~IntervalRowFactoryList() override;
  [[nodiscard]] IntervalRow*
  make(const IntervalModel& interval, QGraphicsItem* parent) const;
};
}
