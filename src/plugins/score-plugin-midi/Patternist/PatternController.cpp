#include "PatternController.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMimeData>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternEdit.hpp>
#include <Patternist/PatternMidiImport.hpp>
#include <Patternist/PatternParsing.hpp>
#include <Patternist/PatternView.hpp>

namespace Patternist
{
Controller::Controller(
    const ProcessModel& model, const score::DocumentContext& ctx, QObject* parent)
    : QObject{parent}
    , m_model{model}
    , m_ctx{ctx}
{
}

void Controller::attach(View& view)
{
  connect(&view, &View::paintStep, this, [this](int lane, int step, Note n) {
    if(!hasPattern())
      return;
    auto p = current();
    if(setStep(p, lane, step, n))
      m_ctx.dispatcher.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
  });
  connect(&view, &View::paintFinished, this, [this] { m_ctx.dispatcher.commit(); });
  connect(&view, &View::paintCancelled, this, [this] { m_ctx.dispatcher.rollback(); });
  m_ctx.dispatcher.beforeOtherEdits(view, [&view] { view.finishEdit(); });

  connect(&view, &View::noteChanged, this, [this](int lane, int note) {
    if(!hasPattern())
      return;
    auto p = current();
    if(!ossia::valid_index(lane, p.lanes))
      return;
    p.lanes[lane].note = note;
    m_ctx.dispatcher.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
  });
  connect(&view, &View::noteChangeFinished, this, [this] { m_ctx.dispatcher.commit(); });

  connect(
      &view, &View::fieldEdited, this, [this](int lane, int step, int field, float v) {
    if(!hasPattern())
      return;
    auto p = current();
    if(!ossia::valid_index(lane, p.lanes))
      return;
    auto& l = p.lanes[lane];
    if(!ossia::valid_index(step, l.params))
      return;
    StepParams sp = l.params[step];
    setStepField(sp, StepField(field), v);
    if(sp == l.params[step])
      return;
    l.params[step] = sp;
    m_ctx.dispatcher.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
  });
  connect(
      &view, &View::fieldValuesEdited, this, [this, &view](int lane, int field) {
    const auto& values = view.draggedValues();
    if(!hasPattern())
      return;
    auto p = current();
    if(!ossia::valid_index(lane, p.lanes))
      return;
    auto& l = p.lanes[lane];
    for(int i = 0; i < std::ssize(values) && i < std::ssize(l.params); i++)
      setStepField(l.params[i], StepField(field), values[i]);
    if(!(p == current()))
      m_ctx.dispatcher.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
  });
  connect(&view, &View::fieldEditFinished, this, [this] { m_ctx.dispatcher.commit(); });

  connect(&view, &View::laneValueEdited, this, [this](int lane, int which, int value) {
    if(!hasPattern())
      return;
    auto p = current();
    if(!ossia::valid_index(lane, p.lanes))
      return;
    (which == 0 ? p.lanes[lane].length : p.lanes[lane].division) = value;
    normalize(p);
    if(!(p == current()))
      m_ctx.dispatcher.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
  });
  connect(&view, &View::laneValueEditFinished, this, [this] {
    m_ctx.dispatcher.commit();
  });

  connect(&view, &View::pressed, this, [this] { pickPattern(false); });
  connect(&view, &View::patternSelected, this, &Controller::selectTab);
  connect(&view, &View::patternLaunched, this, &Controller::launchTab);
  connect(&view, &View::patternDuplicated, this, &Controller::addTab);
  connect(&view, &View::muteToggled, this, &Controller::toggleMute);
  connect(&view, &View::soloToggled, this, &Controller::toggleSolo);
  connect(&view, &View::duplicateAsked, this, [this, &view] {
    const auto& picked = view.selectedLanes();
    const auto copies = duplicateLanes(
        picked.empty() ? std::vector{view.selectedLane()} : picked);
    if(copies.empty())
      return;
    view.setSelectedLane(copies.front());
    // Without its fields under the lanes, only those that are picked are seen
    view.setSelectedLanes(
        copies.size() > 1 || !view.advanced() ? copies : std::vector<int>{});
  });
}

void Controller::selectLanesIn(View& view)
{
  selectLane = [&view](int lane) {
    view.setSelectedLanes({});
    view.setSelectedLane(lane);
    view.laneSelected(lane);
  };
  moveUpShortcut = QKeySequence{Qt::ALT | Qt::Key_Up};
  moveDownShortcut = QKeySequence{Qt::ALT | Qt::Key_Down};
}

bool Controller::hasPattern() const noexcept
{
  return ossia::valid_index(m_model.shownPattern(), m_model.patterns());
}

Pattern Controller::current() const
{
  return m_model.patterns()[m_model.shownPattern()];
}

void Controller::submit(const Pattern& p)
{
  if(!hasPattern() || p == current())
  {
    if(status)
      status(tr("Nothing changed"));
    return;
  }
  CommandDispatcher<> disp{m_ctx.commandStack};
  disp.submit<UpdatePattern>(m_model, m_model.shownPattern(), p);
}

void Controller::fillMenu(QMenu& menu, int lane, int addAfter)
{
  if(!hasPattern())
    return;
  m_model.shown().hold(menu);
  const auto& pat = m_model.patterns()[m_model.shownPattern()];
  if(!ossia::valid_index(addAfter, pat.lanes))
    addAfter = lane;

  if(ossia::valid_index(lane, pat.lanes))
  {
    auto mute = menu.addAction(tr("Mute lane"));
    mute->setCheckable(true);
    mute->setChecked(pat.lanes[lane].mute);
    connect(mute, &QAction::triggered, this, [this, lane] { toggleMute(lane); });

    auto solo = menu.addAction(tr("Solo lane"));
    solo->setCheckable(true);
    solo->setChecked(pat.lanes[lane].solo);
    connect(solo, &QAction::triggered, this, [this, lane] { toggleSolo(lane); });

    connect(
        menu.addAction(tr("Random steps")), &QAction::triggered, this,
        [this, lane] { randomize(lane); });

    menu.addSeparator();
    connect(menu.addAction(tr("Copy lane")), &QAction::triggered, this, [this, lane] {
      copyLanes({lane});
    });
    auto pasteLane = menu.addAction(tr("Paste lane"));
    {
      auto md = QApplication::clipboard()->mimeData();
      pasteLane->setEnabled(md && lanesFromMime(*md));
    }
    connect(pasteLane, &QAction::triggered, this, [this, lane] { pasteLanes({lane}); });
    connect(menu.addAction(tr("Clear lane")), &QAction::triggered, this, [this, lane] {
      clearLanes({lane});
    });

    auto duplicate
        = menu.addAction(tr("Duplicate lane"), duplicateShortcut, this, [this, lane] {
      duplicateLanes({lane});
    });
    duplicate->setEnabled(!isControlLane(pat.lanes[lane]));
    auto remove = menu.addAction(tr("Remove lane"));
    remove->setEnabled(pat.lanes.size() > 1);
    connect(remove, &QAction::triggered, this, [this, lane] { removeLane(lane); });
    menu.addSeparator();

    for(int delta : {-1, 1})
    {
      auto move = menu.addAction(delta < 0 ? tr("Move lane up") : tr("Move lane down"));
      move->setEnabled(ossia::valid_index(lane + delta, pat.lanes));
      if(const auto& keys = delta < 0 ? moveUpShortcut : moveDownShortcut; !keys.isEmpty())
      {
        move->setShortcut(keys);
        move->setShortcutVisibleInContextMenu(true);
      }
      connect(move, &QAction::triggered, this, [this, lane, delta] {
        moveLane(lane, delta);
      });
    }
    menu.addSeparator();
  }

  connect(menu.addAction(tr("Add lane")), &QAction::triggered, this, [this, addAfter] {
    addLane(addAfter);
  });
  for(auto [note, name] :
      {std::pair{accentLane, tr("Add accent lane")}, std::pair{slideLane, tr("Add slide lane")}})
  {
    auto act = menu.addAction(name);
    act->setEnabled(!hasLane(pat, note));
    connect(act, &QAction::triggered, this, [this, note = note] { addControlLane(note); });
  }
  menu.addSeparator();
  Scenario::addFollowAction(menu, *m_model.patternSelect, m_ctx);
  connect(
      menu.addAction(tr("Copy pattern")), &QAction::triggered, this, [this] { copy(); });
  auto paste = menu.addAction(tr("Paste pattern"));
  if(auto md = QApplication::clipboard()->mimeData())
    paste->setEnabled(bool(patternFromMime(*md)));
  connect(paste, &QAction::triggered, this, [this] { this->paste(); });
  connect(menu.addAction(tr("Clear pattern")), &QAction::triggered, this, [this] {
    clear();
  });
  connect(menu.addAction(tr("Rotate left")), &QAction::triggered, this, [this] {
    rotate(-1);
  });
  connect(menu.addAction(tr("Rotate right")), &QAction::triggered, this, [this] {
    rotate(1);
  });
  connect(menu.addAction(tr("Random steps in the pattern")), &QAction::triggered, this, [this] {
    randomize();
  });
}

void Controller::copy() const
{
  copyPattern(m_model.shownPattern());
}

void Controller::copyPattern(int index) const
{
  if(!ossia::valid_index(index, m_model.patterns()))
    return;
  QApplication::clipboard()->setMimeData(patternToMime(m_model.patterns()[index]));
  if(status)
    status(tr("Pattern %1 copied").arg(index));
}

void Controller::pastePattern(int after)
{
  const auto md = QApplication::clipboard()->mimeData();
  auto p = md ? patternFromMime(*md) : std::nullopt;
  if(!p || !ossia::valid_index(after, m_model.patterns()))
    return;
  if(Scenario::followsScenes(*m_model.patternSelect))
  {
    // Into the scene: there is no other pattern
    p->name = m_model.patterns()[after].name;
    CommandDispatcher<>{m_ctx.commandStack}.submit<UpdatePattern>(m_model, after, *p);
    return;
  }
  p->id = Id<Process::StepPattern>{};
  // Its name is what the scenes find it by
  if(ossia::any_of(m_model.patterns(), [&](auto& o) { return o.name == p->name; }))
    p->name.clear();
  insertPattern(after + 1, std::move(*p));
}

void Controller::paste()
{
  if(auto md = QApplication::clipboard()->mimeData())
  {
    if(auto p = patternFromMime(*md))
    {
      if(status)
        status(tr("Pasted into pattern %1").arg(m_model.shownPattern()));
      if(hasPattern())
        p->name = current().name;
      submit(*p);
      return;
    }
  }
  if(status)
    status(tr("The clipboard holds no pattern"));
}

void Controller::copySteps(const StepSelection& s) const
{
  if(!hasPattern() || !s.valid())
    return;
  QApplication::clipboard()->setMimeData(stepsToMime(Patternist::copySteps(current(), s)));
  if(status)
    status(
        s.steps.size() == 1 ? tr("Steps copied")
                            : tr("Steps of %1 lanes copied").arg(s.steps.size()));
}

bool Controller::pasteSteps(int lane, const std::vector<int>& starts)
{
  auto md = QApplication::clipboard()->mimeData();
  if(!md || !hasPattern())
    return false;
  auto steps = stepsFromMime(*md);
  if(!steps)
    return false;
  auto p = current();
  Patternist::pasteSteps(p, *steps, lane, starts);
  if(status)
    status(tr("Steps pasted"));
  submit(p);
  return true;
}

void Controller::copyLanes(const std::vector<int>& lanes) const
{
  if(!hasPattern() || lanes.empty())
    return;
  QApplication::clipboard()->setMimeData(
      lanesToMime(Patternist::copyLanes(current(), lanes)));
  if(status)
    status(lanes.size() == 1 ? tr("Lane copied") : tr("%1 lanes copied").arg(lanes.size()));
}

bool Controller::pasteLanes(const std::vector<int>& targets)
{
  auto md = QApplication::clipboard()->mimeData();
  if(!md || !hasPattern())
    return false;
  auto lanes = lanesFromMime(*md);
  if(!lanes)
    return false;
  auto p = current();
  if(Patternist::pasteLanes(p, *lanes, targets))
    submit(p);
  if(status)
    status(tr("Lanes pasted"));
  return true;
}

void Controller::clearLanes(const std::vector<int>& lanes)
{
  if(!hasPattern() || lanes.empty())
    return;
  auto p = current();
  Patternist::clearLanes(p, lanes);
  submit(p);
}

void Controller::clearSteps(const StepSelection& s)
{
  if(!hasPattern() || !s.valid())
    return;
  auto p = current();
  Patternist::clearSteps(p, s);
  submit(p);
}

void Controller::clear()
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::clear(p);
  if(status)
    status(tr("Pattern %1 cleared").arg(m_model.shownPattern()));
  submit(p);
}

