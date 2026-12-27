#include "Presenter.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/Interval/TimeGrid.hpp>

#include <Library/ProcessPicker.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ProjectClipboard.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QMenu>
#include <QMimeData>
#include <QPointer>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneDrop.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Layer.hpp>
#include <EffectSequencer/LibraryPreset.hpp>
#include <EffectSequencer/View.hpp>

namespace EffectSequencer
{
static constexpr double min_graph_height = 160.;
static constexpr auto laneStepsMimeType = "application/x-score-effect-lane-steps";

Presenter::Presenter(
    const Model& model, View* view, const Process::Context& ctx, QObject* parent)
    : LayerPresenter{model, view, ctx, parent}
    , m_model{model}
    , m_view{view}
{
  auto& stack = ctx.commandStack;
  auto& ongoing = ctx.dispatcher;
  m_view->actions = {
      .editLanes
      = [&](std::vector<Lane> l) { ongoing.submit<EditLanes>(m_model, std::move(l)); },
      .editPattern =
          [&](Pattern p) {
    auto patterns = m_model.patterns();
    patterns[m_model.shownPattern()] = std::move(p);
    ongoing.submit<EditPatterns>(m_model, std::move(patterns));
          },
      .editFinished = [&] { ongoing.commit(); },
      .editCancelled = [&] { ongoing.rollback(); },
      .selectPattern = [this](int n) { selectTab(n); },
      .launchPattern = [this](int n) { launchTab(n); },
      .duplicatePattern = [this] { addTab(); },
      .setRouting =
          [&](Routing r) {
    CommandDispatcher<>{stack}.submit(new SetRouting{m_model, r});
  },
      .setInputLevel
      = [&](float v) {
    ongoing.submit<Process::SetControlValue>(*m_model.inputLevel, v);
      },
      .moveLane
      = [&](int32_t id, int to) { moveLane(m_model, id, to, m_context.context); },
      // Not from inside the event: this view goes away
      .open =
          [this](int32_t id) {
    QMetaObject::invokeMethod(this, [this, id] { open(id); }, Qt::QueuedConnection);
          },
      .selectPort =
          [this](const Process::Port& port) {
    score::SelectionDispatcher{m_context.context.selectionStack}.select(port);
          },
      .chooseCut =
          [this](int32_t id) {
    const auto lane = m_model.lane(id);
    if(!lane)
      return;
    auto menu = new QMenu{qApp->activeWindow()};
    menu->setAttribute(Qt::WA_DeleteOnClose);
    fillCutMenu(*menu, int(lane - m_model.lanes().data()));
    menu->popup(QCursor::pos());
          },
      .newLane = [this] { pickEffect(-1); },
      .canDrop
      = [&](const QMimeData& mime) {
    return canDropEffects(m_model, mime, m_context.context);
      },
      .renameSelected = [this] { rename(m_view->selectedLane()); },
      .bypassSelected = [this] { toggleBypass(m_view->selectedLane()); },
      .duplicateSelected = [this] { duplicate(m_view->selectedLane()); }};

  takeEditActions(*m_view);
  ongoing.beforeOtherEdits(*this, [this] {
    if(m_view->inGesture())
      m_view->finishGesture();
  });

  const auto grid = new Scenario::TimeGridWatcher{model, this};
  const auto showBars = [this](const Scenario::TimeGrid& g) {
    m_view->setSignature(Scenario::signatureAt(g, g.playStart));
  };
  con(model, &Model::timeGridChanged, grid, &Scenario::TimeGridWatcher::update);
  connect(grid, &Scenario::TimeGridWatcher::changed, this, showBars);
  showBars(grid->grid());

  connect(m_view, &View::dropReceived, this, &Presenter::onDrop);
  connect(m_view, &View::laneSelected, this, [this] { showGraph(); });
  connect(m_view, &View::gridHeightChanged, this, [this] {
    layoutGraph();
    minimumAloneHeightChanged();
  });
  model.nodes.removing.connect<&Presenter::onChildRemoving>(this);
  model.nodes.mutable_added.connect<&Presenter::watchEffects>(this);
  for(auto& graph : model.nodes)
    watchEffects(graph);
  con(model, &Model::lanesChanged, this, [this] {
    showGraph();
    layoutGraph();
    minimumAloneHeightChanged();
  });
}

Presenter::~Presenter()
{
  m_view->finishGesture();
  hideGraph();
  blockSignals(true);
  m_patternHeld.reset();
}

const Process::ProcessModel& Presenter::selectedAt(QPointF pos) const
{
  const auto h = m_view->hit(pos);
  const auto graph
      = h.part == View::Part::Name && ossia::valid_index(h.index, m_model.lanes())
            ? m_model.graph(m_model.lanes()[h.index])
            : nullptr;
  return graph ? *graph : m_process;
}

void Presenter::watchEffects(Process::ProcessModel& graph)
{
  con(graph.selection, &Selectable::changed, m_view, [view = m_view] { view->update(); });
  if(auto host = graph.asHost())
  {
    host->childProcesses().mutable_added.connect<&Presenter::onEffectAdded>(this);
    for(auto& effect : host->childProcesses())
      onEffectAdded(effect);
    host->childProcesses().removed.connect<&Presenter::onEffectsChanged>(this);
  }
}

void Presenter::onEffectAdded(Process::ProcessModel& effect)
{
  // A lane has the name of its effect
  con(effect.metadata(), &score::ModelMetadata::NameChanged, m_view,
      [view = m_view] { view->update(); });
  m_view->update();
}

void Presenter::onEffectsChanged(const Process::ProcessModel&)
{
  m_view->update();
}

void Presenter::hideGraph()
{
  delete m_graph;
  delete m_graphView;
  m_graph = nullptr;
  m_graphView = nullptr;
  m_shown = nullptr;
}

void Presenter::onChildRemoving(const Process::ProcessModel& child)
{
  if(m_shown == &child)
    hideGraph();
}

void Presenter::setWidth(qreal width, qreal)
{
  // Its steps are not on the time line: they stay together at its start.
  m_view->setWidth(m_alone ? width : std::min(width, 1400.));
  layoutGraph();
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
  layoutGraph();
}

void Presenter::putToFront()
{
  m_view->setEnabled(true);
}

void Presenter::putBehind()
{
  m_view->setEnabled(false);
}

void Presenter::on_zoomRatioChanged(ZoomRatio) { }
void Presenter::parentGeometryChanged() { }

double Presenter::minimumAloneHeight() const
{
  return m_view->minimumGridHeight() + min_graph_height;
}

void Presenter::setAlone()
{
  if(std::exchange(m_alone, true))
    return;
  m_view->setAlone();
  m_patternHeld = m_model.shown().hold();
  showGraph();
}

void Presenter::showGraph()
{
  if(!m_alone)
    return;
  const auto lane = m_model.lane(m_view->selectedLane());
  auto graph = lane ? m_model.graph(*lane) : nullptr;
  if(graph == m_shown)
    return;

  hideGraph();
  m_shown = graph;
  m_model.setShownLane(m_view->selectedLane());
  m_model.shownChildChanged();
  if(!graph)
  {
    m_view->setBottom(0.);
    return;
  }

  const auto& ctx = m_context.context;
  auto factory
      = ctx.app.interfaces<Process::LayerFactoryList>().get(graph->concreteKey());
  if(!factory)
    return;
  m_graphView = factory->makeFullView(*graph, ctx, m_view);
  if(m_graphView)
    m_graph = factory->makeFullViewPresenter(*graph, m_graphView, ctx, this);
  if(!m_graph)
  {
    // A process that is only a node.
    delete m_graphView;
    m_graphView = nullptr;
    m_view->setBottom(0.);
    return;
  }
  m_graphView->setFlag(QGraphicsItem::ItemClipsChildrenToShape);
  m_graph->setAlone();
  m_graph->putToFront();
  layoutGraph();
}

void Presenter::layoutGraph()
{
  if(!m_graphView)
    return;
  const double h = m_view->height();
  m_view->setBottom(
      std::max(min_graph_height, std::min(h * 0.5, h - m_view->minimumGridHeight())));
  const double top = m_view->gridBottom() + 4.;
  m_graphView->setPos(0., top);
  m_graph->setWidth(m_view->width(), m_view->width());
  m_graph->setHeight(std::max(h - top, 0.));
}

void Presenter::rename(int32_t id)
{
  const auto lane = m_model.lane(id);
  if(!lane)
    return;
  const int index = int(lane - m_model.lanes().data());
  m_view->editName(
      {View::Part::Name, index}, m_model.laneName(*lane), [this, id](const QString& t) {
    auto lanes = m_model.lanes();
    auto it = ossia::find_if(lanes, [&](auto& l) { return l.id == id; });
    if(it == lanes.end() || m_model.laneName(*it) == t)
      return;
    it->name = t;
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new EditLanes{m_model, std::move(lanes)});
  });
}

