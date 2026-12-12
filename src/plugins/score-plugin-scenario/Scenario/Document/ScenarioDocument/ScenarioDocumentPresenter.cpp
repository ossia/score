// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioDocumentPresenter.hpp"
#include <QSignalBlocker>
#include <Scenario/Document/Interval/IntervalHeader.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Process/ProcessHost.hpp>
#include <Scenario/Document/State/StateModel.hpp>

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
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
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
#include <Library/Snippet.hpp>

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

  // Escape is not an action: a layer with its own selection hears it here.
  con(view().view(), &ProcessGraphicsView::keyPress, this, [this](QKeyEvent* e) {
    if(e->key() == Qt::Key_Escape)
      if(auto layer = focusManager().focusedPresenter())
        layer->deselectAll();
  });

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
    con(bar, &AddressBarWidget::processSelected, this,
        [this, &ctx](Process::ProcessModel* proc) {
      if(auto docView = ctx.document.view())
      {
        auto& views = docView->centralViews();
        views.showView(views.mainView());
      }
      setDisplayedProcess(proc);
    });
  }

  // Full views requested from a process's header, node or script.
  Process::setFullViewHandler([](const Process::ProcessModel& proc) {
    auto doc = score::IDocument::documentFromObject(proc);
    if(!doc)
      return;
    auto pres = score::IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(*doc);
    if(!pres)
      return;
    if(auto docView = doc->context().document.view())
    {
      auto& views = docView->centralViews();
      views.showView(views.mainView());
    }
    // Asked again for the process shown alone: leaves it.
    if(pres->displayedProcess() == &proc)
      pres->goUpALevel();
    else
      pres->setDisplayedProcess(&proc);
  });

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

  // Need to reset cables & ports in case of drop
  // due to https://bugreports.qt.io/browse/QTBUG-140114
  con(view().view(), &ProcessGraphicsView::dropFinished, this,
      &ScenarioDocumentPresenter::on_dropFinished);
}

void ScenarioDocumentPresenter::on_dropFinished()
{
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
    void operator()(CentralProcessDisplay&) const noexcept { }
  } vis{};

  ossia::visit(vis, m_centralDisplay);
}

void ScenarioDocumentPresenter::recenter()
{
  recenterNodal();
}

void ScenarioDocumentPresenter::setNodalMode(bool nodal)
{
  // The mode is the interval's: asked for while a process is shown alone, it
  // is the interval that gets shown, in that mode.
  if(m_displayedProcess)
  {
    auto& itv = displayedInterval();
    itv.setViewMode(
        nodal ? IntervalModel::ViewMode::Nodal : IntervalModel::ViewMode::Temporal);
    setDisplayedInterval(&itv);
    return;
  }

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
      void operator()(CentralProcessDisplay&) const noexcept { }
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

  m_displayedProcess = nullptr;
  updateTimelineAction();

  // The view outlives this presenter: nothing of it may still point here.
  view().setFullViewWidgets(nullptr, nullptr);
  view().view().timebarPercentage = {};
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
  if(auto layer = focusManager().focusedPresenter(); layer && layer->selectAll())
    return;
  auto processmodel = focusManager().focusedModel();
  if(processmodel)
  {
    m_selectionDispatcher.select(processmodel->selectableChildren());
  }
}

void ScenarioDocumentPresenter::deselectAll()
{
  if(auto layer = focusManager().focusedPresenter(); layer && layer->deselectAll())
    return;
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
    void operator()(CentralProcessDisplay&) const noexcept { }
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
  // A process shown alone: the rest of its interval is out of sight, nothing
  // is added there.
  if(m_displayedProcess)
    return;
  auto& ctx = m_context;
  ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      ctx, this->displayedInterval(), QPointF{}, *data);
}

void ScenarioDocumentPresenter::on_horizontalZoom(QPointF zoom, QPointF scenePoint)
{
  if(showsNoTimeline())
    return;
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

    c.duration.setGuiDuration(c.duration.guiDuration() * ratio);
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
  // A process shown alone takes the height of the view: the slots of its
  // interval are not there to resize.
  if(m_displayedProcess)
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
    void operator()(CentralProcessDisplay& disp) const noexcept
    {
      disp.on_visibleRectChanged(rect);
    }
    void operator()(ossia::monostate) const noexcept { }
  } vis{rect};

  ossia::visit(vis, this->m_centralDisplay);
  updateSoloHeight();
}