void Controller::rotate(int steps)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::rotate(p, steps);
  if(status)
    status(steps < 0 ? tr("Rotated left") : tr("Rotated right"));
  submit(p);
}

void Controller::transpose(int semitones)
{
  if(!hasPattern())
    return;
  auto p = current();
  if(Patternist::transpose(p, semitones) && status)
    status(tr("Transposed by %1").arg(semitones > 0 ? QStringLiteral("+%1").arg(semitones)
                                                    : QString::number(semitones)));
  submit(p);
}

void Controller::randomize(int lane)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::randomize(p, m_rng, lane);
  if(status)
    status(lane < 0 ? tr("Pattern randomized") : tr("Lane randomized"));
  submit(p);
}

void Controller::toggleMute(int lane)
{
  if(!hasPattern())
    return;
  auto p = current();
  if(!ossia::valid_index(lane, p.lanes))
    return;
  p.lanes[lane].mute = !p.lanes[lane].mute;
  submit(p);
}

void Controller::toggleSolo(int lane)
{
  if(!hasPattern())
    return;
  auto p = current();
  if(!ossia::valid_index(lane, p.lanes))
    return;
  p.lanes[lane].solo = !p.lanes[lane].solo;
  submit(p);
}

void Controller::addLane(int after)
{
  if(!hasPattern())
    return;
  auto p = current();
  const int lane = Patternist::addLane(p, after);
  if(lane < 0)
  {
    if(status)
      status(tr("The pattern has all the lanes it can hold"));
    return;
  }
  submit(p);
  if(selectLane)
    selectLane(lane);
}