int Presenter::shownTab() const
{
  return Scenario::tabOf(m_view->patternTabs(), m_model.shownPattern(), m_scene);
}

void Presenter::selectTab(int index)
{
  const auto& tabs = m_view->patternTabs();
  if(!ossia::valid_index(index, tabs))
    return;
  m_scene = tabs[index].scene;
  Scenario::selectScene(*m_model.patternSelect, tabs[index]);
  const int n = tabs[index].pattern;
  if(n < 0)
    return;
  // A scene can play another one: that is not in the document.
  if(Scenario::followsScenes(*m_model.patternSelect))
    const_cast<Model&>(m_model).showPattern(n);
  else if(n == m_model.currentPattern())
    const_cast<Model&>(m_model).askPattern(n);
  else
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new SetCurrentPattern{m_model, n});
}

void Presenter::launchTab(int index)
{
  const auto& tabs = m_view->patternTabs();
  if(!ossia::valid_index(index, tabs)
     || Scenario::launchTab(*m_model.patternSelect, tabs[index]))
    return;
  const int n = tabs[index].pattern;
  const bool follows = Scenario::followsScenes(*m_model.patternSelect);
  if(follows || n == m_model.currentPattern())
    const_cast<Model&>(m_model).askPattern(n);
  else
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new SetCurrentPattern{m_model, n});
  if(!follows)
    Scenario::playAround(m_model);
}

