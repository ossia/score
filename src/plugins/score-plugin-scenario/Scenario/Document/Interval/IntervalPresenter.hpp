#pragma once
#include <QRectF>

#include <optional>
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>

#include <score/model/Identifier.hpp>

#include <QPoint>
#include <QPointer>

#include <nano_signal_slot.hpp>
#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace Process
{
struct Context;
class LiveTake;
class LiveTakeSpan;
}
namespace Scenario
{
class IntervalHeader;
class IntervalModel;
class IntervalView;

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalPresenter
    : public QObject
    , public Nano::Observer
{
  W_OBJECT(IntervalPresenter)

public:
  IntervalPresenter(
      ZoomRatio zoom, const IntervalModel& model, IntervalView* view,
      IntervalHeader* header, const Process::Context& ctx, QObject* parent);
  virtual ~IntervalPresenter();
  virtual void updateScaling();
  //! Where the slots start in the view
  virtual double slotsTop() const noexcept { return 0.; }

  bool isSelected() const;

  const IntervalModel& model() const;

  IntervalView* view() const;
  IntervalHeader* header() const { return m_header; }

  virtual void on_zoomRatioChanged(ZoomRatio val);
  ZoomRatio zoomRatio() const { return m_zoomRatio; }

  const std::vector<SlotPresenter>& getSlots() const { return m_slots; }

  const Id<IntervalModel>& id() const;

  const Process::Context& context() const { return m_context; }

  void on_minDurationChanged(const TimeVal&);
  void on_maxDurationChanged(const TimeVal&);

  double on_playPercentageChanged(double t);

  virtual void startSlotDrag(int slot, QPointF) const = 0;
  virtual void stopSlotDrag() const = 0;

  virtual void selectedSlot(int) const = 0;
  virtual void requestSlotMenu(int slot, QPoint pos, QPointF sp) const = 0;

  void updateAllSlots() const;

public:
  void pressed(QPointF arg_1) const
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, pressed, arg_1)
  void moved(QPointF arg_1) const E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, moved, arg_1)
  void released(QPointF arg_1) const
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, released, arg_1)

  void askUpdate() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, askUpdate)
  void heightChanged() E_SIGNAL(
      SCORE_PLUGIN_SCENARIO_EXPORT,
      heightChanged) // The vertical size
  void heightPercentageChanged() E_SIGNAL(
      SCORE_PLUGIN_SCENARIO_EXPORT,
      heightPercentageChanged) // The vertical position

protected:
  //! Where the rack of the box ends in its view: takes being recorded into
  //! the box are shown from there
  virtual double rackBottom() const;
  //! Where a process shows in this box, if it does
  std::optional<QRectF> layerRect(const QObject& process) const;
  //! Where a take which goes in a process is shown, if this process is
  std::optional<QRectF> hostRect(const Process::LiveTake& take) const;
  void layoutLiveTakes();
  //! Once for all the takes added or removed in one pass of the event loop:
  //! a session adds all of its takes at once
  void layoutLiveTakesLater();

  //! A nodal slot was added while the interval is shown: as tall as its nodes
  void fitNewNodalSlot(const SlotId& slot);
  //! The nodal slot of a view fitted to the nodes of `procs` a moment from now,
  //! once the command adding them is done: a new slot as tall as they need, the
  //! canvas zoomed out in one that held nodes already.
  void fitNodalSlot(
      const std::vector<Id<Process::ProcessModel>>& procs, Slot::RackView view,
      bool newSlot);
  void scheduleNodalFit(Slot::RackView view);
  std::optional<SlotId> nodalSlot(Slot::RackView view) const;

  void updateChildren();
  void updateBraces();

  // Process presenters are in the slot presenters.
  const IntervalModel& m_model;

  ZoomRatio m_zoomRatio{};
  IntervalView* m_view{};
  IntervalHeader* m_header{};
  const Process::Context& m_context;

  std::vector<SlotPresenter> m_slots;
  std::vector<QPointer<Process::LiveTakeSpan>> m_liveTakes;
  //! Those the next fit is for
  std::vector<Id<Process::ProcessModel>> m_toFit;
  bool m_liveTakesLayoutPending{};
  bool m_fitScheduled{};
  bool m_fitNewSlot{};
};

template <typename T>
const typename T::view_type* view(const T* obj)
{
  return static_cast<const typename T::view_type*>(obj->view());
}

template <typename T>
typename T::view_type* view(T* obj)
{
  return static_cast<typename T::view_type*>(obj->view());
}

template <typename T>
typename T::view_type& view(const T& obj)
{
  return static_cast<typename T::view_type&>(*obj.view());
}

template <typename T>
typename T::view_type& view(T& obj)
{
  return static_cast<typename T::view_type&>(*obj.view());
}
}