void Controller::moveLane(int lane, int delta)
{
  if(!hasPattern())
    return;
  auto p = current();
  const int to = Patternist::moveLane(p, lane, delta);
  if(to < 0)
    return;
  submit(p);
  if(selectLane)
    selectLane(to);
}

bool Controller::drop(const QMimeData& mime)
{
  if(!hasPattern())
    return false;
  if(const auto patterns = parsePatternFiles(mime);
     !patterns.empty() && !patterns[0].empty())
  {
    auto p = patterns[0][0];
    p.name = current().name;
    submit(p);
    return true;
  }
  if(const auto clip = midiFromMime(mime))
  {
    importMidi(*clip);
    return true;
  }
  return false;
}

void Controller::importMidi(const MidiClip& clip)
{
  if(!hasPattern())
    return;
  const auto match = matchToGrid(current(), clip);
  if(match.notes == 0)
  {
    if(status)
      status(tr("The MIDI file has no notes"));
    return;
  }
  if(status)
  {
    QString text
        = match.notes == 1 ? tr("1 note imported") : tr("%1 notes imported").arg(match.notes);
    if(match.dropped > 0)
      text += tr(", %1 left out past the end").arg(match.dropped);
    status(text);
  }
  // After the status: nothing changing is reported in its place.
  submit(match.pattern);
}

