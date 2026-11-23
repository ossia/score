// The scenario validity check that runs around every command, over every
// scenario of the document. It looked for each state in the state lists of all
// the events, and for each event in the event lists of all the time syncs: a
// script building N intervals from the start of a scenario took O(N^3) (2000
// intervals: more than 12 minutes). It also walked every object of the
// document to find the scenarios.
//
// The cases that stand alone come first: the tables of an earlier check must
// not be the ones measured.

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Application/ScenarioValidity.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>

#include <Nodal/Process.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QThread>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

namespace
{
//! As Score.createIntervalAfter(Score.startState(scenario), ...): n intervals,
//! each from a new state of the start event.
void addIntervalsFromStart(
    const score::DocumentContext& ctx, Scenario::ProcessModel& scenar, int n)
{
  const auto start = scenar.startEvent().id();
  for(int i = 0; i < n; i++)
  {
    const double y = 0.05 + 0.9 * i / n;
    Scenario::Command::CreateState state{scenar, start, y};
    state.redo(ctx);
    Scenario::Command::CreateInterval_State_Event_TimeSync itv{
        scenar, state.createdState(), TimeVal::fromMsecs(120000), y, false};
    itv.redo(ctx);
  }
}

//! A scenario in a new process of `itv`, with `n` intervals from its start.
Scenario::ProcessModel& addNestedScenario(
    const score::DocumentContext& ctx, Scenario::IntervalModel& itv, int n)
{
  Scenario::Command::AddOnlyProcessToInterval add{
      itv, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, QPointF{}};
  add.redo(ctx);
  auto& inner = *safe_cast<Scenario::ProcessModel*>(&itv.processes.at(add.processId()));
  addIntervalsFromStart(ctx, inner, n);
  return inner;
}

//! An event of `scenar` that is not its start.
Scenario::EventModel& someOtherEvent(Scenario::ProcessModel& scenar)
{
  for(auto& ev : scenar.events)
    if(ev.id() != scenar.startEvent().id())
      return ev;
  FAIL("only the start event");
  throw;
}

//! In the scenarios nested in a scenario of a saved document, every event
//! lists its first state twice and every time sync its first event twice.
int repeatNestedEntries(
    rapidjson::Value& v, rapidjson::Document::AllocatorType& alloc, int depth = 0)
{
  int repeated = 0;
  if(v.IsObject())
  {
    if(v.HasMember("StartTimeNodeId") && v.HasMember("TimeNodes") && v.HasMember("Events"))
    {
      if(++depth >= 2)
      {
        auto repeatFirst = [&](rapidjson::Value& list) {
          REQUIRE(list.IsArray());
          REQUIRE(!list.Empty());
          rapidjson::Value first{list[0], alloc};
          list.PushBack(first, alloc);
          repeated++;
        };
        for(auto& ev : v["Events"].GetArray())
          repeatFirst(ev["States"]);
        for(auto& ts : v["TimeNodes"].GetArray())
          repeatFirst(ts["Events"]);
      }
    }
    for(auto& m : v.GetObject())
      repeated += repeatNestedEntries(m.value, alloc, depth);
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      repeated += repeatNestedEntries(e, alloc, depth);
  }
  return repeated;
}

//! Each object created logs the addresses the local device does not have
//! yet: for thousands of intervals, building the scenario is spent there.
struct QuietDebug
{
  QuietDebug() { QLoggingCategory::setFilterRules(QStringLiteral("default.debug=false")); }
  ~QuietDebug() { QLoggingCategory::setFilterRules({}); }
};

//! Runs the events for `ms`
void settle(int ms)
{
  QElapsedTimer timer;
  timer.start();
  while(!timer.hasExpired(ms))
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}

//! Counts how many times the graph of the scenario of `itv` is computed: it
//! starts by making every interval valid.
struct GraphComputations
{
  explicit GraphComputations(Scenario::IntervalModel& itv)
  {
    itv.consistency.setValid(false);
    QObject::connect(
        &itv.consistency, &Scenario::ModelConsistency::validChanged, &receiver,
        [this, &itv](bool valid) {
      if(!valid)
        return;
      count++;
      itv.consistency.setValid(false);
        });
  }
  int count{};
  QObject receiver;
};

//! An interval from a new state of `from` to a new state of `to`
Id<Scenario::IntervalModel> link(
    const score::DocumentContext& ctx, Scenario::ProcessModel& scenar,
    const Id<Scenario::EventModel>& from, const Id<Scenario::EventModel>& to,
    bool graphal)
{
  Scenario::Command::CreateState start{scenar, from, 0.5};
  start.redo(ctx);
  Scenario::Command::CreateState end{scenar, to, 0.5};
  end.redo(ctx);
  Scenario::Command::CreateInterval itv{
      scenar, start.createdState(), end.createdState(), graphal};
  itv.redo(ctx);
  return itv.createdInterval();
}

std::vector<Id<Scenario::IntervalModel>>
invalidIntervals(const Scenario::ProcessModel& scenar)
{
  std::vector<Id<Scenario::IntervalModel>> res;
  for(auto& itv : scenar.intervals)
    if(!itv.consistency.isValid())
      res.push_back(itv.id());
  return res;
}

double checkMs(const Scenario::ProcessModel& scenar)
{
  QElapsedTimer timer;
  timer.start();
  Scenario::ScenarioValidityChecker::checkValidity(scenar);
  return timer.nsecsElapsed() / 1e6;
}
}