void Presenter::addTab()
{
  const auto& tabs = m_view->patternTabs();
  const int shown = shownTab();
  if(ossia::valid_index(shown, tabs) && tabs[shown].scene)
    Scenario::addSceneAfter(
        *m_model.patternSelect, Id<Process::Scene>{*tabs[shown].scene}, m_context.context);
  else
    duplicatePattern(m_model.shownPattern());
}

void Presenter::renameTab(int index)
{
  const auto& tabs = m_view->patternTabs();
  if(!ossia::valid_index(index, tabs))
    return;
  const auto tab = tabs[index];
  m_view->editName(
      {View::Part::PatternTab, index}, tab.name,
      [this, scene = tab.scene, n = tab.pattern](const QString& t) {
    if(scene)
      return Scenario::renameScene(*m_model.patternSelect, *scene, t, m_context.context);
    auto patterns = m_model.patterns();
    if(!ossia::valid_index(n, patterns) || patterns[n].name == t)
      return;
    patterns[n].name = t;
    submitPatterns(std::move(patterns));
  });
}

void Presenter::saveLaneToLibrary(int32_t id)
{
  const auto& ctx = m_context.context;
  saveToLibrary(saveLane(m_model, id, ctx), m_model, ctx);
}

void Presenter::copyLane(int32_t id)
{
  auto mime = std::make_unique<QMimeData>();
  mime->setData(
      score::mime::processpreset(), saveLane(m_model, id, m_context.context).toJson());
  mime->setData(laneStepsMimeType, saveLaneSteps(m_model, id));
  score::copyToClipboard(std::move(mime), m_context.context);
}

bool Presenter::copy()
{
  if(!m_view->hasKeyboard())
    return false;
  if(m_view->inGesture())
    return true;
  const auto id = m_view->selectedLane();
  if(m_view->patternPicked())
    copyPattern(m_model.shownPattern());
  else if(!m_model.lane(id))
    return true;
  else if(m_view->selection())
    copySteps(id);
  else
    copyLane(id);
  return true;
}

bool Presenter::cut()
{
  const bool lane
      = !m_view->inGesture() && !m_view->patternPicked() && !m_view->selection();
  const int at = lane ? m_view->selectedIndex() : -1;
  if(!copy() || !remove())
    return false;
  if(at >= 0)
    m_cutAt = at;
  return true;
}

bool Presenter::paste()
{
  if(!m_view->hasKeyboard())
    return false;
  if(m_view->inGesture())
    return true;
  const auto& sel = m_view->selection();
  const int selected = m_view->selectedIndex();
  if(const auto steps = copiedSteps())
    pasteSteps(*steps, sel ? sel.lane0 : std::max(selected, 0), sel.from);
  else if(const auto lane = copiedLane())
  {
    const int cut = std::exchange(m_cutAt, -1);
    showNewLane(loadLane(
        m_model, selected >= 0 ? selected + 1 : cut, lane->preset, m_context.context,
        lane->steps));
  }
  else if(copiedPattern())
    pastePattern(m_model.shownPattern());
  else
    return false;
  return true;
}

bool Presenter::remove()
{
  if(!m_view->hasKeyboard())
    return false;
  if(m_view->inGesture())
    return true;
  if(m_view->patternPicked())
  {
    const auto& tabs = m_view->patternTabs();
    if(const int n = shownTab(); ossia::valid_index(n, tabs) && tabs[n].scene)
      clearPattern(tabs[n].pattern);
    else
      removePattern(m_model.shownPattern());
  }
  else if(m_view->selection())
  {
    clearSelected();
  }
  else if(const auto id = m_view->selectedLane(); m_model.lane(id))
  {
    removeLane(m_model, id, m_context.context);
    // A key held down does not remove them all
    m_view->selectLane(0);
  }
  return true;
}

bool Presenter::selectAll()
{
  if(!m_view->hasKeyboard())
    return false;
  if(!m_view->inGesture())
    m_view->selectAll();
  return true;
}

bool Presenter::deselectAll()
{
  if(m_view->inGesture())
    m_view->cancelGesture();
  else if(m_view->hasKeyboard() && m_view->selection())
    m_view->clearSelection();
  else
    return false;
  return true;
}

void Presenter::showNewLane(int32_t id)
{
  if(id != 0)
    m_view->selectLane(id);
}

int suitsLane(const Model& model, const Process::Descriptor& d)
{
  int res = 0;
  if(d.inlets && d.outlets)
    for(const auto type : *d.inlets)
      if(ossia::contains(*d.outlets, type))
        res = std::max(res, model.hasInlet(type) || model.hasOutlet(type) ? 2 : 1);
  return res;
}

void Presenter::pickEffect(int index)
{
  QPointer<Presenter> self = this;
  Scenario::pickProcess(
      m_context.context.app, Process::ProcessFlags::SupportsTemporal,
      [self, index](const Library::PickedProcess& p) {
    if(!self)
      return;
    self->showNewLane(addLane(self->m_model, index, p, self->m_context.context));
  }, {.first = [self](const Process::Descriptor& d) {
    return self ? suitsLane(self->m_model, d) : 0;
  }});
}

static bool isWholePreset(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(!mime.hasFormat(score::mime::processpreset()))
    return false;
  const auto preset = Process::Preset::fromJson(
      ctx.app.interfaces<Process::ProcessFactoryList>(),
      mime.data(score::mime::processpreset()));
  return preset && preset->key.key == model.concreteKey() && !isLanePreset(*preset);
}