void Controller::addControlLane(uint8_t note)
{
  if(!hasPattern())
    return;
  auto p = current();
  if(Patternist::addControlLane(p, note))
    submit(p);
}

std::vector<int> Controller::duplicateLanes(const std::vector<int>& lanes)
{
  if(!hasPattern())
    return {};
  auto p = current();
  std::vector<int> copies;
  copies.reserve(lanes.size());
  for(int lane : lanes)
    if(const int to = duplicateLane(p, lane + int(copies.size())); to >= 0)
      copies.push_back(to);
  if(copies.empty())
    return {};
  submit(p);
  if(selectLane)
    selectLane(copies.front());
  return copies;
}

void Controller::removeLane(int lane)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::removeLane(p, lane);
  submit(p);
}

void Controller::setLength(int length)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::setLength(p, length);
  submit(p);
}

void Controller::setDivision(int division)
{
  if(!hasPattern() || division <= 0)
    return;
  auto p = current();
  p.division = division;
  submit(p);
}

void Controller::euclidean(int lane, int hits, int rotation, Combine c)
{
  editLane(lane, [&](Lane& l) {
    Patternist::euclidean(m_model.patterns()[m_model.shownPattern()], l, hits, rotation, c);
  });
  if(status)
    status(tr("%n hit(s) spread over the lane", "", hits));
}