TEST_CASE(
    "A small scenario is checked as fast after a large one", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    QuietDebug quiet;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& tiny = addNestedScenario(ctx, *scenar.intervals.begin(), 0);

    // What the check of the tiny scenario costs on its own, compared to a work of
    // the same kind done right after, on the same core: the cores of a machine
    // are not all as fast, and a busy one moves the test between them.
    // They take less than the resolution of some clocks: they are timed by hundreds.
    auto tinyCheckCost = [&] {
      std::array<double, 31> ratios{};
      for(auto& ratio : ratios)
      {
        QElapsedTimer timer;
        timer.start();
        for(int i = 0; i < 200; i++)
          Scenario::ScenarioValidityChecker::checkValidity(tiny);
        const double check = timer.nsecsElapsed();

        timer.restart();
        std::size_t sum = 0;
        for(int i = 0; i < 2000; i++)
        {
          ossia::hash_map<int, int> map;
          map.reserve(4);
          for(int k = 0; k < 4; k++)
            map[i + k] = k;
          sum += map.size();
        }
        REQUIRE(sum == 8000);
        ratio = check / std::max(double(timer.nsecsElapsed()), 1.);
      }
      std::ranges::sort(ratios);
      return ratios[ratios.size() / 2];
    };
    const double before = tinyCheckCost();

    // One check of a large scenario in between: it must leave nothing the
    // following checks of small ones would pay for.
    addIntervalsFromStart(ctx, scenar, 1000);
    REQUIRE_NOTHROW(Scenario::ScenarioValidityChecker::checkValidity(scenar));
    const double after = tinyCheckCost();

    WARN("tiny scenario: " << after / before << " times as long after a large one");
    CHECK(after < 3 * before);
  });
}

TEST_CASE("The graph of a scenario is computed once for many changes", "[scenario][graph]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    QuietDebug quiet;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(doc->context(), scenar, 1);
    settle(20);

    GraphComputations computations{*scenar.intervals.begin()};
    addIntervalsFromStart(doc->context(), scenar, 400);
    CHECK(computations.count == 0);
    settle(20);
    CHECK(computations.count == 1);
  });
}

TEST_CASE("The graph of a scenario is not computed when its document closes", "[scenario][graph]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    QuietDebug quiet;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(doc->context(), scenar, 1);
    settle(20);

    GraphComputations computations{*scenar.intervals.begin()};
    addIntervalsFromStart(doc->context(), scenar, 1);
    // The computation is due
    QThread::msleep(20);
    score::test::close_all_documents(app);
    CHECK(computations.count == 0);
  });
}

