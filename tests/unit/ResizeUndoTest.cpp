// Undoing the resize of an interval gives back all that it had.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Commands/Scenario/Creations/CreationMetaCommand.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/SingleOngoingCommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <Automation/AutomationModel.hpp>
#include <Mapping/MappingModel.hpp>

#include <algorithm>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

using namespace Scenario::Command;

namespace
{
constexpr TimeVal sec(double s) noexcept
{
  return TimeVal::fromMsecs(1000. * s);
}

struct Fixture
{
  score::Document& doc;
  Scenario::IntervalModel& interval;
  Scenario::ScenarioDocumentModel& model
      = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(doc);

  template <typename Command>
  void submit(auto&&... args)
  {
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Command{std::forward<decltype(args)>(args)...});
  }

  template <typename Process>
  Process& add()
  {
    auto cmd = new AddOnlyProcessToInterval{
        interval, Metadata<ConcreteKey_k, Process>::get(), QString{}, QPointF{}};
    const auto id = cmd->processId();
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
    return static_cast<Process&>(interval.processes.at(id));
  }

  void connect(const Process::Port& source, const Process::Port& sink)
  {
    submit<Dataflow::CreateCable>(
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, source,
        sink);
  }

  score::Command* resized(TimeVal t) const
  {
    return doc.context().app.interfaces<Scenario::IntervalResizerList>().make(
        interval, t, ExpandMode::Scale, LockMode::Free);
  }

  void resize(TimeVal t)
  {
    auto cmd = resized(t);
    REQUIRE(cmd);
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  }

  void undo() { doc.commandStack().undo(); }
  void redo() { doc.commandStack().redo(); }

  struct Connection
  {
    int32_t id{};
    QString source, sink;
    bool operator==(const Connection&) const = default;
  };
  //! In the order of execution, once each of their ends is known to have them.
  std::vector<Connection> cables() const
  {
    std::vector<Connection> res;
    for(const auto& cable : model.cables)
    {
      const auto& ctx = doc.context();
      for(const Process::Port* port :
          {static_cast<Process::Port*>(cable.source().try_find(ctx)),
           static_cast<Process::Port*>(cable.sink().try_find(ctx))})
      {
        REQUIRE(port);
        int found = 0;
        for(const auto& c : port->cables())
          found += c.try_find(ctx) == &cable;
        CHECK(found == 1);
      }
      res.push_back(
          {cable.id().val(), cable.source().unsafePath().toString(),
           cable.sink().unsafePath().toString()});
    }
#if defined(OSSIA_NO_FAST_CONTAINERS)
    std::ranges::sort(res, {}, &Connection::id);
#endif
    return res;
  }
};

struct Bounds
{
  TimeVal length, min, max;
  bool rigid{}, minNull{}, maxInfinite{};

  explicit Bounds(const Scenario::IntervalDurations& d)
      : length{d.defaultDuration()}
      , min{d.minDuration()}
      , max{d.maxDuration()}
      , rigid{d.isRigid()}
      , minNull{d.isMinNull()}
      , maxInfinite{d.isMaxInfinite()}
  {
  }
  bool operator==(const Bounds&) const = default;
};

//! The base interval of a new document, and one in its scenario
void on_intervals(auto test)
{
  for(const bool base : {true, false})
    score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
      INFO((base ? "base interval" : "interval of a scenario"));
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      if(base)
      {
        test(ctx, Fixture{*doc, score::test::base_interval(*doc)});
        return;
      }
      Scenario::Command::Macro m{
          new Scenario::Command::CreationMetaCommand, doc->context()};
      auto& scenario = score::test::base_scenario(*doc);
      auto& box = m.createBox(scenario, TimeVal::zero(), sec(10), 0.5);
      m.commit();
      test(ctx, Fixture{*doc, box});
    });
}
}

TEST_CASE("Undoing a resize gives back the cables", "[unit][undo][cables]")
{
  on_intervals([](const auto& ctx, Fixture f) {
    f.resize(sec(10));
    auto& first = f.add<Automation::ProcessModel>();
    auto& second = f.add<Automation::ProcessModel>();
    auto& to = f.add<Mapping::ProcessModel>();

    Fixture around{f.doc, score::test::base_interval(f.doc)};
    auto& other = around.add<Automation::ProcessModel>();
    auto& otherTo = around.add<Mapping::ProcessModel>();

    f.connect(*second.outlet, *to.inlet);
    around.connect(*other.outlet, *otherTo.inlet);
    f.connect(*first.outlet, *to.inlet);
    around.connect(*second.outlet, *otherTo.inlet);
    const auto before = f.cables();
    REQUIRE(before.size() == 4);

    f.resize(sec(5));
    CHECK(f.cables() == before);
    f.undo();
    CHECK(f.cables() == before);
    f.redo();
    CHECK(f.cables() == before);
    score::test::replay_last_command(f.doc);
    CHECK(f.cables() == before);
    f.undo();
    CHECK(f.cables() == before);

    auto loaded = score::test::reload_via_json(ctx, f.doc);
    REQUIRE(loaded);
    CHECK(Fixture{*loaded, score::test::base_interval(*loaded)}.cables() == before);
  });
}

TEST_CASE("Undoing a resize gives back the bounds of the duration", "[unit][undo]")
{
  on_intervals([](const auto& ctx, Fixture f) {
    f.resize(sec(10));
    const auto& durations = f.interval.duration;
    f.submit<SetRigidity>(f.interval, false);
    f.submit<SetMinDuration>(f.interval, sec(2), false);
    f.submit<SetMaxDuration>(f.interval, sec(12), false);
    const Bounds before{durations};
    REQUIRE(before.min == sec(2));
    REQUIRE(before.max == sec(12));

    f.resize(sec(5));
    const Bounds shorter{durations};
    CHECK(shorter.min <= shorter.length);
    CHECK(shorter.max >= shorter.length);
    f.undo();
    CHECK(Bounds{durations} == before);
    f.redo();
    CHECK(Bounds{durations} == shorter);
    score::test::replay_last_command(f.doc);
    CHECK(Bounds{durations} == shorter);
    f.undo();
    CHECK(Bounds{durations} == before);

    f.submit<SetMaxDuration>(f.interval, sec(12), true);
    const Bounds infinite{durations};
    f.resize(sec(5));
    f.undo();
    CHECK(Bounds{durations} == infinite);
    f.submit<SetMinDuration>(f.interval, sec(2), true);
    const Bounds none{durations};
    f.resize(sec(5));
    f.undo();
    CHECK(Bounds{durations} == none);
  });
}

TEST_CASE("A resize that comes back under the mouse changes no bound", "[unit][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc, score::test::base_interval(*doc)};
    f.resize(sec(10));
    f.submit<SetRigidity>(f.interval, false);
    f.submit<SetMinDuration>(f.interval, sec(2), false);
    f.submit<SetMaxDuration>(f.interval, sec(12), false);
    const Bounds before{f.interval.duration};

    const auto& resizers = ctx.interfaces<Scenario::IntervalResizerList>();
    const auto resizer = resizers.find(f.interval);
    REQUIRE(resizer);
    const std::unique_ptr<score::Command> drag{f.resized(sec(9))};
    drag->redo(doc->context());
    for(const double t : {5., 1., 8., 10.})
    {
      resizer->update(*drag, f.interval, sec(t), ExpandMode::Scale, LockMode::Free);
      drag->redo(doc->context());
    }
    CHECK(Bounds{f.interval.duration} == before);
    drag->undo(doc->context());
    CHECK(Bounds{f.interval.duration} == before);
  });
}