void Controller::randomizeField(StepField f, int lane, std::span<const int> steps)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::randomizeField(p, m_rng, f, lane, steps);
  if(status)
    status(tr("%1 randomized").arg(fieldName(f)));
  submit(p);
}

void Controller::resetField(StepField f, int lane, std::span<const int> steps)
{
  if(!hasPattern())
    return;
  auto p = current();
  Patternist::resetField(p, f, lane, steps);
  if(status)
    status(tr("%1 reset").arg(fieldName(f)));
  submit(p);
}

void Controller::setCondition(int lane, int step, Condition c, int a, int b)
{
  editLane(lane, [&](Lane& l) {
    if(!ossia::valid_index(step, l.params))
      return;
    l.params[step].condition = c;
    l.params[step].cycleA = a;
    l.params[step].cycleB = b;
  });
}

void Controller::selectPattern(int index)
{
  if(!ossia::valid_index(index, m_model.patterns()))
    return;
  if(Scenario::followsScenes(*m_model.patternSelect))
    return const_cast<ProcessModel&>(m_model).showPattern(index);
  if(index == m_model.currentPattern())
  {
    // A scene can play another one: that is not in the document.
    const_cast<ProcessModel&>(m_model).askPattern(index);
    return;
  }
  CommandDispatcher<> disp{m_ctx.commandStack};
  disp.submit<SetCurrentPattern>(m_model, index);
}

std::vector<Scenario::PatternTab> Controller::tabs() const
{
  return Scenario::patternTabs(*m_model.patternSelect);
}

int Controller::shownTab() const
{
  return Scenario::tabOf(tabs(), m_model.shownPattern(), m_scene);
}

void Controller::selectTab(int index)
{
  const auto all = tabs();
  if(!ossia::valid_index(index, all))
    return;
  m_scene = all[index].scene;
  selectPattern(all[index].pattern);
  pickPattern(true);
  Scenario::selectScene(*m_model.patternSelect, all[index]);
}

void Controller::launchTab(int index)
{
  const auto all = tabs();
  if(!ossia::valid_index(index, all)
     || Scenario::launchTab(*m_model.patternSelect, all[index]))
    return;
  if(Scenario::followsScenes(*m_model.patternSelect))
    return const_cast<ProcessModel&>(m_model).askPattern(all[index].pattern);
  selectPattern(all[index].pattern);
  Scenario::playAround(m_model);
}

void Controller::renameTab(int index, const QString& name)
{
  const auto all = tabs();
  if(!ossia::valid_index(index, all))
    return;
  if(const auto& scene = all[index].scene)
    Scenario::renameScene(*m_model.patternSelect, *scene, name.trimmed(), m_ctx);
  else
    renamePattern(all[index].pattern, name);
}

