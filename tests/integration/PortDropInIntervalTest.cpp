// A cable let go of over an interval, away from any port: the process picked
// for it goes in that interval, cabled to the port as Tab on the port chains
// it, and its node lands at the drop without covering the nodes there.
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/Scene/SceneHolder.hpp>

#include <Process/ProcessMimeSerialization.hpp>

#include <Automation/AutomationModel.hpp>
#include <Dataflow/PortItem.hpp>
#include <Scenario/Application/Drops/DropProcessInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QMimeData>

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

  //! Another LFO, far from the nodes already there (the root scenario's own)
  Process::ProcessModel* lone(QPointF pos)
  {
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto proc = m.createProcessInNewSlot(*root, lfoKey, {}, pos);
    m.commit();
    REQUIRE(proc);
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

TEST_CASE("A cable dropped against a node goes to its closest free side", "[drop][port][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* out = f.lfo->outlets().front();
    const QRectF lfo = f.rect(*f.lone({1000., 1000.}));

    // Overlapping the top of the node: above it, where it was dropped
    // horizontally. An outlet's process has its top 10 above the drop.
    const QPointF overTop{lfo.left(), lfo.top() - 10.};
    const auto above = f.drop(*out, overTop + QPointF{0., 10.});
    REQUIRE(above);
    CHECK(above->position().x() == overTop.x());
    CHECK(
        above->position().y()
        == lfo.top() - Scenario::nodeVerticalMargin - Scenario::nodeFootprint(*above).height());

    // Overlapping its left side, level with it: to its left
    const auto size = Scenario::nodeFootprint(*above);
    const QPointF overLeft{lfo.left() - size.width() + 15., lfo.top()};
    const auto left = f.drop(*out, overLeft + QPointF{0., 10.});
    REQUIRE(left);
    CHECK(left->position().y() == overLeft.y());
    CHECK(left->position().x() == lfo.left() - Scenario::nodeHorizontalMargin - size.width());

    for(auto* p : {above, left})
      for(const Process::ProcessModel& other : f.root->processes)
        if(&other != p)
          CHECK_FALSE(f.rect(*p).intersects(f.rect(other)));
  });
}

TEST_CASE("A process dropped on a node goes beside it, as close as it can", "[drop][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const auto* target = f.lone({1000., 1000.});
    const QRectF lfo = f.rect(*target);

    // What the process library drags
    QMimeData mime;
    MimeReader<Process::ProcessData>{mime}.serialize(Process::ProcessData{lfoKey, {}, {}});
    const QPointF at{lfo.left(), lfo.top() - 10.};
    Scenario::DropProcessInInterval drop;
    std::vector<const Process::ProcessModel*> before;
    for(const Process::ProcessModel& p : f.root->processes)
      before.push_back(&p);
    REQUIRE(drop.drop(f.doc->context(), *f.root, at, mime));

    REQUIRE(f.root->processes.size() == before.size() + 1);
    const Process::ProcessModel* dropped{};
    for(const Process::ProcessModel& p : f.root->processes)
      if(!ossia::contains(before, &p))
        dropped = &p;
    REQUIRE(dropped);
    CHECK_FALSE(f.rect(*dropped).intersects(lfo));
    CHECK(dropped->position().x() == at.x());
    CHECK(
        dropped->position().y()
        == lfo.top() - Scenario::nodeVerticalMargin - Scenario::nodeFootprint(*dropped).height());

    // Far from any node: exactly at the drop
    REQUIRE(drop.drop(f.doc->context(), *f.root, QPointF{-800., -800.}, mime));
    bool found = false;
    for(const Process::ProcessModel& p : f.root->processes)
      found |= p.position() == QPointF{-800., -800.};
    CHECK(found);
  });
}

TEST_CASE("An automation of the pattern goes up to the last one", "[port][automation]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, f.doc->context()};
    for(const char* sequencer : {"49047204-5c1e-4b54-9f43-2b583f664b2e",
                                 "9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5"})
    {
      CAPTURE(sequencer);
      auto proc = m.createProcessInNewSlot(
          *f.root, UuidKey<Process::ProcessModel>::fromString(
              QString{sequencer}), {}, QPointF{});
      REQUIRE(proc);
      auto holder = dynamic_cast<Process::PatternHolder*>(proc);
      REQUIRE(holder);
      auto& pattern = const_cast<Process::ControlInlet&>(holder->patternInlet());
      pattern.setValue(4);
      REQUIRE(holder->patternCount() == 5);

      auto autom = qobject_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          *f.root, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
          QPointF{}));
      REQUIRE(autom);
      const auto submit = [&](score::Command* cmd) { m.submit(cmd); };
      REQUIRE(Dataflow::setupAutomationOf(pattern, *autom, submit));
      CHECK(autom->min() == 0.);
      CHECK(autom->max() == 4.);

      // Another integer of the same process keeps its whole range
      for(auto* in : proc->inlets())
        if(auto c = qobject_cast<Process::ControlInlet*>(in); c && c != &pattern)
          if(const auto max = c->domain().get().convert_max<float>();
             max > 1. && max < 1000. && c->domain().get().convert_min<float>() < max)
          {
            REQUIRE(Dataflow::setupAutomationOf(*c, *autom, submit));
            CHECK(autom->max() == max);
          }
    }
    m.commit();
  });
}
