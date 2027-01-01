#pragma once
#include <Process/FullViewIcon.hpp>
#include <Process/LayerView.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/SceneFlag.hpp>
#include <Scenario/Document/Interval/TriggerMark.hpp>

#include <Clips/ClipGraphs.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QColor>
#include <QIcon>
#include <QPointer>
#include <QTimer>

#include <nano_observer.hpp>

#include <functional>
#include <optional>
#include <score_plugin_clips_export.h>
#include <vector>
#include <verdigris>

namespace Process
{
class Port;
class ThumbnailPainterList;
struct Context;
}

namespace Clips::Launcher
{
//! What can be under the mouse
enum class Spot : int8_t
{
  Nothing,
  //! A clip, or an empty cell
  Cell,
  LaunchClip,
  //! Of a clip that plays, where there is room for both
  StopClip,
  //! The square of an empty cell
  StopHere,
  Scene,
  LaunchScene,
  AddScene,
  Lane,
  //! The sign of one of its ports
  LanePort,
  //! Whether the scenes start and stop it
  IgnoreScenes,
  Volume,
  StopLane,
  AddLane,
  StopAll,
  Record,
  //! Whether it follows the scenes, if there are some
  FollowScenes,
  //! The corner: what the launched scenes wait for
  Quantization,
  ScrollLanes,
  ScrollScenes
};

//! An arrow that goes through the line of paintQuantization()
void paintIgnoresScenes(QPainter& p, QPointF topLeft, const QColor& color);

struct Hit
{
  Spot spot{Spot::Nothing};
  //! Can be past the lanes and the scenes there are
  CellIndex at;
  LauncherClip* clip{};
  const Process::Port* port{};
};

/**
 * @brief The grid of a launcher, in a single item.
 *
 * Lanes are rows, as the tracks, and scenes are columns: time goes to the right.
 * The `row` of a CellIndex is the index of a scene. There is a lane and a scene
 * more than there are, to drop and add things in. When it does not fit it
 * scrolls, under the headers.
 */
class SCORE_PLUGIN_CLIPS_TEST_EXPORT View final
    : public Process::LayerView
    , public Scenario::AddsProcesses
    , public Nano::Observer
{
  W_OBJECT(View)
public:
  View(const Model& launcher, const Process::Context& ctx, QGraphicsItem* parent);
  ~View() override;

  [[nodiscard]] const Model& launcher() const noexcept { return m_launcher; }
  //! As of the last refresh()
  [[nodiscard]] const CellMap& cells() const noexcept { return m_cells; }

  [[nodiscard]] Hit hit(QPointF pos) const;
  //! The clips in an area, or whose cells are
  [[nodiscard]] CellClips clipsIn(const QRectF& area) const;

  //! Where things are, for the headers -1 as a lane or a row
  [[nodiscard]] QRectF rect(CellIndex i) const;
  [[nodiscard]] QRectF rect(Spot spot, CellIndex i = {}) const;
  //! The cell at a point, even outside of the grid
  [[nodiscard]] CellIndex nearest(QPointF pos) const;

  //! All the grid is always visible: the cells are as small as this needs.
  void setFitted(bool fitted);

  //! The height for which all the lanes are visible
  [[nodiscard]] double contentHeight() const;

  //! What the model or its execution shows changed
  void refresh();
  //! The status of the launcher changed.
  void showStatus();
  //! The status of the scenes of the interval changed.
  void showSceneStatus();
  void showContents();
  void showSceneWait();
  //! What is launched is recorded, or not anymore.
  void showRecording();
  //! What the scenes wait for changed.
  void showQuantization();
  //! The triggers of the clips and of the scenes may be in another state.
  void showTriggers();
  [[nodiscard]] Scenario::TriggerLook trigger(CellIndex cell) const;
  //! Where the mark of a trigger is
  [[nodiscard]] QRectF triggerRect(CellIndex cell) const;
  //! A lane of -1 is a scene.
  void setGhosts(std::vector<CellIndex> ghosts, std::vector<CellIndex> replaced = {});
  [[nodiscard]] const std::vector<CellIndex>& ghosts() const noexcept
  {
    return m_ghosts;
  }
  void setArea(std::optional<QRectF> area);
  void setCursorCell(std::optional<CellIndex> cell);
  [[nodiscard]] std::optional<CellIndex> cursorCell() const noexcept { return m_cursor; }
  //! Whether the scene or the lane where the cursor is is selected
  void setHeaderSelected(bool selected);
  //! The lane whose volume is being dragged: it is told instead of its name.
  void setVolumeShown(std::optional<int> lane);
  void showCell(CellIndex cell);
  void scrollBy(QPointF pixels);
  //! @{ From where the mouse pressed one of the scroll bars
  void holdScrollBar(Spot bar, QPointF pos);
  void dragScrollBar(Spot bar, QPointF pos);
  //! @}

  //! Types the name of a scene, of a lane or of a clip in its place, which it
  //! follows.
  void edit(CellIndex cell, const QString& text, std::function<void(QString)> done);
  [[nodiscard]] QRectF nameRect(CellIndex cell) const;
  //! What the name is on
  [[nodiscard]] QColor ground(CellIndex cell) const;
  //! Of a name
  [[nodiscard]] Process::TextEditor* editor() const noexcept { return m_editor; }

  void rightPressed(QPointF pos) E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, rightPressed, pos)
  //! Neither the mouse nor the keyboard say anymore when what is held is released.
  //! @{
  void ungrabbed() E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, ungrabbed)
  void unfocused() E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, unfocused)
  //! @}
  //! False if the key was not used
  std::function<bool(QKeyEvent&)> onKey;
  //! Tab. False if it is not for the launcher.
  std::function<bool()> onAddProcess;
  bool addProcessAt(QPointF scenePos) override;