void Controller::addTab()
{
  const auto all = tabs();
  const int shown = shownTab();
  if(ossia::valid_index(shown, all) && all[shown].scene)
    Scenario::addSceneAfter(*m_model.patternSelect, *all[shown].scene, m_ctx);
  else
    duplicatePattern();
}

void Controller::removeTab()
{
  const auto all = tabs();
  const int shown = shownTab();
  if(!ossia::valid_index(shown, all))
    return;
  if(const auto& scene = all[shown].scene)
    Scenario::removeScene(*m_model.patternSelect, *scene, m_ctx);
  else
    removePattern(all[shown].pattern);
}

void Controller::duplicatePattern()
{
  duplicatePattern(m_model.shownPattern());
}

void Controller::duplicatePattern(int index)
{
  if(!ossia::valid_index(index, m_model.patterns()))
    return;
  auto copy = m_model.patterns()[index];
  copy.name.clear();
  copy.id = Id<Process::StepPattern>{};
  insertPattern(index + 1, std::move(copy));
}

void Controller::addEmptyPattern(int after)
{
  if(ossia::valid_index(after, m_model.patterns()))
    insertPattern(after + 1, emptied(m_model.patterns()[after]));
}

void Controller::insertPattern(int index, Pattern p)
{
  if(std::ssize(m_model.patterns()) >= ProcessModel::maxPatterns)
    return;
  auto list = m_model.patterns();
  list.insert(list.begin() + index, std::move(p));
  CommandDispatcher<> disp{m_ctx.commandStack};
  disp.submit<ReplacePatterns>(m_model, std::move(list), index);
}

void Controller::fillPatternMenu(QMenu& menu, int n)
{
  const auto all = tabs();
  if(!ossia::valid_index(n, all))
    return;
  const auto& tab = all[n];
  const auto rename = [this, n] {
    if(typeName)
      typeName(n);
  };
  const bool follows = Scenario::followsScenes(*m_model.patternSelect);
  if(follows)
    Scenario::addSceneActions(menu, *m_model.patternSelect, tab, rename, m_ctx);
  const int index = tab.pattern;
  if(!ossia::valid_index(index, m_model.patterns()))
    return Scenario::addFollowAction(menu, *m_model.patternSelect, m_ctx);
  auto rate = menu.addMenu(tr("Step length of the pattern"));
  for(int d : {1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64})
  {
    auto act = rate->addAction(QStringLiteral("1/%1").arg(d), this, [this, index, d] {
      if(!ossia::valid_index(index, m_model.patterns()))
        return;
      auto p = m_model.patterns()[index];
      if(std::exchange(p.division, d) != d)
        CommandDispatcher<>{m_ctx.commandStack}.submit<UpdatePattern>(m_model, index, p);
    });
    act->setCheckable(true);
    act->setChecked(m_model.patterns()[index].division == d);
  }
  if(typeName && !follows)
    menu.addAction(tr("Rename the pattern"), this, rename);
  const bool room = std::ssize(m_model.patterns()) < ProcessModel::maxPatterns;
  menu.addAction(tr("Copy the pattern"), this, [this, index] { copyPattern(index); });
  const auto md = QApplication::clipboard()->mimeData();
  menu.addAction(tr("Paste the pattern"), this, [this, index] {
    pastePattern(index);
  })->setEnabled((room || follows) && md && patternFromMime(*md));
  if(follows)
  {
    menu.addAction(tr("Clear the pattern"), this, [this, index] {
      if(!ossia::valid_index(index, m_model.patterns()))
        return;
      auto p = m_model.patterns()[index];
      Patternist::clear(p);
      CommandDispatcher<>{m_ctx.commandStack}.submit<UpdatePattern>(m_model, index, p);
    });
    menu.addAction(tr("Launch only this one"), this, [this, index] {
      const_cast<ProcessModel&>(m_model).askPattern(index);
    });
    if(!tab.scene && m_model.patterns().size() > 1)
      menu.addAction(
          tr("Remove the pattern"), this, [this, index] { removePattern(index); });
    return Scenario::addFollowAction(menu, *m_model.patternSelect, m_ctx);
  }
  menu.addAction(tr("Duplicate the pattern"), this, [this, index] {
    duplicatePattern(index);
  })->setEnabled(room);
  menu.addAction(tr("Add an empty pattern"), this, [this, index] {
    addEmptyPattern(index);
  })->setEnabled(room);
  if(m_model.patterns().size() > 1)
    menu.addAction(
        tr("Remove the pattern"), this, [this, index] { removePattern(index); });
  Scenario::addFollowAction(menu, *m_model.patternSelect, m_ctx);
}