bool dropOnSequencer(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(isWholePreset(model, mime, ctx) || !canDropEffects(model, mime, ctx))
    return false;
  dropEffects(model, {}, mime, ctx, Process::dropChooserMenu(ctx));
  return true;
}

void Presenter::onDrop(const QPointF& pos, const QMimeData& mime)
{
  const auto& ctx = m_context.context;
  if(isWholePreset(m_model, mime, ctx))
  {
    handlePresetDrop(pos, mime);
    return;
  }
  dropEffects(
      m_model, m_view->placeAt(pos), mime, ctx, Process::dropChooserMenu(ctx),
      [self = QPointer{this}](int32_t id) {
    if(self)
      self->showNewLane(id);
  });
}

void Presenter::open(int32_t id)
{
  const auto lane = m_model.lane(id);
  if(auto graph = lane ? m_model.graph(*lane) : nullptr)
    Process::showFullView(*graph);
}

void Presenter::submitPatterns(std::vector<Pattern> patterns)
{
  if(patterns != m_model.patterns())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new EditPatterns{m_model, std::move(patterns)});
}

template <typename F>
auto Presenter::laneEdit(int32_t id, F f)
{
  return [this, id, f] {
    auto patterns = m_model.patterns();
    auto& p = patterns[m_model.shownPattern()];
    auto& l = p.lane(id);
    normalize(p);
    f(p, l);
    submitPatterns(std::move(patterns));
  };
}

void Presenter::fillStepMenu(QMenu& menu, int32_t id, int step)
{
  const auto& p = m_model.pattern();
  const auto l = p.find(id);
  step %= l ? laneLength(p, *l) : p.length;
  const int block = l ? blockStart(p, *l, step) : -1;
  if(block < 0)
    return;

  auto chance = menu.addMenu(tr("Chance"));
  for(int c : {100, 90, 75, 50, 25, 10})
  {
    auto act = chance->addAction(
        QStringLiteral("%1 %").arg(c), this,
        laneEdit(id, [block, c](Pattern&, Process::StepLane& l) {
      l.trigs[block].chance = c / 100.f;
        }));
    act->setCheckable(true);
    act->setChecked(std::lround(l->trigs[block].chance * 100.f) == c);
  }
  Process::addConditions(
      *menu.addMenu(tr("Plays")), l->trigs[block],
      [this, id, block](Process::StepCondition c, int a, int b) {
    laneEdit(id, [=](Pattern&, Process::StepLane& l) {
      auto& t = l.trigs[block];
      t.condition = c;
      t.cycleA = a;
      t.cycleB = b;
    })();
  });
  if(step > block)
    menu.addAction(tr("Split here"), this, laneEdit(id, [step](Pattern& p, auto& l) {
      splitBlock(p, l, step);
    }));
  if(block > 0 && blockStart(p, *l, block - 1) >= 0)
    menu.addAction(tr("Join with the one before"), this, laneEdit(id, [block](Pattern& p, auto& l) {
      joinBlock(p, l, block);
    }));
  menu.addAction(tr("Reset the settings of the step"), this, laneEdit(id, [step, block](Pattern&, auto& l) {
    l.trigs[step] = {};
    copyBlockSettings(l.trigs[block], {});
  }));
}

static constexpr auto stepsMimeType = "application/x-score-effect-steps";

void Presenter::copySteps(int32_t id) const
{
  // The lanes of the selection, else the whole lane, each with its steps
  const auto& p = m_model.pattern();
  const auto sel = m_view->selection();
  Pattern res;
  res.length = p.length;
  res.division = p.division;
  const auto copy = [&](int32_t lane, int from, int count) {
    auto src = p.find(lane) ? *p.find(lane) : Process::StepLane{.lane = lane};
    Pattern whole = p;
    whole.lanes = {std::move(src)};
    normalize(whole);
    auto& steps = res.lanes.emplace_back(
        Process::copySteps(whole, whole.lanes[0], from, count));
    steps.lane = int32_t(res.lanes.size());
  };
  if(sel)
    for(int i = sel.lane0; i <= sel.lane1 && i < std::ssize(m_model.lanes()); i++)
    {
      const auto steps = m_view->selectedSteps(i);
      copy(m_model.lanes()[i].id, steps.from, steps.count);
    }
  else
    copy(id, 0, Pattern::maxLength);
  auto mime = new QMimeData;
  mime->setData(stepsMimeType, toJson(res));
  QApplication::clipboard()->setMimeData(mime);
}

std::optional<Pattern> Presenter::copiedSteps()
{
  const auto mime = QApplication::clipboard()->mimeData();
  if(!mime || !mime->hasFormat(stepsMimeType))
    return {};
  const auto doc = readJson(mime->data(stepsMimeType));
  if(!doc.IsObject())
    return {};
  auto res = fromJson<Pattern>(mime->data(stepsMimeType));
  if(res.lanes.empty())
    return {};
  return res;
}