bool ScenarioDocumentPresenter::showsNoTimeline() const noexcept
{
  return ossia::get_if<CentralProcessDisplay>(&m_centralDisplay);
}

void ScenarioDocumentPresenter::setLargeView()
{
  if(showsNoTimeline())
    return;
  auto& c = displayedInterval();

  // A process shown alone: its own whole length, hosted ones included.
  auto whole = c.contentDuration();
  if(auto proc = m_displayedProcess.data(); proc && m_soloSavedView)
    whole = std::max(whole, TimeVal{proc->contentDuration() * 1.1});
  c.duration.setGuiDuration(whole);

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
  // The interval's mode: a process shown alone in it has none.
  return displayedElements.initialized()
         && displayedInterval().viewMode() == IntervalModel::ViewMode::Nodal;
}

void ScenarioDocumentPresenter::updateTimelineAction()
{
  if(!m_timelineAction)
    return;
  // The action is shared by every document.
  auto current = m_context.app.currentDocument();
  if(current && &current->document != &m_context.document)
    return;
  // Timeline or nodes is a choice for an interval: a process shown alone has
  // one view.
  m_timelineAction->setEnabled(!m_displayedProcess);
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
  // A full view without a time axis has nothing to zoom: the interval's
  // view is fitted again when it comes back.
  if(showsNoTimeline())
    return;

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
  updateSoloHeight();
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
  // Nor is the center of a process shown alone its interval's.
  if(userScroll && dx != 0 && !m_soloSavedView)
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
        if(auto box = addPickedProcessInNewBox(ctx, *s, pt, p))
          score::SelectionDispatcher{ctx.selectionStack}.select(*box);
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
    Command::Macro m{new Command::AddProcessInNewSlot, ctx};
    if(addPickedProcess(m, *itv, p))
      m.commit();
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
    void operator()(CentralProcessDisplay&) const noexcept { }
  } vis{dat};
  // A process shown alone hides the rest of its interval: nothing is added
  // there out of sight. What is selected in the process takes the new one,
  // else a host puts it among its children.
  if(m_displayedProcess)
  {
    // A snippet is content of a timeline or a node view, not a process.
    if(dat.key == Library::snippetKey())
      return;
    if(!(selectionIsInShownProcess()
         && CentralIntervalDisplay::addProcessToSelection(*this, dat)))
      addToShownHost(&dat, nullptr);
    return;
  }
  ossia::visit(vis, m_centralDisplay);
}

bool ScenarioDocumentPresenter::selectionIsInShownProcess() const noexcept
{
  auto shown = m_displayedProcess.data();
  const auto& sel = m_context.selectionStack.currentSelection();
  if(!shown || sel.empty())
    return false;
  for(const auto& obj : sel)
  {
    if(!obj)
      return false;
    // A cable is not a child of the processes it links, and what goes next
    // to a port goes next to its process: a port of the shown process itself
    // would put it in the hidden interval.
    const QObject* o = obj.data();
    if(auto cable = qobject_cast<const Process::Cable*>(o))
      o = cable->source().try_find(m_context);
    if(qobject_cast<const Process::Port*>(o))
      o = o->parent();
    bool inside = false;
    for(o = o ? o->parent() : nullptr; o && !inside; o = o->parent())
      inside = o == shown;
    if(!inside)
      return false;
  }
  return true;
}

