#pragma once
#include <Process/Scene/Scene.hpp>
#include <Process/TextEditor.hpp>
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/SceneTag.hpp>

#include <Magnetism/MagneticInfo.hpp>

#include <QGraphicsItem>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <score_plugin_scenario_export.h>

#include <memory>
#include <optional>
#include <vector>

class QMenu;
class QMimeData;
namespace Scenario
{
class IntervalModel;

//! "Add scene marker": the scenes of the interval, and a new one, for this date in
//! it.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT
void addSceneMarkerMenu(QMenu& menu, const IntervalModel& interval, TimeVal date);

//! Where the scenes of an interval are, right under its header: in its own view
//! and in its box. Those that have a date start there by themselves; the others are
//! at the right end of what is visible, where they leave those that have one usable.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneRow final
    : public QObject
    , public QGraphicsItem
{
public:
  static constexpr int Type = 90079;
  static constexpr double Height = 15.;

  SceneRow(const IntervalModel& interval, QGraphicsItem* parent);
  ~SceneRow() override;

  //! Whether the box of the interval has one: it has scenes. Folded too.
  static bool shownInBox(const IntervalModel& interval) noexcept;

  int type() const override { return Type; }
  //! Whether the date that is asked to the magnets is for a marker of this
  //! interval: neither itself nor those next to it attract it.
  static bool placesMarkerIn(const IntervalModel& interval) noexcept;
  void setZoomRatio(ZoomRatio ratio);
  //! That of the default duration of the interval, and what is shown in all: in a
  //! box nothing is after its default duration, as for its layers.
  void setWidth(double w, double room = 0.);
  //! How far the interval can play, in what is shown
  double reach() const;

  enum class Part : uint8_t
  {
    None,
    //! Whether the markers are followed
    Power,
    //! Of a marker: plays from it
    Launch,
    //! Of a marker: the rest of it
    Name,
    //! Of the selected marker: what a launch of its scene waits for
    Quantization,
    //! Of the selected marker: removes it
    Remove,
    //! Until the next marker, or before the first one
    Band,
    //! A scene without a date
    Square,
    //! The scenes for which there is no room
    More,
    New
  };
  struct Hit
  {
    Part part{};
    //! Among the markers, or among the scenes for a square
    int index{-1};
    //! Of a square that is open
    SceneTag::Part of{};
    friend bool operator==(const Hit&, const Hit&) noexcept = default;
  };
  Hit hit(QPointF pos) const;
  //! Of the marker, without what is left of its band
  QRectF flagRect(int marker) const;
  //! Until the next one
  QRectF bandRect(int marker) const;
  QRectF launchRect(int marker) const;
  //! Empty if there is no room for it, or if it has a date
  QRectF squareRect(int scene) const;
  QRectF newSceneRect() const;
  //! At the left of what is visible. Empty if there is no room
  QRectF powerRect() const;
  SceneLook look(int marker) const;
  TriggerLook trigger(int scene) const;

  QRectF boundingRect() const override;
  QPainterPath shape() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  SceneTag tag(int marker) const;
  //! Where it is drawn from: its date, or enough before it to stay whole when the
  //! interval ends right after
  double leftOf(int marker) const;
  //! Where the next marker is, or what else ends it
  double endOf(int marker) const;
  //! Of the row, from and to
  std::pair<double, double> visible() const;
  //! It is after all that the interval can play
  bool isOut(int marker) const;
  //! In a box, which ends at the default duration: its scene is among the undated ones
  bool isBeyond(const Process::SceneMarker& marker) const;
  //! Where a marker can be: before the end of the row, which it never plays
  TimeVal within(TimeVal date) const;
  //! Same, once the magnets have moved it
  Process::MagneticInfo attracted(TimeVal date) const;
  Process::MagneticInfo dateAt(double x) const;
  //! As a state that is moved shows what attracts it
  void setSnapLine(const Process::MagneticInfo& at);
  struct Undated;
  //! The part of the row for the scenes that have no date
  const Undated& undated() const;
  SceneLook sceneLook(const Id<Process::Scene>& scene) const;

  //! Only that: update() is for the whole item once something listens to
  //! QGraphicsScene::changed.
  void repaint(const QRectF& r);
  void on_scenesChanged();
  void on_statusChanged();
  void on_positionChanged();
  void updateBlinking();
  //! The marker that started what plays. -1: none, it was launched
  int litMarker() const;
  void refreshTriggers();
  //! f() changes what plays: what is shown differently after it is repainted
  template <typename F>
  void changeLooks(F f);

  void hover(QPointF pos);
  void drag(double x);
  void selectMarker(std::optional<TimeVal> date);
  //! A scene without a date: it opens, with the same signs as a marker
  void selectSquare(std::optional<Id<Process::Scene>> scene);
  void clickSquare(const Hit& at, QPointF pos, QPoint screenPos, QWidget* widget);
  void openQuantizationMenu(
      const Id<Process::Scene>& scene, QPoint screenPos, QWidget* widget);
  //! That of the marker or of the square that is selected
  std::optional<Id<Process::Scene>> selectedScene() const;
  void removeSelected();
  //! -1 if there is none anymore where it was
  int selectedMarker() const;
  void finishDrag();
  void cancelDrag();
  void dragSquare(int scene, QWidget* widget);
  void launch(int scene);
  void playFrom(const Process::SceneMarker& marker);
  void removeMarker(TimeVal date);
  bool takes(const QKeyEvent& event) const;
  void copySelected();
  //! At the mouse, or after the one that is selected
  void paste();
  //! In the marker at this date, or in the square of the scene, which opens
  void typeName(const Id<Process::Scene>& scene, std::optional<TimeVal> date);
  //! Null when that is not what is typed
  Process::TextEditor* typedIn(
      const Id<Process::Scene>& scene, const std::optional<TimeVal>& date) const;
  void openMenu(QPointF pos, QPoint screenPos, QWidget* widget);
  void setOffered(std::optional<TimeVal> date);
  QString help(const Hit& at) const;

  bool eventFilter(QObject* watched, QEvent* event) override;
  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  const IntervalModel& m_interval;
  double m_width{};
  double m_room{};
  ZoomRatio m_ratio{1.};

  struct Dragged
  {
    TimeVal from;
    TimeVal to;
    //! Between the marker and the mouse
    double offset{};
    //! Those of the markers next to it
    std::optional<TimeVal> before, after;
    bool moved{};
  };
  //! Kept as long as nothing it depends on changes
  mutable std::unique_ptr<Undated> m_layout;
  std::optional<Dragged> m_dragged;
  std::optional<Dragged> endDrag();
  Hit m_pressed;
  Hit m_hovered;
  //! The one the keys are for, by its date: as long as the row has the keyboard
  std::optional<TimeVal> m_selected;
  std::optional<Id<Process::Scene>> m_open;
  //! Where the mouse was when it opened: a second click there removes nothing
  std::optional<QPointF> m_openedAt;
  QPointer<Process::TextEditor> m_editor;
  //! Whose name is typed: the scene, and the date of its marker
  std::optional<std::pair<Id<Process::Scene>, std::optional<TimeVal>>> m_typed;
  //! Where a click adds a marker
  std::optional<TimeVal> m_offered;

  //! Where the mouse was last in the row
  double m_mouse{-1.};
  QGraphicsLineItem* m_snapLine{};

  //! It waits for the grid to play from there
  std::optional<TimeVal> m_waitingMarker;
  std::optional<Id<Process::Scene>> m_playing, m_waiting;
  //! See litMarker
  int m_lit{-1};
  //! Those of the scenes, in their order
  std::vector<TriggerLook> m_triggers;
  QTimer m_blinking;
  //! Where the scenes without a date were painted
  QRectF m_undated;
};

//! Asks for the name of a new scene, with a marker at this date if there is one.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT
void askNewScene(const IntervalModel& interval, std::optional<TimeVal> date);

//! What launches a scene of the interval shown, dropped at this date in it: a
//! marker. Returns false if it is something else.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT
bool dropSceneMarker(
    const IntervalModel& interval, TimeVal date, const QMimeData& mime);
}