void Presenter::pasteSteps(const Pattern& steps, int index, double time)
{
  auto patterns = m_model.patterns();
  auto& p = patterns[m_model.shownPattern()];
  for(int i = 0; i < std::ssize(steps.lanes); i++)
  {
    if(!ossia::valid_index(index + i, m_model.lanes()))
      break;
    auto& l = p.lane(m_model.lanes()[index + i].id);
    normalize(p);
    Process::pasteSteps(p, l, steps.lanes[i], m_view->stepAt(index + i, time));
  }
  submitPatterns(std::move(patterns));
}

void Presenter::clearSelected()
{
  auto patterns = m_model.patterns();
  auto& p = patterns[m_model.shownPattern()];
  const auto sel = m_view->selection();
  for(int i = sel.lane0; i <= sel.lane1 && ossia::valid_index(i, m_model.lanes()); i++)
  {
    auto& l = p.lane(m_model.lanes()[i].id);
    normalize(p);
    // Over the end of the loop: its two sides
    const auto steps = m_view->selectedSteps(i);
    if(steps.count == 0)
      continue;
    const int end = steps.from + steps.count, length = laneLength(p, l);
    eraseSteps(p, l, steps.from, std::min(end, length) - 1);
    if(end > length)
      eraseSteps(p, l, 0, end - length - 1);
  }
  submitPatterns(std::move(patterns));
}

void Presenter::fillStepsMenu(QMenu& menu, int index, int step)
{
  const auto id = m_model.lanes()[index].id;
  const bool some = bool(m_view->selection());
  menu.addAction(
      some ? tr("Copy the selected steps") : tr("Copy the steps of the lane"),
      some ? QKeySequence::Copy : QKeySequence{}, this,
      [this, id] { copySteps(id); });
  auto paste = menu.addAction(
      step > 0 ? tr("Paste the steps here") : tr("Paste the steps"), this,
      [this, index, step] {
    if(auto steps = copiedSteps())
      pasteSteps(*steps, index, m_view->timeOf(index, std::max(step, 0)));
  });
  paste->setEnabled(bool(copiedSteps()));
  if(some)
    menu.addAction(
        tr("Clear the selected steps"), QKeySequence::Delete, this,
        [this] { clearSelected(); });
}

void Presenter::fillLaneMenu(QMenu& menu, int32_t id)
{
  const auto& p = m_model.pattern();
  const auto l = p.find(id);
  const int length = l ? laneLength(p, *l) : p.length;
  auto fill = menu.addMenu(tr("Euclidean fill"));
  const auto euclid = [&](QMenu& to, Process::StepCombine how) {
    for(int n = 1; n <= std::min(length, 16); n++)
      to.addAction(tr("%1 of %2").arg(n).arg(length), this, laneEdit(id, [n, how](Pattern& p, auto& l) {
        euclideanSteps(p, l, n, 0, how);
      }));
  };
  euclid(*fill, Process::StepCombine::Replace);
  fill->addSeparator();
  euclid(*fill->addMenu(tr("Add to the steps")), Process::StepCombine::Add);
  euclid(*fill->addMenu(tr("Keep the steps on it")), Process::StepCombine::Mask);
  menu.addAction(tr("Rotate left"), this, laneEdit(id, [](Pattern& p, auto& l) {
    rotateSteps(p, l, -1);
  }));
  menu.addAction(tr("Rotate right"), this, laneEdit(id, [](Pattern& p, auto& l) {
    rotateSteps(p, l, 1);
  }));
  menu.addAction(tr("Random steps"), this, laneEdit(id, [](Pattern& p, auto& l) {
    std::mt19937 rng{std::random_device{}()};
    randomSteps(p, l, rng);
  }));
  menu.addAction(tr("Fill the lane"), this, laneEdit(id, [length](Pattern& p, auto& l) {
    drawBlock(p, l, 0, length - 1);
  }));
  menu.addAction(tr("Clear the lane"), this, laneEdit(id, [length](Pattern& p, auto& l) {
    eraseSteps(p, l, 0, length - 1);
  }));

  auto steps = menu.addMenu(tr("Steps of the lane"));
  const auto own = [&](const QString& text, int n) {
    auto act = steps->addAction(
        text, this, laneEdit(id, [n](Pattern&, Process::StepLane& l) { l.length = n; }));
    act->setCheckable(true);
    act->setChecked((l ? l->length : 0) == n);
  };
  own(tr("As the pattern"), 0);
  for(int n : {2, 3, 4, 5, 6, 7, 8, 12, 16, 24, 32, 64})
    own(QString::number(n), n);
  auto rate = menu.addMenu(tr("Step length of the lane"));
  const auto ownRate = [&](const QString& text, int n) {
    auto act = rate->addAction(
        text, this, laneEdit(id, [n](Pattern&, Process::StepLane& l) { l.division = n; }));
    act->setCheckable(true);
    act->setChecked((l ? l->division : 0) == n);
  };
  ownRate(tr("As the pattern"), 0);
  for(int n : {1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64})
    ownRate(QStringLiteral("1/%1").arg(n), n);

  auto perHit = menu.addMenu(tr("Random on each hit of a ratchet"));
  for(const auto& [bit, text] :
      {std::pair{Process::VelocityPerHit, tr("Intensity")},
       std::pair{Process::TimingPerHit, tr("Timing")},
       std::pair{Process::GatePerHit, tr("Gate")}})
  {
    auto act = perHit->addAction(text, this, laneEdit(id, [bit](Pattern&, Process::StepLane& l) {
      l.randomPerHit ^= bit;
    }));
    act->setCheckable(true);
    act->setChecked(l && (l->randomPerHit & bit));
  }
}