TEST_CASE("The intervals of a cycle are found", "[scenario][graph]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    QuietDebug quiet;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);

    // More than 2^40 ways from the start to the end
    std::vector<Id<Scenario::EventModel>> events{scenar.startEvent().id()};
    for(int i = 1; i <= 41; i++)
    {
      Scenario::Command::CreateState from{scenar, events.back(), 0.2};
      from.redo(ctx);
      Scenario::Command::CreateInterval_State_Event_TimeSync itv{
          scenar, from.createdState(), TimeVal::fromMsecs(1000 * i), 0.2, false};
      itv.redo(ctx);
      events.push_back(scenar.state(itv.createdState()).eventId());
      link(ctx, scenar, *(events.end() - 2), events.back(), false);
    }
    settle(20);
    CHECK(!scenar.hasCycles());

    // Back, but not through intervals that all are of the graph
    link(ctx, scenar, events[4], events[2], true);
    settle(20);
    CHECK(!scenar.hasCycles());
    CHECK(invalidIntervals(scenar).empty());

    const auto a = link(ctx, scenar, events[2], events[3], true);
    const auto b = link(ctx, scenar, events[3], events[4], true);
    settle(20);
    CHECK(scenar.hasCycles());
    // These, the one that goes back, and the two timed ones they each double
    const auto invalid = invalidIntervals(scenar);
    CHECK(invalid.size() == 7);
    CHECK(ossia::contains(invalid, a));
    CHECK(ossia::contains(invalid, b));
  });
}

// In a debug build a failed check asserts instead of throwing.
#if !defined(SCORE_DEBUG)
TEST_CASE(
    "A check started during a check leaves it unchanged", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& itv = *scenar.intervals.begin();
    auto& a = addNestedScenario(ctx, itv, 1);
    auto& b = addNestedScenario(ctx, itv, 0);

    // A state of `a` whose event does not exist: the check removes it, and
    // an observer of that removal checks `b`.
    const Id<Scenario::StateModel> orphan{12345};
    a.states.add_quiet(new Scenario::StateModel{
        orphan, Id<Scenario::EventModel>{12345}, 0.5, ctx, &a});
    struct CheckOnRemoval
    {
      const Scenario::ProcessModel& other;
      int calls{};
      void removed(const Scenario::StateModel&)
      {
        calls++;
        Scenario::ScenarioValidityChecker::checkValidity(other);
      }
    } observer{b};
    a.states.removed.connect<&CheckOnRemoval::removed>(observer);

    CHECK_NOTHROW(Scenario::ScenarioValidityChecker::checkValidity(a));
    a.states.removed.disconnect<&CheckOnRemoval::removed>(observer);
    CHECK(observer.calls == 1);
    CHECK(!a.findState(orphan));
  });
}

TEST_CASE(
    "A scenario whose lists repeat an element is valid and loads",
    "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& itv = *scenar.intervals.begin();
    auto& inner = addNestedScenario(ctx, itv, 2);

    // A time sync that lists its event twice: one element lists it, as the
    // check has always required.
    auto& ev = someOtherEvent(inner);
    auto& sync = inner.timeSync(ev.timeSync());
    REQUIRE(sync.events().size() == 1);
    sync.setEvents({ev.id(), ev.id()});
    CHECK_NOTHROW(Scenario::ScenarioValidityChecker::checkValidity(inner));
    CHECK_NOTHROW(doc->commandStack().validateDocument());
    sync.setEvents({ev.id()});

    // A document saved with such lists, states repeated by their event too:
    // loading it checks every scenario, and one that fails is left out.
    auto json = readJson(score::test::save_as_json(*doc));
    const int repeated = repeatNestedEntries(json, json.GetAllocator());
    REQUIRE(repeated == int(inner.events.size() + inner.timeSyncs.size()));

    // Loading may replace the unmodified document this one is
    const auto itvId = itv.id();
    const auto innerId = inner.id();
    const auto processes = itv.processes.size();
    const auto intervals = inner.intervals.size();
    const auto states = inner.states.size();
    const auto startStates = inner.startEvent().states().size();

    auto& delegates = app.interfaces<score::DocumentDelegateList>();
    auto reloaded = app.docManager.loadDocument(
        app, QStringLiteral("repeated-entries"), jsonToByteArray(json),
        JSONObject::type(), *delegates.begin());
    REQUIRE(reloaded);
    auto& rscenar = score::test::base_scenario(*reloaded);
    auto ritv = rscenar.findInterval(itvId);
    REQUIRE(ritv);
    REQUIRE(ritv->processes.size() == processes);
    auto it = ritv->processes.find(innerId);
    REQUIRE(it != ritv->processes.end());
    auto rinner = qobject_cast<Scenario::ProcessModel*>(&*it);
    REQUIRE(rinner);
    CHECK(rinner->intervals.size() == intervals);
    CHECK(rinner->states.size() == states);
    // As saved: the lists were not rewritten
    CHECK(rinner->startEvent().states().size() == startStates + 1);
    CHECK_NOTHROW(reloaded->commandStack().validateDocument());
  });
}