bool ScenarioDocumentPresenter::addToShownHost(
    const Library::ProcessData* proc, const Process::Preset* preset)
{
  auto shown = m_displayedProcess.data();
  if(!shown || !shown->asHost())
    return false;
  auto& host = const_cast<Process::ProcessModel&>(*shown);
  const auto& children = host.asHost()->childProcesses();
  // Next to the last child, as a drop at the same place would.
  QPointF pos{20., 20.};
  for(const auto& child : children)
    pos.setX(std::max(pos.x(), child.position().x() + child.size().width() + 40.));
  Command::Macro m{new Command::DropChildProcesses, m_context};
  if(proc)
    m.createChildProcess(host, proc->key, proc->customData, pos);
  else if(preset)
    m.loadChildProcessFromPreset(host, *preset, pos);
  m.commit();
  return true;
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
    void operator()(CentralProcessDisplay&) const noexcept { }
  } vis{dat};
  if(m_displayedProcess)
  {
    if(!(selectionIsInShownProcess()
         && CentralIntervalDisplay::addPresetToSelection(*this, dat)))
      addToShownHost(nullptr, &dat);
    return;
  }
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

  // A process shown alone is shown whole: the saved zoom is its interval's.
  if(auto z = displayedInterval().zoom(); z > 0 && !m_soloSavedView)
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

    minimap.setMinDistance(2. * viewWidth / cstDur.impl);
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
      void operator()(CentralProcessDisplay&) const noexcept { }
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
    void operator()(CentralProcessDisplay&) const noexcept { }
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
  if(showsNoTimeline())
    return;

  m_updatingMinimap = true;
  auto& c = displayedInterval();
  const auto dur = c.duration.guiDuration();

  // Compute new zoom level
  // 1000 flicks per pixels -> roughly 800 pixels for one millisecond
  const auto newZoom = std::max(computeZoom(l, r), 1000.);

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

  // Save state in interval; not that of a process shown alone in it.
  if(!m_reloadingMinimap && !m_soloSavedView)
  {
    c.setZoom(newZoom);
    c.setMidTime(TimeVal(
        dur.impl * (view().visibleSceneRect().center().x() / dur.toPixels(newZoom))));
  }

  m_zooming = false;

  m_updatingMinimap = false;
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
  if(m_displayedProcess)
    return;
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
  gv.timebarPercentage = [this]() -> std::optional<double> {
    if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
      return fv->soloPlayPercentage();
    return std::nullopt;
  };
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

  // Compute min handle spacing.
  // The maximum zoom in the main view should be 10 pixels for one millisecond.
  // Given the viewWidth and the guiDuration, compute the distance required.
  minimap.setMinDistance(2. * viewWidth / cstDur.impl);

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
  const bool leaving = m_displayedProcess;
  leaveProcess();
  if(displayedElements.initialized() && !leaving)
  {
    if(&interval == &displayedElements.interval())
    {
      selectTop();
      return;
    }
  }
  displayInterval(interval);
}

static const Process::ProcessModel* hostProcessOf(const Process::ProcessModel& p) noexcept
{
  auto host = qobject_cast<const Process::ProcessModel*>(p.parent());
  return host && host->asHost() ? host : nullptr;
}

void ScenarioDocumentPresenter::leaveProcess()
{
  if(m_soloSavedView)
  {
    if(auto itv = m_soloSavedView->interval.data())
    {
      itv->duration.setGuiDurationToSave(std::nullopt);
      itv->duration.setGuiDuration(m_soloSavedView->guiDuration);
      itv->setZoom(m_soloSavedView->zoom);
      itv->setMidTime(m_soloSavedView->midTime);
    }
    m_soloSavedView.reset();
  }
  m_displayedProcess = nullptr;
  updateTimelineAction();
  disconnect(m_processConnection);
  for(auto removing : m_processContainers)
    removing->disconnect<&ScenarioDocumentPresenter::on_processRemoving>(this);
  m_processContainers.clear();
  view().setFullViewWidgets(nullptr, nullptr);
}

void ScenarioDocumentPresenter::setDisplayedProcess(const Process::ProcessModel* proc)
{
  if(!proc || proc == m_displayedProcess)
    return;
  auto factory = m_context.processList.findDefaultFactory(*proc);
  if(!factory || !factory->hasFullView(*proc))
    return;

  // The interval the process plays in gives it its time: the closest one
  // that can be shown.
  auto& provider = m_context.app.interfaces<DisplayedElementsProviderList>();
  IntervalModel* itv = closestParentInterval(proc->parent());
  while(itv && !provider.make(&DisplayedElementsProvider::make, *itv).interval)
    itv = closestParentInterval(itv->parent());
  if(!itv)
    return;

  leaveProcess();
  m_displayedProcess = proc;
  m_processInterval = itv;
  // The view of the interval is its own: kept aside for as long as the
  // process is shown, whose length is the one shown, and put back after.
  m_soloSavedView
      = SavedIntervalView{itv, itv->zoom(), itv->midTime(), itv->duration.guiDuration()};
  itv->duration.setGuiDurationToSave(itv->duration.guiDuration());
  QPointer<IntervalModel> around = itv;
  QPointer<const Process::ProcessModel> host = hostProcessOf(*proc);
  // Deleted without a container telling first: its layers go now, the view
  // is rebuilt once out of its destructor.
  m_processConnection = con(*proc, &QObject::destroyed, this, [this, around, host] {
    leaveProcess();
    m_centralDisplay.emplace<ossia::monostate>();
    showAfterRemoval(nullptr, host, around);
  });

  // The process, or a host above it, removed: leave before its layer goes.
  for(const QObject* obj = proc; obj && obj != itv; obj = obj->parent())
  {
    auto p = qobject_cast<const Process::ProcessModel*>(obj);
    if(!p)
      continue;
    Nano::Signal<void(const Process::ProcessModel&)>* removing{};
    if(auto parentItv = qobject_cast<IntervalModel*>(p->parent()))
      removing = &parentItv->processes.removing;
    else if(auto parentSt = qobject_cast<StateModel*>(p->parent()))
      removing = &parentSt->stateProcesses.removing;
    else if(auto host = Process::asHost(p->parent()))
      removing = &host->childProcesses().removing;
    if(removing)
    {
      removing->connect<&ScenarioDocumentPresenter::on_processRemoving>(this);
      m_processContainers.push_back(removing);
    }
  }

  displayInterval(*itv);
  view().addressBar().setTargetObject(score::IDocument::unsafe_path(*proc));
}