template <typename F>
void Presenter::editLane(int32_t id, F f)
{
  auto lanes = m_model.lanes();
  const auto it = ossia::find_if(lanes, [&](auto& l) { return l.id == id; });
  if(it == lanes.end() || m_view->inGesture())
    return;
  f(*it);
  if(lanes != m_model.lanes())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new EditLanes{m_model, std::move(lanes)});
}

void Presenter::toggleBypass(int32_t id)
{
  editLane(id, [](Lane& l) { l.bypassed = !l.bypassed; });
}

void Presenter::duplicate(int32_t id)
{
  if(m_model.lane(id))
    showNewLane(duplicateLane(m_model, id, m_context.context));
}

void Presenter::fillCutMenu(QMenu& menu, int index)
{
  const auto& lane = m_model.lanes()[index];
  const auto id = lane.id;
  const auto signals = m_model.signals(index);
  for(const auto& [mode, text] :
      {std::pair{CutMode::Both, tr("Cut its input and its output")},
       std::pair{CutMode::Input, tr("Cut its input: it rings")},
       std::pair{CutMode::Output, tr("Cut its output: it keeps hearing")}})
  {
    if(!hasCut(signals, mode))
      continue;
    auto act = menu.addAction(text, this, [this, id, mode] {
      editLane(id, [&](Lane& l) { l.cut = mode; });
    });
    act->setCheckable(true);
    act->setChecked(lane.cut == mode);
  }
}

void Presenter::fillEffectMenu(QMenu& menu, int index)
{
  const auto& lane = m_model.lanes()[index];
  const auto id = lane.id;
  if(!m_alone && m_model.graph(lane))
    menu.addAction(tr("Open the effect"), this, [this, id] { open(id); });
  menu.addAction(tr("Rename the effect"), QKeySequence{Qt::Key_F2}, this, [this, id] { rename(id); });
  {
    auto act = menu.addAction(
        tr("Bypass"), QKeySequence{Qt::Key_M}, this, [this, id] { toggleBypass(id); });
    act->setCheckable(true);
    act->setChecked(lane.bypassed);
  }
  {
    auto act = menu.addAction(
        tr("Solo"), this, [this, id] { editLane(id, [](Lane& l) { l.solo = !l.solo; }); });
    act->setCheckable(true);
    act->setChecked(lane.solo);
  }
  const auto signals = m_model.signals(index);
  for(const auto& [level, text, member] :
      {std::tuple{Process::Level::Mix, tr("Mix"), &Lane::mix},
       std::tuple{Process::Level::Pan, tr("Pan"), &Lane::pan},
       std::tuple{Process::Level::Volume, tr("Volume"), &Lane::volume}})
  {
    if(!hasLevel(signals, level))
      continue;
    auto sub = menu.addMenu(
        QStringLiteral("%1: %2").arg(text, Process::levelToText(level, lane.*member)));
    Process::addLevelAction(
        *sub, *m_view, m_view->rect({View::Part::Name, index}), level, lane.*member,
        [this, id, member](double v) {
      editLane(id, [&](Lane& l) { l.*member = float(v); });
    });
    sub->addAction(
        Process::levelToText(level, Process::defaultLevel(level)), this,
        [this, id, member, level] {
      editLane(id, [&](Lane& l) { l.*member = float(Process::defaultLevel(level)); });
    });
  }
  {
    auto plays = menu.addMenu(tr("Plays"));
    for(std::size_t i = 0; i < playsNames().size(); i++)
    {
      auto act = plays->addAction(playsNames()[i], this, [this, id, i] {
        editLane(id, [i](Lane& l) { l.plays = Plays(i); });
      });
      act->setCheckable(true);
      act->setChecked(int(lane.plays) == int(i));
    }
    plays->addSeparator();
    auto act = plays->addAction(restartsName(), this, [this, id](bool b) {
      editLane(id, [b](Lane& l) { l.restarts = b; });
    });
    act->setCheckable(true);
    act->setChecked(lane.restarts);
  }
  if(hasCut(signals) && lane.plays == Plays::WithScore)
    fillCutMenu(*menu.addMenu(tr("While its steps are off")), index);
  // Of the steps, when some are selected
  const bool keys = !m_view->selection();
  menu.addAction(
      tr("Copy the effect"), keys ? QKeySequence::Copy : QKeySequence{}, this,
      [this, id] { copyLane(id); });
  menu.addAction(
      tr("Duplicate the effect"), QKeySequence{Qt::CTRL | Qt::Key_D}, this,
      [this, id] { duplicate(id); });
  menu.addAction(tr("Save the effect in the library"), this, [this, id] {
    saveLaneToLibrary(id);
  });
  menu.addAction(
      tr("Remove the effect"), keys ? QKeySequence::Delete : QKeySequence{}, this,
      [this, id] { removeLane(m_model, id, m_context.context); });
}

