// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioDocumentView.hpp"

#include "AddressBarWidget.hpp"

#include <Process/Dataflow/CableDragAutoScroller.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Scenario/Document/Interval/SceneLaunchBar.hpp>
#include <Scenario/Application/Menus/TransportActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalView.hpp>
#include <Scenario/Document/Minimap/OverviewButton.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>
#include <Scenario/Document/ScenarioDocument/SnapshotAction.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/BackgroundRenderer.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/GraphicsProxyObject.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/DoubleSlider.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/TextLabel.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QOpenGLWindow>
#include <QPainter>
#include <QRect>
#include <QScrollBar>
#include <QThread>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

#include <Transport/DocumentPlugin.hpp>

#if defined(SCORE_WEBSOCKETS)
#include "WebSocketView.hpp"
#endif
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::ScenarioDocumentView)
W_OBJECT_IMPL(Scenario::ProcessGraphicsView)
namespace Scenario
{

namespace
{
static int defaultEditorRefreshRate()
{
#if defined(__EMSCRIPTEN__)
  return 50; // ~20fps — WASM single-thread can't handle higher rates
#else
  const auto tcount = QThread::idealThreadCount();
  if(tcount <= 4)
    return 30;
  else if(tcount <= 8)
    return 16;
  else
    return 8;
#endif
}
}
ProcessGraphicsView::ProcessGraphicsView(
    const score::GUIApplicationContext& ctx, QGraphicsScene* scene, QWidget* parent)
    : QGraphicsView{scene, parent}
    , m_app{ctx}
    , m_opengl{ctx.applicationSettings.opengl}
{
  m_lastwheel = std::chrono::steady_clock::now();

  setAlignment(Qt::AlignTop | Qt::AlignLeft);
  setFrameStyle(0);
  setDragMode(QGraphicsView::NoDrag);
  setAcceptDrops(true);
  setFocusPolicy(Qt::WheelFocus);
  setRenderHints(
      QPainter::Antialiasing | QPainter::SmoothPixmapTransform
      | QPainter::TextAntialiasing);
  // setCacheMode(QGraphicsView::CacheBackground);

#if !defined(__EMSCRIPTEN__)
  setOptimizationFlag(QGraphicsView::DontSavePainterState, true);
  setOptimizationFlag(QGraphicsView::DontAdjustForAntialiasing, true);
  setAttribute(Qt::WA_PaintOnScreen, false);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  viewport()->setAttribute(Qt::WA_OpaquePaintEvent, true);
#endif
  /*startTimer(32);

#if defined(__APPLE__)
  // setRenderHints(0);
  // setOptimizationFlag(QGraphicsView::IndirectPainting, true);
#endif*/
}

ProcessGraphicsView::~ProcessGraphicsView() { }

bool ProcessGraphicsView::autoScrollBy(QPoint delta)
{
  if(autoScrollHandler)
    return autoScrollHandler(delta);
  return Dataflow::CableDragAutoScroller::scrollBarsBy(*this, delta);
}

void ProcessGraphicsView::scrollHorizontal(double dx)
{
  if(auto bar = horizontalScrollBar())
  {
    bar->setValue(bar->value() + dx);
    if(m_opengl)
      viewport()->update();
  }
}

QRectF ProcessGraphicsView::visibleRect() const noexcept
{
  // The viewport, not rect(): the scroll bars are not part of what is shown
  const auto vp = this->viewport()->rect();
  return QRectF{this->mapToScene(vp.topLeft()), this->mapToScene(vp.bottomRight())};
}

std::optional<double> ProcessGraphicsView::timebarX() const noexcept
{
  if(!(timebarVisible && currentView && currentTimebar))
    return std::nullopt;
  double pctg = currentTimebar->playPercentage();
  if(timebarPercentage)
    if(auto p = timebarPercentage())
      pctg = *p;

  // A fraction of the longest the interval can last when that is known,
  // else of its nominal duration: IntervalPresenter::on_playPercentageChanged
  // fills the same width.
  const double whole
      = currentView->infinite() ? currentView->defaultWidth() : currentView->maxWidth();
  return currentView->mapToScene(pctg * whole, 0.).x();
}

void ProcessGraphicsView::updateTimebar()
{
  const auto line = timebarX();
  if(line == m_drawnTimebar)
    return;

  const auto* vp = viewport();
  for(const auto& x : {m_drawnTimebar, line})
    if(x)
      viewport()->update(
          mapFromScene(QPointF{*x, mapToScene(QPoint{}).y()}).x() - 2, 0, 5,
          vp->height());
  m_drawnTimebar = line;
}

void ProcessGraphicsView::drawForeground(QPainter* painter, const QRectF& rect)
{
  if(const auto line = m_drawnTimebar)
  {
    const double view_x = *line;
    if(view_x < rect.x() || view_x > rect.x() + rect.width())
      return;

    auto top = mapToScene(QPoint{0, 0}).y();
    auto bottom = mapToScene(QPoint{0, height()}).y();

    // Halfway between the canvas and the text, for dark and light skins alike
    const QColor bg = palette().color(QPalette::Window);
    const QColor fg = palette().color(QPalette::WindowText);
    painter->setPen(QPen{
        QColor::fromRgbF(
            (bg.redF() + fg.redF()) / 2., (bg.greenF() + fg.greenF()) / 2.,
            (bg.blueF() + fg.blueF()) / 2.),
        1.0});
    painter->drawLine(QPointF{view_x - 0.5, top}, QPointF{view_x - 0.5, bottom});
  }
}

void ProcessGraphicsView::drawBackground(QPainter* painter, const QRectF& rect)
{
  if(!this->currentBackground)
  {
    if(this->m_globalRenderers.empty())
    {
      return QGraphicsView::drawBackground(painter, rect);
    }
    else
    {
      if(this->m_globalRenderers.back()->render(painter, rect))
        return;
      else
        return QGraphicsView::drawBackground(painter, rect);
    }
  }

  if(currentBackground->render(painter, rect))
    return;
  else
    return QGraphicsView::drawBackground(painter, rect);
}

void ProcessGraphicsView::resizeEvent(QResizeEvent* ev)
{
  QGraphicsView::resizeEvent(ev);
  sizeChanged(size());

  visibleRectChanged(visibleRect());

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::scrollContentsBy(int dx, int dy)
{
  QGraphicsView::scrollContentsBy(dx, dy);

  this->scene()->update();
  if(dx != 0)
    scrolled(dx);

  visibleRectChanged(visibleRect());

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::wheelEvent(QWheelEvent* event)
{
  {
    // Code from QGraphicsView::wheelEvent ; we want to propagate to children
    // but we handle scrolling ourselves (slower, Qt scrolling is too fast)
    QGraphicsSceneWheelEvent wheelEvent(QEvent::GraphicsSceneWheel);
    wheelEvent.setWidget(viewport());
    wheelEvent.setScenePos(mapToScene(event->position().toPoint()));
    wheelEvent.setScreenPos(event->globalPosition().toPoint());
    wheelEvent.setButtons(event->buttons());
    wheelEvent.setModifiers(event->modifiers());
    const bool horizontal
        = qAbs(event->angleDelta().x()) > qAbs(event->angleDelta().y());
    wheelEvent.setDelta(horizontal ? event->angleDelta().x() : event->angleDelta().y());
    wheelEvent.setPixelDelta(event->pixelDelta());
    wheelEvent.setPhase(event->phase());
    wheelEvent.setInverted(event->isInverted());
    wheelEvent.setOrientation(horizontal ? Qt::Horizontal : Qt::Vertical);
    wheelEvent.setAccepted(false);
    wheelEvent.setTimestamp(event->timestamp());
    QCoreApplication::sendEvent(this->scene(), &wheelEvent);
    // An item used it
    if(wheelEvent.isAccepted())
      return;
  }

  const auto pressedModifier = qApp->keyboardModifiers();
  const auto m_hZoom = pressedModifier == Qt::ControlModifier;
  const auto m_vZoom = pressedModifier == Qt::ShiftModifier;

#if !defined(__APPLE__)
  const auto t = std::chrono::steady_clock::now();
  static int wheelCount = 0;

  if(std::chrono::duration_cast<std::chrono::milliseconds>(t - m_lastwheel).count() < 16
     && wheelCount < 3)
  {
    wheelCount++;
    return;
  }
  wheelCount = 0;
  m_lastwheel = t;
#endif
  const QPoint angleDelta = event->angleDelta();
  const QPointF delta = {angleDelta.x() / 8., angleDelta.y() / 8.};
  if(m_hZoom)
  {
    QPoint pos = event->position().toPoint();
    horizontalZoom(delta, mapToScene(pos));
    return;
  }
  else if(m_vZoom)
  {
    QPoint pos = event->position().toPoint();
    verticalZoom(delta, mapToScene(pos));
    return;
  }

  const auto pixDelta = event->pixelDelta();

  const auto hsb = this->horizontalScrollBar();
  const auto vsb = this->verticalScrollBar();

  if(pixDelta != QPoint{})
  {
    hsb->setValue(hsb->value() - event->pixelDelta().x() / 2.);
    vsb->setValue(vsb->value() - event->pixelDelta().y() / 2.);
  }
  else if(angleDelta != QPoint{})
  {
    struct MyWheelEvent : public QWheelEvent
    {
      MyWheelEvent(const QWheelEvent& other)
          : QWheelEvent{other}
      {
        this->m_angleDelta.ry() /= 4.;
        this->m_pixelDelta.ry() /= 4.;
      }
    };
    MyWheelEvent e{*event};

    if(qAbs(event->angleDelta().x()) > qAbs(event->angleDelta().y()))
      QCoreApplication::sendEvent(hsb, &e);
    else
      QCoreApplication::sendEvent(vsb, &e);
  }

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::keyPressEvent(QKeyEvent* event)
{
  keyPress(event);
  for(auto& plug : m_app.guiApplicationPlugins())
    plug->on_keyPressEvent(*event);
  event->ignore();

  QGraphicsView::keyPressEvent(event);

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::keyReleaseEvent(QKeyEvent* event)
{
  keyRelease(event);
  for(auto& plug : m_app.guiApplicationPlugins())
    plug->on_keyReleaseEvent(*event);
  event->ignore();

  QGraphicsView::keyReleaseEvent(event);

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::focusOutEvent(QFocusEvent* event)
{
  focusedOut();
  event->ignore();

  QGraphicsView::focusOutEvent(event);

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::leaveEvent(QEvent* event)
{
  focusedOut();
  QGraphicsView::leaveEvent(event);

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::checkAndRemoveCurrentDialog(QPoint pos)
{
  // Close the small output panels (gain/pan, etc) if we're clicking somewhere else
  if(auto dialog = this->scene()->activePanel())
  {
    const auto notChildOfDialog = [dialog](QGraphicsItem* item) {
      if(!item)
        return true;

      auto parent = item->parentItem();
      if(!parent || (parent != dialog && parent->parentItem() != dialog))
        return true;

      return false;
    };
    const auto other = itemAt(pos);
    if(other)
    {
      switch(other->type())
      {
        case Dataflow::PortItem::Type: {
          if(notChildOfDialog(other))
          {
            delete dialog;
          }
          break;
        }
        case Dataflow::CableItem::Type: {
          auto cable = static_cast<Dataflow::CableItem*>(other);
          if(notChildOfDialog(cable->source()) && notChildOfDialog(cable->target()))
          {
            delete dialog;
          }
          break;
        }
        default: {
          const auto mapped_pos = other->mapToItem(dialog, QPointF{0, 0});
          if(!dialog->contains(mapped_pos))
          {
            delete dialog;
          }
          break;
        }
      }
    }
    else
    {
      delete dialog;
    }
  }
}

void ProcessGraphicsView::mousePressEvent(QMouseEvent* event)
{
#if defined(__EMSCRIPTEN__)
  score::reclaimMainWindowFocus();
#endif
  mousePress(event);
  // workaround for some items not getting release event sometimes.
  if(m_press_release_chain.contains(event->button()))
  {
    QMouseEvent ev(
        QEvent::Type::MouseButtonRelease, event->pos(), event->globalPosition(),
        event->button(), event->button() | event->buttons(), Qt::KeyboardModifiers{});

    QGraphicsView::mouseReleaseEvent(&ev);
    m_press_release_chain.erase(event->button());
  }
  m_press_release_chain.insert(event->button());
  checkAndRemoveCurrentDialog(event->pos());

  QGraphicsView::mousePressEvent(event);

  // Handle right-click menu in nodal view
  if(event->button() & Qt::RightButton)
  {
    const auto item = itemAt(event->pos());
    if(!item)
    {
      emptyContextMenuRequested(event->pos());
    }
  }

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::mouseMoveEvent(QMouseEvent* event)
{
  mouseMove(event);
  QGraphicsView::mouseMoveEvent(event);

  if(m_opengl)
    viewport()->update();
}

void ProcessGraphicsView::mouseReleaseEvent(QMouseEvent* event)
{
  mouseRelease(event);
  QGraphicsView::mouseReleaseEvent(event);
  if(m_opengl)
    viewport()->update();
  m_press_release_chain.erase(event->button());
}

//! Drops on the timebars of the full view go to the view, as in empty space
static bool isViewDropTarget(const QGraphicsItem& item) noexcept
{
  const auto t = item.type();
  return t >= 90076 && t <= 90078;
}

void ProcessGraphicsView::dragEnterEvent(QDragEnterEvent* event)
{
  QGraphicsView::dragEnterEvent(event);
  event->accept();
}

void ProcessGraphicsView::dragMoveEvent(QDragMoveEvent* event)
{
  QGraphicsView::dragMoveEvent(event);
  if(event->isAccepted())
    return;
  // Over nothing or a timebar, dropEvent takes the drop itself. Over an item,
  // the scene's answer stands: the drop would go to the item that refused it,
  // and the cursor has to show that.
  auto item = itemAt(event->position().toPoint());
  if(!item || isViewDropTarget(*item))
    event->accept();
}

void ProcessGraphicsView::dragLeaveEvent(QDragLeaveEvent* event)
{
  QGraphicsView::dragLeaveEvent(event);
  event->accept();
}

void ProcessGraphicsView::dropEvent(QDropEvent* event)
{
  dropStarted();
  auto item = itemAt(event->position().toPoint());
  if(!item)
  {
    dropRequested(event->position().toPoint(), event->mimeData());
    event->accept();
  }
  else if(isViewDropTarget(*item))
  {
    // Drop on timebars in full view
    dropRequested(event->position().toPoint(), event->mimeData());
    event->accept();
  }
  else
  {
    QGraphicsView::dropEvent(event);
  }
  dropFinished();
}

void ProcessGraphicsView::contextMenuEvent(QContextMenuEvent* event)
{
  // We check the cursor in order to prevent some amount of buggy cases of editing
  // a slider / knob and falling into https://bugreports.qt.io/projects/QTBUG/issues/QTBUG-97044
  auto cur = QGuiApplication::overrideCursor();
  if(cur)
  {
    if(cur->shape() == Qt::BlankCursor)
    {
      event->accept();
      return;
    }
  }

  QGraphicsView::contextMenuEvent(event);
}

bool ProcessGraphicsView::event(QEvent* event)
{
  switch(event->type())
  {
    case QEvent::KeyPress: {
      // Tab adds a process, as in node editors, rather than moving the focus
      // from item to item. Text being typed in the score keeps it.
      const auto& key = static_cast<QKeyEvent&>(*event);
      if(key.key() == Qt::Key_Tab && key.modifiers() == Qt::NoModifier)
      {
        const auto* focus = scene() ? scene()->focusItem() : nullptr;
        if(!focus
           || !(focus->isWidget()
                || (focus->flags() & QGraphicsItem::ItemAcceptsInputMethod)))
        {
          addProcessRequested();
          return true;
        }
      }
      return QGraphicsView::event(event);
    }
    case QEvent::HoverEnter:
      hoverEnterEvent(static_cast<QHoverEvent*>(event));
      return QGraphicsView::event(event);
    case QEvent::HoverLeave:
      hoverLeaveEvent(static_cast<QHoverEvent*>(event));
      return QGraphicsView::event(event);
    case QEvent::HoverMove:
      hoverMoveEvent(static_cast<QHoverEvent*>(event));
      return QGraphicsView::event(event);
    // case QEvent::TabletPress:
    // case QEvent::TabletRelease:
    case QEvent::TabletMove:
      tabletMove(static_cast<QTabletEvent*>(event));
      return QGraphicsView::event(event);

#if !defined(QT_NO_GESTURES)
    case QEvent::NativeGesture: {
      auto gest = static_cast<QNativeGestureEvent*>(event);
      switch(gest->gestureType())
      {
        case Qt::NativeGestureType::ZoomNativeGesture: {
          double zoom = gest->value() * 100.;
          QPointF delta = {zoom, zoom};

          QPointF pos = this->mapFromGlobal(gest->globalPosition());
          horizontalZoom(delta, mapToScene(pos.toPoint()));

          return true;
        }
        default:
          return QGraphicsView::event(event);
      }

      return true;
    }
#endif

    default:
      return QGraphicsView::event(event);
  }
}

void ProcessGraphicsView::hoverEnterEvent(QHoverEvent* event)
{
  hoverEnter(event);
}

void ProcessGraphicsView::hoverMoveEvent(QHoverEvent* event)
{
  hoverMove(event);
  const auto scenePos = this->mapToScene(event->position().toPoint());
  auto items = this->scene()->items(scenePos);
  auto set_tip = [&](const QString& t) {
    QStatusTipEvent ev{t};
    auto obj = reinterpret_cast<QObject*>(this->m_app.mainWindow);
    obj->event(&ev);
  };
  for(int i = 0; i < items.size(); ++i)
  {
    if(const auto& tooltip = items.at(i)->toolTip(); !tooltip.isEmpty())
    {
      set_tip(tooltip);
      return;
    }
  }

  set_tip(QString{});
}
void ProcessGraphicsView::hoverLeaveEvent(QHoverEvent* event)
{
  hoverLeave(event);
}

namespace
{
//! A band of the header's colour, which it continues down the canvas's left
//! side, with a line on the canvas's side
struct ToolColumn final : QWidget
{
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    const auto s = score::surfaces(QApplication::palette());
    p.fillRect(rect(), s.header);
    score::drawHairline(
        p, QPointF(width() - 1, 0), QPointF(width() - 1, height()), s.divider);
  }
};
}

ScenarioDocumentView::ScenarioDocumentView(
    const score::DocumentContext& ctx, QObject* parent)
    : score::DocumentDelegateView{parent}
    , m_widget{new QWidget}
    , m_context{ctx}
    // No QObject parent: these scenes are by-value members, so giving them
    // m_widget as parent means ~QWidget deletes them via deleteChildren() --
    // `delete` on an address inside ScenarioDocumentView, which is not a heap
    // allocation. m_timeRulerScene already gets this right. The members are
    // destroyed with the view, which is what owns them.
    , m_scene{nullptr}
    // Heap, not by value: the layout below reparents these three into
    // m_widget, so Qt deletes them. See the note on their declarations.
    , m_view{new ProcessGraphicsView{ctx.app, &m_scene, m_widget}}
    , m_timeRulerView{new TimeRulerGraphicsView{&m_timeRulerScene}}
    , m_timeRuler{new MusicalRuler{m_timeRulerView}}
    , m_minimapScene{nullptr}
    , m_minimapView{new MinimapGraphicsView{&m_minimapScene}}
    , m_minimap{new Minimap{}}
    , m_addressBar{new AddressBarWidget{ctx}}
{
  auto& scenario_settings = ctx.app.settings<Scenario::Settings::Model>();

  con(ctx.document.commandStack(), &score::CommandStack::stackChanged, this,
      [&] { m_view->viewport()->update(); });

#if defined(SCORE_WEBSOCKETS)
  auto wsview = new WebSocketView(m_scene, 9998, this);
#endif

  score::setHelp(m_view, "Main score view. Drop things in here.");
  score::setHelp(
      m_timeRulerView, "The time ruler keeps track of time. Scroll by dragging it.");
  score::setHelp(
      m_minimapView, "A minimap which shows an overview of the topmost score");
  m_view->setSizePolicy(QSizePolicy{QSizePolicy::Expanding, QSizePolicy::Expanding});

  m_widget->addAction(new SnapshotAction{m_scene, m_widget});

  score::watchSceneInputMethod(m_scene);
  score::watchSceneInputMethod(m_timeRulerScene);

  // Transport
  /// Zoom
  QAction* zoomIn = new QAction(tr("Zoom in"), m_widget);
  m_widget->addAction(zoomIn);
  zoomIn->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  zoomIn->setShortcuts({QKeySequence::ZoomIn, tr("Ctrl+=")});
  connect(zoomIn, &QAction::triggered, this, [this] { keyboardZoom(1); });
  QAction* zoomOut = new QAction(tr("Zoom out"), m_widget);
  m_widget->addAction(zoomOut);
  zoomOut->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  zoomOut->setShortcut(QKeySequence::ZoomOut);
  connect(zoomOut, &QAction::triggered, this, [this] { keyboardZoom(-1); });
  QAction* largeView = new QAction{tr("Large view"), m_widget};
  m_widget->addAction(largeView);
  largeView->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  largeView->setShortcut(tr("Ctrl+0"));
  connect(
      largeView, &QAction::triggered, this, [this] { setLargeView(); },
      Qt::QueuedConnection);
  con(*m_minimap, &Minimap::rescale, largeView, &QAction::trigger);

  // Time Ruler

  {
    auto setupTimeRuler = [this, largeView](bool b) {
      delete m_timeRuler;
      if(b)
        m_timeRuler = new MusicalRuler{m_timeRulerView};
      else
        m_timeRuler = new TimeRuler{m_timeRulerView};

      connect(m_timeRuler, &TimeRuler::rescale, largeView, &QAction::trigger);
      connect(
          m_timeRuler, &TimeRuler::doubleClicked, this,
          &ScenarioDocumentView::requestTransport);
      m_timeRulerScene.addItem(m_timeRuler);
      timeRulerChanged();
    };

    con(scenario_settings, &Settings::Model::MeasureBarsChanged, this,
        [setupTimeRuler](bool b) { setupTimeRuler(b); });
    setupTimeRuler(scenario_settings.getMeasureBars());
  }

  // view layout
  m_baseObject = new BaseGraphicsObject{};
  m_scene.addItem(m_baseObject);

  // The timeline's tools in a column on its left, beside the rulers and the
  // score rather than over them; the score's start stays visible
  auto row = new score::MarginLess<QHBoxLayout>;
  row->setSpacing(0);
  m_widget->setLayout(row);
  m_widget->setContentsMargins(0, 0, 0, 0);
  // The same column in the timeline and the nodes, so that the canvas does
  // not move when switching: the timeline's tools, then the zoom
  auto column = new ToolColumn;
  column->setObjectName("DocumentToolColumn");
  column->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  auto columnLayout = new score::MarginLess<QVBoxLayout>{column};
  score::onSkinChange(column, [columnLayout] {
    const int m = score::scaledPixels(4);
    columnLayout->setContentsMargins(m, m + 2, m + 1, m);
  });
  const auto makeBar = [columnLayout](const QString& name, const char* objectName) {
    auto bar = new QToolBar{name};
    bar->setObjectName(objectName);
    bar->setOrientation(Qt::Vertical);
    bar->setFloatable(false);
    bar->setMovable(false);
    score::setSkinIconSize(bar, 24);
    // On the column's band, without a panel of its own
    QPalette pal = bar->palette();
    pal.setColor(QPalette::Window, Qt::transparent);
    pal.setColor(QPalette::Button, Qt::transparent);
    bar->setPalette(pal);
    bar->setAutoFillBackground(false);
    columnLayout->addWidget(bar, 0, Qt::AlignHCenter);
    return bar;
  };
  m_tools = makeBar(tr("Timeline tools"), "TimelineTools");
  m_zoom = makeBar(tr("Zoom"), "ZoomTools");
  columnLayout->addStretch(1);
  row->addWidget(column);
  auto lay = m_mainColumn = new score::MarginLess<QVBoxLayout>;
  row->addLayout(lay, 1);

  m_minimapScene.addItem(m_minimap);
  m_minimapScene.setItemIndexMethod(QGraphicsScene::NoIndex);

  m_timeRulerScene.setItemIndexMethod(QGraphicsScene::NoIndex);

  m_sceneBar = new SceneLaunchBar{m_widget};
  lay->addWidget(m_sceneBar);
  auto overview = new score::MarginLess<QHBoxLayout>;
  overview->setSpacing(0);
  overview->addWidget(m_minimapView, 1);
  m_extendButton = new OverviewButton{OverviewButton::Extend, m_widget};
  overview->addWidget(m_extendButton);
  m_fitButton = new OverviewButton{OverviewButton::FitContent, m_widget};
  overview->addWidget(m_fitButton);
  lay->addLayout(overview);
  lay->addWidget(m_timeRulerView);
  // The timeline, and its overview where its vertical scroll bar was
  m_verticalMinimap = new VerticalMinimap{
      *m_view, [&ctx](const Process::ProcessModel& proc) -> Process::MiniLayer* {
    auto& factories = ctx.app.interfaces<Process::LayerFactoryList>();
    if(auto fac = factories.findDefaultFactory(proc))
      return fac->makeMiniLayer(proc, nullptr);
    return nullptr;
  }};
  m_viewRow = new score::MarginLess<QHBoxLayout>;
  m_viewRow->setSpacing(0);
  m_viewRow->addWidget(m_view, 1);
  m_viewRow->addWidget(m_verticalMinimap);
  lay->addLayout(m_viewRow, 1);

  lay->setSpacing(1);

  m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  auto& skin = score::Skin::instance();
  con(skin, &score::Skin::changed, this, [&] {
    auto& skin = Process::Style::instance();
    // The shade of a light skin is too close to the numbers
    m_timeRulerView->setBackgroundBrush(
        score::Skin::instance().isLight() ? skin.MinimapBackground().main.brush
                                          : skin.MinimapBackground().darker300.brush);
    m_minimapView->setBackgroundBrush(skin.MinimapBackground());
    m_view->setBackgroundBrush(skin.Background());
    // Its width follows the skin's scale
    m_verticalMinimap->updateGeometry();
    m_verticalMinimap->refresh();
  });

  skin.changed();

  m_widget->setObjectName("ScenarioViewer");

  // Cursors
  // focusedOut also fires while the view is being torn down at shutdown, by
  // which point the GUI application plug-ins are gone. guiApplicationPlugin<T>()
  // is abort-on-missing (ApplicationComponents.hpp: SCORE_ABORT), so the
  // unguarded lookup made every --script exit a SIGABRT. Use the non-aborting
  // form: with no plug-in there is no edition state left to reset.
  con(this->view(), &ProcessGraphicsView::focusedOut, this, [&] {
    if(auto* plug = ctx.app.components.findGuiApplicationPlugin<ScenarioApplicationPlugin>())
      plug->editionSettings().setTool(Scenario::Tool::Select);
  });

  updateBackgroundMode();
}

void ScenarioDocumentView::updateBackgroundMode()
{
  if(m_timer != -1)
  {
    killTimer(m_timer);
    m_timer = -1;
  }

  const bool opengl = m_context.app.applicationSettings.opengl;
  const bool wantsFullUpdates = !m_view->m_globalRenderers.empty();

  double refreshRate = defaultEditorRefreshRate();
  if(m_transport)
  {
    auto& scenario_settings = m_context.app.settings<Scenario::Settings::Model>();
    const auto rate = scenario_settings.getExecutionRefreshRate();
    if(rate > 0)
      refreshRate = 1000. / rate;
  }
#if defined(__EMSCRIPTEN__)
  // Cap the refresh rate on WASM to avoid starving the single-threaded event loop
  refreshRate = std::max(refreshRate, (double)defaultEditorRefreshRate());
#endif

  if(!wantsFullUpdates)
  {
    if(opengl)
    {
      // m_minimapView->setViewport(new QOpenGLWidget);
      // m_timeRulerView->setViewport(new QOpenGLWidget);
      auto vp = new QOpenGLWidget{};
      m_view->setViewport(vp);

      // m_minimapView->setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
      // m_timeRulerView->setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
      m_view->setViewportUpdateMode(QGraphicsView::NoViewportUpdate);

      // m_minimapView->viewport()->setUpdatesEnabled(true);
      // m_timeRulerView->viewport()->setUpdatesEnabled(true);
      m_view->viewport()->setUpdatesEnabled(true);

      m_timer = startTimer(refreshRate, Qt::PreciseTimer);
    }
    else
    {
      // m_minimapView->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
      m_view->setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
      // m_timeRulerView->setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
      if(m_view->timebarVisible && m_view->timebarPlaying)
        m_timer = startTimer(refreshRate, Qt::PreciseTimer);
    }
  }
  else
  {
#if defined(__EMSCRIPTEN__)
    // On WASM, FullViewportUpdate at high rates starves the single-threaded event loop.
    // Use MinimalViewportUpdate and let the background renderer request updates explicitly.
    m_view->setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    m_timer = startTimer(refreshRate, Qt::CoarseTimer);
#else
    m_view->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    m_timer = startTimer(refreshRate, Qt::PreciseTimer);
#endif
  }
  m_view->updateTimebar();
  m_view->update();
}

ScenarioDocumentView::~ScenarioDocumentView()
{
  // The two teardown orders differ, and both have to be safe.
  //
  //  - App quit with a document open: QTabWidget owns m_widget and deletes it
  //    first, so ~QWidget has already deleted these three as its children.
  //    Every QPointer is null here and each delete is a no-op.
  //  - Document close: ~DocumentView calls CentralViewStack::releaseMainView,
  //    which orphans m_widget (setParent(nullptr)) rather than deleting it,
  //    and hands its lifetime back to us. Nothing Qt-side ever frees it or
  //    anything under it -- the three views, the actions, the layout.
  //    Here the QPointers are live and this is what frees them.
  //
  // Doing it in the destructor body, before the members are destroyed, keeps
  // each view gone before the by-value QGraphicsScene it renders.
  //
  // m_minimap and m_baseObject are deliberately absent: they are top-level
  // items of by-value scenes, and a QGraphicsScene deletes those itself.
  delete m_view.data();
  delete m_timeRulerView.data();
  delete m_minimapView.data();
  delete m_verticalMinimap.data();
  delete m_widget.data();
}

void ScenarioDocumentView::zoom(double zx, double zy)
{
  if(zx > 0)
    m_minimap->zoomIn();
  else
    m_minimap->zoomOut();
}

void ScenarioDocumentView::scroll(double dx, double dy)
{
  auto& gv = *this->m_view;
  if(dx != 0)
  {
    const auto hsb = gv.horizontalScrollBar();
    hsb->setValue(hsb->value() - dx);
  }
  if(dy != 0)
  {
    const auto vsb = gv.verticalScrollBar();

    vsb->setValue(vsb->value() - dy);
  }
}

void ScenarioDocumentView::addBackgroundRenderer(score::BackgroundRenderer* r)
{
  m_view->m_globalRenderers.push_back(r);
  updateBackgroundMode();
}

score::BackgroundRenderer*
ScenarioDocumentView::activeBackgroundRenderer() const noexcept
{
  // Same precedence as ProcessGraphicsView::drawBackground
  if(m_view->currentBackground)
    return m_view->currentBackground;
  if(!m_view->m_globalRenderers.empty())
    return m_view->m_globalRenderers.back();
  return nullptr;
}

void ScenarioDocumentView::removeBackgroundRenderer(score::BackgroundRenderer* r)
{
  ossia::remove_erase(m_view->m_globalRenderers, r);
  updateBackgroundMode();
}

QWidget* ScenarioDocumentView::getWidget()
{
  return m_widget;
}

qreal ScenarioDocumentView::viewWidth() const
{
  return m_view->width();
}

QRectF ScenarioDocumentView::viewportRect() const
{
  return m_view->viewport()->rect();
}

QRectF ScenarioDocumentView::visibleSceneRect() const
{
  // Not QRect::bottomRight(), which is the last pixel instead of the edge
  const auto* viewport = m_view->viewport();
  return QRectF{
      m_view->mapToScene(0, 0),
      m_view->mapToScene(viewport->width(), viewport->height())};
}

VerticalMinimap& ScenarioDocumentView::verticalMinimap()
{
  return *m_verticalMinimap;
}

void ScenarioDocumentView::showRulers(bool b)
{
  m_minimapView->setVisible(b);
  m_extendButton->setVisible(b);
  m_fitButton->setVisible(b);
  m_timeRulerView->setVisible(b);
  m_verticalMinimap->setActive(b);
}

void ScenarioDocumentView::showTimeRuler(bool b)
{
  m_timeRulerView->setVisible(b);
}

void ScenarioDocumentView::setFullViewWidgets(QWidget* top, QWidget* side)
{
  // The top one first: it may update the side one until it goes.
  delete m_fullViewTop.data();
  delete m_fullViewSide.data();
  m_fullViewTop = top;
  m_fullViewSide = side;
  if(!m_widget)
    return;
  if(top && m_mainColumn)
    m_mainColumn->insertWidget(0, top);
  if(side && m_viewRow)
    m_viewRow->addWidget(side);
}

void ScenarioDocumentView::ready()
{
  const bool opengl = m_context.app.applicationSettings.opengl;

  if(opengl)
  {
    auto& transport = m_context.plugin<Transport::DocumentPlugin>();
    con(transport, &Transport::DocumentPlugin::play, this, [this] {
      m_transport = true;
      updateBackgroundMode();
    });

    con(transport, &Transport::DocumentPlugin::stop, this, [this] {
      m_transport = false;
      updateBackgroundMode();
    });
  }
}

void ScenarioDocumentView::timerEvent(QTimerEvent* event)
{
  // m_minimapView->viewport()->update();
  // m_timeRulerView->viewport()->update();
  m_view->updateTimebar();
  if(m_view->viewportUpdateMode() != QGraphicsView::SmartViewportUpdate)
    m_view->viewport()->update();
}
}
