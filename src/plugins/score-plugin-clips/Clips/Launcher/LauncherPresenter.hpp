#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/Style/Level.hpp>

#include <Clips/Commands/OngoingEdit.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <score/command/Dispatchers/NamedEdit.hpp>
#include <score/selection/Selection.hpp>

#include <QPointer>

#include <score_plugin_clips_export.h>
#include <functional>
#include <optional>
#include <span>
#include <vector>
#include <verdigris>

class QKeyEvent;
class QMimeData;

namespace Clips::Launcher
{
//! Turns what is done with the mouse and the keyboard on a launcher into
//! launches and commands.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT Presenter final : public Process::LayerPresenter
{
  W_OBJECT(Presenter)
public:
  Presenter(
      const Model& launcher, View* view, const Process::Context& ctx, QObject* parent);
  ~Presenter() override;

  static constexpr double recommendedHeight = 260.;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio ratio) override;
  void parentGeometryChanged() override;
  double minimumAloneHeight() const override;

  bool copy() override;
  bool cut() override;
  bool paste() override;
  bool remove() override;
  bool selectAll() override;
  bool deselectAll() override;

  void fillContextMenu(
      QMenu& menu, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

private:
  //! Of the cells where something lands, those whose clip it replaces. `leaving`: whose
  //! clips go elsewhere at the same time
  [[nodiscard]] std::vector<CellIndex> replacedBy(
      std::span<const CellIndex> landing, std::span<const CellIndex> leaving) const;

  enum class Gesture : int8_t
  {
    None,
    //! A clip played as long as the button is down
    Hold,
    Area,
    Move,
    Volume,
    MoveLane,
    MoveScene,
    ScrollLanes,
    ScrollScenes
  };

  //! What a drag from outside can be used for
  struct DraggedKinds
  {
    std::optional<State::Expression> trigger;
    bool state{};
    bool content{};
    //! Among the content: they keep their places
    bool clips{};
  };
  enum class DropOn : int8_t
  {
    Nothing,
    //! A new clip
    Cell,
    ClipTrigger,
    SceneTrigger,
    SceneState,
    //! After what the lane gives, next to the launcher, or in its empty cells
    Lane
  };
  [[nodiscard]] DraggedKinds kindsOf(const QMimeData& mime) const;
  [[nodiscard]] DropOn dropOn(const Hit& h, const DraggedKinds& kinds) const;
  //! False if it is for a cell
  bool dropOnTarget(QPointF pos, const QMimeData& mime);
  void setTrigger(const LauncherClip& clip, const State::Expression& e);
  void dropOnLane(const Id<Clips::Lane>& lane, const QMimeData& mime);
  //! `library`: a source goes next to the launcher too, else it makes a clip
  void addToLane(
      const Id<Clips::Lane>& lane, const std::vector<Dropped>& dropped, bool library);
  //! Asks which process goes after the lane that is selected. False if there is none.
  bool pickForLane();

  void on_pressed(QPointF pos);
  void on_moved(QPointF pos);
  void on_released(QPointF pos);
  void on_doubleClicked(QPointF pos);
  bool on_key(QKeyEvent& ev);
  void on_drag(QPointF pos, const QMimeData& mime);
  void on_drop(QPointF pos, const QMimeData& mime);
  void cancel();
  //! No other edit starts until the gesture ends: it was made for a document
  //! which may not stay so.
  [[nodiscard]] bool editing() const noexcept
  {
    return m_gesture != Gesture::None && m_gesture != Gesture::Hold;
  }

  void press(const LauncherClip& clip);
  void release();
  void launchRow(int row);
  void stopLane(int lane);
  void stopAll();

  //! Goes on out of the view, to a track or to the timeline
  //! With what launches this scene
  void dragOut(
      const CellClips& clips, CellIndex from,
      const std::optional<Id<Process::Scene>>& scene = {});
  void dragVolume(QPointF pos);
  void enterVolume(const Id<Lane>& lane, double gain);

  void setCursor(CellIndex cell, bool extend);
  //! After a change which did not come from here, such as an undo: not on a row
  //! or a lane which went away, and on the clip if a single one is selected.
  void keepCursor();
  //! The header of a lane is what the keys are about.
  void enterLane(int lane);
  //! A header is selected as long as nothing else is
  void followSelection();
  //! Something else is.
  void leaveLane();
  //! The keys come here, not to the title of the process.
  [[nodiscard]] bool hasKeys() const;
  [[nodiscard]] CellClips selectedClips() const;
  [[nodiscard]] CellClips clipsOf(int row) const;
  void select(const CellClips& clips);
  void select(const CellIds& ids);
  void toggle(const LauncherClip& clip);
  void open(const LauncherClip& clip);
  void addScene(int row);
  //! Of what was just added
  void askName(CellIndex cell);
  void afterName(std::function<void()> f);
  //! The scene, if it is its row which is selected
  void duplicateSelected();
  bool removeClips();
  //! All of a scene or of a lane, when it is what is selected
  std::optional<Id<Process::Scene>> selectedScene() const;
  std::optional<Id<Clips::Lane>> selectedLane() const;
  //! A scene or a lane of the clipboard goes after the selected one, else at the end.
  //! @{
  bool canPasteWhole() const;
  bool pasteWhole();
  //! @}
  void addCopyActions(QMenu& menu, CellIndex at);
  //! Of the scene or of the lane that was cut: where it is pasted if none is selected
  CellIndex m_cut;
  //! Of its header
  [[nodiscard]] bool isScene(CellIndex cell) const;
  void duplicateAndSelect(const Id<Process::Scene>& scene);
  void addLane(int index);
  void rename(CellIndex cell);
  void setColor(CellIndex cell, const score::ColorRef& color);
  void toggleIgnoresScenes(const Id<Lane>& lane);
  void pasteIn(std::optional<CellIndex> cell);

  //! One undo step made of several commands. `f` returns the new clips.
  template <typename F>
  void inMacro(F&& f);
  template <typename Cmd, typename F>
  void changeSelected(F&& change);
  void setLoop(bool loop);
  void setMuted(bool muted);
  template <typename F>
  void editLanes(F&& f);

  //! In the tracks next to the launcher, the first row at the start
  void copyToTracks(const CellClips& clips);

  void fillClipMenu(QMenu& menu, const LauncherClip& clip);
  void fillCellMenu(QMenu& menu, CellIndex cell);
  void fillSceneMenu(QMenu& menu, int row);
  void fillLaneMenu(QMenu& menu, int lane);
  void fillColorMenu(QMenu& menu, CellIndex cell);

  const Model& m_launcher;
  View* m_view{};
  OngoingEdit m_edit;
  score::NamedEdit m_named;
  //! Where the clips which are dragged were
  std::vector<CellIndex> m_moved;
  DraggedKinds m_dragged{.content = true};
  std::optional<Id<LauncherClip>> m_held;
  //! Where it was: a preset may replace it
  std::pair<Id<Lane>, Id<Process::Scene>> m_heldCell;
  Process::LevelDrag m_volume;
  QPointF m_origin;
  CellIndex m_from;
  CellIndex m_cursor;
  //! What was selected with the scene that the inspector is about
  //! Before the press which opens the menu
  std::optional<Selection> m_selectedBefore;
  std::optional<Selection> m_shownWith;
  //! How many lanes and rows there were at the last change
  CellIndex m_size;
  Gesture m_gesture{Gesture::None};
  bool m_dragging{};
  bool m_toggled{};
  //! Pressed with Ctrl: selects one more, unless it is dragged.
  bool m_ctrlPressed{};
  //! What is dragged stays: known when the drag starts.
  bool m_copies{};
};
}
