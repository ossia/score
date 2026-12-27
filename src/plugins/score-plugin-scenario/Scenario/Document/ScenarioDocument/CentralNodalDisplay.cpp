#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/FullView/IntervalRow.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/FullView/TimeSignatureItem.hpp>
#include <Scenario/Document/Interval/FullView/Timebar.hpp>
#include <Scenario/Document/ScenarioDocument/CentralNodalDisplay.hpp>
#include <Scenario/Document/ScenarioDocument/MusicalGrid.hpp>
#include <Scenario/Document/ScenarioDocument/NodalOverview.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Library/Snippet.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <QCursor>
#include <Library/ProcessesItemModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QMenu>
#include <QTimer>

namespace Scenario
{
struct CentralNodalDisplay::Row
{
  //! Where the date 0 is, as in the timeline
  static constexpr double left = 10.;

  explicit Row(IntervalRow& r)
      : row{&r}
  {
    bars.lightBars = &light;
    bars.lighterBars = &lighter;
  }
  ~Row() { delete row.data(); }

  QPointer<IntervalRow> row;
  // The lines are not shown, only their numbers in the ruler
  LightBars light;
  LighterBars lighter;
  Timebars bars;
  MusicalGrid grid{bars};
  ZoomRatio ratio{};
};

CentralNodalDisplay::CentralNodalDisplay(ScenarioDocumentPresenter& p)
    : parent{p}
{
}

void CentralNodalDisplay::init()
{
  auto& itv = parent.displayedInterval();
  auto& view = parent.view();
  ProcessGraphicsView& gv = view.view();
  presenter = new NodalIntervalView{
      NodalIntervalView::AllItems, itv, parent.context(), &view.baseItem()};
  // Its zoom buttons are in the document's tool column
  presenter->setZoomControlsVisible(false);

  view.view().setSceneRect(QRectF{0, 0, 10, 10});

  // The canvas is infinite: revealing what lies further means panning the
  // node container, as dragging the background does (the view's scroll bars
  // have nothing to scroll with a 10x10 scene).
  gv.autoScrollHandler = [this](QPoint delta) {
    if(!presenter)
      return false;
    presenter->panBy(-QPointF{delta});
    return true;
  };
  con(gv, &ProcessGraphicsView::dropRequested, presenter,
      [this, &gv](QPoint viewPos, const QMimeData* data) {
    auto sp = gv.mapToScene(viewPos);
    auto ip = presenter->mapFromScene(sp);
    presenter->on_drop(ip, data);
  });

  con(gv, &ProcessGraphicsView::emptyContextMenuRequested, presenter,
      [this, &gv](const QPoint& pos) {
    QMenu contextMenu(&gv);
    auto recenter = contextMenu.addAction(QObject::tr("Recenter"));

    auto act = contextMenu.exec(gv.mapToGlobal(pos));
    if(act == recenter)
      this->recenter();
  });

  overview = new NodalOverview{*presenter, gv};

  if(auto row = parent.context().app.interfaces<IntervalRowFactoryList>().make(
         itv, &view.baseItem()))
  {
    row->setZValue(presenter->zValue() + 1.);
    row->setSlots({});
    row->setFloating(true);
    m_row = std::make_unique<Row>(*row);
    useRuler(view.timeRuler());
    con(parent.context().document.commandStack(), &score::CommandStack::stackChanged,
        row, [this] { fitRow(); });
  }

  on_visibleRectChanged(gv.visibleRect());
  QTimer::singleShot(0, presenter, &NodalIntervalView::recenterRelativeToView);
}

std::optional<QPointF> CentralNodalDisplay::newNodePosition() const
{
  if(!presenter)
    return std::nullopt;
  return newProcessPositionAround(parent.displayedInterval(), presenter->viewCenter());
}

void CentralNodalDisplay::recenter()
{
  const auto& nodes = presenter->enclosingRect();
  auto& gv = parent.view().view();
  gv.centerOn(presenter->mapToScene(nodes.center()));
}

void CentralNodalDisplay::on_addProcessFromLibrary(const Library::ProcessData& dat)
{
  // A snippet adds its processes and their cables, at the mouse when it is
  // over the view.
  if(dat.key == Library::snippetKey())
  {
    if(presenter)
    {
      auto& gv = parent.view().view();
      const auto scenePos = gv.mapToScene(gv.mapFromGlobal(QCursor::pos()));
      insertSnippetInInterval(
          parent.context(), parent.displayedInterval(),
          presenter->pastePosition(scenePos), dat.customData);
    }
    return;
  }

  auto createInParentInterval = [&] {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    if(const auto pos = newNodePosition())
      m.createProcessInNewSlot(parent.displayedInterval(), dat, *pos);
    else
      m.createProcessInNewSlot(parent.displayedInterval(), dat);
    m.commit();
  };

  // Try to see if a cable is selected.
  {
    auto sel = filterSelectionByType<Process::Cable>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::Cable& cbl = *sel.front();
      createProcessInCable(parent.context(), parent.model(), dat, {}, {}, cbl);
      return;
    }
  }

