#pragma once
class QHBoxLayout;
class QVBoxLayout;
#include <Process/Dataflow/AutoScrollableView.hpp>

#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioScene.hpp>
#include <Scenario/Document/TimeRuler/TimeRuler.hpp>
#include <Scenario/Document/TimeRuler/TimeRulerGraphicsView.hpp>

#include <score/graphics/ArrowDialog.hpp>
#include <score/graphics/GraphicsProxyObject.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/tools/Events.hpp>
#include <score/widgets/MimeData.hpp>

#include <ossia/detail/flat_set.hpp>

#include <QGraphicsView>
#include <QMimeData>
#include <QPoint>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <verdigris>

#include <functional>
#include <optional>

class QGraphicsView;
class QObject;
class QWidget;
class QFocusEvent;
class QGraphicsScene;
class QKeyEvent;
class QPainterPath;
class QResizeEvent;
class QSize;
class QWheelEvent;
class SceneGraduations;

namespace score
{
struct DocumentContext;
struct GUIApplicationContext;

class BackgroundRenderer;
}

class QToolBar;
namespace Scenario
{
class SceneLaunchBar;
class VerticalMinimap;
class OverviewButton;
class AddressBarWidget;
class Minimap;
class ScenarioScene;
class IntervalDurations;
class IntervalView;
class TimeRuler;
class ScenarioDocumentView;
class SCORE_PLUGIN_SCENARIO_EXPORT ProcessGraphicsView final
    : public QGraphicsView
    , public Dataflow::AutoScrollableView
{
  W_OBJECT(ProcessGraphicsView)
public:
  ProcessGraphicsView(
      const score::GUIApplicationContext& ctx, QGraphicsScene* scene, QWidget* parent);
  ~ProcessGraphicsView() override;

  void scrollHorizontal(double dx);
  QRectF visibleRect() const noexcept;

  /**
   * @brief How the content is moved when something (a cable being dragged
   * against the edge) asks to reveal more of it.
   *
   * Set by the central display in charge: the nodal canvas pans its node
   * container, the timeline grows past its end. Without one, the scroll bars
   * move, which only goes as far as the current scene rect.
   */
  std::function<bool(QPoint)> autoScrollHandler;
  bool autoScrollBy(QPoint delta) override;

  QPointer<score::ArrowDialog> currentPopup{};

  IntervalDurations* currentTimebar{};
  //! Where the play line is, as a fraction of currentView, when it is not
  //! currentTimebar's: a hosted process shown alone plays in its own time.
  std::function<std::optional<double>()> timebarPercentage;
  QPointer<IntervalView> currentView{};

  score::BackgroundRenderer* currentBackground{};
  bool timebarPlaying{};
  bool timebarVisible{};
  //! Where the play line is in the scene, when there is one.
  std::optional<double> timebarX() const noexcept;
  //! Moves the line that is drawn there, and has both places painted again.
  void updateTimebar();

public:
  void drawForeground(QPainter* painter, const QRectF& rect) override;
  void sizeChanged(const QSize& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sizeChanged, arg_1)
  void scrolled(int arg_1) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, scrolled, arg_1)
  void focusedOut() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, focusedOut)
  void horizontalZoom(QPointF pixDelta, QPointF pos)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, horizontalZoom, pixDelta, pos)
  void verticalZoom(QPointF pixDelta, QPointF pos)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, verticalZoom, pixDelta, pos)

  void visibleRectChanged(QRectF r)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, visibleRectChanged, r)
  void dropRequested(QPoint pos, const QMimeData* mime)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, dropRequested, pos, mime)
  void emptyContextMenuRequested(QPoint pos)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, emptyContextMenuRequested, pos)

  void dropStarted() W_SIGNAL(dropStarted);
  void dropFinished() W_SIGNAL(dropFinished);

  void mousePress(QMouseEvent* p) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, mousePress, p);
  void mouseMove(QMouseEvent* p) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, mouseMove, p);
  void mouseRelease(QMouseEvent* p)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, mouseRelease, p);
  void hoverEnter(QHoverEvent* p) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, hoverEnter, p);
  void hoverMove(QHoverEvent* p) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, hoverMove, p);
  void hoverLeave(QHoverEvent* p) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, hoverLeave, p);
  void keyPress(QKeyEvent* e) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, keyPress, e);
  //! Tab was pressed: a process is to be added
  void addProcessRequested() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, addProcessRequested);
  void keyRelease(QKeyEvent* e) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, keyRelease, e);
  void tabletMove(QTabletEvent* e) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, tabletMove, e);

private:
  void resizeEvent(QResizeEvent* ev) override;
  void scrollContentsBy(int dx, int dy) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  bool event(QEvent*) override;

  void hoverEnterEvent(QHoverEvent* event);
  void hoverMoveEvent(QHoverEvent* event);
  void hoverLeaveEvent(QHoverEvent* event);

  void checkAndRemoveCurrentDialog(QPoint pos);
  void drawBackground(QPainter* painter, const QRectF& rect) override;
  const score::GUIApplicationContext& m_app;

  std::chrono::steady_clock::time_point m_lastwheel;
  ossia::flat_set<Qt::MouseButton> m_press_release_chain{};
  std::vector<score::BackgroundRenderer*> m_globalRenderers;
  std::optional<double> m_drawnTimebar;
  bool m_opengl{false};

  friend class ScenarioDocumentView;
};

