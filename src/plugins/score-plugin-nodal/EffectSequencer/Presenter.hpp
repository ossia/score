#pragma once
#include <Process/LayerPresenter.hpp>

#include <EffectSequencer/Model.hpp>

#include <nano_observer.hpp>

namespace EffectSequencer
{
class View;

//! How well a process suits a new lane: best when it gives back a type that it
//! takes and that the sequencer has already.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT int
suitsLane(const Model& model, const Process::Descriptor& d);

//! Shown alone, the graph of the selected lane is under the grid.
class SCORE_PLUGIN_NODAL_EXPORT Presenter final
    : public Process::LayerPresenter
    , public Nano::Observer
{
public:
  Presenter(
      const Model& model, View* view, const Process::Context& ctx, QObject* parent);
  ~Presenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;
  void setAlone() override;
  double minimumAloneHeight() const override;

  void fillContextMenu(
      QMenu&, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

  //! On the selected steps, or else the selected lane, as long as the grid is what
  //! has the keyboard. While the mouse edits something they do nothing.
  bool copy() override;
  bool cut() override;
  bool paste() override;
  bool remove() override;
  //! On the name of a lane: its effect, as in the object tree
  [[nodiscard]] const Process::ProcessModel& selectedAt(QPointF pos) const override;
  bool selectAll() override;
  bool deselectAll() override;

  //! What shows the graph of the selected lane, when shown alone.
  Process::LayerPresenter* graphPresenter() const noexcept { return m_graph; }

private:
  void onDrop(const QPointF& pos, const QMimeData& mime);
  void copyLane(int32_t id);
  //! The graph of the lane, in full view.
  void open(int32_t lane);
  void rename(int32_t lane);
  void duplicate(int32_t lane);
  void toggleBypass(int32_t lane);
  //! A tab of the patterns: see Scenario::patternTabs
  void selectTab(int n);
  //! Its scene, or its pattern if it has none
  void launchTab(int n);
  void addTab();
  void renameTab(int n);
  int shownTab() const;
  void saveLaneToLibrary(int32_t lane);
  void pickEffect(int index);
  //! Nothing for 0: it was not made.
  void showNewLane(int32_t id);
  void fillStepMenu(QMenu& menu, int32_t lane, int step);
  void fillLaneMenu(QMenu& menu, int32_t lane);
  //! For the selected steps, else those of the lane; `step` is where it was
  //! clicked, or -1.
  void fillStepsMenu(QMenu& menu, int index, int step);
  void copySteps(int32_t lane) const;
  static std::optional<Pattern> copiedSteps();
  void copyPattern(int n) const;
  std::optional<Pattern> copiedPattern() const;
  void pastePattern(int after);
  void clearPattern(int n);
  void removePattern(int n);
  struct CopiedLane
  {
    Process::Preset preset;
    QByteArray steps;
  };
  std::optional<CopiedLane> copiedLane() const;
  //! In each lane from the step at that time, see View::timeOf
  void pasteSteps(const Pattern& steps, int index, double time);
  void clearSelected();
  //! Not a step of the history without a change
  void submitPatterns(std::vector<Pattern> patterns);
  void fillEffectMenu(QMenu& menu, int index);
  void fillCutMenu(QMenu& menu, int index);
  void fillGridMenu(QMenu& menu);
  template <typename F>
  void editLane(int32_t id, F f);
  //! What they add goes at this place, -1 for the end.
  void fillAddMenu(QMenu& menu, int index);
  void fillPatternMenu(QMenu& menu, int n);
  void duplicatePattern(int n);
  void addEmptyPattern(int after);
  void insertPattern(int n, Pattern p);
  //! Edits the steps of a lane in the current pattern.
  template <typename F>
  auto laneEdit(int32_t id, F f);
  void showGraph();
  void hideGraph();
  void onChildRemoving(const Process::ProcessModel&);
  //! The name of a lane is the one of its first effect.
  void watchEffects(Process::ProcessModel& graph);
  void onEffectAdded(Process::ProcessModel& effect);
  void onEffectsChanged(const Process::ProcessModel&);
  void layoutGraph();

  const Model& m_model;
  View* m_view{};
  //! Of the tab chosen last
  std::optional<Id<Process::Scene>> m_scene;
  Process::LayerView* m_graphView{};
  Process::LayerPresenter* m_graph{};
  //! The one m_graph shows.
  const Process::ProcessModel* m_shown{};
  //! Of the lane that was cut: where it is pasted if none is selected
  int m_cutAt{-1};
  Process::ShownPattern::Hold m_patternHeld;
  bool m_alone{};
};
}