  // Try to see if a process is selected.
  {
    auto sel = filterSelectionByType<Process::ProcessModel>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::ProcessModel& parentProcess = *sel.front();
      if(auto out = firstSignalOutlet(parentProcess))
      {
        createProcessAfterPort(parent, dat, {}, {}, parentProcess, *out, true);
      }
      else
      {
        createInParentInterval();
      }

      return;
    }
  }
  // Else try to see if a port is selected.
  {
    // FIXME does not work if we select the port by clicking on its name
    auto sel = filterSelectionByType<Process::Port>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::Port& p = *sel.front();
      auto parentProcess = closestParentProcessBeforeInterval(&p);
      if(parentProcess)
      {
        if(auto inl = qobject_cast<const Process::Inlet*>(&p))
          createProcessBeforePort(parent, dat, {}, {}, *parentProcess, *inl);
        else if(auto inl = qobject_cast<const Process::Outlet*>(&p))
          createProcessAfterPort(parent, dat, {}, {}, *parentProcess, *inl);
      }
      else
        createInParentInterval();
      return;
    }
  }

  // Else just create there
  createInParentInterval();
}

void CentralNodalDisplay::on_addPresetFromLibrary(const Process::Preset& dat)
{
  auto createInParentInterval = [&] {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    if(const auto pos = newNodePosition())
      m.loadProcessFromPreset(parent.displayedInterval(), dat, *pos);
    else
      m.loadProcessFromPreset(parent.displayedInterval(), dat);
    m.commit();
  };

  // Try to see if a cable is selected.
  {
    auto sel = filterSelectionByType<Process::Cable>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::Cable& cbl = *sel.front();
      loadPresetInCable(parent.context(), parent.model(), dat, cbl);
      return;
    }
  }

  // Try to see if a process is selected.
  {
    auto sel = filterSelectionByType<Process::ProcessModel>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::ProcessModel& parentProcess = *sel.front();
      if(auto out = firstSignalOutlet(parentProcess))
      {
        loadPresetAfterPort(parent, dat, parentProcess, *out, true);
      }
      else
      {
        createInParentInterval();
      }

      return;
    }
  }
  // Else try to see if a port is selected.
  {
    auto sel = filterSelectionByType<Process::Port>(
        parent.context().selectionStack.currentSelection());
    if(sel.size() == 1)
    {
      const Process::Port& p = *sel.front();
      auto parentProcess = closestParentProcessBeforeInterval(&p);
      if(parentProcess)
      {
        if(auto inl = qobject_cast<const Process::Inlet*>(&p))
          loadPresetBeforePort(parent, dat, *parentProcess, *inl);
        else if(auto inl = qobject_cast<const Process::Outlet*>(&p))
          loadPresetAfterPort(parent, dat, *parentProcess, *inl);
      }
      else
        createInParentInterval();
      return;
    }
  }

  // Else just create there
  createInParentInterval();
}

void CentralNodalDisplay::on_visibleRectChanged(const QRectF& rect)
{
  // The canvas covers the visible part of the view; it places its content
  // relative to this rect, which must therefore be right from the start and
  // not only after the first resize.
  if(presenter)
    presenter->setRect({0, 0, rect.width(), rect.height()});
  fitRow();
}

void CentralNodalDisplay::fitRow()
{
  if(!m_row || !m_row->row)
    return;
  const auto rect = parent.view().view().visibleRect();
  const double width = rect.width() - 2. * Row::left;
  if(width <= 0.)
    return;

  const auto& itv = parent.displayedInterval();
  const TimeVal whole{std::max(itv.contentDuration(), m_row->row->lastDate()) * 1.05};
  if(whole <= TimeVal::zero())
    return;
  const ZoomRatio ratio = whole.impl / width;
  m_row->ratio = ratio;
  m_row->row->setPos(rect.x() + Row::left, rect.y());
  m_row->row->setZoomRatio(ratio);
  m_row->row->setWidth(width);

  auto& ruler = parent.view().timeRuler();
  ruler.setZoomRatio(ratio);
  ruler.setStartPoint(TimeVal::zero());
  ruler.setWidth(rect.width());
  if(const auto metrics = closestParentWithMusicalMetrics(&itv); metrics.parent)
  {
    const auto all = rect.adjusted(-100., 0., 100., 0.);
    m_row->grid.setMeasures(metrics.parent->timeSignatureMap());
    m_row->grid.compute(
        metrics.delta, ratio, all,
        TimeVal::fromPixels(all.x() - rect.x() - Row::left, ratio) + metrics.delta);
  }
}

void CentralNodalDisplay::useRuler(TimeRulerBase& ruler)
{
  if(!m_row)
    return;
  ruler.setGrid(m_row->grid);
  fitRow();
}

IntervalRow* CentralNodalDisplay::playedRow() const noexcept
{
  return m_row ? m_row->row.data() : nullptr;
}

ZoomRatio CentralNodalDisplay::zoomRatio() const noexcept
{
  return m_row ? m_row->ratio : ZoomRatio{};
}

void CentralNodalDisplay::on_executionTimer()
{
  auto& itv = parent.displayedInterval();
  auto pctg = itv.duration.playPercentage();
  presenter->on_playPercentageChanged(pctg, itv.duration.defaultDuration());
}

CentralNodalDisplay::~CentralNodalDisplay()
{
  parent.view().view().autoScrollHandler = {};
  delete overview.data();
  delete presenter;
}
}