private:
  void on_clipRemoved(const LauncherClip& clip);
  //! The color of what it sends; none if it is nothing
  [[nodiscard]] std::optional<QColor>
  messagesOf(const Scenario::StateModel& state) const;

  //! What is at the start or at the end of a clip
  struct Side
  {
    Scenario::TriggerLook trigger{Scenario::TriggerLook::None};
    bool condition{};
    bool empty() const noexcept
    {
      return trigger == Scenario::TriggerLook::None && !condition;
    }
    bool operator==(const Side&) const noexcept = default;
  };
  struct Sides
  {
    Side start, end;
    bool operator==(const Sides&) const noexcept = default;
  };
  struct Layout
  {
    double left{}, header{}, top{}, bottom{};
    //! Of the scroll bar at the left of the lanes
    double bar{};
    //! Height of a lane, width of a scene, and of what comes after the last ones
    double lane{}, addLane{}, scene{}, addScene{};
    int lanes{}, scenes{};
    //! With the new ones there is room for
    int shownScenes{};
    bool compact{};
  };
  [[nodiscard]] Layout layout() const;
  [[nodiscard]] double pinned() const;
  //! What is on the screen, from there
  [[nodiscard]] double shownWidth(double left) const;
  //! Where it goes out of sight
  [[nodiscard]] double shownRight() const;
  struct ScrollBar
  {
    QRectF track, handle;
  };
  //! Empty if there is nothing to scroll
  [[nodiscard]] ScrollBar scrollBar(Spot spot) const;
  [[nodiscard]] QPointF maxScroll(const Layout& l) const;
  [[nodiscard]] QRectF rect(const Layout& l, CellIndex i) const;
  [[nodiscard]] QRectF sceneRect(int index) const;
  //! The line of the name, and the width of what is before the signs of the ports
  [[nodiscard]] std::pair<QRectF, double> laneLine(int index) const;
  [[nodiscard]] const Process::Port* portAt(int lane, QPointF pos) const;
  [[nodiscard]] bool hasNote(int index) const noexcept;

  [[nodiscard]] bool hasStop(const LauncherClip& clip, const QRectF& cell) const;
  //! Of its name, after what is at its left
  [[nodiscard]] QRectF titleIn(const LauncherClip& clip, const QRectF& cell) const;
  [[nodiscard]] Sides sidesOf(const LauncherClip* clip) const;
  //! The cell of a clip, without its sides
  [[nodiscard]] QRectF inside(const LauncherClip* clip, const QRectF& cell) const;
  //! A scene of the interval, over its column
  [[nodiscard]] Scenario::SceneFlag flag(int index) const;

  void paint_impl(QPainter* painter) const override;
  void paintClip(
      QPainter& p, const LauncherClip& clip, const Lane& lane, const LaneStatus& status,
      bool pending, const QRectF& r) const;
  bool paintContent(
      QPainter& p, const LauncherClip& clip, const Process::GridStyle::Tint& tint,
      const QRectF& r) const;
  void paintEmpty(
      QPainter& p, const Lane& lane, const Row& row, bool hovered, const QRectF& r) const;
  void paintLane(QPainter& p, const Lane& lane, int index, const QRectF& r) const;
  void paintScene(QPainter& p, const Row& row, const QRectF& r) const;
  void paintSide(
      QPainter& p, const QRectF& r, const Side& side, const QColor& ground,
      const QColor& color) const;
  //! Of what it plays, for the middle of its line
  [[nodiscard]] ossia::small_vector<QIcon, 3>
  iconsOf(const LauncherClip& clip, const QRectF& cell) const;
  //! At the right of a cell, for a clip that has images. Empty if there is no room.
  [[nodiscard]] QRectF pictureOf(const LauncherClip& clip, const QRectF& cell) const;
  void paintPicture(QPainter& p, const LauncherClip& clip, const QRectF& r) const;
  //! Once what is not there yet may be
  void paintAgain() const;
  //! How long it is, in bars, where there is room for it: at the right of its name, or
  //! `alone`
  [[nodiscard]] std::optional<std::pair<QString, double>> lengthIn(
      const QRectF& room, const LauncherClip& clip, const QFontMetrics& font,
      bool alone) const;
  //! What is left for the name of a clip in its title
  [[nodiscard]] QRectF nameIn(
      const QRectF& cell, const LauncherClip& clip, const LaneStatus& status,
      const QFontMetrics& font) const;
  //! The clip whose title is pointed at
  [[nodiscard]] std::optional<Process::TitleLine> title() const;

  [[nodiscard]] const std::vector<Row>& rows() const noexcept { return m_cells.rows(); }
  void findTriggers();
  //! In the item and in the help panel, for what is under the mouse
  void showHelp();
  void redraw(const QRectF& r);
  [[nodiscard]] score::ButtonTile tile(bool hovered) const noexcept;
  [[nodiscard]] CellIndex editedCell() const;
  void placeEditor();
  //! Its name is being typed, and drawn as such
  [[nodiscard]] bool isTyped(CellIndex cell) const;
  void paintTyped(QPainter& p) const;
  void updateBlinking();
  [[nodiscard]] std::optional<Id<Process::Scene>> pendingScene() const;
  void redrawPending(const Id<Process::Scene>& scene);
  [[nodiscard]] QString help(const Hit& h) const;
  [[nodiscard]] QString spotHelp(const Hit& h) const;
  [[nodiscard]] QString triggerHelp(const Hit& h) const;
  [[nodiscard]] QString noteHelp(const Hit& h) const;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void wheelEvent(QGraphicsSceneWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool sceneEvent(QEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;

  const Model& m_launcher;
  const Process::Context& m_context;
  const Process::ThumbnailPainterList& m_painters;
  mutable ClipGraphs m_graphs;
  //! Of the states at the ends of the clips which send something
  mutable ossia::hash_map<const Scenario::StateModel*, QColor> m_messages;
  CellMap m_cells;
  std::vector<LaneStatus> m_status;
  //! In the last status
  bool m_lit{};
  //! Of the rows, and of the clips by their ids
  std::vector<Scenario::TriggerLook> m_sceneTriggers;
  ossia::flat_map<int32_t, Sides> m_clipSides;
  std::vector<CellIndex> m_ghosts;
  //! Those whose clip goes away for what is dropped
  std::vector<CellIndex> m_replaced;
  std::optional<QRectF> m_area;
  std::optional<CellIndex> m_cursor;
  std::optional<int> m_volume;
  QString m_quantization;
  double m_rate{};
  QPointer<Process::TextEditor> m_editor;
  std::pair<std::optional<Id<Lane>>, std::optional<Id<Process::Scene>>> m_edited;
  QMetaObject::Connection m_scrolled;
  QTimer m_blinking;
  QPointF m_scroll;
  //! In the handle of the scroll bar that is held
  QPointF m_grab;
  double m_bar{1.};
  //! Where the mouse is
  std::optional<QPointF> m_mouse;
  Hit m_hovered;
  Process::FullViewIcon m_open;
  mutable bool m_refreshing{};
  bool m_dropsContent{};
  bool m_headerSelected{};
  bool m_fitted{};
  //! What is dragged over it can go in the empty cells.
  bool m_fits{};
  //! What is dragged over it is a preset for the whole launcher.
  bool m_presetOver{};
};
}
