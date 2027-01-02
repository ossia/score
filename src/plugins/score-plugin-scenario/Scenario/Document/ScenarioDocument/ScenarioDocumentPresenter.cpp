// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioDocumentPresenter.hpp"
#include <QSignalBlocker>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/Interval/IntervalHeader.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Process/ProcessHost.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include "ZoomPolicy.hpp"

#include <Process/Dataflow/Port.hpp>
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
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsModel.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsProviderList.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsToolPalette/DisplayedElementsToolPaletteFactoryList.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneLaunchBar.hpp>
#include <Scenario/Document/Interval/SceneReadoutBar.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Minimap/OverviewButton.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Document/ScenarioDocument/NodalOverview.hpp>
#include <Scenario/Document/ScenarioDocument/AddressBarWidget.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioScene.hpp>
#include <Scenario/Document/TimeRuler/TimeRuler.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/HostLayer.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessWidget.hpp>
#include <LocalTree/ScriptableReference.hpp>
#include <Library/Snippet.hpp>

#include <QTimer>
#include <score/widgets/HelpInteraction.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/actions/Toolbar.hpp>
#include <score/actions/ToolbarManager.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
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
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>

#include <ossia-qt/invoke.hpp>

#include <QApplication>
#include <QCursor>
#include <QDebug>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QActionGroup>
#include <QMenu>
#include <QScrollBar>
#include <QSize>
#include <QToolBar>
#include <QGraphicsProxyWidget>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QWidgetAction>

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

namespace
{
//! Its arrow is centred on the capitals of the address beside it, which are not
//! in the middle of the line
class BackButton final : public QToolButton
{
  void paintEvent(QPaintEvent*) override
  {
    QStylePainter p{this};
    QStyleOptionToolButton opt;
    initStyleOption(&opt);
    opt.icon = {};
    p.drawComplexControl(QStyle::CC_ToolButton, opt);

    // The arrow is from 1/8 to 6/8 of the height of its icon
    constexpr double arrowCenter = 3.5 / 8.;
    const QFontMetricsF text{score::Skin::instance().Bold10Pt};
    const double y = (height() - text.height()) / 2. + text.ascent()
                     - text.capHeight() / 2. - arrowCenter * iconSize().height();
    icon().paint(
        &p, QRect{QPoint{(width() - iconSize().width()) / 2, qRound(y)}, iconSize()},
        Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled,
        isDown() ? QIcon::On : QIcon::Off);
  }
};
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

