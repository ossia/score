#pragma once
#include <Scenario/Document/Interval/IntervalPresenter.hpp>

#include <score_plugin_scenario_export.h>

#include <verdigris>
class QGraphicsItem;
class QObject;
namespace Process
{
class ProcessModel;
class GraphicsShapeItem;
}
class QMimeData;
namespace Scenario
{
class EventModel;
class SlotHeader;
class DefaultHeaderDelegate;
class AddLayerZone;
class SceneRow;
class TemporalIntervalHeader;
class TemporalIntervalView;
struct SlotPresenter;
class NodalIntervalView;
class SCORE_PLUGIN_SCENARIO_EXPORT TemporalIntervalPresenter final
    : public IntervalPresenter
{
  W_OBJECT(TemporalIntervalPresenter)

public:
  using view_type = TemporalIntervalView;
  const auto& id() const
  {
    return IntervalPresenter::id();
  } // To please boost::const_mem_fun

  TemporalIntervalPresenter(
      ZoomRatio zoom, const IntervalModel& viewModel, const Process::Context& ctx,
      bool handles, QGraphicsItem* parentobject, QObject* parent);

  ~TemporalIntervalPresenter() override;

  void updateScaling() override;
  double slotsTop() const noexcept override;
  void updateHeight();

  void on_zoomRatioChanged(ZoomRatio val) override;

  void changeRackState();
  void selectedSlot(int) const override;
  TemporalIntervalView* view() const;
  TemporalIntervalHeader* header() const;

  void requestSlotMenu(int slot, QPoint pos, QPointF sp) const override;
  void requestProcessSelectorMenu(int slot, QPoint pos, QPointF sp) const;

public:
  void intervalHoverEnter() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, intervalHoverEnter)
  void intervalHoverLeave() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, intervalHoverLeave)

private:
  double rackHeight() const;
  //! Without the line of the event that ends it: for all that is in the box
  double innerWidth() const;
  //! Returns whether it came or went.
  bool updateSceneRow();
  void updateAddLayer();
  void on_drop(QPointF pos, const QMimeData& mime);
  double collapsedRackHeight() const;

  void createSlot(int pos, const Slot& slt);
  void createCollapsedSlot(int pos, const Slot& aSlt);

  void createLayer(int slot, const Process::ProcessModel& proc);

  //! Calls f(slot, layer) for each layer that shows a process now: slots are added,
  //! removed and moved, and several can show the same process.
  void forEachLayer(const Process::ProcessModel& proc, auto&& f);
  void updateProcessShape(int slot, LayerData& data);
  void removeLayer(int slot, const Process::ProcessModel& proc);
  //! After layers of the process were removed: another slot can still show it
  void disconnectIfNotShown(const Process::ProcessModel& proc);
  void on_slotRemoved(int pos);
  void updateProcessesShape();
  void updatePositions();
  //! updatePositions, except past the first few calls of a pass of the event
  //! loop: those are laid out once, at the next pass
  void updatePositionsSoon();
  void on_layerModelPutToFront(int slot, const Process::ProcessModel& proc);
  void on_layerModelPutToBack(int slot, const Process::ProcessModel& proc);
  void on_rackChanged();
  void on_processesChanged(const Process::ProcessModel&);
  void on_processRemoving(const Process::ProcessModel&);
  void on_requestOverlayMenu(QPointF);
  void on_rackVisibleChanged(bool);
  void on_defaultDurationChanged(const TimeVal&);

  void on_doubleClick();

  void startSlotDrag(int slot, QPointF) const override;
  void stopSlotDrag() const override;

  void setHeaderWidth(const LayerSlotPresenter& slot, double w) const;
  void setHeaderWidth(const NodalSlotPresenter& slot, double w) const;
  void createNodalSlot();
  //! The nodal slot fitted to the nodes of `procs` a moment from now, once
  //! the command adding them is done: a new slot as tall as they need, one
  //! that held nodes already at least as tall.
  void fitNodalSlot(const std::vector<Id<Process::ProcessModel>>& procs, bool newSlot);
  void scheduleNodalFit();

  //! The processes added since the last fit, for the next one
  std::vector<Id<Process::ProcessModel>> m_toFit;
  int m_layoutsThisPass{};
  bool m_layoutPending{};
  bool m_handles{true};
  bool m_fitScheduled{false};
  bool m_fitNewSlot{false};
};
}