TEST_CASE("The document check reaches a scenario in a state", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& state = scenar.state(scenar.intervals.begin()->endState());

    // As Score.createProcess(state, "Scenario", "") does
    Scenario::Command::AddStateProcessToState add{
        state, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get()};
    add.redo(ctx);
    auto& inner = *safe_cast<Scenario::ProcessModel*>(
        &state.stateProcesses.at(add.processId()));
    addIntervalsFromStart(ctx, inner, 2);
    REQUIRE_NOTHROW(doc->commandStack().validateDocument());

    const auto someState = inner.startEvent().states().front();
    auto& other = someOtherEvent(inner);
    other.addState(someState);
    CHECK_THROWS_AS(doc->commandStack().validateDocument(), std::runtime_error);
    other.removeState(someState);
    REQUIRE_NOTHROW(doc->commandStack().validateDocument());
  });
}
#endif

#if !defined(SCORE_DEBUG)
namespace
{
//! A scenario in a new node of `nodal`, with `n` intervals from its start.
Scenario::ProcessModel&
addScenarioNode(const score::DocumentContext& ctx, Nodal::Model& nodal, int n)
{
  Scenario::Command::AddChildProcess node{
      nodal, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, QPointF{},
      Id<Process::ProcessModel>{1}};
  node.redo(ctx);
  auto& inner = *safe_cast<Scenario::ProcessModel*>(&nodal.nodes.at(node.processId()));
  addIntervalsFromStart(ctx, inner, n);
  return inner;
}

//! An inconsistency in `inner` is found by the check of the whole document
void checkReached(score::Document& doc, Scenario::ProcessModel& inner)
{
  REQUIRE_NOTHROW(doc.commandStack().validateDocument());
  const auto someState = inner.startEvent().states().front();
  auto& other = someOtherEvent(inner);
  other.addState(someState);
  CHECK_THROWS_AS(doc.commandStack().validateDocument(), std::runtime_error);
  other.removeState(someState);
  REQUIRE_NOTHROW(doc.commandStack().validateDocument());
}
}

// Any process may hold processes: here a Nodal process holds the scenario,
// in an interval and in a state.
TEST_CASE("The document check reaches a scenario in a Nodal process", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& itv = *scenar.intervals.begin();
    const auto nodalKey = Metadata<ConcreteKey_k, Nodal::Model>::get();

    SECTION("in an interval")
    {
      Scenario::Command::AddOnlyProcessToInterval add{itv, nodalKey, {}, QPointF{}};
      add.redo(ctx);
      auto& nodal = *safe_cast<Nodal::Model*>(&itv.processes.at(add.processId()));
      checkReached(*doc, addScenarioNode(ctx, nodal, 2));
    }

    SECTION("in a state")
    {
      auto& state = scenar.state(itv.endState());
      Scenario::Command::AddStateProcessToState add{state, nodalKey};
      add.redo(ctx);
      auto& nodal
          = *safe_cast<Nodal::Model*>(&state.stateProcesses.at(add.processId()));
      checkReached(*doc, addScenarioNode(ctx, nodal, 2));
    }
  });
}