void ScenarioDocumentPresenter::on_processRemoving(const Process::ProcessModel& p)
{
  auto shown = m_displayedProcess.data();
  if(!shown)
    return;
  bool above = false;
  for(const QObject* o = shown; o && !above; o = o->parent())
    above = o == &p;
  if(!above)
    return;
  // The removal is under way: the interval may still list the process. Drop
  // its view now, then show it again where it went if it was only moved,
  // else its host, else the interval.
  // When the document closes, all of them go before this runs.
  QPointer<IntervalModel> around = m_processInterval.data();
  QPointer<const Process::ProcessModel> host = hostProcessOf(p);
  leaveProcess();
  m_centralDisplay.emplace<ossia::monostate>();
  showAfterRemoval(shown, host, around);
}

void ScenarioDocumentPresenter::showAfterRemoval(
    QPointer<const Process::ProcessModel> moved,
    QPointer<const Process::ProcessModel> host, QPointer<IntervalModel> around)
{
  QPointer<IntervalModel> base = &model().baseInterval();
  QTimer::singleShot(
      0, this, [this, moved, host, around, base, generation = m_displayGeneration] {
    // Something else was shown since.
    if(generation != m_displayGeneration)
      return;
    for(auto proc : {moved, host})
    {
      if(!proc)
        continue;
      setDisplayedProcess(proc.data());
      if(m_displayedProcess)
        return;
    }
    if(around)
      displayInterval(*around);
    else if(base)
      displayInterval(*base);
  });
}

void ScenarioDocumentPresenter::showProcessDisplay()
{
  auto proc = m_displayedProcess.data();
  auto factory = m_context.processList.findDefaultFactory(*proc);
  const bool temporal = factory->fullViewIsTemporal(*proc);

  auto& gv = view().view();
  // A full view without a time axis fills the view, and only scrolls when
  // it cannot be made as short.
  gv.setHorizontalScrollBarPolicy(
      temporal ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
  gv.setVerticalScrollBarPolicy(
      temporal ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAsNeeded);
  gv.setDragMode(QGraphicsView::NoDrag);
  gv.setContextMenuPolicy(Qt::DefaultContextMenu);

  view().setFullViewWidgets(nullptr, nullptr);
  m_centralDisplay.emplace<ossia::monostate>();
  updateTimelineAction();

  if(temporal)
  {
    // The interval's full view with this process alone, at the view's height:
    // its ruler, zoom, play bar and tools.
    m_restoringView = true;
    m_centralDisplay.emplace<CentralIntervalDisplay>(*this);
    ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay)->init();
    if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
      fv->setSolo(proc);
    updateSoloHeight();

    // The process's whole duration.
    QPointer<const Process::ProcessModel> shown = proc;
    QTimer::singleShot(0, this, [this, shown] {
      if(!shown || shown != m_displayedProcess)
        return;
      restoreZoom();
      setLargeView();
      if(view().view().timebarPlaying)
        startTimeBar();
    });
    view().showRulers(true);
  }
  else
  {
    gv.timebarVisible = false;
    m_centralDisplay.emplace<CentralProcessDisplay>(*this, *proc);
    ossia::get_if<CentralProcessDisplay>(&m_centralDisplay)->init();
    view().showRulers(false);
    // Laid out on the next turn
    QTimer::singleShot(0, this, [this] { viewSettled(); });
  }

  // What the process puts around its full view.
  Process::LayerPresenter* shown{};
  if(auto d = ossia::get_if<CentralProcessDisplay>(&m_centralDisplay))
    shown = d->presenter;
  else if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
    if(!fv->getSlots().empty())
      if(auto slt = fv->getSlots().front().getLayerSlot(); slt && !slt->layers.empty())
        shown = slt->layers.front().mainPresenter();
  if(shown)
  {
    auto w = factory->makeFullViewWidgets(
        const_cast<Process::ProcessModel&>(*proc), m_context, *shown);
    view().setFullViewWidgets(w.top, w.side);
    // The process is the one edited here: actions and the inspector follow
    // it, with either kind of full view.
    m_context.focusDispatcher.focus(shown);
    score::SelectionDispatcher{m_context.selectionStack}.select(*proc);
  }
}