  // The overview beside the timeline: after each edit, and at most a few times
  // a second while the timeline changes otherwise (an interval being dragged, a
  // sound file read, a value moving)
  con(ctx.document.commandStack(), &score::CommandStack::stackChanged, this,
      &ScenarioDocumentPresenter::refreshVerticalMinimap);
  {
    auto throttle = new QTimer{this};
    throttle->setSingleShot(true);
    throttle->setInterval(300);
    connect(
        throttle, &QTimer::timeout, this,
        &ScenarioDocumentPresenter::refreshVerticalMinimap);
    connect(
        view().view().scene(), &QGraphicsScene::changed, throttle, [this, throttle] {
      if(!throttle->isActive() && ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
        throttle->start();
    });
  }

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

  // In the node view, the keyboard zooms and fits the nodes: the timeline's
  // minimap is not shown.
  con(view(), &ScenarioDocumentView::setLargeView, this, [this] {
    if(auto canvas = nodeCanvas())
      canvas->rescale();
    else
      setLargeView();
  });
  con(view(), &ScenarioDocumentView::keyboardZoom, this, [this](int direction) {
    if(auto canvas = nodeCanvas())
    {
      if(direction > 0)
        canvas->zoomPlus();
      else
        canvas->zoomMinus();
    }
    else
    {
      if(direction > 0)
        view().minimap().zoomIn();
      else
        view().minimap().zoomOut();
    }
  });

  con(view().timeRuler(), &TimeRuler::drag, this,
      &ScenarioDocumentPresenter::on_timeRulerDragEvent);
  con(view().timeRuler(), &TimeRuler::scrubPressed, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubPressEvent);
  con(view().timeRuler(), &TimeRuler::scrubMoved, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubMoveEvent);
  con(view().timeRuler(), &TimeRuler::scrubReleased, this,
      &ScenarioDocumentPresenter::on_timeRulerScrubReleaseEvent);
  con(view().timeRuler(), &TimeRuler::menuRequested, this,
      &ScenarioDocumentPresenter::on_timeRulerMenu);
  con(view(), &ScenarioDocumentView::timeRulerChanged, this,
      &ScenarioDocumentPresenter::on_timeRulerChanged);

  con(view().minimap(), &Minimap::visibleRectChanged, this,
      &ScenarioDocumentPresenter::on_minimapChanged);
  view().extendButton().setAction(
      [this] { extendShownDuration(); }, [this] { return extendedDuration(); });
  view().fitButton().setAction(
      [this] { setLargeView(); }, [this] { return wholeDuration(); });

  con(view(), &ScenarioDocumentView::requestTransport, this,
      &ScenarioDocumentPresenter::on_requestTransport);

  // Escape is not an action: a layer with its own selection hears it here.
  con(view().view(), &ProcessGraphicsView::keyPress, this, [this](QKeyEvent* e) {
    if(e->key() == Qt::Key_Escape && !e->isAutoRepeat())
      on_escape();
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
      auto& views = docView->centralViews();
      views.setNavigationWidget(&bar);

      auto back = new BackButton;
      back->setObjectName("BackButton");
      back->setIcon(makeIcons(
          QStringLiteral(":/icons/arrow_up_on.png"),
          QStringLiteral(":/icons/arrow_up_off.png"),
          QStringLiteral(":/icons/arrow_up_disabled.png")));
      back->setAutoRaise(true);
      back->setFocusPolicy(Qt::TabFocus);
      score::setSkinIconSize(back, 16);
      back->hide();
      connect(back, &QToolButton::clicked, this, [this, &views] {
        views.showView(views.mainView());
        // Queued: what it leaves can have the focus, or be under the mouse
        QTimer::singleShot(0, this, &ScenarioDocumentPresenter::goUpALevel);
      });
      views.setBackWidget(back);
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

  // Timeline | Nodes, before the views the document's processes open
  if(auto docView = ctx.document.view())
  {
    auto& views = docView->centralViews();
    updateViewSelector();
    connect(
        &views, &score::CentralViewStack::mainViewModeRequested, this,
        [this](int mode) {
      if(!m_displayedProcess)
        setNodalMode(mode == 1);
    });
    connect(
        &views, &score::CentralViewStack::currentViewChanged, this,
        &ScenarioDocumentPresenter::updateDocumentTools);
    setupDocumentTools();
  }

  // The canvas' items are laid out for the skin's fonts, and keep copies of
  // its pixmaps, when they are made: with another skin, they are made again.
  // Once the changes settle: a colour dragged in the skin editor changes the
  // skin at every step.
  m_skinRelayout.setSingleShot(true);
  m_skinRelayout.setInterval(250);
  connect(&m_skinRelayout, &QTimer::timeout, this, [this] {
    // Not while the document closes: its interval may be gone already
    if(displayedElements.hasInterval())
    {
      if(m_displayedProcess)
        showProcessDisplay();
      else
        switchMode(isNodal());
    }
  });
  con(score::Skin::instance(), &score::Skin::changed, this,
      [this] { m_skinRelayout.start(); });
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
  const ZoomRatio zoom
      = std::max({double((end - start).impl) / viewWidth, minZoom, m_zoomRatio});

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

void ScenarioDocumentPresenter::recenter()
{
  if(auto nodal = ossia::get_if<CentralNodalDisplay>(&m_centralDisplay))
    nodal->recenter();
  else if(auto canvas = nodeCanvas())
    canvas->recenter();
}

void ScenarioDocumentPresenter::setNodalMode(bool nodal)
{
  // Chosen: kept as it is from now on
  if(displayedElements.hasInterval())
    displayedInterval().setViewModeSettled();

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

  if(nodal != isNodal())
    switchMode(nodal);
}

void ScenarioDocumentPresenter::switchMode(bool nodal)
{
  const auto mode
      = nodal ? IntervalModel::ViewMode::Nodal : IntervalModel::ViewMode::Temporal;
  displayedInterval().setViewMode(mode);

  // The node canvas pans by itself, past any edge: its scroll bars would have
  // nothing to scroll. The timeline scrolls vertically with its overview.
  view().view().setHorizontalScrollBarPolicy(
      nodal ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAlwaysOn);
  view().view().setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
      {
        restoreZoom();
        // The height to scroll in is known once it is laid out
        if(auto disp = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
          disp->restoreScroll();
      }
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
  view().sceneBar().setInterval(nodal ? &displayedInterval() : nullptr);
  view().showRulers(!nodal);
  if(auto nodes = ossia::get_if<CentralNodalDisplay>(&m_centralDisplay);
     nodes && nodes->playedRow())
    view().showTimeRuler(true);

  if(auto docView = m_context.document.view())
    docView->centralViews().setMainViewMode(nodal ? 1 : 0);
  updateDocumentTools();
  viewModeChanged(nodal);
}

void ScenarioDocumentPresenter::setupDocumentTools()
{
  auto docView = m_context.document.view();
  if(!docView)
    return;

  std::vector<const score::Toolbar*> bars;
  for(const auto& [key, tb] : m_context.app.toolbars.get())
    if(tb.row() == Qt::NoToolBarArea && tb.toolbar())
      bars.push_back(&tb);
  ossia::sort(bars, [](auto lhs, auto rhs) { return lhs->column() < rhs->column(); });

  auto header = new QWidget;
  header->setObjectName("DocumentTools");
  auto lay = new score::MarginLess<QHBoxLayout>{header};
  lay->setSpacing(2);
  m_sceneReadout = new SceneReadoutBar{header};
  lay->addWidget(m_sceneReadout);
  auto& column = view().timelineTools();
  for(auto tb : bars)
  {
    // The edition tools of the timeline go beside it
    const bool timelineTools = tb->key() == StringKey<score::Toolbar>("Tools");
    for(QAction* act : tb->toolbar()->actions())
    {
      if(timelineTools)
      {
        if(act->isSeparator())
          column.addSeparator();
        else
          column.addAction(act);
        continue;
      }
      if(act->isSeparator() || qobject_cast<QWidgetAction*>(act))
        continue;
      auto btn = new QToolButton;
      btn->setDefaultAction(act);
      // Its own action on a click, the menu of its options on the arrow
      if(act->menu())
        btn->setPopupMode(QToolButton::MenuButtonPopup);
      btn->setAutoRaise(true);
      btn->setFocusPolicy(Qt::NoFocus);
      score::setSkinIconSize(btn, 20);
      // A button hidden in a view keeps its room: the others, and the view
      // selector centred beside them, stay where they are when switching
      auto policy = btn->sizePolicy();
      policy.setRetainSizeWhenHidden(true);
      btn->setSizePolicy(policy);
      lay->addWidget(btn);
      m_headerTools.emplace_back(btn, score::shownInViews(act));
    }
  }
  docView->centralViews().setToolsWidget(header);

  // Zoom, for whichever of the timeline or the nodes is shown
  {
    auto& zoom = view().zoomTools();
    const auto add
        = [&zoom, this](const QString& text, const QString& icon, auto f) -> QAction* {
      auto act = new QAction{text, &zoom};
      setIcons(
          act, QStringLiteral(":/icons/zoom_%1_on.png").arg(icon),
          QStringLiteral(":/icons/zoom_%1_hover.png").arg(icon),
          QStringLiteral(":/icons/zoom_%1_off.png").arg(icon),
          QStringLiteral(":/icons/zoom_%1_disabled.png").arg(icon));
      connect(act, &QAction::triggered, this, f);
      zoom.addAction(act);
      return act;
    };
    auto in = add(tr("Zoom in"), QStringLiteral("in"), [this] { view().keyboardZoom(1); });
    score::setHelp(
        in, score::withShortcut(tr("Zoom in"), QKeySequence::ZoomIn),
        score::withShortcut(tr("Zoom in"), QKeySequence::ZoomIn)
            + tr("\nZoom in on the timeline or on the nodes, whichever is shown."));
    auto out
        = add(tr("Zoom out"), QStringLiteral("out"), [this] { view().keyboardZoom(-1); });
    score::setHelp(
        out, score::withShortcut(tr("Zoom out"), QKeySequence::ZoomOut),
        score::withShortcut(tr("Zoom out"), QKeySequence::ZoomOut)
            + tr("\nZoom out of the timeline or of the nodes, whichever is shown."));
    const QKeySequence large{tr("Ctrl+0")};
    m_centerNodes = add(tr("Actual size"), QStringLiteral("actual"), [this] {
      if(auto canvas = nodeCanvas())
        canvas->rescale();
    });
    score::setHelp(
        m_centerNodes, score::withShortcut(tr("Actual size"), large),
        score::withShortcut(tr("Actual size"), large)
            + tr("\nShow the nodes at their own size."));
    // The timeline's whole duration, or all the nodes
    auto fit = add(tr("Fit everything in view"), QStringLiteral("fit"), [this] {
      if(auto canvas = nodeCanvas())
        canvas->recenter();
      else
        view().setLargeView();
    });
    score::setHelp(
        fit, tr("Fit everything in view"),
        tr("Fit everything in view\nThe whole duration of the timeline, or all the "
           "nodes. In the timeline, %1 does the same.")
            .arg(large.toString(QKeySequence::NativeText)));
    // The nodes' overview: when nodes are out of the view, always, or never
    m_nodesOverview = add(tr("Overview"), QStringLiteral("overview"), [] {});
    score::setHelp(
        m_nodesOverview, tr("Overview"),
        tr("Overview\nWhen to show the map of all the nodes, in the corner of the "
           "view: while some are out of view, always, or never."));
    {
      auto menu = new QMenu{&zoom};
      auto group = new QActionGroup{menu};
      const auto choice = [&](const QString& text, NodalOverview::Mode mode) {
        auto act = menu->addAction(text);
        act->setCheckable(true);
        group->addAction(act);
        // The choice is the same for every document: another may have changed it
        connect(menu, &QMenu::aboutToShow, act, [act, mode] {
          act->setChecked(NodalOverview::mode() == mode);
        });
        connect(
            act, &QAction::triggered, this, [mode] { NodalOverview::setMode(mode); });
      };
      choice(tr("When nodes are out of view"), NodalOverview::Automatic);
      choice(tr("Always"), NodalOverview::Always);
      choice(tr("Never"), NodalOverview::Hidden);
      m_nodesOverview->setMenu(menu);
      if(auto btn = qobject_cast<QToolButton*>(zoom.widgetForAction(m_nodesOverview)))
        btn->setPopupMode(QToolButton::InstantPopup);
    }
  }
  updateDocumentTools();
}

void ScenarioDocumentPresenter::updateDocumentTools()
{
  auto docView = m_context.document.view();
  if(!docView)
    return;

  // The bit of the view shown, as score::setShownInViews numbers them
  const auto& views = docView->centralViews();
  const bool score = views.currentView() == views.mainView();
  // A process shown alone has the tools of the timeline, or of the nodes for
  // those it hosts, or none
  const bool timeline = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay);
  const bool nodal = nodeCanvas();
  const unsigned shown = !score     ? score::otherViews
                         : timeline ? 1u << 0
                         : nodal || (m_displayedProcess && m_displayedProcess->asHost())
                             ? 1u << 1
                                    : 0u;
  for(auto& [btn, where] : m_headerTools)
    if(btn)
      btn->setVisible(where & shown);
  view().timelineTools().setVisible(timeline);
  view().zoomTools().setVisible(timeline || nodal);
  if(m_centerNodes)
    m_centerNodes->setVisible(nodal);
  if(m_nodesOverview)
    m_nodesOverview->setVisible(nodal);
}

ScenarioDocumentPresenter::~ScenarioDocumentPresenter()
{
  delete m_miniLayer;

  m_displayedProcess = nullptr;

  // The view outlives this presenter: nothing of it may still point here.
  view().setFullViewWidgets(nullptr, nullptr);
  view().view().timebarPercentage = {};
  if(m_sceneReadout)
    m_sceneReadout->setInterval(nullptr);
  view().sceneBar().setInterval(nullptr);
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

Process::LayerPresenter* ScenarioDocumentPresenter::editedLayer() const noexcept
{
  if(auto v = dynamic_cast<Process::LayerView*>(view().scene().focusItem()))
    if(auto layer = v->editor())
      return layer;
  return m_focusManager.focusedPresenter();
}

void ScenarioDocumentPresenter::selectAll()
{
  if(auto layer = editedLayer(); layer && layer->selectAll())
    return;
  auto processmodel = focusManager().focusedModel();
  if(processmodel)
  {
    m_selectionDispatcher.select(processmodel->selectableChildren());
  }
}

void ScenarioDocumentPresenter::deselectAll()
{
  if(auto layer = editedLayer(); layer && layer->deselectAll())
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
    void operator()(CentralNodalDisplay& disp) const noexcept { disp.fitRow(); }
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
  auto date = TimeVal::zero();
  if(auto itv = qobject_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
  {
    const auto pos = view().view().mapToScene(viewPos);
    if(itv->dropOnRuler(pos, *data))
      return;
    date = dateOfDrop(
        ctx, displayedInterval(), itv->view()->mapFromScene(pos).x(), m_zoomRatio);
  }
  ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      ctx, this->displayedInterval(), QPointF{}, *data, date);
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
  updateSlotHeights();
}

NodeCanvas* ScenarioDocumentPresenter::nodeCanvas() const noexcept
{
  if(auto nodal = ossia::get_if<CentralNodalDisplay>(&m_centralDisplay))
    return nodal->presenter;
  if(auto process = ossia::get_if<CentralProcessDisplay>(&m_centralDisplay))
    return process->canvas;
  return nullptr;
}

bool ScenarioDocumentPresenter::showsNoTimeline() const noexcept
{
  return ossia::get_if<CentralProcessDisplay>(&m_centralDisplay);
}

TimeVal ScenarioDocumentPresenter::wholeDuration() const
{
  auto whole = displayedInterval().contentDuration();
  // A process shown alone: its own whole length, hosted ones included.
  if(auto proc = m_displayedProcess.data(); proc && m_soloSavedView)
    whole = std::max(whole, TimeVal{proc->contentDuration() * 1.1});
  return whole;
}

void ScenarioDocumentPresenter::setLargeView()
{
  if(showsNoTimeline())
    return;
  displayedInterval().duration.setGuiDuration(wholeDuration());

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
  return displayedElements.hasInterval()
         && displayedInterval().viewMode() == IntervalModel::ViewMode::Nodal;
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

  // Update the time interval if the window is greater. The nodes, which have more
  // room, do not show it.
  auto& c = displayedInterval();
  auto visible_rect = view().visibleSceneRect();
  if(!isNodal()
     && visible_rect.width() > c.duration.guiDuration().toPixels(m_zoomRatio))
  {
    auto t = TimeVal::fromPixels(visible_rect.width(), m_zoomRatio);
    auto min_time = c.contentDuration();

    c.duration.setGuiDuration((min_time > t ? min_time : t));
  }

  updateMinimap();
  updateSlotHeights();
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

void ScenarioDocumentPresenter::scheduleZoomCheck()
{
  // A process says its content changed once per element: once per note a
  // command adds or removes in a piano roll. Its length is computed from all of
  // them, so it is checked once, when the command has ended.
  if(std::exchange(m_zoomCheckQueued, true))
    return;
  // A closing document destroys its model and then runs the event loop with
  // the presenter still alive
  QPointer<const IntervalModel> itv = &displayedInterval();
  QMetaObject::invokeMethod(
      this,
      [this, itv] {
        m_zoomCheckQueued = false;
        if(itv && itv == &displayedInterval())
          ensureZoomInRange();
      },
      Qt::QueuedConnection);
}

void ScenarioDocumentPresenter::on_displayedProcessAdded(const Process::ProcessModel& proc)
{
  m_contentConnections.push_back(
      con(proc, &Process::ProcessModel::contentDurationChanged, this,
          &ScenarioDocumentPresenter::scheduleZoomCheck));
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

//! The port of the input or output node of a chain.
static const Process::Port* endOfChain(const Process::ProcessModel& proc)
{
  const auto host = Process::asHost(static_cast<const QObject*>(proc.parent()));
  if(!host || host->chainedSignals().empty())
    return nullptr;
  const auto find = [&](const auto& ports) -> const Process::Port* {
    const Process::Port* first{};
    for(auto port : ports)
      if(auto inner = host->innerPort(*port); inner && inner->parent() == &proc)
      {
        if(!inner->cables().empty())
          return inner;
        if(!first)
          first = inner;
      }
    return first;
  };
  if(auto p = find(host->hostProcess().inlets()))
    return p;
  return find(host->hostProcess().outlets());
}

static bool inChain(const Process::ProcessModel& proc)
{
  const auto host = Process::asHost(static_cast<const QObject*>(proc.parent()));
  return host && !host->chainedSignals().empty();
}

Dataflow::HostPresenter* ScenarioDocumentPresenter::graphToAddIn() const
{
  auto& gv = view().view();
  const auto& selection = context().selectionStack.currentSelection();
  if(selection.size() > 1)
    return nullptr;
  const QObject* selected = selection.empty() ? nullptr : selection.at(0).data();

  // The one under the mouse, unless something else than what it is in is
  // selected
  const QPoint at = gv.mapFromGlobal(QCursor::pos());
  if(gv.viewport()->rect().contains(at))
    for(auto item = gv.itemAt(at); item; item = item->parentItem())
      if(auto host = dynamic_cast<Dataflow::HostView*>(item); host && host->presenter())
      {
        if(!selected)
          return host->presenter();
        for(const QObject* o = &host->presenter()->model();
            qobject_cast<const Process::ProcessModel*>(o); o = o->parent())
          if(o == selected)
            return host->presenter();
        break;
      }

  // The one of the process selected, or shown alone
  if(m_displayedProcess)
    for(auto item : gv.scene()->items())
      if(auto host = dynamic_cast<Dataflow::HostView*>(item);
         host && host->presenter() && host->isVisible())
        if(auto model = &host->presenter()->model();
           model == selected
           || (!selected && (model == m_displayedProcess || model == shownProcess())))
          return host->presenter();
  return nullptr;
}

void ScenarioDocumentPresenter::pickProcessToAdd()
{
  // What is selected out of the process shown alone is hidden: nothing goes
  // next to it.
  const Selection selection = m_displayedProcess && !selectionIsInShownProcess()
                                  ? Selection{}
                                  : context().selectionStack.currentSelection();

  // A port: what can be cabled to it, put beside its node and chained to it
  // as the library does it. The new process's port of the same kind is then
  // selected, so that Tab again goes on with the chain.
  for(const auto& obj : selection)
  {
    auto port = qobject_cast<const Process::Port*>(obj.data());
    if(!port && selection.size() == 1)
      if(auto node = qobject_cast<const Process::ProcessModel*>(obj.data()))
        port = endOfChain(*node);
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
      const auto named = [&](Process::ProcessModel& created, score::Dispatcher& disp) {
        keepPickedName(created, p.name, self->context().app, disp);
      };
      if(auto outlet = qobject_cast<const Process::Outlet*>(from.data()))
      {
        if(p.preset)
          loadPresetAfterPort(*self, *p.preset, *source, *outlet);
        else
          createProcessAfterPort(
              *self, Process::ProcessData{p.key, {}, p.customData}, std::nullopt, named,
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
              *self, Process::ProcessData{p.key, {}, p.customData}, std::nullopt, named,
              *source, *inlet);
        if(auto added = selectedProcess(sel); added && added != source)
          if(auto next = firstInletOfType(*added, type))
            sel.pushNewSelection({const_cast<Process::Inlet*>(next)});
      }
    },
        Library::PickerOptions{portFilter(*port)});
    return;
  }

  {
    auto& gv = view().view();
    const QPoint at = gv.mapFromGlobal(QCursor::pos());
    if(gv.viewport()->rect().contains(at))
      for(auto item = gv.itemAt(at); item; item = item->parentItem())
        if(auto adds = dynamic_cast<AddsProcesses*>(item);
           adds && adds->addProcessAt(gv.mapToScene(at)))
          return;
    // The keyboard may be in it with the mouse elsewhere
    if(auto adds = dynamic_cast<AddsProcesses*>(gv.scene()->focusItem());
       adds && adds->addProcessAt(gv.mapToScene(at)))
      return;
  }

  // The emptiness of the graph of a process: anything can go there.
  if(auto graph = graphToAddIn())
  {
    auto& gv = view().view();
    graph->openProcessPicker(
        graph->nodePosition(gv.mapToScene(gv.mapFromGlobal(QCursor::pos()))));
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
    // from, as from that outlet; beside an effect of a lane, modulators too
    Library::PickerOptions options;
    if(auto proc = qobject_cast<const Process::ProcessModel*>(selection.at(0).data()))
    {
      if(auto out = firstSignalOutlet(*proc); out && !inChain(*proc))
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

  if(auto canvas = nodeCanvas())
  {
    auto& gv = view().view();
    const QPointF scenePos = gv.mapToScene(gv.mapFromGlobal(QCursor::pos()));
    canvas->openProcessPicker(canvas->pastePosition(scenePos));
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
  {
    // The interval around a process shown alone is hidden too
    if(m_displayedProcess)
      return;
    target = &displayedInterval();
  }

  // The document may be closed before a process is picked.
  QPointer<const IntervalModel> itv = target;
  pickProcess(
      ctx.app, Process::ProcessFlags::SupportsTemporal,
      [itv, &ctx, self = QPointer{this}](const Library::PickedProcess& p) {
    if(!itv || !self)
      return;
    self->addInSight([&] {
      addPickedProcessAndSelect(ctx, new Command::AddProcessInNewSlot, *itv, p);
    });
  });
}

template <typename F>
void ScenarioDocumentPresenter::addInSight(F&& add)
{
  const auto& processes = displayedInterval().processes;
  std::vector<Id<Process::ProcessModel>> had;
  had.reserve(processes.size());
  for(const auto& proc : processes)
    had.push_back(proc.id());
  add();
  const auto shown
      = qobject_cast<const FullViewIntervalPresenter*>(displayedIntervalPresenter());
  const auto added = ossia::find_if(
      processes, [&](const auto& proc) { return !ossia::contains(had, proc.id()); });
  if(!shown || added == processes.end())
    return;
  if(const auto slot = shown->slotRect(*added); !slot.isEmpty())
  {
    const auto x = view().visibleSceneRect().center().x();
    view().view().ensureVisible(QRectF{x, slot.top(), 1., slot.height()}, 0, 0);
  }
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
    if(dat.key == Library::snippetKey())
    {
      insertSnippetInShownProcess(dat.customData);
      return;
    }
    if(!(selectionIsInShownProcess()
         && CentralIntervalDisplay::addProcessToSelection(*this, dat)))
      addToShownHost(&dat, nullptr);
    return;
  }
  addInSight([&] { ossia::visit(vis, m_centralDisplay); });
}

void ScenarioDocumentPresenter::insertSnippetInShownProcess(const QString& path)
{
  if(auto timeline = ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay))
  {
    timeline->insertSnippet(path);
  }
  else if(auto canvas = nodeCanvas())
  {
    auto& gv = view().view();
    const QPointF scenePos = gv.mapToScene(gv.mapFromGlobal(QCursor::pos()));
    insertSnippetInHost(
        m_context, *m_displayedProcess, canvas->pastePosition(scenePos), path);
  }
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
  const QPointF pos = newChildPosition(*host.asHost());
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
  addInSight([&] { ossia::visit(vis, m_centralDisplay); });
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
  con(tr, &TimeRuler::menuRequested, this, &ScenarioDocumentPresenter::on_timeRulerMenu);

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
    void operator()(CentralNodalDisplay& disp) const noexcept { disp.useRuler(tr); }
    void operator()(ossia::monostate) const noexcept { }
    void operator()(CentralProcessDisplay&) const noexcept { }
  } vis{tr};
  ossia::visit(vis, this->m_centralDisplay);

  on_horizontalPositionChanged(0);
}

TimeVal ScenarioDocumentPresenter::extendedDuration() const
{
  const TimeVal cur = displayedInterval().duration.guiDuration();
  return std::max(cur, std::min(TimeVal{cur * 1.5}, ZoomPolicy::maxGuiDuration));
}

void ScenarioDocumentPresenter::extendShownDuration()
{
  auto& map = view().minimap();
  if(showsNoTimeline() || map.width() <= 0.)
    return;

  auto& c = displayedInterval();
  const TimeVal cur = c.duration.guiDuration();
  const TimeVal longer = extendedDuration();
  if(longer <= cur || cur <= TimeVal::zero())
    return;
  // From the date it starts at to the new end
  const double left = map.leftHandle() * double(cur.impl) / longer.impl;
  c.duration.setGuiDuration(longer);
  map.modifyHandles(left, map.width());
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

  // Save state in interval; not that of a process shown alone in it.
  if(!m_reloadingMinimap && !m_soloSavedView)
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

TimeVal ScenarioDocumentPresenter::timeRulerClickTime(QPointF pt) const noexcept
{
  // Signal comes from double click on TimeRuler
  const QRectF visible_scene_rect = view().visibleSceneRect();

  // 10: timeruler pixel delta
  if(auto nodes = ossia::get_if<CentralNodalDisplay>(&m_centralDisplay))
    return TimeVal::fromPixels(pt.x() - 10, nodes->zoomRatio());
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

void ScenarioDocumentPresenter::on_timeRulerMenu(QPointF pt, QPoint screenPos)
{
  auto menu = new QMenu{&view().rulerView()};
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setObjectName(QStringLiteral("TimeRulerMenu"));
  addPlayFromHereActions(*menu, displayedInterval(), timeRulerClickTime(pt));
  menu->popup(screenPos);
}

void ScenarioDocumentPresenter::updateRect(const QRectF& rect)
{
  view().view().setSceneRect(rect);
}

void ScenarioDocumentPresenter::refreshVerticalMinimap()
{
  updateVerticalMinimap();
  if(auto& strip = view().verticalMinimap(); strip.isVisible())
    strip.refresh();
}

void ScenarioDocumentPresenter::updateVerticalMinimap()
{
  auto& strip = view().verticalMinimap();
  auto itv = displayedElements.hasInterval()
                     && ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay)
                 ? qobject_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter())
                 : nullptr;
  if(!itv)
  {
    strip.clear();
    return;
  }

  // Each slot of the interval at the height the timeline shows it
  std::vector<VerticalMinimap::Band> bands;
  bands.reserve(itv->getSlots().size());
  for(const SlotPresenter& slot : itv->getSlots())
  {
    if(auto layer = slot.getLayerSlot(); layer && !layer->layers.empty())
    {
      if(auto v = layer->layers.front().mainView())
      {
        const auto r = v->mapRectToScene(v->boundingRect());
        bands.push_back({r.top(), r.height(), &layer->layers.front().model()});
      }
    }
    else if(auto nodal = slot.getNodalSlot(); nodal && nodal->view)
    {
      const auto r = nodal->view->mapRectToScene(nodal->view->boundingRect());
      bands.push_back({r.top(), r.height(), nullptr});
    }
  }
  // Across what the score holds: up to the end of its last interval, or its
  // whole duration if something else than a scenario fills it. What the
  // timeline shows past that is empty.
  const TimeVal duration = displayedInterval().duration.defaultDuration();
  TimeVal span = TimeVal::zero();
  for(const auto& band : bands)
  {
    auto sc = qobject_cast<const Scenario::ProcessModel*>(band.process);
    // Loops go on up to the interval's end
    if(sc && !(sc->loops() && sc->loopDuration() < duration))
      for(const IntervalModel& c : sc->intervals)
        span = std::max(
            span, c.date() + c.duration.defaultDuration() - sc->startOffset());
    else if(band.process)
      span = std::max(span, duration);
  }
  if(span <= TimeVal::zero())
    span = duration;
  strip.setInterval(
      itv->view()->scenePos().y(),
      itv->view()->intervalColor(Process::Style::instance()).color());
  strip.setContent(
      std::move(bands), std::max(span, TimeVal::fromMsecs(1)).impl,
      duration.impl);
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
  const bool visible = gv.timebarPlaying && set.getTimeBar() && gv.currentView
                       && (&displayedInterval().duration == gv.currentTimebar)
                       && !(m_displayedProcess
                            && m_displayedProcess->flags()
                                   & Process::ProcessFlags::NoTimeAxis);
  if(std::exchange(gv.timebarVisible, visible) != visible)
    view().updateBackgroundMode();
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
  const auto lh_x = viewWidth * (visibleSceneRect.left() / cstWidth);
  const auto rh_x = viewWidth * (visibleSceneRect.right() / cstWidth);

  minimap.setHandles(lh_x, rh_x);

  updateVerticalMinimap();
}

void ScenarioDocumentPresenter::setDisplayedInterval(IntervalModel* itv)
{
  // Can't be a ref because of a qmetatype quirk
  auto& interval = *itv;
  const bool leaving = m_displayedProcess;
  leaveProcess();
  if(displayedElements.hasInterval() && !leaving)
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
      const TimeVal gui = itv->duration.guiDurationToSave();
      itv->duration.setGuiDurationToSave(std::nullopt);
      itv->duration.setGuiDuration(gui);
      itv->setZoom(m_soloSavedView->zoom);
      itv->setMidTime(m_soloSavedView->midTime);
    }
    m_soloSavedView.reset();
  }
  if(const auto host = m_displayedProcess ? m_displayedProcess->asHost() : nullptr)
    host->shownChildChanged.disconnect<&ScenarioDocumentPresenter::showProcessPath>(this);
  m_displayedProcess = nullptr;
  disconnect(m_processConnection);
  for(auto removing : m_processContainers)
    removing->disconnect<&ScenarioDocumentPresenter::on_processRemoving>(this);
  m_processContainers.clear();
  view().setFullViewWidgets(nullptr, nullptr);
}

void ScenarioDocumentPresenter::setDisplayedProcess(const Process::ProcessModel* proc)
{
  if(!proc)
    return;
  if(const auto host = Process::asHost(proc->parent()); host && host->showChild(*proc))
  {
    setDisplayedProcess(&host->hostProcess());
    // What is added goes in it
    const auto inIt = [&](const auto& selected) {
      for(const QObject* o = selected.data(); o; o = o->parent())
        if(o == proc)
          return true;
      return false;
    };
    if(shownProcess() == proc
       && !ossia::any_of(m_context.selectionStack.currentSelection(), inIt))
      score::SelectionDispatcher{m_context.selectionStack}.select(*proc);
    return;
  }
  if(proc == m_displayedProcess)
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
      = SavedIntervalView{itv, itv->zoom(), itv->midTime()};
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
    else if(auto scene = qobject_cast<SceneModel*>(p->parent()))
      removing = &scene->processes.removing;
    else if(auto host = Process::asHost(p->parent()))
      removing = &host->childProcesses().removing;
    if(removing)
    {
      removing->connect<&ScenarioDocumentPresenter::on_processRemoving>(this);
      m_processContainers.push_back(removing);
    }
  }

  displayInterval(*itv);
  if(const auto host = proc->asHost())
    host->shownChildChanged.connect<&ScenarioDocumentPresenter::showProcessPath>(this);
  showProcessPath();
  updateBackButton();
  updateViewSelector();
}

const Process::ProcessModel* ScenarioDocumentPresenter::shownProcess() const noexcept
{
  const auto shown = m_displayedProcess.data();
  const auto host = shown ? shown->asHost() : nullptr;
  const auto child = host ? host->shownChild() : nullptr;
  return child ? child : shown;
}

void ScenarioDocumentPresenter::showProcessPath()
{
  if(const auto shown = shownProcess())
    view().addressBar().setTargetObject(score::IDocument::unsafe_path(*shown));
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
      temporal ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
  gv.setDragMode(QGraphicsView::NoDrag);
  gv.setContextMenuPolicy(Qt::DefaultContextMenu);

  view().setFullViewWidgets(nullptr, nullptr);
  view().sceneBar().setInterval(nullptr);
  m_centralDisplay.emplace<ossia::monostate>();

  if(temporal)
  {
    // The interval's full view with this process alone, at the view's height:
    // its ruler, zoom, play bar and tools.
    m_restoringView = true;
    m_centralDisplay.emplace<CentralIntervalDisplay>(*this);
    ossia::get_if<CentralIntervalDisplay>(&m_centralDisplay)->init();
    if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
      fv->setSolo(proc);
    updateSlotHeights();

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

  updateDocumentTools();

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

void ScenarioDocumentPresenter::updateSlotHeights()
{
  if(auto fv = dynamic_cast<FullViewIntervalPresenter*>(displayedIntervalPresenter()))
  {
    // The scene is the interval's view and its margin: the slot takes what
    // the view has left once the headers and the footer are counted, so that
    // nothing is left to scroll to.
    const double h = view().view().viewport()->height() - FullViewSceneMargin
                     - IntervalHeader::headerHeight();
    if(m_displayedProcess)
      fv->setSoloHeight(
          h - fv->slotsTop() - SlotHeader::headerHeight() - SlotFooter::footerHeight());
    else
      fv->shareHeight(h);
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

  // Null when it is being destroyed: its processes map then disconnects itself
  if(m_contentInterval)
  {
    auto& procs = m_contentInterval->processes;
    procs.added.disconnect<&ScenarioDocumentPresenter::on_displayedProcessAdded>(*this);
    procs.removing.disconnect<&ScenarioDocumentPresenter::on_displayedProcessRemoving>(
        *this);
  }
  displayedElements.setDisplayedElements(std::move(elements));
  // Theirs only follow the selection while they are shown
  displayedElements.setSelection(ctx.selectionStack.currentSelection());

  view().addressBar().setTargetObject(score::IDocument::unsafe_path(interval));
  updateBackButton();
  updateViewSelector();
  if(m_sceneReadout)
    m_sceneReadout->setInterval(&interval);
  if(ossia::get_if<CentralNodalDisplay>(&m_centralDisplay))
    view().sceneBar().setInterval(&interval);

  if(auto cur = ctx.app.currentDocument();
     ctx.app.mainWindow && cur && &cur->document == &ctx.document)
  {
    auto& transport
        = ctx.app.guiApplicationPlugin<ScenarioApplicationPlugin>().transportActions();
    transport.setLocalPlayShown(&interval != &model().baseInterval());
    transport.setStartSync(&displayedElements.startTimeSync());
  }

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
            &ScenarioDocumentPresenter::scheduleZoomCheck));
  interval.processes.added.connect<&ScenarioDocumentPresenter::on_displayedProcessAdded>(
      *this);
  interval.processes.removing
      .connect<&ScenarioDocumentPresenter::on_displayedProcessRemoving>(*this);
  m_contentInterval = &interval;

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

  // Until a mode is chosen for it: what has something in time is shown in time, and
  // the others as nodes. The interval keeps, in the document, whether one was.
  // The inputs and outputs that a clip gets from its lane are nothing in it yet.
  const bool hasContent
      = ossia::any_of(interval.processes, [](const Process::ProcessModel& p) {
    return !p.madeByParent();
  });
  if(!interval.viewModeSettled() && hasContent
     && &interval != &model().baseInterval())
  {
    const auto& slots = interval.smallView();
    const bool onlyNodes
        = !slots.empty() && ossia::all_of(slots, [](const Slot& s) { return s.nodal; });
    const bool inTime
        = ossia::any_of(interval.processes, [](const Process::ProcessModel& p) {
      return !(p.flags() & Process::ProcessFlags::TimeIndependent);
    });
    interval.setViewMode(
        inTime && !onlyNodes ? IntervalModel::ViewMode::Temporal
                             : IntervalModel::ViewMode::Nodal);
  }
  switchMode(interval.viewMode() == IntervalModel::ViewMode::Nodal);

  // Timebar
  updateTimeBar();
}

void ScenarioDocumentPresenter::on_viewModelDefocused(const Process::ProcessModel* vm)
{
  // Deselect
  // Note : why these two lines ?
  // selectionStack.clear() should clear the selection everywhere anyway.
  // What is selected in several processes stays when the focus goes between them.
  if(vm && m_selectedIn.size() <= 1)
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

void ScenarioDocumentPresenter::updateBackButton()
{
  auto docView = m_context.document.view();
  if(!docView)
    return;
  auto back = docView->centralViews().backWidget();
  if(!back)
    return;

  const auto keys = m_context.app.actions.action<Actions::GoToParent>()
                        .action()
                        ->shortcut()
                        .toString(QKeySequence::NativeText);
  score::setHelp(
      back, tr("Back (%1)").arg(keys),
      tr("Back\nShow the interval or the process that holds this one. Escape does "
         "the same when nothing is selected."));
  back->setVisible(m_displayedProcess || &displayedInterval() != &model().baseInterval());
}

void ScenarioDocumentPresenter::updateViewSelector()
{
  auto docView = m_context.document.view();
  if(!docView)
    return;
  auto& views = docView->centralViews();
  if(auto proc = m_displayedProcess.data())
  {
    // It has no timeline nor nodes to choose from: what it is
    const auto factory
        = m_context.app.interfaces<Process::ProcessFactoryList>().get(proc->concreteKey());
    views.setMainViewModes({factory ? factory->prettyName() : proc->prettyShortName()});
    return;
  }
  auto& actions = m_context.app.actions;
  views.setMainViewModes(
      {tr("Timeline"), tr("Nodes")},
      {score::withShortcut(
           tr("Timeline"), actions.action<Actions::TimelineView>().action()->shortcut())
           + tr("\nThe shown interval in time: its processes as layers, one above "
                "the other."),
       score::withShortcut(
           tr("Nodes"), actions.action<Actions::NodesView>().action()->shortcut())
           + tr("\nThe shown interval's processes as nodes, joined by their "
                "cables.")});
  views.setMainViewMode(isNodal() ? 1 : 0);
}

void ScenarioDocumentPresenter::on_escape()
{
  auto& gv = view().view();
  auto& scene = view().scene();
  const auto focus = scene.focusItem();
  const bool busy
      = QGuiApplication::mouseButtons() != Qt::NoButton || scene.mouseGrabberItem()
        || !gv.rubberBandRect().isEmpty() || scene.activePanel()
        || (focus
            && ((focus->flags() & QGraphicsItem::ItemAcceptsInputMethod)
                || focus->type() == QGraphicsProxyWidget::Type));

  if(auto layer = editedLayer(); layer && layer->deselectAll())
    return;
  if(busy)
    return;

  const QObject* shown = m_displayedProcess.data();
  if(!shown)
  {
    if(&displayedInterval() == &model().baseInterval())
      return;
    shown = &displayedInterval();

    auto& tools = m_context.app.guiApplicationPlugin<ScenarioApplicationPlugin>()
                      .editionSettings();
    if(const auto tool = tools.tool(); isCreationTool(tool) || tool == Tool::Play)
    {
      tools.setTool(Tool::Select);
      if(tools.tool() != tool)
        return;
    }
  }

  const auto selection = m_context.selectionStack.currentSelection();
  if(ossia::any_of(selection, [shown](const auto& obj) {
    return obj && obj.data() != shown;
  }))
  {
    m_selectionDispatcher.deselect();
    return;
  }

  // Not from inside the key event: the items that hear it next are gone then
  QTimer::singleShot(0, this, [this, generation = m_displayGeneration] {
    if(generation == m_displayGeneration)
      goUpALevel();
  });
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

void ScenarioDocumentPresenter::goUpToInterval()
{
  if(!displayedElements.initialized())
    return;
  auto& shown = displayedInterval();
  if(m_displayedProcess)
    setDisplayedInterval(&shown);
  else if(auto itv = closestParentInterval(shown.parent()))
    setDisplayedInterval(itv);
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

  // Clips of several tracks can be selected together
  std::vector<QPointer<Process::ProcessModel>> selectedIn;
  for(const auto& elt : s)
  {
    if(qobject_cast<Process::ProcessModel*>(elt.data())
       || qobject_cast<Process::Port*>(elt.data())
       || qobject_cast<Process::Cable*>(elt.data()))
      continue;
    if(auto proc = Process::parentProcess(elt.data());
       proc && !ossia::contains(selectedIn, proc))
      selectedIn.push_back(proc);
  }
  for(const auto& proc : std::exchange(m_selectedIn, std::move(selectedIn)))
    if(proc && !ossia::contains(m_selectedIn, proc))
    {
      proc->setSelection(Selection{});
      proc->selection.set(false);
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
                   || obj == &displayedElements.endState()
                   || (qobject_cast<const SceneModel*>(obj)
                       && obj->parent() == &displayedElements.interval());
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

        for(const auto& other : m_selectedIn)
          if(other && other != newProc)
          {
            other->setSelection(s);
            other->selection.set(true);
          }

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