std::optional<Presenter::CopiedLane> Presenter::copiedLane() const
{
  const score::CopiedObjects mime{m_context.context};
  if(!mime->hasFormat(score::mime::processpreset()))
    return {};
  auto preset = Process::Preset::fromJson(
      m_context.context.app.interfaces<Process::ProcessFactoryList>(),
      mime->data(score::mime::processpreset()));
  if(!preset || preset->key.key != m_model.concreteKey() || !isLanePreset(*preset))
    return {};
  return CopiedLane{std::move(*preset), mime->data(laneStepsMimeType)};
}

void Presenter::fillAddMenu(QMenu& menu, int index)
{
  menu.addAction(tr("Add an effect..."), this, [this, index] { pickEffect(index); });
  menu.addAction(tr("Add an empty lane"), this, [this, index] {
    showNewLane(addLane(m_model, index, laneGraphKey(), {}, m_context.context));
  });
  if(const auto lane = copiedLane())
    menu.addAction(tr("Paste the effect"), this, [this, index, lane] {
      showNewLane(loadLane(
          m_model, index, lane->preset, m_context.context, lane->steps));
    });
}

static constexpr auto patternMimeType = "application/x-score-effect-pattern";

void Presenter::copyPattern(int n) const
{
  if(!ossia::valid_index(n, m_model.patterns()))
    return;
  JSONReader r;
  savePattern(r, m_model, m_model.patterns()[n]);
  auto mime = new QMimeData;
  mime->setData(patternMimeType, r.toByteArray());
  QApplication::clipboard()->setMimeData(mime);
}

std::optional<Pattern> Presenter::copiedPattern() const
{
  const auto mime = QApplication::clipboard()->mimeData();
  if(!mime || !mime->hasFormat(patternMimeType))
    return {};
  return loadPattern(readJson(mime->data(patternMimeType)), m_model);
}

void Presenter::pastePattern(int after)
{
  auto p = copiedPattern();
  if(!p)
    return;
  if(Scenario::followsScenes(*m_model.patternSelect))
  {
    // Into the scene: there is no other pattern
    auto patterns = m_model.patterns();
    if(!ossia::valid_index(after, patterns))
      return;
    p->id = patterns[after].id;
    p->name = patterns[after].name;
    patterns[after] = std::move(*p);
    submitPatterns(std::move(patterns));
    return;
  }
  p->id = Id<Process::StepPattern>{};
  // Its name is what the scenes find it by
  if(ossia::any_of(m_model.patterns(), [&](auto& o) { return o.name == p->name; }))
    p->name.clear();
  insertPattern(after + 1, std::move(*p));
}

void Presenter::clearPattern(int n)
{
  auto patterns = m_model.patterns();
  if(!ossia::valid_index(n, patterns))
    return;
  patterns[n].lanes.clear();
  submitPatterns(std::move(patterns));
}

void Presenter::removePattern(int n)
{
  auto patterns = m_model.patterns();
  if(!ossia::valid_index(n, patterns) || patterns.size() < 2)
    return;
  patterns.erase(patterns.begin() + n);
  const int current = m_model.currentPattern();
  CommandDispatcher<>{m_context.context.commandStack}.submit(new EditPatterns{
      m_model, std::move(patterns), std::max(current - (n <= current ? 1 : 0), 0)});
}

void Presenter::duplicatePattern(int n)
{
  if(!ossia::valid_index(n, m_model.patterns()))
    return;
  // Its name is what the scenes find it by
  auto copy = m_model.patterns()[n];
  copy.name.clear();
  copy.id = Id<Process::StepPattern>{};
  insertPattern(n + 1, std::move(copy));
}

void Presenter::addEmptyPattern(int after)
{
  if(!ossia::valid_index(after, m_model.patterns()))
    return;
  Pattern p;
  p.length = m_model.patterns()[after].length;
  p.division = m_model.patterns()[after].division;
  insertPattern(after + 1, std::move(p));
}

void Presenter::insertPattern(int n, Pattern p)
{
  if(std::ssize(m_model.patterns()) >= Model::maxPatterns)
    return;
  auto patterns = m_model.patterns();
  patterns.insert(patterns.begin() + n, std::move(p));
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new EditPatterns{m_model, std::move(patterns), n});
}

