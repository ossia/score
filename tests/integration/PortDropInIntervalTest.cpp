// A cable let go of over an interval, away from any port: the process picked
// for it goes in that interval, cabled to the port as Tab on the port chains
// it, and its node lands at the drop without covering the nodes there.
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

namespace
{
const UuidKey<Process::ProcessModel> lfoKey{"0b1b1816-c33e-4796-a16d-5aab27fe600f"};

struct Fixture
{
  score::Document* doc{};
  Scenario::IntervalModel* root{};
  Process::ProcessModel* lfo{};

  explicit Fixture(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    root = &score::test::base_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    lfo = m.createProcessInNewSlot(*root, lfoKey, {}, QPointF{100., 100.});
    m.commit();
    REQUIRE(lfo);
  }

  //! What the picker adds: another LFO
  Process::ProcessModel* drop(const Process::Port& from, std::optional<QPointF> at)
  {
    const auto before = root->processes.size();
    auto proc = Scenario::addProcessCabledToPort(
        doc->context(), *root, from, at, [&](Scenario::Command::Macro& m) {
      return m.createProcessInNewSlot(*root, lfoKey, {}, QPointF{});
    });
    REQUIRE(root->processes.size() == before + 1);
    return proc;
  }

  QRectF rect(const Process::ProcessModel& p) const
  {
    return {p.position(), Scenario::nodeFootprint(p)};
  }

  //! The ports of `a` cabled to one of `b`'s
  bool cabled(const Process::Port& src, const Process::Port& snk) const
  {
    for(auto& c : src.cables())
      if(auto* cable = c.try_find(doc->context()))
        if(cable->source().try_find(doc->context()) == &src
           && cable->sink().try_find(doc->context()) == &snk)
          return true;
    return false;
  }
};

const Process::ControlInlet* firstControl(const Process::ProcessModel& p)
{
  for(auto* in : p.inlets())
    if(auto c = qobject_cast<const Process::ControlInlet*>(in);
       c && c->type() == Process::PortType::Message)
      return c;
  return nullptr;
}
}

TEST_CASE("A cable dropped from an outlet makes a process after it, at the drop", "[drop][port][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* out = f.lfo->outlets().front();
    const int index = f.doc->commandStack().currentIndex();
    const auto count = f.root->processes.size();

    // Over the node of the LFO: moved down past it, at the drop's x
    const QPointF at = f.lfo->position() + QPointF{20., 10.};
    auto proc = f.drop(*out, at);
    REQUIRE(proc);
    CHECK(proc->position().x() == at.x());
    CHECK_FALSE(f.rect(*proc).intersects(f.rect(*f.lfo)));

    // Cabled from the outlet to its first inlet of that type
    auto* in = Scenario::firstInletOfType(*proc, out->type());
    REQUIRE(in);
    CHECK(f.cabled(*out, *in));

    // One step to undo
    CHECK(f.doc->commandStack().currentIndex() == index + 1);
    f.doc->commandStack().undo();
    CHECK(f.root->processes.size() == count);
    CHECK(out->cables().empty());
  });
}

TEST_CASE("A cable dropped from an inlet makes a process before it, at the drop", "[drop][port][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* ctl = firstControl(*f.lfo);
    REQUIRE(ctl);

    // Far from any node: exactly where it was dropped, ending there
    const QPointF at{-500., 400.};
    auto proc = f.drop(*ctl, at);
    REQUIRE(proc);
    CHECK(proc->position().x() + Scenario::nodeFootprint(*proc).width() == at.x());
    CHECK(proc->position().y() == at.y() - 10.);

    auto* out = Scenario::firstOutletOfType(*proc, ctl->type());
    REQUIRE(out);
    CHECK(f.cabled(*out, *ctl));
  });
}

TEST_CASE("A cable dropped where no position is known goes beside its node", "[drop][port][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto proc = f.drop(*f.lfo->outlets().front(), std::nullopt);
    REQUIRE(proc);
    CHECK(proc->position().x() > f.lfo->position().x());
    CHECK_FALSE(f.rect(*proc).intersects(f.rect(*f.lfo)));
  });
}
