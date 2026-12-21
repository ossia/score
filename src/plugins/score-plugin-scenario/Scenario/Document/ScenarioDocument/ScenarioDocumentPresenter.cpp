// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioDocumentPresenter.hpp"

#include <LocalTree/ScriptableReference.hpp>

#include "ZoomPolicy.hpp"

#include <Process/DocumentPlugin.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <QCursor>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsModel.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsProviderList.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsToolPalette/DisplayedElementsToolPaletteFactoryList.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/AddressBarWidget.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioScene.hpp>
#include <Scenario/Document/TimeRuler/TimeRuler.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessWidget.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/Toolbar.hpp>
#include <score/actions/ToolbarManager.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/ObjectIdentifier.hpp>
#include <score/model/path/ObjectPath.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/plugins/documentdelegate/DocumentDelegatePresenter.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/statemachine/GraphicsSceneToolPalette.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/Clamp.hpp>
#include <score/widgets/DoubleSlider.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>

#include <ossia-qt/invoke.hpp>

#include <QApplication>
#include <QDebug>
#include <QMenu>
#include <QScrollBar>
#include <QSize>
#include <QToolBar>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::ScenarioDocumentPresenter)
namespace Scenario
{

const ScenarioDocumentModel& ScenarioDocumentPresenter::model() const noexcept
{
  return static_cast<const ScenarioDocumentModel&>(m_model);
}

ZoomRatio ScenarioDocumentPresenter::zoomRatio() const noexcept
{
  return m_zoomRatio;
}

ScenarioDocumentView& ScenarioDocumentPresenter::view() const noexcept
{
  return safe_cast<ScenarioDocumentView&>(m_view);
}

ScenarioDocumentPresenter::ScenarioDocumentPresenter(
    const score::DocumentContext& ctx, score::DocumentPresenter* parent_presenter,
    const score::DocumentDelegateModel& delegate_model,
    score::DocumentDelegateView& delegate_view)
    : DocumentDelegatePresenter{parent_presenter, delegate_model, delegate_view}
    , m_selectionDispatcher{ctx.selectionStack}
    , m_focusManager{ctx.document.focusManager()}
    , m_context{ctx, m_dataflow, m_focusDispatcher}
{
  using namespace score;

  // Setup the connections
  if(auto win = static_cast<score::View*>(score::GUIAppContext().mainWindow))
  {
    connect(
        win, &View::sizeChanged, this, &ScenarioDocumentPresenter::on_windowSizeChanged,
        Qt::QueuedConnection);
    connect(
        win, &View::ready, this, &ScenarioDocumentPresenter::on_viewReady,
        Qt::QueuedConnection);

    if(auto scroll_act = ctx.app.actions.action<Actions::AutoScroll>();
       scroll_act.action())
    {
      m_autoScroll = scroll_act.action()->isChecked();
    }
  }

  con(view().view(), &ProcessGraphicsView::sizeChanged, this,
      &ScenarioDocumentPresenter::on_windowSizeChanged, Qt::QueuedConnection);

  con(view().view(), &ProcessGraphicsView::visibleRectChanged, this,
      &ScenarioDocumentPresenter::on_visibleRectChanged);
  con(view().view(), &ProcessGraphicsView::addProcessRequested, this,
      &ScenarioDocumentPresenter::pickProcessToAdd);

  // Emphasize what the selection refers to: the targets of a selected state,
  // the referrers of any other object
  con(ctx.selectionStack, &score::SelectionStack::currentSelectionChanged, this,
      [&ctx](const Selection&, const Selection& sel) {
    auto tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>();
    if(!tree)
      return;
    std::vector<const QObject*> objects;
    auto add = [&](const std::vector<QObject*>& v) {
      for(auto o : v)
        objects.push_back(o);
    };
    for(auto& obj : sel)
    {
      if(!obj)
        continue;
      if(qobject_cast<const StateModel*>(obj.data()))
      {
        add(tree->targets(*obj));
      }
      else
      {
        add(tree->referrers(*obj));
        if(auto proc = qobject_cast<const Process::ProcessModel*>(obj.data()))
        {
          for(auto p : proc->inlets())
            add(tree->referrers(*p));
          for(auto p : proc->outlets())
            add(tree->referrers(*p));
        }
      }
    }
    tree->setEmphasized(std::move(objects));
  });

  con(view().view(), &ProcessGraphicsView::horizontalZoom, this,
      &ScenarioDocumentPresenter::on_horizontalZoom);
  con(view().view(), &ProcessGraphicsView::verticalZoom, this,
      &ScenarioDocumentPresenter::on_verticalZoom);
  con(view().view(), &ProcessGraphicsView::scrolled, this,
      &ScenarioDocumentPresenter::on_horizontalPositionChanged);

  con(view(), &ScenarioDocumentView::setLargeView, this,
      &ScenarioDocumentPresenter::setLargeView);

  con(view().timeRuler(), &TimeRuler::drag, this,
      &ScenarioDocumentPresenter::on_timeRulerDragEvent);
  con(view().timeRuler(), &TimeRuler::scrubPressed, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubPressEvent);
  con(view().timeRuler(), &TimeRuler::scrubMoved, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubMoveEvent);
  con(view().timeRuler(), &TimeRuler::scrubReleased, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubReleaseEvent);
  con(view(), &ScenarioDocumentView::timeRulerChanged, this,
      &ScenarioDocumentPresenter::on_timeRulerChanged);

  con(view().minimap(), &Minimap::visibleRectChanged, this,
      &ScenarioDocumentPresenter::on_minimapChanged);

  con(view(), &ScenarioDocumentView::requestTransport, this,
      &ScenarioDocumentPresenter::on_requestTransport);

  // Focus
  connect(
      &m_focusDispatcher,
      qOverload<QPointer<Process::LayerPresenter>>(&FocusDispatcher::focus), this,
      &ScenarioDocumentPresenter::setFocusedPresenter, Qt::QueuedConnection);

  auto& set = ctx.app.settings<Settings::Model>();
  con(set, &Settings::Model::TimeBarChanged, this,
      &ScenarioDocumentPresenter::updateTimeBar);

  con(set, &Settings::Model::GraphicZoomChanged, this,
      [](double d) { Process::Style::instance().setIntervalWidth(d); });

  // Help for the FocusDispatcher.
  connect(
      this, &ScenarioDocumentPresenter::setFocusedPresenter, &m_focusManager,
      static_cast<void (Process::ProcessFocusManager::*)(
          QPointer<Process::LayerPresenter>)>(&Process::ProcessFocusManager::focus));

  con(m_focusManager, &Process::ProcessFocusManager::sig_defocusedViewModel, this,
      &ScenarioDocumentPresenter::on_viewModelDefocused);
  con(m_focusManager, &Process::ProcessFocusManager::sig_focusedViewModel, this,
      &ScenarioDocumentPresenter::on_viewModelFocused);
  con(
      m_focusManager, &Process::ProcessFocusManager::sig_focusedRoot, this,
      [] {
    ScenarioApplicationPlugin& app
        = score::GUIAppContext().guiApplicationPlugin<ScenarioApplicationPlugin>();
    app.editionSettings().setExpandMode(ExpandMode::GrowShrink);
      },
      Qt::QueuedConnection);

  // Execution timers

  auto& settings = score::AppContext().settings<Scenario::Settings::Model>();
  if(settings.getExecutionUpdate())
  {
    con(m_context.execTimer, &QTimer::timeout, this,
        &ScenarioDocumentPresenter::on_executionTimer, Qt::UniqueConnection);
    con(settings, &Scenario::Settings::Model::ExecutionUpdateChanged, this,
        [this](bool b) {
      if(b)
      {
        con(m_context.execTimer, &QTimer::timeout, this,
            &ScenarioDocumentPresenter::on_executionTimer, Qt::UniqueConnection);
      }
      else
      {
        QObject::disconnect(
            &m_context.execTimer, &QTimer::timeout, this,
            &ScenarioDocumentPresenter::on_executionTimer);
      }
    });
  }

  // Nodal mode control
  if(auto tb = ctx.app.toolbars.get().find(StringKey<score::Toolbar>("UISetup"));
     tb != ctx.app.toolbars.get().end())
  {
    // Nodal stuff
    auto actions = tb->second.toolbar()->actions();
    SCORE_ASSERT(!actions.empty());

    m_timelineAction = actions[0];
    SCORE_ASSERT(m_timelineAction);

    connect(
        m_timelineAction.get(), &QAction::toggled, this,
        &ScenarioDocumentPresenter::on_timelineModeSwitch);

    m_musicalAction = actions[1];
  }

  // Library double-click
  if(auto processLib = ctx.app.findPanel<Library::ProcessPanel>())
  {
    con(processLib->processWidget().processView(),
        &Library::ProcessTreeView::doubleClicked, this,
        &ScenarioDocumentPresenter::on_addProcessFromLibrary);
    con(processLib->processWidget().presetView(),
        &Library::PresetTreeView::doubleClicked, this,
        &ScenarioDocumentPresenter::on_addPresetFromLibrary);
  }

  // Address bar: in the navigation bar shared by every central view
  {
    auto& bar = view().addressBar();
    if(auto docView = ctx.document.view())
    {
      docView->centralViews().setNavigationWidget(&bar);
    }
    con(bar, &AddressBarWidget::intervalSelected, this,
        [this, &ctx](IntervalModel* itv) {
      // Travelling in the hierarchy always brings the score back
      if(auto docView = ctx.document.view())
      {
        auto& views = docView->centralViews();
        views.showView(views.mainView());
      }
      setDisplayedInterval(itv);
    });
  }

  setDisplayedInterval(&model().baseInterval());
  QTimer::singleShot(0, this, [this] {
    // Only re-applies the handles to the laid-out view: nothing the user did,
    // so it must not overwrite the zoom the interval was loaded with.
    m_reloadingMinimap = true;
    view().minimap().zoom(0.0);
    m_reloadingMinimap = false;
  });

  // Drop on cables
  connect(
      &m_dataflow, &Process::DataflowManager::cableItemCreated, this,
      &ScenarioDocumentPresenter::on_cableItemCreated);
  model().cables.mutable_added.connect<&ScenarioDocumentPresenter::on_cableAdded>(*this);
  model().cables.removing.connect<&ScenarioDocumentPresenter::on_cableRemoving>(*this);

  // What a drop creates, to show it whole
  con(view().view(), &ProcessGraphicsView::dropStarted, this,
      &ScenarioDocumentPresenter::on_dropStarted);
  // Need to reset cables & ports in case of drop
  // due to https://bugreports.qt.io/browse/QTBUG-140114
  con(view().view(), &ProcessGraphicsView::dropFinished, this,
      &ScenarioDocumentPresenter::on_dropFinished);
}

void ScenarioDocumentPresenter::on_dropStarted()
{
  // A drop whose handler threw did not finish
  stopTrackingDrop();
  if(!ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
    return;
  for(auto& proc : displayedInterval().processes)
  {
    if(auto s = qobject_cast<Scenario::ProcessModel*>(&proc))
    {
      s->intervals.added.connect<&ScenarioDocumentPresenter::on_intervalDropped>(*this);
      m_dropScenarios.emplace_back(s);
    }
  }
}

void ScenarioDocumentPresenter::on_intervalDropped(const IntervalModel& itv)
{
  m_droppedIntervals.emplace_back(&itv);
}

void ScenarioDocumentPresenter::stopTrackingDrop()
{
  for(auto& s : m_dropScenarios)
    if(s)
      s->intervals.added.disconnect<&ScenarioDocumentPresenter::on_intervalDropped>(
          *this);
  m_dropScenarios.clear();
  m_droppedIntervals.clear();
}

void ScenarioDocumentPresenter::fitDroppedBoxes()
{
  if(m_zoomRatio <= 0 || !ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
    return;

  std::optional<TimeVal> start, end;
  for(auto& itv : m_droppedIntervals)
  {
    if(!itv)
      continue;
    const auto s = itv->date();
    const auto e = s + itv->duration.defaultDuration();
    start = start ? std::min(*start, s) : s;
    end = end ? std::max(*end, e) : e;
  }
  if(!start)
    return;

  // Boxes the view can show at its zoom stay where they were dropped
  const double viewWidth = view().viewportRect().width();
  if(viewWidth <= 0. || double((*end - *start).impl) <= viewWidth * m_zoomRatio)
    return;

  fitTimeRange(*start, *end);
}

void ScenarioDocumentPresenter::fitTimeRange(TimeVal start, TimeVal end)
{
  const double viewWidth = view().viewportRect().width();
  auto& map = view().minimap();
  if(viewWidth <= 0. || map.width() <= 0. || end <= start)
    return;

  // A margin on both sides, so that the ends are not against the borders
  const auto margin = TimeVal{(end - start).impl / 40};
  start = std::max(TimeVal::zero(), start - margin);
  end = end + margin;

  // The interval reaches the end of what is shown: the scene and the scroll
  // bar go that far
  auto& c = displayedInterval();
  if(c.duration.guiDuration() < end)
    c.duration.setGuiDuration(end);

  const auto minZoom = minZoomRatio();
  const ZoomRatio zoom = std::max(double((end - start).impl) / viewWidth, minZoom);

  // Inverse of computeZoom() and of the position on_minimapChanged() takes
  const double dur = c.duration.guiDuration().impl;
  const double handleWidth = computeReverseZoom(zoom);
  const double l = ossia::clamp(
      start.impl / dur * map.width(), 0., std::max(0., map.width() - handleWidth));
  map.setMinDistance(minHandleDistance(minZoom));
  map.restoreHandles(l, l + handleWidth);
}

void ScenarioDocumentPresenter::on_dropFinished()
{
  fitDroppedBoxes();
  stopTrackingDrop();

  for(auto& [model, item] : this->m_dataflow.cables())
  {
    if(!item)
      continue;
    item->resetDrop();
  }
  for(auto& [model, item] : this->m_dataflow.ports())
  {
    if(!item)
      continue;
    item->resetDrop();
    QGraphicsItem* parent = item->parentItem();
    Process::NodeItem* node{};
    while(parent && !(node = qgraphicsitem_cast<Process::NodeItem*>(parent)))
    {
      parent = parent->parentItem();
    }
    if(node)
      node->resetDrop();
  }
}

void ScenarioDocumentPresenter::recenterNodal()
{
  struct
  {
    void operator()(CentralIntervalDisplay& disp) const noexcept { }
    void operator()(CentralNodalDisplay& disp) const noexcept { disp.recenter(); }
    void operator()(ossia::monostate) const noexcept { }
  } vis{};

  ossia::visit(vis, m_centralDisplay);
}

void ScenarioDocumentPresenter::recenter()
{
  recenterNodal();
}

void ScenarioDocumentPresenter::setNodalMode(bool nodal)
{
  // Route through the toolbar action so its checked state stays in sync:
  // toggling it triggers on_timelineModeSwitch() -> switchMode().
  if(m_timelineAction)
    m_timelineAction->setChecked(!nodal);
  else
    switchMode(nodal);
}

void ScenarioDocumentPresenter::switchMode(bool nodal)
{
  const auto mode
      = nodal ? IntervalModel::ViewMode::Nodal : IntervalModel::ViewMode::Temporal;
  displayedInterval().setViewMode(mode);

  view().view().setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  view().view().setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  view().view().setDragMode(QGraphicsView::NoDrag);
  view().view().setContextMenuPolicy(Qt::DefaultContextMenu);

  // First clear the display
  m_centralDisplay.emplace<ossia::monostate>();

  // Then reconstruct depending on the mode we want
  if(nodal)
  {
    view().view().timebarVisible = false;

    m_centralDisplay.emplace<CentralNodalDisplay>(*this);
    // Its nodes are placed when it is laid out, on the next turn
    QTimer::singleShot(0, this, [this] { viewSettled(); });
  }
  else
  {
    // Until restoreZoom() has put the interval's zoom / center back, the view
    // only moves because it is being laid out.
    m_restoringView = true;
    m_centralDisplay.emplace<CentralIntervalDisplay>(*this);

    // It may happen that the score is closed and this event is called
    // and the event is processed before this is deleted, but after the interval
    // is, so we have to double-check
    QPointer<IntervalModel> itv = &displayedElements.interval();
    QTimer::singleShot(0, this, [this, itv] {
      if(itv)
        restoreZoom();
      if(view().view().timebarPlaying)
        startTimeBar();
    });
  }

  {
    const struct
    {
      void operator()(CentralIntervalDisplay& disp) const noexcept { disp.init(); }
      void operator()(CentralNodalDisplay& disp) const noexcept { disp.init(); }
      void operator()(ossia::monostate) const noexcept { }
    } init_vis{};
    ossia::visit(init_vis, m_centralDisplay);
  }

  /*
  for(auto& cable : m_dataflow.cables())
  {
    cable.second->check();
  }
  */
  view().showRulers(!nodal);
}

ScenarioDocumentPresenter::~ScenarioDocumentPresenter()
{
  delete m_miniLayer;

  m_centralDisplay.emplace<ossia::monostate>();

  for(auto& [cable, item] : m_dataflow.cables())
    delete item;
  m_dataflow.cables().clear();
  SCORE_ASSERT(m_dataflow.ports().empty());
  m_dataflow.ports().clear();
}

IntervalModel& ScenarioDocumentPresenter::displayedInterval() const noexcept
{
  return displayedElements.interval();
}

IntervalPresenter* ScenarioDocumentPresenter::displayedIntervalPresenter() const noexcept
{
  if(auto itv_pres = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
    return itv_pres->presenter.intervalPresenter();
  return nullptr;
}

void ScenarioDocumentPresenter::selectAll()
{
  auto processmodel = focusManager().focusedModel();
  if(processmodel)
  {
    m_selectionDispatcher.select(processmodel->selectableChildren());
  }
}

void ScenarioDocumentPresenter::deselectAll()
{
  m_selectionDispatcher.deselect();
}

const CentralDisplay& ScenarioDocumentPresenter::display() const noexcept
{
  return m_centralDisplay;
}

void ScenarioDocumentPresenter::selectTop()
{
  focusManager().focus(this);
  score::SelectionDispatcher{m_context.selectionStack}.select(Selection{
      &displayedElements.startState(), &displayedElements.interval(),
      &displayedElements.endState()});
}

void ScenarioDocumentPresenter::setZoomRatio(ZoomRatio newRatio)
{
  m_zoomRatio = newRatio;

  view().timeRuler().setZoomRatio(newRatio);

  const struct
  {
    ZoomRatio zoomRatio{};
    void operator()(CentralIntervalDisplay& disp) const noexcept
    {
      disp.presenter.on_zoomRatioChanged(zoomRatio);
    }
    void operator()(CentralNodalDisplay& disp) const noexcept { }
    void operator()(ossia::monostate) const noexcept { }
  } vis{m_zoomRatio};
  ossia::visit(vis, m_centralDisplay);

  for(auto& cbl : m_dataflow.cables())
  {
    if(cbl.second)
      cbl.second->resize();
  }
}

void ScenarioDocumentPresenter::on_dropInEmptyFullView(
    QPoint viewPos, const QMimeData* data)
{
  auto& ctx = m_context;
  ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      ctx, this->displayedInterval(), QPointF{}, *data);
}

void ScenarioDocumentPresenter::on_horizontalZoom(QPointF zoom, QPointF scenePoint)
{
  auto& map = view().minimap();

  // Position in pixels of the scroll in the viewport
  const double x_view = view().view().mapFromScene(scenePoint).x();
  const auto x_view_percent = x_view / double(view().viewportRect().width());

  // Zoom while keeping the zoomed-to position constant
  auto lh = map.leftHandle();
  auto rh = map.rightHandle();

  // Zoom
  lh += 0.01 * (rh - lh) * x_view_percent * zoom.y() / 2.;
  rh -= 0.01 * (rh - lh) * (1. - x_view_percent) * zoom.y() / 2.;

  if(lh < 0 && rh > 0)
  {
    // 0.3 to make sure that we don't "dezoom" too fast.
    lh *= -1. * 0.3;
    double ratio = 1. + lh / rh;
    auto& c = displayedInterval();

    const TimeVal cur = c.duration.guiDuration();
    const TimeVal grown = cur * ratio;
    const TimeVal limit = std::max(cur, ZoomPolicy::maxGuiDuration);
    c.duration.setGuiDuration(std::min(grown, limit));
    lh = 0;
    rh += lh;
  }
  view().minimap().modifyHandles(lh, rh);
}

void ScenarioDocumentPresenter::on_verticalZoom(QPointF zoom, QPointF scenePoint)
{
  auto z = ossia::clamp(zoom.y(), -100., 100.);
  if(z == 0.)
    return;
  auto& c = displayedInterval();
  const FullRack& slts = c.fullView();
  for(std::size_t i = 0; i < slts.size(); i++)
  {
    SlotId slot{i, Slot::FullView};
    c.setSlotHeight(slot, c.getSlotHeight(slot) + z);
  }
}

void ScenarioDocumentPresenter::on_timeRulerDragEvent(QPointF previous, QPointF current)
{
  view().view().scrollHorizontal(previous.x() - current.x());
}

void ScenarioDocumentPresenter::on_visibleRectChanged(const QRectF& rect)
{
  struct
  {
    const QRectF& rect;
    void operator()(CentralIntervalDisplay& disp) const noexcept
    {
      if(auto p = disp.presenter.intervalPresenter())
        p->on_visibleRectChanged(rect);
    }
    void operator()(CentralNodalDisplay& disp) const noexcept
    {
      disp.on_visibleRectChanged(rect);
    }
    void operator()(ossia::monostate) const noexcept { }
  } vis{rect};

  ossia::visit(vis, this->m_centralDisplay);
}

void ScenarioDocumentPresenter::setLargeView()
{
  auto& c = displayedInterval();

  c.duration.setGuiDuration(c.contentDuration());

  updateMinimap();
  // updateMinimap only sizes the minimap once there is a zoom; the large
  // view is what gives the first one, from handles spanning the view.
  view().minimap().setWidth(view().viewportRect().width());
  view().minimap().setLargeView();
}

void ScenarioDocumentPresenter::startTimeBar()
{
  auto& gv = view().view();
  gv.currentTimebar = &displayedInterval().duration;
  gv.timebarPlaying = true;
  updateTimeBar();

  view().updateBackgroundMode();
}

void ScenarioDocumentPresenter::stopTimeBar()
{
  view().view().currentTimebar = nullptr;
  view().view().timebarPlaying = false;
  view().view().timebarVisible = false;

  view().updateBackgroundMode();
}

bool ScenarioDocumentPresenter::isNodal() const noexcept
{
  return m_timelineAction && !m_timelineAction->isChecked();
}

void ScenarioDocumentPresenter::setAutoScroll(bool c)
{
  m_autoScroll = c;
}

static bool window_size_set = false;
void ScenarioDocumentPresenter::on_windowSizeChanged(QSize sz)
{
  // Queued: it can arrive while the document closes, after its model is gone.
  if(!displayedElements.hasInterval())
    return;

  // Keep the same zoom level with the new width.
  // Left handle should not move.
  auto new_w = view().viewWidth();
  if(new_w <= 0)
    return;

  // The zoom could not be computed while the view had no width: fit the
  // interval now that it has one.
  if(m_zoomPending)
  {
    m_zoomPending = false;
    restoreZoom();
  }

  if(m_zoomRatio == -1)
    return;

  view().timeRuler().setWidth(new_w);

  // Update the time interval if the window is greater.
  auto& c = displayedInterval();
  auto visible_rect = view().visibleSceneRect();
  if(visible_rect.width() > c.duration.guiDuration().toPixels(m_zoomRatio))
  {
    auto t = TimeVal::fromPixels(visible_rect.width(), m_zoomRatio);
    auto min_time = c.contentDuration();

    c.duration.setGuiDuration((min_time > t ? min_time : t));
  }

  updateMinimap();
  window_size_set = true;
}

void ScenarioDocumentPresenter::on_horizontalPositionChanged(int dx)
{
  // Prevent loops
  if(m_updatingView)
    return;

  // Don't update when in nodal (this breaks the zoom / position saving)
  auto itv = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay);
  if(!itv)
    return;

  auto& c = displayedInterval();
  auto& gv = view().view();

  // Scrolls from restoring the saved view, or from layout before there is a
  // zoom, are not the user's: storing them would round the loaded values.
  const bool userScroll = !m_reloadingMinimap && !m_restoringView && m_zoomRatio > 0;

  if(dx < 0 && !m_zooming && userScroll)
  {
    auto cur_rect = gv.mapToScene(gv.rect()).boundingRect();
    auto scene_rect = gv.sceneRect();
    if(cur_rect.x() + cur_rect.width() - dx > (scene_rect.width()))
    {
      auto t = TimeVal::fromPixels(cur_rect.x() + cur_rect.width() - dx, m_zoomRatio);
      c.duration.setGuiDuration(t);
      scene_rect.adjust(0, 0, 5, 0);
      gv.setSceneRect(scene_rect);
    }
  }
  else if(dx > 0 && !m_zooming && userScroll)
  {
    auto min_time = c.contentDuration();
    if(min_time < c.duration.guiDuration())
    {
      auto cur_rect = gv.mapToScene(gv.rect()).boundingRect();
      auto t = std::max(
          TimeVal::fromPixels(cur_rect.x() + cur_rect.width() - dx, m_zoomRatio),
          min_time);
      c.duration.setGuiDuration(t);

      auto scene_rect = gv.sceneRect();
      scene_rect.adjust(0, 0, -dx, 0);
      gv.setSceneRect(scene_rect);
    }
  }

  QRectF visible_scene_rect = view().visibleSceneRect();

  view().timeRuler().setStartPoint(
      TimeVal::fromPixels(visible_scene_rect.x(), m_zoomRatio));
  // dx == 0 (e.g. a time ruler change) did not move the view: the center is
  // the one already saved, recomputing it would only round it.
  if(userScroll && dx != 0)
  {
    const auto dur = c.duration.guiDuration();
    double center_pixel_percentage
        = (visible_scene_rect.center().x() / dur.toPixels(m_zoomRatio));
    c.setMidTime(dur * center_pixel_percentage);
  }

  if(!m_updatingMinimap)
  {
    updateMinimap();
  }
}

double ScenarioDocumentPresenter::computeReverseZoom(ZoomRatio r)
{
  const auto view_width = view().viewportRect().width();
  const auto dur = displayedInterval().duration.guiDuration();

  const auto map_w = view().minimap().width();

  return map_w * r * view_width / dur.impl;
}

ZoomRatio ScenarioDocumentPresenter::computeZoom(double l, double r)
{
  const auto map_w = view().minimap().width();
  const auto view_width = view().viewportRect().width();
  const auto dur = displayedInterval().duration.guiDuration();

  // Compute new zoom level
  const auto disptime = dur.impl * ((r - l) / map_w);
  return disptime / view_width;
}

ZoomRatio ScenarioDocumentPresenter::minZoomRatio() const noexcept
{
  // Not only the interval's own span: the boxes of its scenario may go past it
  const auto& c = displayedInterval();
  const auto extent = std::max(c.duration.guiDuration(), c.contentDuration());
  return ZoomPolicy::minZoomRatio(double(extent.impl));
}

double ScenarioDocumentPresenter::minHandleDistance(ZoomRatio minZoom) const noexcept
{
  // Inverse of computeZoom()
  const auto dur = displayedInterval().duration.guiDuration();
  if(dur.impl <= 0)
    return 0.;
  return minZoom * view().minimap().width() * view().viewportRect().width() / dur.impl;
}

void ScenarioDocumentPresenter::ensureZoomInRange()
{
  // In the middle of a zoom, which applies the limit itself
  if(m_zoomRatio <= 0 || m_updatingMinimap)
    return;
  if(!ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
    return;
  const auto viewWidth = view().viewportRect().width();
  if(viewWidth <= 0 || view().minimap().width() <= 0)
    return;

  const auto minZoom = minZoomRatio();
  if(m_zoomRatio >= minZoom)
    return;

  // The time at the center of the view stays there
  const auto dur = displayedInterval().duration.guiDuration();
  const double center = view().visibleSceneRect().center().x() * m_zoomRatio;
  auto& map = view().minimap();
  const double handleWidth = computeReverseZoom(minZoom);
  const double l = ossia::clamp(
      (center / minZoom - viewWidth / 2.) * viewWidth * minZoom / dur.impl, 0.,
      std::max(0., map.width() - handleWidth));
  map.setMinDistance(minHandleDistance(minZoom));
  // Not modifyHandles(), which clamps each handle against the other's old place
  map.restoreHandles(l, l + handleWidth);
}

void ScenarioDocumentPresenter::on_displayedProcessAdded(const Process::ProcessModel& proc)
{
  m_contentConnections.push_back(
      con(proc, &Process::ProcessModel::contentDurationChanged, this,
          &ScenarioDocumentPresenter::ensureZoomInRange));
  ensureZoomInRange();
}

void ScenarioDocumentPresenter::on_displayedProcessRemoving(
    const Process::ProcessModel& proc)
{
  // It may still say so while it is destroyed, with the interval half gone
  disconnect(&proc, &Process::ProcessModel::contentDurationChanged, this, nullptr);
}

//! The one process selected, if that is what is
static const Process::ProcessModel* selectedProcess(const score::SelectionStack& sel)
{
  const auto& s = sel.currentSelection();
  return s.size() == 1 ? qobject_cast<const Process::ProcessModel*>(s.at(0).data())
                       : nullptr;
}

std::pair<const Scenario::ProcessModel*, Scenario::Point>
ScenarioDocumentPresenter::scenarioUnderMouse() const
{
  auto& gv = view().view();
  const QPoint at = gv.viewport()->mapFromGlobal(QCursor::pos());
  if(!gv.viewport()->rect().contains(at))
    return {};
  for(QGraphicsItem* item : gv.items(at))
  {
    // What is drawn over the score and cannot be clicked is passed over
    if(item->acceptedMouseButtons() == Qt::NoButton)
      continue;
    // The first that can be: a box, a state... is not the emptiness
    if(item->type() != ScenarioView::Type)
      return {};
    auto view = static_cast<const ScenarioView*>(item);
    auto pres = view->presenter();
    if(!pres)
      return {};
    return {&pres->model(), pres->toScenarioPoint(view->mapFromScene(gv.mapToScene(at)))};
  }
  return {};
}

void ScenarioDocumentPresenter::pickProcessToAdd()
{
  const auto& selection = context().selectionStack.currentSelection();

  // A port: what can be cabled to it, put beside its node and chained to it
  // as the library does it. The new process's port of the same kind is then
  // selected, so that Tab again goes on with the chain.
  for(const auto& obj : selection)
  {
    auto port = qobject_cast<const Process::Port*>(obj.data());
    if(!port)
      continue;
    auto proc = qobject_cast<const Process::ProcessModel*>(port->parent());
    if(!proc || !closestParentInterval(port))
      break;

    QPointer<ScenarioDocumentPresenter> self = this;
    QPointer<const Process::Port> from = port;
    QPointer<const Process::ProcessModel> source = proc;
    pickProcess(
        context().app, Process::ProcessFlags::SupportsTemporal,
        [self, from, source](const Library::PickedProcess& p) {
      if(!self || !from || !source)
        return;
      auto& sel = self->context().selectionStack;
      const auto type = from->type();
      if(auto outlet = qobject_cast<const Process::Outlet*>(from.data()))
      {
        if(p.preset)
          loadPresetAfterPort(*self, *p.preset, *source, *outlet);
        else
          createProcessAfterPort(
              *self, Process::ProcessData{p.key, {}, p.customData}, std::nullopt, {},
              *source, *outlet);
        // They select the new process
        if(auto added = selectedProcess(sel); added && added != source)
          if(auto next = firstOutletOfType(*added, type))
            sel.pushNewSelection({const_cast<Process::Outlet*>(next)});
      }
      else if(auto inlet = qobject_cast<const Process::Inlet*>(from.data()))
      {
        if(p.preset)
          loadPresetBeforePort(*self, *p.preset, *source, *inlet);
        else
          createProcessBeforePort(
              *self, Process::ProcessData{p.key, {}, p.customData}, std::nullopt, {},
              *source, *inlet);
        if(auto added = selectedProcess(sel); added && added != source)
          if(auto next = firstInletOfType(*added, type))
            sel.pushNewSelection({const_cast<Process::Inlet*>(next)});
      }
    },
        Library::PickerOptions{portFilter(*port)});
    return;
  }

  // A node or a cable: what the library adds when a process or preset is
  // double-clicked in it, after the node or in the cable. A scenario that is
  // selected is not one: clicking in it selects it.
  const bool chains = ossia::any_of(selection, [](const auto& obj) {
    auto proc = qobject_cast<const Process::ProcessModel*>(obj.data());
    return (proc && !qobject_cast<const Scenario::ProcessModel*>(proc))
           || qobject_cast<const Process::Cable*>(obj.data());
  });
  if(chains && selection.size() == 1)
  {
    // From a node, what can be cabled after the outlet it would be cabled
    // from, as from that outlet
    Library::PickerOptions options;
    if(auto proc = qobject_cast<const Process::ProcessModel*>(selection.at(0).data()))
    {
      if(auto out = firstSignalOutlet(*proc))
        options.ports = portFilter(*out);
    }
    // In a cable, what can take what its source sends
    else if(auto cable = qobject_cast<const Process::Cable*>(selection.at(0).data()))
    {
      if(auto src = cable->source().try_find(context()))
        options.ports = portFilter(*src);
    }

    QPointer<ScenarioDocumentPresenter> self = this;
    pickProcess(
        context().app, Process::ProcessFlags::SupportsTemporal,
        [self](const Library::PickedProcess& p) {
      if(!self)
        return;
      if(p.preset)
        self->on_addPresetFromLibrary(*p.preset);
      else
        self->on_addProcessFromLibrary(
            Library::ProcessData{{p.key, p.name, p.customData}, {}, {}});
    }, std::move(options));
    return;
  }

  if(auto nodal = ossia::get_if<CentralNodalDisplay>(&m_centralDisplay);
     nodal && nodal->presenter)
  {
    auto& gv = view().view();
    const QPointF scenePos = gv.mapToScene(gv.mapFromGlobal(QCursor::pos()));
    nodal->presenter->openProcessPicker(nodal->presenter->pastePosition(scenePos));
    return;
  }

  // A box, or the box of a process, selected: in it. A scenario that is
  // selected is not one: clicking in it selects it.
  const IntervalModel* target{};
  for(const auto& obj : selection)
  {
    if(auto itv = qobject_cast<const IntervalModel*>(obj.data()))
      target = itv;
    else if(auto proc = qobject_cast<const Process::ProcessModel*>(obj.data());
            proc && !qobject_cast<const Scenario::ProcessModel*>(proc))
      target = qobject_cast<const IntervalModel*>(proc->parent());
    if(target)
      break;
  }

  const auto& ctx = context();
  // Else, the mouse over the emptiness of a scenario: a new box there
  if(!target)
    if(auto [scenario, pt] = scenarioUnderMouse(); scenario)
    {
      QPointer<const Scenario::ProcessModel> s = scenario;
      pickProcess(
          ctx.app, Process::ProcessFlags::SupportsTemporal,
          [s, pt, &ctx](const Library::PickedProcess& p) {
        if(!s)
          return;
        if(auto proc = addPickedProcessInNewBox(ctx, *s, pt, p))
          ctx.selectionStack.pushNewSelection({proc});
      });
      return;
    }

  if(!target)
    target = &displayedInterval();

  // The document may be closed before a process is picked.
  QPointer<const IntervalModel> itv = target;
  pickProcess(
      ctx.app, Process::ProcessFlags::SupportsTemporal,
      [itv, &ctx](const Library::PickedProcess& p) {
    if(!itv)
      return;
    addPickedProcessAndSelect(ctx, new Command::AddProcessInNewSlot, *itv, p);
  });
}

void ScenarioDocumentPresenter::on_addProcessFromLibrary(const Library::ProcessData& dat)
{
  if(&this->context().app.currentDocument()->document != &this->context().document)
    return;

  const struct
  {
    const Library::ProcessData& dat;
    void operator()(CentralIntervalDisplay& disp) const noexcept
    {
      disp.on_addProcessFromLibrary(dat);
    }
    void operator()(CentralNodalDisplay& disp) const noexcept
    {
      disp.on_addProcessFromLibrary(dat);
    }
    void operator()(ossia::monostate) const noexcept { }
  } vis{dat};
  ossia::visit(vis, m_centralDisplay);
}

void ScenarioDocumentPresenter::on_addPresetFromLibrary(const Process::Preset& dat)
{
  if(&this->context().app.currentDocument()->document != &this->context().document)
    return;

  const struct
  {
    const Process::Preset& dat;
    void operator()(CentralIntervalDisplay& disp) const noexcept
    {
      disp.on_addPresetFromLibrary(dat);
    }
    void operator()(CentralNodalDisplay& disp) const noexcept
    {
      disp.on_addPresetFromLibrary(dat);
    }
    void operator()(ossia::monostate) const noexcept { }
  } vis{dat};
  ossia::visit(vis, m_centralDisplay);
}

void ScenarioDocumentPresenter::on_cableItemCreated(Dataflow::CableItem* item)
{
  connect(
      item, &Dataflow::CableItem::dropReceived, this,
      &ScenarioDocumentPresenter::on_dropOnCable);
}

void ScenarioDocumentPresenter::on_dropOnCable(const QPointF& pos, const QMimeData& mime)
{
  auto item = qobject_cast<Dataflow::CableItem*>(QObject::sender());
  if(!item)
    return;

  auto dropOnCable = new Scenario::DropOnCable{*item, model(), m_context};
  dropOnCable->drop(pos, mime);
  dropOnCable->deleteLater();
}

void ScenarioDocumentPresenter::restoreZoom()
{
  // Same width as updateMinimap() and computeZoom(): the viewport's, which
  // leaves out the vertical scroll bar.
  const auto viewWidth = view().viewportRect().width();
  m_restoringView = true;
  if(viewWidth <= 0)
  {
    // Nothing to fit to yet: done again from the first resize.
    m_zoomPending = true;
    return;
  }

  if(auto z = displayedInterval().zoom(); z > 0)
  {
    auto& c = displayedInterval();
    const auto cstDur = c.duration.guiDuration();

    auto& minimap = view().minimap();
    minimap.setWidth(viewWidth);

    // Exact inverse of computeZoom(): any offset taken off here is not added
    // back there, and would shrink the saved zoom on every open.
    const double handle_width = computeReverseZoom(z);
    const double handle_center = (c.midTime() / cstDur) * viewWidth;

    // Moved rather than clipped at the edges of the minimap: clipping would
    // change the width, hence the zoom.
    const double lx = ossia::clamp(
        handle_center - handle_width / 2., 0., std::max(0., viewWidth - handle_width));

    minimap.setMinDistance(minHandleDistance(minZoomRatio()));
    m_reloadingMinimap = true;
    minimap.restoreHandles(lx, lx + handle_width);
    m_reloadingMinimap = false;
  }
  else
  {
    setLargeView();
  }

  // What the layout still does in answer to this (the queued minimap nudge,
  // the scroll bars settling) is not a user change either.
  QTimer::singleShot(0, this, [this] {
    m_restoringView = false;
    viewSettled();
  });
}

void ScenarioDocumentPresenter::on_viewReady()
{
  auto itv = QPointer<IntervalModel>{&displayedInterval()};
  QTimer::singleShot(0, this, [this, itv] {
    if(!itv)
      return;

    restoreZoom();

    if(!window_size_set)
      on_windowSizeChanged({});

    const struct
    {
      QRectF rect;
      void operator()(CentralIntervalDisplay& disp) const noexcept
      {
        disp.on_visibleRectChanged(rect);
      }
      void operator()(CentralNodalDisplay& disp) const noexcept
      {
        disp.on_visibleRectChanged(rect);
      }
      void operator()(ossia::monostate) const noexcept { }
    } vis{view().view().visibleRect()};
    ossia::visit(vis, m_centralDisplay);

    if(view().view().timebarPlaying)
      startTimeBar();
  });
}

void ScenarioDocumentPresenter::on_cableAdded(Process::Cable& c)
{
  // Run async because the cable model may have been
  // created before the port item have in e.g. an undo command
  ossia::qt::run_async(this, [this, ptr = QPointer{&c}] {
    if(ptr)
    {
      m_dataflow.createCable(*ptr, m_context, &view().scene());
    }
  });
}

void ScenarioDocumentPresenter::on_cableRemoving(const Process::Cable& c)
{
  auto it = m_dataflow.cables().find(const_cast<Process::Cable*>(&c));
  if(it != m_dataflow.cables().end())
  {
    delete it->second;
    m_dataflow.cables().erase(it);
  }
}

void ScenarioDocumentPresenter::on_timeRulerChanged()
{
  auto& tr = view().timeRuler();

  con(tr, &TimeRuler::drag, this, &ScenarioDocumentPresenter::on_timeRulerDragEvent);
  con(tr, &TimeRuler::scrubPressed, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubPressEvent);
  con(tr, &TimeRuler::scrubMoved, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubMoveEvent);
  con(tr, &TimeRuler::scrubReleased, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubReleaseEvent);

  if(m_zoomRatio > 0)
    tr.setZoomRatio(m_zoomRatio);
  tr.setWidth(view().viewWidth());

  struct
  {
    Scenario::TimeRulerBase& tr;
    void operator()(CentralIntervalDisplay& disp) const noexcept
    {
      if(auto p = disp.presenter.intervalPresenter())
      {
        tr.setGrid(p->grid());
        p->on_zoomRatioChanged(p->zoomRatio());
      }
    }
    void operator()(CentralNodalDisplay& disp) const noexcept { }
    void operator()(ossia::monostate) const noexcept { }
  } vis{tr};
  ossia::visit(vis, this->m_centralDisplay);

  on_horizontalPositionChanged(0);
}

void ScenarioDocumentPresenter::on_minimapChanged(double l, double r)
{
  // Nothing to fit to yet: the view is not laid out. The zoom would come
  // out as NaN and stick; it is computed again from the first resize.
  if(view().viewportRect().width() <= 0 || view().minimap().width() <= 0)
  {
    m_zoomPending = true;
    return;
  }

  m_updatingMinimap = true;
  auto& c = displayedInterval();
  const auto dur = c.duration.guiDuration();

  // Compute new zoom level, no finer than what keeps the whole interval
  // within the coordinates QGraphicsView can paint.
  const auto asked = computeZoom(l, r);
  const auto newZoom = std::max(asked, minZoomRatio());
  const bool clamped = newZoom > asked;

  // Compute new x position
  const auto newCstWidth = dur.toPixels(newZoom);
  auto view_width = view().viewportRect().width();
  const auto newX = newCstWidth * l / view_width;

  m_zooming = true;
  auto& gv = view().view();
  const auto& vp = *gv.viewport();
  const double w = vp.width();
  const double h = vp.height();

  const QRectF visible_scene_rect = view().visibleSceneRect();
  const double y = visible_scene_rect.top();

  // At a zoom forced coarser than the handles asked for, the interval may be
  // narrower than the view: it is extended to fill it and to reach the end of
  // what it contains, before the scene is laid out at the new zoom.
  if(clamped && newCstWidth < view_width)
    c.duration.setGuiDuration(
        std::max(TimeVal::fromPixels(view_width, newZoom), c.contentDuration()));

  // Set zoom. Even when it is the one already set: a display built since
  // (the temporal view coming back from the nodal one) starts at the
  // interval's stored zoom, which differs when the stored one could not be
  // honoured (an interval shorter than the view is fitted to it).
  setZoomRatio(newZoom);

  // Set viewport position
  auto newView = QRectF{newX, y, (qreal)w, (qreal)h};
  gv.ensureVisible(newView, 0., 0.);
  gv.viewport()->update();

  view().timeRuler().setWidth(gv.width());

  // Save state in interval
  if(!m_reloadingMinimap)
  {
    const auto newDur = c.duration.guiDuration();
    c.setZoom(newZoom);
    c.setMidTime(TimeVal(
        newDur.impl
        * (view().visibleSceneRect().center().x() / newDur.toPixels(newZoom))));
  }

  m_zooming = false;

  m_updatingMinimap = false;

  // The handles show the zoom the view took, not the one they asked for
  if(clamped)
    updateMinimap();
}

void ScenarioDocumentPresenter::on_executionTimer()
{
  if(auto n = ossia::get_if<CentralNodalDisplay>(&this->m_centralDisplay))
  {
    n->on_executionTimer();
  }
  else if(ossia::get_if<CentralIntervalDisplay>(&this->m_centralDisplay))
  {
    if(m_autoScroll)
      autoScroll();
  }
}

void ScenarioDocumentPresenter::autoScroll()
{
  const auto& sel = this->context().selectionStack.currentSelection();
  auto& root = this->model().baseInterval();

  const Scenario::IntervalModel* sel_itv = &root;
  if(sel.size() == 1)
  {
    if(auto i = qobject_cast<const Scenario::IntervalModel*>(sel.at(0)))
    {
      if(i->executing())
        sel_itv = i;
    }
  }

  if(!sel_itv)
    return;

  auto& dur = sel_itv->duration;
  auto delta = Scenario::timeDelta(sel_itv, &root);
  auto visible_play_percentage = [&] {
    if(dur.isMaxInfinite())
    {
      return std::min(dur.playPercentage(), 1.);
    }
    else
    {
      return dur.playPercentage();
    }
  };

  double exec_d = visible_play_percentage()
                  * (delta + dur.defaultDuration()).toPixels(this->m_zoomRatio);
  auto center = view().view().visibleRect().center();
  view().view().ensureVisible(
      {exec_d - 100, center.y() - 10, view().viewWidth() / 2., 20});
}

void ScenarioDocumentPresenter::on_timelineModeSwitch(bool b)
{
  const bool nodal = !b;
  const bool m_nodal = ossia::get_if<CentralNodalDisplay>(&this->m_centralDisplay);
  if(nodal && !m_nodal)
    switchMode(true);
  else if(!nodal && m_nodal)
    switchMode(false);
}

TimeVal ScenarioDocumentPresenter::timeRulerClickTime(QPointF pt) const noexcept
{
  // Signal comes from double click on TimeRuler
  const QRectF visible_scene_rect = view().visibleSceneRect();

  // 10: timeruler pixel delta
  return TimeVal::fromPixels(visible_scene_rect.x() + pt.x() - 10, m_zoomRatio);
}

void ScenarioDocumentPresenter::on_requestTransport(QPointF pt)
{
  auto& exec_ctx
      = m_context.app.guiApplicationPlugin<ScenarioApplicationPlugin>().execution();
  // The ruler date is relative to the displayed interval.
  exec_ctx.playIntervalAtDate(
      const_cast<IntervalModel*>(&displayedInterval()), timeRulerClickTime(pt));
}

void ScenarioDocumentPresenter::on_timeRulerScrubPressEvent(QPointF, QPointF pt)
{
  auto& exec
      = context().app.guiApplicationPlugin<ScenarioApplicationPlugin>().execution();
  m_scrubHandler.on_pressed(*this, exec, timeRulerClickTime(pt));

  auto& skin = score::Skin::instance();
  m_context.app.mainWindow->setCursor(skin.CursorPlayFromHere);
}
void ScenarioDocumentPresenter::on_timeRulerScrubMoveEvent(QPointF, QPointF pt)
{
  auto& exec
      = context().app.guiApplicationPlugin<ScenarioApplicationPlugin>().execution();
  m_scrubHandler.on_moved(*this, exec, timeRulerClickTime(pt));
}
void ScenarioDocumentPresenter::on_timeRulerScrubReleaseEvent(QPointF, QPointF pt)
{
  auto& exec
      = context().app.guiApplicationPlugin<ScenarioApplicationPlugin>().execution();
  m_scrubHandler.on_released(*this, exec, timeRulerClickTime(pt));
  m_scrubHandler.m_scrubbingTimer.stop();

  m_context.app.mainWindow->unsetCursor();
}

void ScenarioDocumentPresenter::updateRect(const QRectF& rect)
{
  view().view().setSceneRect(rect);
}

const Process::Context& ScenarioDocumentPresenter::context() const noexcept
{
  return m_context;
}

void ScenarioDocumentPresenter::updateTimeBar()
{
  auto& set = m_context.app.settings<Settings::Model>();
  auto& gv = view().view();
  // The interval view is recreated whenever the mode or the displayed interval
  // changes.
  auto* itv_pres = displayedIntervalPresenter();
  gv.currentView = itv_pres ? itv_pres->view() : nullptr;
  gv.timebarVisible = gv.timebarPlaying && set.getTimeBar() && gv.currentView
                      && (&displayedInterval().duration == gv.currentTimebar);
}

void ScenarioDocumentPresenter::updateMinimap()
{
  if(m_zoomRatio == -1)
    return;

  auto& minimap = view().minimap();

  const auto viewRect = view().viewportRect();
  const auto visibleSceneRect = view().visibleSceneRect();
  const auto viewWidth = viewRect.width();
  const auto cstDur = displayedInterval().duration.guiDuration();
  const auto cstWidth = cstDur.toPixels(m_zoomRatio);

  // ZoomRatio in the minimap view
  const auto zoomRatio = cstDur.impl / viewWidth;

  minimap.setWidth(viewWidth);
  if(m_miniLayer)
  {
    m_miniLayer->setWidth(viewWidth);
    m_miniLayer->setZoomRatio(zoomRatio);
  }

  // Handles no closer than the finest zoom on_minimapChanged() allows
  minimap.setMinDistance(minHandleDistance(minZoomRatio()));

  // Compute handle positions.
  const auto vp_x1 = visibleSceneRect.left();

  // Not visibleSceneRect().right(), which is one pixel short: computeZoom()
  // reads the handles as spanning the whole viewport width.
  const auto lh_x = viewWidth * (vp_x1 / cstWidth);
  const auto rh_x = viewWidth * ((vp_x1 + viewWidth) / cstWidth);

  minimap.setHandles(lh_x, rh_x);
}

void ScenarioDocumentPresenter::setDisplayedInterval(IntervalModel* itv)
{
  // Can't be a ref because of a qmetatype quirk
  auto& interval = *itv;
  auto& ctx = model().context();
  if(displayedElements.initialized())
  {
    if(&interval == &displayedElements.interval())
    {
      selectTop();
      return;
    }
  }

  auto& provider = ctx.app.interfaces<DisplayedElementsProviderList>();
  DisplayedElementsContainer elements
      = provider.make(&DisplayedElementsProvider::make, interval);
  if(!elements.interval)
  {
    qWarning() << "could not put interval in fullview";
    return;
  }

  // Null when it is being destroyed: its processes map then disconnects itself
  if(m_contentInterval)
  {
    auto& procs = m_contentInterval->processes;
    procs.added.disconnect<&ScenarioDocumentPresenter::on_displayedProcessAdded>(*this);
    procs.removing.disconnect<&ScenarioDocumentPresenter::on_displayedProcessRemoving>(
        *this);
  }
  displayedElements.setDisplayedElements(std::move(elements));

  view().addressBar().setTargetObject(score::IDocument::unsafe_path(interval));

  m_focusManager.focusNothing();

  disconnect(m_intervalConnection);
  disconnect(m_durationConnection);
  if(&interval != &model().baseInterval())
  {
    m_intervalConnection = con(interval, &QObject::destroyed, this, [&]() {
      setDisplayedInterval(&model().baseInterval());
    });
  }
  m_durationConnection
      = con(interval.duration, &IntervalDurations::guiDurationChanged, this, [this] {
          ensureZoomInRange();
          updateMinimap();
        });

  // A box, a paste, a load or a longer process in the interval: the zoom
  // must still fit what it spans
  for(auto& c : m_contentConnections)
    disconnect(c);
  m_contentConnections.clear();
  for(auto& proc : interval.processes)
    m_contentConnections.push_back(
        con(proc, &Process::ProcessModel::contentDurationChanged, this,
            &ScenarioDocumentPresenter::ensureZoomInRange));
  interval.processes.added.connect<&ScenarioDocumentPresenter::on_displayedProcessAdded>(
      *this);
  interval.processes.removing
      .connect<&ScenarioDocumentPresenter::on_displayedProcessRemoving>(*this);
  m_contentInterval = &interval;

  // Setup of the layer in the minimap
  delete m_miniLayer;
  m_miniLayer = nullptr;

  auto& layerFactoryList = ctx.app.interfaces<Process::LayerFactoryList>();
  for(auto& proc : interval.processes)
  {
    if(auto fac = layerFactoryList.findDefaultFactory(proc))
    {
      if((m_miniLayer = fac->makeMiniLayer(proc, nullptr)))
      {
        m_miniLayer->setHeight(40);
        m_miniLayer->setWidth(view().minimap().width());
        view().minimap().scene()->addItem(m_miniLayer);
        con(proc, &Process::ProcessModel::identified_object_destroying, this, [this] {
          delete m_miniLayer;
          m_miniLayer = nullptr;
        });
        break;
      }
    }
  }

  // Setup of the nodal stuff
  {
    if(m_timelineAction)
    {
      switch(interval.viewMode())
      {
        case Scenario::IntervalModel::Temporal:
          m_timelineAction->setChecked(true);
          break;
        case Scenario::IntervalModel::Nodal:
          m_timelineAction->setChecked(false);
          break;
      }
    }
    switchMode(interval.viewMode() == IntervalModel::ViewMode::Nodal);
  }

  // Timebar
  updateTimeBar();
}

void ScenarioDocumentPresenter::on_viewModelDefocused(const Process::ProcessModel* vm)
{
  // Deselect
  // Note : why these two lines ?
  // selectionStack.clear() should clear the selection everywhere anyway.
  if(vm)
    vm->setSelection({});

  score::IDocument::documentContext(*this).selectionStack.clearAllButLast();
}

void ScenarioDocumentPresenter::on_viewModelFocused(const Process::ProcessModel* process)
{
  // If the parent of the layer is a interval, we set the focus on the
  // interval too.
  auto slot = process->parent();
  if(!slot)
    return;
  auto rack = slot->parent();
  if(!rack)
    return;
  auto cm = rack->parent();
  if(auto interval = dynamic_cast<IntervalModel*>(cm))
  {
    if(m_focusedInterval)
      m_focusedInterval->focusChanged(false);

    m_focusedInterval = interval;
    m_focusedInterval->focusChanged(true);
  }
}

void ScenarioDocumentPresenter::focusFrontProcess()
{
  // TODO this snippet is useful, put it somewhere in some Toolkit file.
  auto itv_disp = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay);
  if(!itv_disp)
    return;
  FullViewIntervalPresenter* cst_pres = itv_disp->presenter.intervalPresenter();

  if(cst_pres && !cst_pres->getSlots().empty())
  {
    auto& firstSlot = cst_pres->getSlots().front();
    if(auto slt = firstSlot.getLayerSlot())
    {
      if(!slt->layers.empty())
      {
        if(auto p = slt->layers.front().mainPresenter())
          focusManager().focus(p);
      }
      else
      {
        qDebug() << "Warning: trying to focus slot with no layers";
      }
    }
    else
    {
      qDebug() << "Warning: trying to focus non-layer slot";
    }
  }
}

void ScenarioDocumentPresenter::goUpALevel()
{
  if(!this->displayedElements.initialized())
    return;

  QObject* itv = &this->displayedElements.interval();
  while(itv)
  {
    itv = itv->parent();
    if(auto itv_ = qobject_cast<const IntervalModel*>(itv))
    {
      setDisplayedInterval(const_cast<IntervalModel*>(itv_));
      return;
    }
  }
}

void ScenarioDocumentPresenter::setNewSelection(const Selection& old, const Selection& s)
{
  m_focusManager.selectionChanged();
  auto process = m_focusManager.focusedModel();
  auto clearProcessSelection = [this](Process::ProcessModel* process) {
    if(process)
    {
      process->setSelection(Selection{});
      process->selection.set(false);
      for(auto& con : m_processSelectionConnections)
        QObject::disconnect(con);
      m_processSelectionConnections.clear();
    }
  };

  ossia::hash_set<const QObject*> kept;
  if(!old.empty())
  {
    kept.reserve(s.size());
    for(const auto& e : s)
      kept.insert(e.data());
  }
  for(auto& e : old)
  {
    if(!kept.contains(e.data()))
    {
      if(auto proc = qobject_cast<Process::ProcessModel*>(e))
      {
        proc->selection.set(false);
      }
      else if(auto port = qobject_cast<Process::Port*>(e))
      {
        port->selection.set(false);
        if(auto proc = qobject_cast<Process::ProcessModel*>(port->parent()))
          proc->selection.set(false);
      }
      else if(auto cable = qobject_cast<Process::Cable*>(e))
      {
        cable->selection.set(false);
      }
    }
  }

  // Manages the selection (different case if we're
  // selecting something in a process, or something in full view)
  if(s.empty())
  {
    clearProcessSelection(process);
    displayedElements.setSelection(Selection{});

    // Note : once here was a call to defocus a presenter. Why ? See git blame.
  }
  else if(ossia::any_of(s, [&](const QObject* obj) {
            return obj == &displayedElements.interval()
                   || obj == &displayedElements.startTimeSync()
                   || obj == &displayedElements.endTimeSync()
                   || obj == &displayedElements.startEvent()
                   || obj == &displayedElements.endEvent()
                   || obj == &displayedElements.startState()
                   || obj == &displayedElements.endState();
          }))
  {
    clearProcessSelection(process);

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(
        *score::IDocument::documentFromObject(this));
    if(pres)
      m_focusManager.focus(pres);

    displayedElements.setSelection(s);
  }
  else
  {
    displayedElements.setSelection(Selection{});

    // We know by the presenter that all objects
    // in a given selection are in the same Process.
    std::vector<Process::ProcessModel*> selectedProcesses;
    for(auto& elt : s)
    {
      if(auto obj = qobject_cast<Process::ProcessModel*>(elt))
        selectedProcesses.push_back(obj);
    }

    if(selectedProcesses.empty())
    {
      // Select child of processes
      auto newProc = Process::parentProcess(*s.begin());
      if(newProc)
      {
        if(process && process != newProc)
        {
          clearProcessSelection(process);
        }

        newProc->setSelection(s);
        if(process)
        {
          process->selection.set(false);
        }
        newProc->selection.set(true);

        m_processSelectionConnections.push_back(connect(
            newProc, &Process::ProcessModel::identified_object_destroying, this,
            &ScenarioDocumentPresenter::deselectAll, Qt::UniqueConnection));
      }
      else
      {
        // NOTE: happens when we delete a cable in full nodal view
        qDebug() << "Weird case ?? " << (QObject*)s.begin()->data();
        if(process)
          clearProcessSelection(process);
      }
    }
    else
    {
      if(process && !ossia::contains(selectedProcesses, process))
      {
        clearProcessSelection(process);
      }

      for(auto newProc : selectedProcesses)
      {
        newProc->selection.set(true);
        m_processSelectionConnections.push_back(connect(
            newProc, &Process::ProcessModel::identified_object_destroying, this,
            &ScenarioDocumentPresenter::deselectAll, Qt::UniqueConnection));
      }
    }

    for(auto& elt : s)
    {
      if(auto cable = qobject_cast<Process::Cable*>(elt.data()))
        cable->selection.set(true);
      else if(auto port = qobject_cast<Process::Port*>(elt.data()))
        port->selection.set(true);
    }
  }

  view().view().setFocus();
}

Process::ProcessFocusManager& ScenarioDocumentPresenter::focusManager() const noexcept
{
  return m_focusManager;
}
}