void Presenter::fillPatternMenu(QMenu& menu, int index)
{
  const auto& tabs = m_view->patternTabs();
  if(!ossia::valid_index(index, tabs))
    return;
  const auto tab = tabs[index];
  const auto rename = [this, index] { renameTab(index); };
  const auto& ctx = m_context.context;
  const bool follows = Scenario::followsScenes(*m_model.patternSelect);
  if(follows)
    Scenario::addSceneActions(menu, *m_model.patternSelect, tab, rename, ctx);
  const int n = tab.pattern;
  if(!ossia::valid_index(n, m_model.patterns()))
    return Scenario::addFollowAction(menu, *m_model.patternSelect, ctx);
  auto rate = menu.addMenu(tr("Step length of the pattern"));
  for(int d : {1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64})
  {
    auto act = rate->addAction(QStringLiteral("1/%1").arg(d), this, [this, n, d] {
      auto patterns = m_model.patterns();
      if(!ossia::valid_index(n, patterns))
        return;
      patterns[n].division = d;
      submitPatterns(std::move(patterns));
    });
    act->setCheckable(true);
    act->setChecked(m_model.patterns()[n].division == d);
  }
  if(!follows)
    menu.addAction(tr("Rename the pattern"), this, rename);
  const bool room = std::ssize(m_model.patterns()) < Model::maxPatterns;
  menu.addAction(tr("Copy the pattern"), this, [this, n] { copyPattern(n); });
  menu.addAction(tr("Paste the pattern"), this, [this, n] {
    pastePattern(n);
  })->setEnabled((room || follows) && copiedPattern());
  if(follows)
  {
    menu.addAction(tr("Clear the pattern"), this, [this, n] { clearPattern(n); });
    menu.addAction(tr("Launch only this one"), this, [this, n] {
      const_cast<Model&>(m_model).askPattern(n);
    });
    if(!tab.scene && m_model.patterns().size() > 1)
      menu.addAction(tr("Remove the pattern"), this, [this, n] { removePattern(n); });
    return Scenario::addFollowAction(menu, *m_model.patternSelect, ctx);
  }
  menu.addAction(tr("Duplicate the pattern"), this, [this, n] {
    duplicatePattern(n);
  })->setEnabled(room);
  menu.addAction(tr("Add an empty pattern"), this, [this, n] {
    addEmptyPattern(n);
  })->setEnabled(room);
  if(m_model.patterns().size() > 1)
    menu.addAction(tr("Remove the pattern"), this, [this, n] { removePattern(n); });
  Scenario::addFollowAction(menu, *m_model.patternSelect, ctx);
}

//! What is above the lanes where there is room.
void Presenter::fillGridMenu(QMenu& menu)
{
  auto steps = menu.addMenu(tr("Steps of the pattern"));
  for(int n : {2, 3, 4, 5, 6, 7, 8, 12, 16, 24, 32, 64})
  {
    auto act = steps->addAction(QString::number(n), this, [this, n] {
      auto patterns = m_model.patterns();
      patterns[m_model.shownPattern()].length = n;
      submitPatterns(std::move(patterns));
    });
    act->setCheckable(true);
    act->setChecked(m_model.pattern().length == n);
  }
  auto routing = menu.addMenu(tr("Effects"));
  for(const auto& [r, text] : {std::pair{Routing::Series, tr("Series")},
                               std::pair{Routing::Parallel, tr("Parallel")}})
  {
    auto act = routing->addAction(text, this, [this, r] {
      if(r != m_model.routing())
        m_view->actions.setRouting(r);
    });
    act->setCheckable(true);
    act->setChecked(m_model.routing() == r);
  }
  auto values = menu.addAction(tr("Values of the steps"), this, [this] {
    m_view->showValues(!m_view->valuesShown());
  });
  values->setCheckable(true);
  values->setChecked(m_view->valuesShown());
}

void Presenter::fillContextMenu(
    QMenu& menu, QPoint pos, QPointF scenepos, const Process::LayerContextMenuManager& m)
{
  LayerPresenter::fillContextMenu(menu, pos, scenepos, m);
  m_model.shown().hold(menu);
  using Part = View::Part;
  const auto h = m_view->hit(m_view->mapFromScene(scenepos));

  // What was clicked, then what it is in.
  if(h.part == Part::PatternTab || h.part == Part::PatternLaunch)
  {
    fillPatternMenu(menu, h.index);
    menu.addSeparator();
    fillAddMenu(menu, -1);
    return;
  }
  if(ossia::valid_index(h.index, m_model.lanes()) && h.part >= Part::Bypass)
  {
    const auto id = m_model.lanes()[h.index].id;
    m_view->selectLane(id);
    if(h.part == Part::Step)
    {
      fillStepMenu(menu, id, h.step);
      fillStepsMenu(menu, h.index, h.step);
      menu.addSeparator();
      fillLaneMenu(menu, id);
      menu.addSeparator();
      fillEffectMenu(menu, h.index);
    }
    else
    {
      if(const auto level = View::levelOf(h.part))
      {
        Process::addLevelAction(
            menu, *m_view, m_view->rect(h), *level, m_view->levelIn(h.index, *level),
            [this, id, level = *level](double value) {
          if(const auto lane = m_model.lane(id); lane && !m_view->inGesture())
            m_view->enterLevel(int(lane - m_model.lanes().data()), level, value);
        });
        menu.addSeparator();
      }
      fillEffectMenu(menu, h.index);
      menu.addSeparator();
      fillStepsMenu(menu, h.index, -1);
      fillLaneMenu(menu, id);
    }
    menu.addSeparator();
    fillAddMenu(menu, h.index + 1);
  }
  else
  {
    if(h.part == Part::Input)
    {
      Process::addLevelAction(
          menu, *m_view, m_view->rect(h), Process::Level::Mix, m_view->inputLevel(),
          [this](double v) {
        if(!m_view->inGesture())
          CommandDispatcher<>{m_context.context.commandStack}.submit(
              new Process::SetControlValue{*m_model.inputLevel, float(v)});
      });
      menu.addSeparator();
    }
    fillAddMenu(menu, -1);
  }
  menu.addSeparator();
  fillPatternMenu(menu, shownTab());
  if(m_view->isCompact())
    fillGridMenu(menu);
}
}