void Controller::renamePattern(const QString& name)
{
  if(!hasPattern())
    return;
  renamePattern(m_model.shownPattern(), name);
}

void Controller::renamePattern(int index, const QString& name)
{
  if(!ossia::valid_index(index, m_model.patterns()))
    return;
  auto p = m_model.patterns()[index];
  p.name = name.trimmed();
  if(p.name != m_model.patterns()[index].name)
    CommandDispatcher<>{m_ctx.commandStack}.submit<UpdatePattern>(m_model, index, p);
}

void Controller::removePattern()
{
  removePattern(m_model.shownPattern());
}

void Controller::removePattern(int index)
{
  if(!ossia::valid_index(index, m_model.patterns()) || m_model.patterns().size() <= 1)
    return;
  auto list = m_model.patterns();
  list.erase(list.begin() + index);
  const int shown = m_model.shownPattern();
  const int next = std::min(shown - (index < shown ? 1 : 0), int(list.size()) - 1);
  CommandDispatcher<> disp{m_ctx.commandStack};
  disp.submit<ReplacePatterns>(m_model, std::move(list), next);
}

bool Controller::copySelection(const View& view) const
{
  if(m_patternPicked)
    copy();
  else if(view.selection().valid())
    copySteps(view.selection());
  else if(!view.selectedLanes().empty())
    copyLanes(view.selectedLanes());
  else
    return false;
  return true;
}

bool Controller::pasteInto(const View& view)
{
  auto md = QApplication::clipboard()->mimeData();
  if(!md)
    return false;
  if(auto steps = stepsFromMime(*md))
  {
    const auto t = view.pasteTarget(steps->lanes.size());
    pasteSteps(t.lane, t.starts);
  }
  else if(auto lanes = lanesFromMime(*md))
  {
    // Over the lanes picked, or from the lane under the mouse down.
    std::vector<int> targets = view.selectedLanes();
    if(targets.empty())
      for(int i = 0, first = view.pasteTarget(lanes->lanes.size()).lane;
          first >= 0 && i < int(lanes->lanes.size()); i++)
        targets.push_back(first + i);
    pasteLanes(targets);
  }
  else if(patternFromMime(*md))
  {
    if(m_patternPicked)
      pastePattern(m_model.shownPattern());
    else
      paste();
  }
  else
  {
    return false;
  }
  return true;
}

bool Controller::cutSelection(const View& view)
{
  if(!m_patternPicked)
    return clearSelection(view);
  const auto all = tabs();
  if(const int n = shownTab(); ossia::valid_index(n, all) && all[n].scene)
    clear();
  else
    removePattern();
  return true;
}

bool Controller::removeSelection(const View& view)
{
  if(m_patternPicked)
    return cutSelection(view);
  if(view.selectedLanes().empty() || !hasPattern())
    return clearSelection(view);
  auto p = current();
  Patternist::removeLanes(p, view.selectedLanes());
  submit(p);
  return true;
}

bool Controller::clearSelection(const View& view)
{
  if(view.selection().valid())
    clearSteps(view.selection());
  else if(!view.selectedLanes().empty())
    clearLanes(view.selectedLanes());
  else
    return false;
  return true;
}
}