class SCORE_PLUGIN_SCENARIO_EXPORT ScenarioDocumentView final
    : public score::DocumentDelegateView
{
  W_OBJECT(ScenarioDocumentView)

public:
  ScenarioDocumentView(const score::DocumentContext& ctx, QObject* parent);
  ~ScenarioDocumentView() override;

  QWidget* getWidget() override;

  BaseGraphicsObject& baseItem() { return *m_baseObject; }

  ScenarioScene& scene() { return m_scene; }

  ProcessGraphicsView& view() { return *m_view; }

  qreal viewWidth() const;

  QGraphicsView& rulerView() { return *m_timeRulerView; }

  TimeRulerBase& timeRuler() { return *m_timeRuler; }

  Minimap& minimap() { return *m_minimap; }
  //! Beside the timeline, in place of its vertical scroll bar
  VerticalMinimap& verticalMinimap();
  //! After the end of the minimap
  OverviewButton& extendButton() { return *m_extendButton; }
  OverviewButton& fitButton() { return *m_fitButton; }

  //! Path of the displayed interval, shown in the document's navigation bar
  AddressBarWidget& addressBar() { return *m_addressBar; }

  QRectF viewportRect() const;
  QRectF visibleSceneRect() const;

  void showRulers(bool);
  //! Without the overviews
  void showTimeRuler(bool);
  //! The column of the timeline's tools, on the left of the score
  QToolBar& timelineTools() { return *m_tools; }
  //! Over the nodes of an interval
  SceneLaunchBar& sceneBar() { return *m_sceneBar; }
  //! Below them, in the timeline and the nodes
  QToolBar& zoomTools() { return *m_zoom; }
  //! Widgets above and beside the view, for the full view of a process;
  //! nulls remove them. The view takes ownership.
  void setFullViewWidgets(QWidget* top, QWidget* side);
  void ready() override;

  void zoom(double zx, double zy);
  void scroll(double dx, double dy);

  void addBackgroundRenderer(score::BackgroundRenderer*);
  void removeBackgroundRenderer(score::BackgroundRenderer*);
  score::BackgroundRenderer* activeBackgroundRenderer() const noexcept override;
  void updateBackgroundMode();

  void elementsScaleChanged(double arg_1) W_SIGNAL(elementsScaleChanged, arg_1);
  void setLargeView() W_SIGNAL(setLargeView);
  //! Zoom in (> 0) or out (< 0) from the keyboard: the minimap of the
  //! timeline, or the node view when it is shown.
  void keyboardZoom(int direction) W_SIGNAL(keyboardZoom, direction);
  void timeRulerChanged() W_SIGNAL(timeRulerChanged);
  void requestTransport(QPointF pt) W_SIGNAL(requestTransport, pt);

private:
  void timerEvent(QTimerEvent* event) override;
  // Orphaned by CentralViewStack::releaseMainView on document close, after
  // which we are its only owner; deleted by Qt first if the window goes down
  // with the document still in it. QPointer covers both.
  QPointer<QWidget> m_widget;
  const score::DocumentContext& m_context;
  ScenarioScene m_scene;

  // The three views below are put into m_widget's layout, which REPARENTS
  // them: Qt then deletes them through ~QWidget's deleteChildren(). As
  // by-value members that would be `delete` on an address inside this object,
  // which is not a heap allocation -- the same defect the scenes and the base
  // item have to avoid.
  //
  // Heap-allocated, they are Qt's to delete, and QPointer means we can also
  // delete them ourselves in ~ScenarioDocumentView for the OTHER teardown
  // order (a document closed with removeTab orphans the widget, so nothing
  // Qt-side ever deletes it) without risking a double free. Deleting them in
  // the destructor BODY also keeps the original ordering guarantee: a view
  // dies before the by-value scene it renders.
  QPointer<ProcessGraphicsView> m_view;
  //! Children of m_widget: above the rulers, and right of the view.
  QPointer<QWidget> m_fullViewTop;
  QPointer<QWidget> m_fullViewSide;
  QVBoxLayout* m_mainColumn{};
  SceneLaunchBar* m_sceneBar{};
  QHBoxLayout* m_viewRow{};
  // Owned by the scene, not by value. m_scene is a QObject child of m_widget,
  // so ~QWidget destroys it -- and QGraphicsScene::clear() deletes its
  // top-level items -- before ScenarioDocumentView's own members are destroyed.
  // As a by-value member that would be `delete` on a non-heap address.
  BaseGraphicsObject* m_baseObject{};

  QGraphicsScene m_timeRulerScene;
  QPointer<TimeRulerGraphicsView> m_timeRulerView;
  TimeRulerBase* m_timeRuler{};
  QGraphicsScene m_minimapScene;
  QPointer<MinimapGraphicsView> m_minimapView;
  // Same treatment as m_baseObject: a QGraphicsItem added to a scene that
  // deletes its top-level items, so it must be heap-allocated and left to
  // that scene. Never deleted here.
  Minimap* m_minimap{};
  //! In m_widget's layout, like the views above
  QPointer<VerticalMinimap> m_verticalMinimap;
  //! Children of m_widget, deleted with it
  OverviewButton* m_extendButton{};
  OverviewButton* m_fitButton{};

  AddressBarWidget* m_addressBar{};
  //! A child of m_widget, deleted with it
  QToolBar* m_tools{};
  QToolBar* m_zoom{};

  int m_timer{-1};
  bool m_transport{};
};
}
