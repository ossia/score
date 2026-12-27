#pragma once
#include <QPointer>
#include <Scenario/Document/Interval/FullView/IntervalRow.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>

#include <Magnetism/MagneticInfo.hpp>

#include <score/selection/SelectionDispatcher.hpp>

#include <verdigris>

#include <optional>
namespace Process
{
class DefaultHeaderDelegate;
}
class QMimeData;
namespace Scenario
{
//! Space kept above the full view interval, for the time signature bar.
inline constexpr double FullViewTopMargin = 24.;
//! What the scene of a full view has above and below the interval's view.
inline constexpr double FullViewSceneMargin = 40.;

namespace Settings
{
class Model;
}
class MusicalGrid;
class SlotView;
class SlotHandle;
class AddLayerZone;
class EmptyPlace;
class NodalIntervalView;
class SceneRow;
class SnapLine;
struct Timebars;
class UnplayedParts;
class SCORE_PLUGIN_SCENARIO_EXPORT FullViewIntervalPresenter final
    : public IntervalPresenter
{
  W_OBJECT(FullViewIntervalPresenter)

public:
  using view_type = FullViewIntervalView;

  FullViewIntervalPresenter(
      ZoomRatio zoom, const IntervalModel& viewModel, const Process::Context& ctx,
      QGraphicsItem* parentobject, QObject* parent);

  ~FullViewIntervalPresenter() override;

  void updateHeight();
  void on_zoomRatioChanged(ZoomRatio val) override;

  Process::MagneticInfo magneticPosition(const QObject* obj, TimeVal t) const noexcept;
  void showMagnetism(const QObject* obj, const Process::MagneticInfo& at);

  const std::vector<SlotPresenter>& getSlots() const { return m_slots; }
  double on_playPercentageChanged(double t);
  //! Where the slot of a process is in the scene. Empty if it has none.
  [[nodiscard]] QRectF slotRect(const Process::ProcessModel& proc) const;

  MusicalGrid& grid() const noexcept;

  void on_visibleRectChanged(QRectF);

  void setSnapLine(TimeVal t, bool enabled);
  //! Also when the view is moved: the row of what plays the interval stays in sight
  void placeRows();

  //! Above the interval's view: the ruler
  double topMargin() const noexcept;
  double slotsTop() const noexcept override;
  //! Null without scenes
  SceneRow* sceneRow() const noexcept { return m_sceneRow; }
  //! Null when what holds the interval has none for it
  IntervalRow* playedRow() const noexcept { return m_playedRow; }
  //! Something dropped on the ruler, in the scene. Returns whether it is taken.
  bool dropOnRuler(QPointF scenePos, const QMimeData& mime);

  /**
   * Shows only @p proc, as its full view (LayerFactory::makeFullView), its
   * height following setSoloHeight: the process alone in the main view.
   * Null shows the interval's full-view slots again.
   */
  void setSolo(const Process::ProcessModel* proc);
  const Process::ProcessModel* solo() const noexcept { return m_solo; }
  //! For a hosted process shown alone: how far it is in its own time, as a
  //! fraction of the interval's duration. nullopt for anything else.
  std::optional<double> soloPlayPercentage() const noexcept;
  void setSoloHeight(double h);
  //! What holds the interval plays a part of it: the slots whose height was never
  //! changed share this one.
  void shareHeight(double h);

private:
  void updateTimeBars();
  void updateSceneRow();
  void updateSceneRowWidth();
  void placePlayedRow();
  void updateSharedHeight();
  void startSlotDrag(int slot, QPointF) const override;
  void stopSlotDrag() const override;

  void requestSlotMenu(int slot, QPoint pos, QPointF sp) const override;
  void updateScaling() override;
  double rackBottom() const override;
  void selectedSlot(int) const override;

  void on_modeChanged(IntervalModel::ViewMode);
  void on_defaultDurationChanged(const TimeVal&);
  void on_guiDurationChanged(const TimeVal&);
  void
  on_guiDurationChanged(LayerSlotPresenter& slot, double gui_width, double def_width);
  void
  on_guiDurationChanged(NodalSlotPresenter& slot, double gui_width, double def_width);
  void createSlot(int pos, const FullSlot& slt);
  void
  setupSlot(LayerSlotPresenter& slot, const Process::ProcessModel& proc, int slot_i);
  void setupSlot(NodalSlotPresenter& slot, int slot_i);
  void updateProcessShape(int slot);
  void updateProcessShape(LayerData& layer, const LayerSlotPresenter& pres);
  void updateProcessShape(LayerSlotPresenter& slot, int idx);
  void updateProcessShape(NodalSlotPresenter& slot, int idx);
  void on_slotRemoved(int);

  void updateProcessesShape();
  void updatePositions();
  //! After a slot is added or removed: positions and height only
  void updateSlotPositions();
  void updateVerticalPositions();
  //! The slot that shows a process, wherever it is now
  LayerSlotPresenter* layerSlotOf(const Process::ProcessModel& proc) noexcept;

  double rackHeight() const;
  void on_rackChanged();

  // NodalIntervalView* m_nodal{};
  QRectF m_sceneRect{};

  Timebars* m_timebars{};
  SceneRow* m_sceneRow{};
  SnapLine* m_snapLine{};
  IntervalRow* m_playedRow{};

  MusicalGrid* m_grid{};
  //! Parent interval providing the grid's time signatures; its changes redraw
  //! the grid.
  const IntervalModel* m_metricsModel{};
  QMetaObject::Connection m_metricsConnection;

  const Scenario::Settings::Model& m_settings;

  void updateEmptyPlace();
  //! What is seen of the interval
  [[nodiscard]] QRectF shownPart() const;
  void on_drop(QPointF pos, const QMimeData& mime);
  void pickProcessToAdd();
  EmptyPlace* m_emptyPlace{};
  AddLayerZone* m_addLayer{};

  void updateUnplayed();
  [[nodiscard]] std::vector<IntervalRow::SlotArea> layerAreas() const;
  UnplayedParts* m_unplayed{};

  double slotHeight(const LayerData& ld) const noexcept;
  void createSoloSlot();
  QPointer<const Process::ProcessModel> m_solo;
  double m_soloHeight{300.};
  double m_heightToShare{};
};
}