#endif

TEST_CASE("The scenario check grows linearly with the scenario", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    QuietDebug quiet;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);

    addIntervalsFromStart(ctx, scenar, 1);
    auto& itv = *scenar.intervals.begin();
    auto& small = addNestedScenario(ctx, itv, 125);
    auto& large = addNestedScenario(ctx, itv, 1000);
    REQUIRE(large.startEvent().states().size() >= 1000);
    REQUIRE_NOTHROW(Scenario::ScenarioValidityChecker::checkValidity(small));
    REQUIRE_NOTHROW(Scenario::ScenarioValidityChecker::checkValidity(large));

    // Timed one right after the other, on the same core: the cores of a machine
    // are not all as fast, and a busy one moves the test between them.
    std::array<double, 31> ratios{};
    for(auto& ratio : ratios)
    {
      const double ms = checkMs(small);
      ratio = checkMs(large) / std::max(ms, 0.01);
    }
    std::ranges::sort(ratios);

    // 8 times the intervals: 8 times the work when linear, 64 times when
    // quadratic. The margin is for the noise of a shared machine.
    const double ratio = ratios[ratios.size() / 2];
    WARN("1000 intervals take " << ratio << " times as long as 125");
    CHECK(ratio < 24);
  });
}

#if !defined(SCORE_DEBUG)
TEST_CASE("The scenario check still finds inconsistent scenarios", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 3);
    REQUIRE_NOTHROW(doc->commandStack().validateDocument());

    auto& start = scenar.startEvent();
    const auto someState = start.states().front();
    Scenario::EventModel* other{};
    for(auto& ev : scenar.events)
      if(ev.id() != start.id())
        other = &ev;
    REQUIRE(other);

    SECTION("a state listed by two events")
    {
      other->addState(someState);
      CHECK_THROWS_AS(
          Scenario::ScenarioValidityChecker::checkValidity(scenar), std::runtime_error);
      CHECK_THROWS_AS(doc->commandStack().validateDocument(), std::runtime_error);
      other->removeState(someState);
    }

    SECTION("an event listed by two time syncs")
    {
      auto& sync = scenar.timeSync(other->timeSync());
      Scenario::TimeSyncModel* otherSync{};
      for(auto& ts : scenar.timeSyncs)
        if(ts.id() != sync.id())
          otherSync = &ts;
      REQUIRE(otherSync);
      otherSync->addEvent(other->id());
      CHECK_THROWS_AS(
          Scenario::ScenarioValidityChecker::checkValidity(scenar), std::runtime_error);
      CHECK_THROWS_AS(doc->commandStack().validateDocument(), std::runtime_error);
      otherSync->removeEvent(other->id());
      other->changeTimeSync(sync.id());
    }

    REQUIRE_NOTHROW(doc->commandStack().validateDocument());
  });
}

TEST_CASE("The document check reaches a scenario in a scenario", "[scenario][validity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    addIntervalsFromStart(ctx, scenar, 1);
    auto& itv = *scenar.intervals.begin();

    Scenario::Command::AddOnlyProcessToInterval add{
        itv, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, QPointF{}};
    add.redo(ctx);
    auto& inner = *safe_cast<Scenario::ProcessModel*>(&itv.processes.at(add.processId()));
    addIntervalsFromStart(ctx, inner, 2);
    REQUIRE_NOTHROW(doc->commandStack().validateDocument());

    auto& start = inner.startEvent();
    const auto someState = start.states().front();
    Scenario::EventModel* other{};
    for(auto& ev : inner.events)
      if(ev.id() != start.id())
        other = &ev;
    REQUIRE(other);
    other->addState(someState);
    CHECK_THROWS_AS(doc->commandStack().validateDocument(), std::runtime_error);
    other->removeState(someState);
    REQUIRE_NOTHROW(doc->commandStack().validateDocument());
  });
}
#endif