void ScenarioDocumentPresenter::updateSoloHeight()
{
  if(!m_displayedProcess)
    return;
  if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
  {
    // The scene is the interval's view and its margin: the slot takes what
    // the view has left once the headers and the footer are counted, so that
    // nothing is left to scroll to.
    const double h = view().view().viewport()->height();
    fv->setSoloHeight(
        h - FullViewSceneMargin - IntervalHeader::headerHeight()
        - SlotHeader::headerHeight() - SlotFooter::footerHeight());
  }
}

void ScenarioDocumentPresenter::displayInterval(IntervalModel& interval)
{
  ++m_displayGeneration;
  auto& ctx = model().context();

  auto& provider = ctx.app.interfaces<DisplayedElementsProviderList>();
  DisplayedElementsContainer elements
      = provider.make(&DisplayedElementsProvider::make, interval);
  if(!elements.interval)
  {
    qWarning() << "could not put interval in fullview";
    return;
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
          updateMinimap();
        });

  // Setup of the layer in the minimap
  delete m_miniLayer;
  m_miniLayer = nullptr;

  auto& layerFactoryList = ctx.app.interfaces<Process::LayerFactoryList>();
  auto showInMinimap = [&](const Process::ProcessModel& proc) {
    auto fac = layerFactoryList.findDefaultFactory(proc);
    if(!fac || !(m_miniLayer = fac->makeMiniLayer(proc, nullptr)))
      return false;
    m_miniLayer->setHeight(40);
    m_miniLayer->setWidth(view().minimap().width());
    view().minimap().scene()->addItem(m_miniLayer);
    con(proc, &Process::ProcessModel::identified_object_destroying, this,
        [this, layer = m_miniLayer] {
      // Unless the minimap shows another process by now
      if(m_miniLayer != layer)
        return;
      delete m_miniLayer;
      m_miniLayer = nullptr;
    });
    return true;
  };
  // The minimap is an overview of what is shown: the process shown alone,
  // else the first process of the interval that has one.
  if(auto shown = m_displayedProcess.data())
  {
    showInMinimap(*shown);
  }
  else
  {
    for(auto& proc : interval.processes)
      if(showInMinimap(proc))
        break;
  }

  if(m_displayedProcess)
  {
    showProcessDisplay();
    updateTimeBar();
    return;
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

  // From a process shown alone: its host if it is hosted, else its interval.
  if(auto proc = m_displayedProcess.data())
  {
    if(auto host = qobject_cast<const Process::ProcessModel*>(proc->parent());
       host && host->asHost())
      setDisplayedProcess(host);
    else
      setDisplayedInterval(&displayedInterval());
    return;
  }

  // From an interval: the interval above it, or the process it is in when
  // that one is hosted, since only its host shows it.
  for(QObject* obj = displayedElements.interval().parent(); obj; obj = obj->parent())
  {
    if(auto itv = qobject_cast<IntervalModel*>(obj))
    {
      setDisplayedInterval(itv);
      return;
    }
    if(auto proc = qobject_cast<const Process::ProcessModel*>(obj);
       proc && Process::asHost(proc->parent()))
    {
      setDisplayedProcess(proc);
      // Not one that shows alone: the next step up.
      if(m_displayedProcess == proc)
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
