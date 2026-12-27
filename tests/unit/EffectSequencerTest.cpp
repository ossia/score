// The effect sequencers as processes: their lanes edited through commands,
// saved, kept as presets, and played by the engine in a document.

#include <Process/Commands/SetControlValue.hpp>
#include <Process/StepGrid/StepFields.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#if defined(SCORE_TEST_HAS_JS)
#include <JS/Qml/EditContext.hpp>

#include <QJSEngine>
#endif
#include <Nodal/Process.hpp>

#include <score/tools/GainScale.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#if defined(SCORE_TEST_HAS_JS)
#include <NoteRack/Process.hpp>
#endif
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <algorithm>

#include <cmath>

#include <QDeadlineTimer>
#include <QFile>

#include <functional>

using namespace EffectSequencer;
using namespace score::test::effects;
using Key = UuidKey<Process::ProcessModel>;

namespace
{
const Key audio_filter = Key::fromString(QString{"13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"});
const Key value_filter = Key::fromString(QString{"ae84e8b6-74ff-4259-aeeb-305d95cdfcab"});
const Key midi_scale = Key::fromString(QString{"06b33b83-bb67-4f7a-9980-f5d66e4266c5"});

void check_same(const Model& a, const Model& b)
{
  CHECK(a.lanes() == b.lanes());
  CHECK(a.patterns() == b.patterns());
  CHECK(a.currentPattern() == b.currentPattern());
  CHECK(a.routing() == b.routing());
  CHECK(a.inputLevel->value() == b.inputLevel->value());
  REQUIRE(a.nodes.size() == b.nodes.size());
  for(auto& l : a.lanes())
  {
    REQUIRE(a.graph(l));
    REQUIRE(b.graph(l));
    CHECK(a.graph(l)->concreteKey() == b.graph(l)->concreteKey());
    const auto pa = lanePorts(*a.graph(l)), pb = lanePorts(*b.graph(l));
    for(std::size_t k = 0; k < signalCount; k++)
    {
      REQUIRE(bool(pa.in[k]) == bool(pb.in[k]));
      REQUIRE(bool(pa.out[k]) == bool(pb.out[k]));
      if(pa.in[k])
        CHECK(pa.in[k]->id() == pb.in[k]->id());
      if(pa.out[k])
        CHECK(pa.out[k]->id() == pb.out[k]->id());
    }
    CHECK(a.signalsOf(l) == b.signalsOf(l));
  }
  const auto same = [](const auto& pa, const auto& pb) {
    REQUIRE(pa.size() == pb.size());
    for(std::size_t i = 0; i < pa.size(); i++)
    {
      CHECK(pa[i]->id() == pb[i]->id());
      CHECK(pa[i]->type() == pb[i]->type());
    }
  };
  same(a.inlets(), b.inlets());
  same(a.outlets(), b.outlets());
}

struct audio_player : player<ossia::audio_inlet, ossia::audio_outlet>
{
  std::vector<double> heard;
  audio_player(score::Document& doc, Model& m)
      : player{doc, m}
  {
    source->f = [this](auto&, ossia::audio_outlet& out, const auto&) {
      out->set_channels(2);
      for(int c = 0; c < 2; c++)
        out->channel(c).assign(buffer, 1.);
    };
    sink->f = [this](ossia::audio_inlet& in, auto&, const auto&) {
      if(in->channels() == 0)
        heard.insert(heard.end(), buffer, 0.);
      else
        for(int i = 0; i < buffer; i++)
          heard.push_back(in->channel(0)[i]);
    };
  }
  double level(double seconds) const { return heard.at(at(seconds)); }
  //! First sample from there that is not as the one before.
  int64_t change(double seconds) const
  {
    for(std::size_t i = at(seconds) + 1; i < heard.size(); i++)
      if(heard[i] != heard[i - 1])
        return i;
    return -1;
  }
};

void expression(Process::ProcessModel& p, const char* name, const char* text)
{
  score::test::control_named(p, name).setValue(std::string(text));
}

int32_t add_gain(Model& m, const score::DocumentContext& ctx, const char* gain)
{
  const auto id = addLane(m, -1, audio_filter, {}, ctx);
  REQUIRE(id != 0);
  const std::string e
      = "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * " + std::string(gain)
        + "; }";
  expression(effect_in(m, *m.lane(id)), "Expression", e.c_str());
  return id;
}

}

TEST_CASE("Effect sequencer: lanes are edited through commands", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    CHECK(m.lanes().empty());
    REQUIRE(m.patterns().size() == 1);
    CHECK(m.inlets().size() == 10);
    CHECK(m.outlets().empty());

    const auto a = addLane(m, -1, laneGraphKey(), {}, dc);
    const auto b = addLane(m, -1, audio_filter, {}, dc);
    const auto c = addLane(m, 0, audio_filter, {}, dc);
    REQUIRE(m.lanes().size() == 3);
    CHECK(m.inlets().size() == 11);
    CHECK(m.outlets().size() == 1);
    CHECK(m.lanes()[0].id == c);
    CHECK(m.lanes()[1].id == a);
    CHECK(m.lanes()[2].id == b);
    CHECK(m.nodes.size() == 3);
    CHECK(m.laneName(*m.lane(a)) == "(empty)");
    CHECK(m.laneName(*m.lane(b)) == effect_in(m, *m.lane(b)).prettyShortName());
    // The effect is in the signal of its lane, all in one step.
    {
      auto& graph = safe_cast<Nodal::Model&>(*m.graph(*m.lane(b)));
      const auto& fx = effect_in(m, *m.lane(b));
      CHECK(graph.nodes.size() == 3);
      const auto ports = lanePorts(fx);
      REQUIRE(ports.in[audio]);
      REQUIRE(ports.in[audio]->cables().size() == 1);
      CHECK(ports.in[audio]->cables()[0].find(dc).source().find(dc).parent() == graph.portsNode(true));
      REQUIRE(ports.out[audio]->cables().size() == 1);
      CHECK(ports.out[audio]->cables()[0].find(dc).sink().find(dc).parent() == graph.portsNode(false));
    }
    stack.undo();
    CHECK(m.lanes().size() == 2);
    CHECK(m.nodes.size() == 2);
    stack.redo();
    REQUIRE(m.lanes().size() == 3);
    REQUIRE(m.graph(m.lanes()[0]));

    setPattern(m, dc, pattern(m, {"1---", "-12-", "---1"}));
    const auto drawn = m.patterns();

    // The steps stay with their lane, whatever its place.
    moveLane(m, c, 2, dc);
    CHECK(m.lanes()[2].id == c);
    CHECK(m.patterns() == drawn);
    stack.undo();
    CHECK(m.lanes()[0].id == c);

    removeLane(m, a, dc);
    CHECK(m.lanes().size() == 2);
    CHECK(m.nodes.size() == 2);
    CHECK(!m.pattern().find(a));
    CHECK(m.pattern().find(b));
    stack.undo();
    REQUIRE(m.lanes().size() == 3);
    CHECK(m.patterns() == drawn);
    CHECK(m.graph(m.lanes()[1]));

    {
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetRouting{m, Routing::Parallel});
      disp.submit(new Process::SetControlValue{*m.inputLevel, 0.25f});
      disp.submit(new SetCurrentPattern{m, 3});
    }
    CHECK(m.routing() == Routing::Parallel);
    CHECK(m.patterns().size() == 4);
    stack.undo();
    CHECK(m.currentPattern() == 0);
    CHECK(m.patterns().size() == 1);
    stack.undo();
    stack.undo();
    CHECK(m.routing() == Routing::Series);
    CHECK(m.inputLevel->value() == ossia::value{1.f});
    while(stack.canUndo())
      stack.undo();
    while(stack.canRedo())
      stack.redo();
  });
}

namespace
{
const char* half = "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * 0.5; }";

//! The cables inside the graph of a lane, by the names of what they link.
std::vector<std::pair<const QObject*, const QObject*>>
cables(score::Document& doc, const Process::ProcessModel& graph)
{
  std::vector<std::pair<const QObject*, const QObject*>> res;
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  for(auto& c : model.cables)
  {
    const QObject* from = c.source().find(doc.context()).parent();
    const QObject* to = c.sink().find(doc.context()).parent();
    if(from->parent() == &graph)
      res.emplace_back(from, to);
  }
  std::sort(res.begin(), res.end());
  return res;
}

std::vector<const Process::ProcessModel*> effects_of(const Nodal::Model& graph)
{
  std::vector<const Process::ProcessModel*> res;
  for(auto& p : graph.nodes)
    if(&p != graph.portsNode(true) && &p != graph.portsNode(false))
      res.push_back(&p);
  return res;
}

void remove_processes(
    score::Document& doc, const std::vector<const Process::ProcessModel*>& p)
{
  Scenario::removeIntervalProcesses(p, Scenario::RemovalLinks::Reconnect, doc.context());
}
}

TEST_CASE("Effect sequencer: a drag keeps the pattern that is chosen meanwhile", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    CommandDispatcher<>{dc.commandStack}.submit(
        new EditPatterns{m, {Pattern{}, Pattern{}}, 0});
    const auto before = m.patterns();
    const auto index = stack.currentIndex();

    bool reacted{};
    QObject::connect(&m, &Model::patternsChanged, &m, [&] {
      if(!std::exchange(reacted, true))
        CommandDispatcher<>{dc.commandStack}.submit(new SetCurrentPattern{m, 1});
    });
    for(int length : {5, 6})
    {
      auto patterns = m.patterns();
      patterns[0].length = length;
      dc.dispatcher.submit<EditPatterns>(m, std::move(patterns));
    }
    dc.dispatcher.commit();
    CHECK(m.currentPattern() == 1);
    const auto after = m.patterns();
    CHECK(after[0].length == 6);
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(m.patterns() == before);
    CHECK(m.currentPattern() == 0);
    stack.redo();
    CHECK(m.patterns() == after);
    CHECK(m.currentPattern() == 1);
  });
}

TEST_CASE("Effect sequencer: an effect goes into the signal of its lane", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    const auto in = nodal.portsNode(true);
    REQUIRE(in);
    CHECK(!lanePorts(nodal).in[audio]);
    using links = std::vector<std::pair<const QObject*, const QObject*>>;
    const auto sorted = [](links l) {
      std::sort(l.begin(), l.end());
      return l;
    };
    // The steps say how much of the lane is heard, all along
    const auto cables = [](auto& doc, auto& nodal) {
      auto res = ::cables(doc, nodal);
      const auto it = ossia::find(
          res, std::pair<const QObject*, const QObject*>{
                   nodal.portsNode(true), nodal.portsNode(false)});
      REQUIRE(it != res.end());
      res.erase(it);
      return res;
    };
    CHECK(cables(*doc, nodal).empty());

    auto a = insertEffect(nodal, audio_filter, {}, dc);
    REQUIRE(a);
    auto out = nodal.portsNode(false);
    REQUIRE(out);
    const auto ports = lanePorts(nodal);
    CHECK(ports.in[audio] != nodal.inlet.get());
    CHECK(ports.out[audio] != nodal.outlet.get());
    CHECK(cables(*doc, nodal) == sorted({{in, a}, {a, out}}));
    CHECK(out->position().x() > a->position().x());
    stack.undo();
    CHECK(cables(*doc, nodal).empty());
    CHECK(nodal.nodes.size() == 2);
    CHECK(m.outlets().empty());
    stack.redo();
    out = nodal.portsNode(false);
    REQUIRE(out);
    a = insertEffect(nodal, audio_filter, {}, dc);
    REQUIRE(nodal.nodes.size() == 4);
    const Process::ProcessModel* b{};
    for(auto& p : nodal.nodes)
      if(&p != in && &p != out && &p != a)
        b = &p;
    REQUIRE(b);
    CHECK(cables(*doc, nodal) == sorted({{in, b}, {b, a}, {a, out}}));
    const auto idA = a->id(), idB = b->id();

    // One of them, then all: the chain is closed, in one step each time
    remove_processes(*doc, {b});
    CHECK(cables(*doc, nodal) == sorted({{in, a}, {a, out}}));
    stack.undo();
    CHECK(nodal.nodes.size() == 4);
    CHECK(cables(*doc, nodal).size() == 3);
    remove_processes(*doc, effects_of(nodal));
    CHECK(cables(*doc, nodal) == links{{in, out}});
    stack.undo();
    CHECK(cables(*doc, nodal).size() == 3);
    a = &nodal.nodes.at(idA);
    b = &nodal.nodes.at(idB);

    // A Nodal hears nothing until it is given ports: it is beside, its mix is
    // added to what goes through the others
    auto inner = insertEffect(nodal, laneGraphKey(), {}, dc);
    REQUIRE(inner);
    CHECK(
        cables(*doc, nodal) == sorted({{in, b}, {b, a}, {a, out}, {inner, out}}));
    remove_processes(*doc, {inner});
    CHECK(cables(*doc, nodal).size() == 3);
#if defined(SCORE_TEST_HAS_JS)
    // By a script as well
    JS::EditJsContext js;
    js.remove(const_cast<Process::ProcessModel*>(effects_of(nodal).front()));
    CHECK(cables(*doc, nodal).size() == 2);
    stack.undo();
    CHECK(cables(*doc, nodal).size() == 3);
#endif
    while(stack.canUndo())
      stack.undo();
    while(stack.canRedo())
      stack.redo();
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Effect sequencer: scripts edit the lanes", "[effects][js][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    QJSEngine engine;
    engine.globalObject().setProperty("Editor", engine.newQObject(new JS::EditJsContext));
    QJSEngine::setObjectOwnership(&m, QJSEngine::CppOwnership);
    engine.globalObject().setProperty("seq", engine.newQObject(&m));
    const auto run = [&](const char* code) {
      const auto r = engine.evaluate(QString::fromUtf8(code));
      INFO(code << ": " << r.toString().toStdString());
      CHECK_FALSE(r.isError());
      return r;
    };
    const auto json = [&](const char* code) {
      return run((std::string{"JSON.stringify("} + code + ")").c_str())
          .toString()
          .toStdString();
    };
    const auto names = [&] { return json("Editor.lanes(seq).map(l => l.name)"); };
    const auto before = stack.currentIndex();

    CHECK(run("Editor.addLane(seq, {process: '13e1f4b0-1c2c-40e6-93ad-dfc91aac5335'})").toInt() == 0);
    CHECK(stack.currentIndex() == before + 1);
    const auto name = m.laneName(m.lanes()[0]);
    CHECK(effect_in(m, m.lanes()[0]).inlets().front()->cables().size() == 1);
    CHECK(json("Editor.lanes(seq)[0].hears") == "[\"Audio\"]");
    CHECK(json("Editor.lanes(seq)[0].bypassed") == "false");
    CHECK(json("Editor.lanes(seq)[0].gives") == "[\"Audio\"]");
    CHECK(run("Editor.addLane(seq)").toInt() == 1);
    CHECK(run("Editor.addLane(seq, {}, 0)").toInt() == 0);
    REQUIRE(m.lanes().size() == 3);

    run("Editor.setLane(seq, 0, {name: 'first'})");
    run("Editor.setLane(seq, 2, {name: 'last'})");
    CHECK(m.lanes()[0].name == "first");
    run("Editor.moveLane(seq, 'last', 0)");
    CHECK(
        names() == "[\"last\",\"first\",\"" + name.toStdString() + "\"]");

    // As it is given; what cannot go on with anything starts.
    run("Editor.setLaneSteps(seq, 'first', [2, 2, 0, true])");
    CHECK(json("Editor.laneSteps(seq, 'first').slice(0, 5)") == "[1,2,0,1,0]");
    CHECK(m.pattern().length == 16);
    CHECK(json("Editor.laneSteps(seq, 'last').length") == "16");
    run("Editor.setLaneSteps(seq, 'last', Array(20).fill(1), 0)");
    CHECK(m.pattern().length == 20);
    stack.undo();
    CHECK(m.pattern().length == 16);

    // A lane with a length of its own
    auto patterns = m.patterns();
    patterns[0].lane(m.lanes()[0].id).length = 4;
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new EditPatterns{m, std::move(patterns)});
    CHECK(json("Editor.laneSteps(seq, 'last').length") == "4");
    run("Editor.setLaneSteps(seq, 'last', [0, 1, 0, 0, 1, 2])");
    CHECK(json("Editor.laneSteps(seq, 'last')") == "[0,1,0,0,1,2]");
    CHECK(m.pattern().length == 16);
    run("Editor.setLaneSteps(seq, 'last', [1])");
    CHECK(json("Editor.laneSteps(seq, 'last')") == "[1,0,0,0,0,0]");

    engine.globalObject().setProperty("graph", run("Editor.laneContent(seq, 'first')"));
    CHECK(engine.globalObject().property("graph").toQObject() == m.graph(m.lanes()[1]));

    // All of it in the step of the macro
    const auto at = stack.currentIndex();
    run("Editor.startMacro(); Editor.addLane(seq); Editor.removeLane(seq, 'first');"
        "Editor.endMacro();");
    CHECK(stack.currentIndex() == at + 1);
    CHECK(m.lanes().size() == 3);
    stack.undo();
    CHECK(m.lanes()[1].name == "first");
    CHECK(json("Editor.laneSteps(seq, 'first').slice(0, 5)") == "[1,2,0,1,0]");

    // Nothing is made
    for(auto wrong :
        {"Editor.addLane(seq, {process: 'no such process'})", "Editor.removeLane(seq, 'nobody')",
         "Editor.setLaneSteps(seq, 7, [1])", "Editor.laneSteps(seq, 0, 9)",
         "Editor.setLaneSteps(seq, 0, Array(500).fill(1))", "Editor.lanes(graph)"})
    {
      INFO(wrong);
      CHECK(engine.evaluate(wrong).isError());
    }
    CHECK(stack.currentIndex() == at);
    while(stack.currentIndex() > before)
      stack.undo();
    CHECK(m.lanes().empty());
    CHECK(m.nodes.empty());
  });
}

TEST_CASE("Editor.createProcess makes a lane or a pad", "[effects][noterack][js][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    QJSEngine engine;
    engine.globalObject().setProperty(
        "Editor", engine.newQObject(new JS::EditJsContext));
    QJSEngine::setObjectOwnership(&m, QJSEngine::CppOwnership);
    engine.globalObject().setProperty("seq", engine.newQObject(&m));
    const auto run = [&](const char* code) {
      const auto r = engine.evaluate(QString::fromUtf8(code));
      INFO(code << ": " << r.toString().toStdString());
      CHECK_FALSE(r.isError());
      return r.toQObject();
    };

    const auto before = stack.currentIndex();
    const auto effect
        = run("Editor.createProcess(seq, '13e1f4b0-1c2c-40e6-93ad-dfc91aac5335', '')");
    REQUIRE(effect);
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(m.lanes().size() == 1);
    CHECK(m.nodes.size() == 1);
    CHECK(effect == &effect_in(m, m.lanes()[0]));
    CHECK(effect_in(m, m.lanes()[0]).inlets().front()->cables().size() == 1);

    const auto graph = run("Editor.createProcess(seq, 'Nodal', '')");
    REQUIRE(m.lanes().size() == 2);
    REQUIRE(graph);
    CHECK(graph == m.graph(m.lanes()[1]));

    const auto rack = qobject_cast<NoteRack::Model*>(
        run("var rack = Editor.createProcess(Editor.rootInterval(), 'Note rack', ''); "
            "rack"));
    REQUIRE(rack);
    const auto at = stack.currentIndex();
    for(int i = 1; i < 3; i++)
    {
      const auto source = run(
          "Editor.createProcess(rack, '13e1f4b0-1c2c-40e6-93ad-dfc91aac5335', '')");
      REQUIRE(source);
      CHECK(stack.currentIndex() == at + i);
      REQUIRE(int(rack->pads().size()) == i);
      CHECK(int(rack->nodes.size()) == i);
      CHECK(source->parent() == rack->graph(rack->pads().back()));
    }
    CHECK(rack->pads()[0].note != rack->pads()[1].note);

    while(stack.currentIndex() > before)
      stack.undo();
    CHECK(m.lanes().empty());
    CHECK(m.nodes.empty());
  });
}

#endif
TEST_CASE("Effect sequencer: a new lane passes the signal", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    SECTION("Audio, then with an effect added and removed while it plays")
    {
      auto& m = make(*doc);
      addLane(m, -1, laneGraphKey(), {}, dc);
      add_gain(m, dc, "0");
      auto& nodal = *m.graph(m.lanes()[0]);
      setPattern(m, dc, pattern(m, {"-1-1"}));
      audio_player p{*doc, m};
      p.run(4 * step);
      for(double t : {0.5, 1.5, 2.5, 3.5})
        CHECK(p.level(t * step) == 1.);

      auto fx = insertEffect(nodal, audio_filter, {}, dc);
      REQUIRE(fx);
      expression(*fx, "Expression", half);
      p.sync();
      p.run(4 * step);
      CHECK(p.level(4.5 * step) == 1.);
      CHECK(p.level(5.5 * step) == 0.5);
      CHECK(p.level(6.5 * step) == 1.);

      remove_processes(*doc, {fx});
      p.sync();
      p.run(4 * step);
      CHECK(p.level(9.5 * step) == 1.);

      // One made while it plays
      addLane(m, -1, laneGraphKey(), {}, dc);
      setPattern(m, dc, pattern(m, {"----", "----", "1111"}));
      p.sync();
      p.run(4 * step);
      CHECK(p.level(13.5 * step) == 1.);
    }
    SECTION("Values and MIDI, at their date")
    {
      const auto check = [&]<typename In, typename Out>(
                             Model& m, const Key& used, auto send, auto dates) {
        addLane(m, -1, laneGraphKey(), {}, dc);
        addLane(m, -1, used, {}, dc);
        setPattern(m, dc, pattern(m, {"1111"}));
        player<In, Out> p{*doc, m};
        std::vector<int64_t> heard;
        bool now = false;
        p.source->f = [&](auto&, Out& out, const auto&) {
          if(std::exchange(now, false))
            send(out);
        };
        p.sink->f = [&](In& in, auto&, const auto&) { dates(in, heard); };
        p.run(0.5 * step);
        heard.clear();
        now = true;
        p.run(0.2 * step);
        REQUIRE(heard.size() == 1);
        CHECK(heard[0] == 37);
      };
      check.template operator()<ossia::midi_inlet, ossia::midi_outlet>(
          make(*doc), midi_scale,
          [](ossia::midi_outlet& out) {
        out->messages.push_back(
            libremidi::ump_from_midi1(libremidi::channel_events::note_on(1, 60, 100)));
        out->messages.back().timestamp = 37;
      },
          [](ossia::midi_inlet& in, auto& heard) {
        for(auto& m : in->messages)
          heard.push_back(m.timestamp);
      });
      check.template operator()<ossia::value_inlet, ossia::value_outlet>(
          make(*doc), value_filter,
          [](ossia::value_outlet& out) { out->write_value(3.f, 37); },
          [](ossia::value_inlet& in, auto& heard) {
        for(auto& v : in->get_data())
          heard.push_back(v.timestamp);
      });
    }
  });
}

namespace
{
Process::Cable* cable_out_of(score::Document& doc, const Process::Outlet& o)
{
  REQUIRE(o.cables().size() <= 1);
  return o.cables().empty() ? nullptr : &o.cables().front().find(doc.context());
}

void uncable(score::Document& doc, const Process::Outlet& o)
{
  auto c = cable_out_of(doc, o);
  REQUIRE(c);
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Dataflow::RemoveCable{model, *c});
}

void cable(score::Document& doc, const Process::Outlet& from, const Process::Inlet& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
}

void propagate(score::Document& doc, const Process::Outlet& o, bool on)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Process::SetPropagate{o, on});
}

//! The levels that were heard since then, without those that repeat.
std::vector<double> levels(const std::vector<double>& heard, std::size_t from)
{
  std::vector<double> res{heard.begin() + from, heard.end()};
  res.erase(std::unique(res.begin(), res.end()), res.end());
  return res;
}
}

TEST_CASE("Effect sequencer: what propagates in a lane plays there", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "0.5");
    // For the sequencer to have its output whatever the first one does
    add_gain(m, dc, "0");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    setPattern(m, dc, pattern(m, {"2222", "2222"}));
    auto& fx = effect_in(m, m.lanes()[0]);
    auto& out = *fx.outlets().front();
    REQUIRE(out.type() == Process::PortType::Audio);
    REQUIRE(cable_out_of(*doc, out));
    auto& to = cable_out_of(*doc, out)->sink().find(dc);
    const bool propagated = GENERATE(true, false);
    propagate(*doc, out, propagated);

    audio_player p{*doc, m};
    p.run(step);
    const auto start = p.heard.size() / 2;
    REQUIRE(levels(p.heard, start) == std::vector{0.5});

    SECTION("the cable is removed and made again")
    {
      uncable(*doc, out);
      CHECK(Process::isPropagated(out) == propagated);
      p.sync();
      p.run(step);
      cable(*doc, out, to);
      CHECK_FALSE(Process::isPropagated(out));
      p.sync();
      p.run(step);
      doc->commandStack().undo();
      p.sync();
      p.run(step);
      doc->commandStack().undo();
      p.sync();
      p.run(step);
      if(propagated)
        CHECK(levels(p.heard, start) == std::vector{0.5});
      else
        CHECK(p.heard[start + p.at(0.9 * step)] == 0.);
      CHECK(p.heard.back() == 0.5);
    }
    SECTION("the cable is turned off and on")
    {
      auto& c = *cable_out_of(*doc, out);
      for(int i = 0; i < 2; i++)
      {
        c.setEnabled(false);
        CHECK(Process::isPropagated(out) == propagated);
        p.sync();
        const auto off = p.heard.size();
        p.run(step);
        CHECK(levels(p.heard, off) == std::vector{propagated ? 0.5 : 0.});
        c.setEnabled(true);
        CHECK_FALSE(Process::isPropagated(out));
        p.sync();
        const auto on = p.heard.size();
        p.run(step);
        CHECK(levels(p.heard, on) == std::vector{0.5});
      }
      if(propagated)
        CHECK(levels(p.heard, start) == std::vector{0.5});

      // Made again, off
      c.setEnabled(false);
      uncable(*doc, out);
      cable(*doc, out, to);
      cable_out_of(*doc, out)->setEnabled(false);
      p.sync();
      p.run(step);
      // A cable to the outputs takes the place of the propagation for good
      CHECK_FALSE(out.propagate());
      CHECK(p.heard.back() == 0.);
      propagate(*doc, out, true);
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == 0.5);
      doc->commandStack().undo();
      cable_out_of(*doc, out)->setEnabled(true);
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == 0.5);
    }
    SECTION("a command of the engine at a time")
    {
      const auto each = [&] {
        QApplication::processEvents();
        auto& queue = dc.plugin<Execution::DocumentPlugin>().context().executionQueue;
        Execution::ExecutionCommand command;
        for(bool more = true; more;)
        {
          ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
          more = queue.try_dequeue(command);
          if(more)
            command();
          ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
          p.run(double(p.buffer) / p.st.sampleRate);
        }
      };
      uncable(*doc, out);
      each();
      cable(*doc, out, to);
      each();
      doc->commandStack().undo();
      each();
      doc->commandStack().undo();
      each();
      CHECK(std::ranges::max(levels(p.heard, start)) == 0.5);
    }
    SECTION("propagated or not while it plays")
    {
      uncable(*doc, out);
      propagate(*doc, out, true);
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == 0.5);
      const auto from = p.heard.size();
      propagate(*doc, out, false);
      p.sync();
      p.run(step);
      CHECK(levels(p.heard, from) == std::vector{0.});
      propagate(*doc, out, true);
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == 0.5);
      // As what the "Outputs" of the lane get
      auto lanes = m.lanes();
      const auto volume = [&](double gain) {
        lanes[0].volume = gain;
        CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
        p.sync();
        p.run(step);
        return p.heard.back();
      };
      CHECK(
          volume(score::gainFromText("-12 dB").value())
          == Catch::Approx(0.5 * std::pow(10., -12. / 20.)));
      CHECK(volume(4.) == Catch::Approx(0.5));
      CHECK(volume(0.5) == Catch::Approx(0.25));
      setPattern(m, dc, pattern(m, {"----", "2222"}));
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == 0.);
    }
  });
}

TEST_CASE("Effect sequencer: a cable of a lane is turned off, for each type", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "0.5");
    add_gain(m, dc, "0");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    setPattern(m, dc, pattern(m, {"2222", "2222"}));
    auto& out = *effect_in(m, m.lanes()[0]).outlets().front();
    const bool propagated = GENERATE(true, false);
    propagate(*doc, out, propagated);
    using enum Process::CableType;
    const auto type
        = GENERATE(ImmediateGlutton, ImmediateStrict, DelayedGlutton, DelayedStrict);
    const bool on_first = GENERATE(true, false);
    CAPTURE(propagated, type, on_first);
    auto& c = *cable_out_of(*doc, out);
    c.setType(type);
    c.setEnabled(on_first);

    // An immediate strict cable that is off stops the effect
    const double off = propagated && type != ImmediateStrict ? 0.5 : 0.;
    audio_player p{*doc, m};
    p.run(step);
    CHECK(p.heard.back() == (on_first ? 0.5 : off));
    for(int i = 0; i < 4; i++)
    {
      c.setEnabled(!c.enabled());
      p.sync();
      p.run(step);
      CHECK(p.heard.back() == (c.enabled() ? 0.5 : off));
    }
  });
}

namespace
{
//! What an outlet gives, from now on.
struct tap
{
  using node_t = lambda_node<ossia::audio_inlet, ossia::audio_outlet>;
  std::shared_ptr<node_t> node = std::make_shared<node_t>();
  std::vector<double> heard;
  tap(player_base& p, const ossia::node_ptr& from, ossia::outlet* out)
  {
    node->f = [this, &p](ossia::audio_inlet& in, auto&, const auto&) {
      for(int i = 0; i < p.buffer; i++)
        heard.push_back(
            in->channels() > 0 && in->channel(0).size() > std::size_t(i)
                ? in->channel(0)[i]
                : 0.);
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    node->prepare(p.st);
    p.g->add_node(node);
    p.g->connect(p.g->allocate_edge(
        ossia::immediate_glutton_connection{}, out, node->root_inputs()[0], from, node));
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    p.before = [this, &p, next = std::move(p.before)] {
      ossia::token_request tk;
      tk.prev_date = ossia::time_value{p.frames};
      tk.date = ossia::time_value{p.frames + p.buffer};
      node->request(tk);
      if(next)
        next();
    };
  }
  tap(player_base& p, const Process::Outlet& o)
      : tap{p, p.plug.context().setup.outlets.at(const_cast<Process::Outlet*>(&o)).first,
            p.plug.context().setup.outlets.at(const_cast<Process::Outlet*>(&o)).second}
  {
  }
};

const char* through = "for (var i := 0; i < x[]; i += 1) { out[i] := x[i]; }";

//! An effect in a lane gets the input and what comes out of the sequencer, and
//! is sent to a process next to it.
struct feedback
{
  score::Document& doc;
  Model& m{make(doc)};
  Process::ProcessModel* next{};
  Process::Outlet* out{};
  Process::Inlet* in{};
  //! \p other: the lane has an output whatever the effect does
  explicit feedback(
      score::Document& d, Process::CableType type, bool propagated, bool other)
      : doc{d}
  {
    auto& dc = doc.context();
    add_gain(m, dc, "0.5");
    if(other)
    {
      auto add = new Scenario::Command::AddChildProcess{
          *m.graph(m.lanes()[0]),
          Key::fromString(QString{"846a5de5-47f9-46c5-a898-013cb20951d0"}),
          QStringLiteral("import Score\nScript { AudioOutlet { } }"), QPointF{}};
      const auto id = add->processId();
      CommandDispatcher<>{dc.commandStack}.submit(add);
      auto& silence
          = *m.graph(m.lanes()[0])->asHost()->childProcesses().at(id).outlets().front();
      if(!silence.propagate())
        propagate(doc, silence, true);
    }
    add_gain(m, dc, "0.25");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    setPattern(m, dc, pattern(m, {"2222", "2222"}));
    next = score::test::add_process(
        doc, QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"), {});
    REQUIRE(next);
    expression(*next, "Expression", through);
    auto& fx = effect_in(m, m.lanes()[0]);
    out = fx.outlets().front();
    in = fx.inlets().front();
    uncable(doc, *out);
    cable(doc, *out, *next->inlets().front());
    propagate(doc, *out, propagated);
    auto back = m.outlet(Process::PortType::Audio);
    REQUIRE(back);
    cable(doc, *back, *in);
    cable_out_of(doc, *back)->setType(type);
  }
};

//! The input goes up by one in each buffer.
struct ramp_player : audio_player
{
  double n{};
  using audio_player::audio_player;
  ramp_player(score::Document& doc, Model& m)
      : audio_player{doc, m}
  {
    source->f = [this](auto&, ossia::audio_outlet& out, const auto&) {
      n += 1.;
      out->set_channels(2);
      for(int c = 0; c < 2; c++)
        out->channel(c).assign(buffer, n);
    };
  }
  void buffers(int k) { run((k - 0.5) * buffer / st.sampleRate); }
};
}

TEST_CASE("Effect sequencer: what it plays goes back in one of its lanes", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using enum Process::CableType;
    const auto type = GENERATE(ImmediateGlutton, DelayedGlutton);
#if defined(SCORE_TEST_HAS_JS)
    const bool other = GENERATE(false, true);
#else
    constexpr bool other = false;
#endif
    CAPTURE(type, other);
    std::vector<double> heard[2];
    for(bool propagated : {false, true})
    {
      CAPTURE(propagated);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      feedback f{*doc, type, propagated, other};
      ramp_player p{*doc, f.m};
      tap t{p, *f.next->outlets().front()};
      p.buffers(32);
      REQUIRE(p.n >= 32);
      const double n = p.n;
      // The effect, with the sequencer in this buffer or in the one before
      const double late = n - (t.heard.empty() ? 0. : t.heard.back() / 0.5 - n) / 0.25;
      CHECK(t.heard.size() == std::size_t(p.frames));
      CHECK(late == Catch::Approx(type == DelayedGlutton ? 1. : 0.).margin(1e-6));
      heard[propagated] = t.heard;

      if(type == DelayedGlutton && propagated)
      {
        // seq = in / 4 + fx, and fx = (in + seq before) / 2
        auto& c = *cable_out_of(*doc, *f.out);
        const auto fx = [&](int k) {
          double seq{}, res{};
          for(double x = p.n - 64; x <= p.n; x += 1.)
          {
            res = (x + seq) * 0.5;
            seq = 0.25 * x + res;
          }
          return k ? seq : res;
        };
        for(int i = 0; i < 2; i++)
        {
          c.setEnabled(false);
          p.sync();
          p.buffers(64);
          CHECK(p.heard.back() == Catch::Approx(fx(1)));
          CHECK(t.heard.back() == 0.);
          c.setEnabled(true);
          p.sync();
          p.buffers(16);
          CHECK(p.heard.back() == Catch::Approx(0.25 * p.n));
          CHECK(t.heard.back() == Catch::Approx(0.5 * (p.n + 0.25 * (p.n - 1.))));
        }
      }
      else if(propagated)
      {
        // A real cycle: nothing plays while it is there
        auto& c = *cable_out_of(*doc, *f.out);
        c.setEnabled(false);
        p.sync();
        const auto before = p.heard.size();
        p.buffers(4);
        CHECK(p.heard.size() == before);
        c.setEnabled(true);
        p.sync();
        p.buffers(4);
        CHECK(p.heard.size() > before);
        CHECK(p.heard.back() == Catch::Approx(0.25 * p.n));
      }
    }
    CHECK(heard[0] == heard[1]);
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Effect sequencer: a cable turned off gives a lane its only audio", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    // With another lane that has an output, or not
    const bool other = GENERATE(true, false);
    CAPTURE(other);
    const auto constant = QStringLiteral(R"_(import Score
Script {
  AudioOutlet { id: out }
  tick: function(token, state) {
    var b = new Array(state.timings(token).length).fill(0.25);
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_");
    auto add = new Scenario::Command::AddChildProcess{
        *m.graph(m.lanes()[0]),
        Key::fromString(QString{"846a5de5-47f9-46c5-a898-013cb20951d0"}), constant,
        QPointF{}};
    const auto id = add->processId();
    CommandDispatcher<>{dc.commandStack}.submit(add);
    auto& out = *m.graph(m.lanes()[0])->asHost()->childProcesses().at(id).outlets().front();
    if(other)
      add_gain(m, dc, "0");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    if(other)
      setPattern(m, dc, pattern(m, {"2222", "2222"}));
    else
      setPattern(m, dc, pattern(m, {"2222"}));

    auto next = score::test::add_process(
        *doc, QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"), {});
    REQUIRE(next);
    expression(*next, "Expression", through);
    if(next->outlets().front()->propagate())
      propagate(*doc, *next->outlets().front(), false);
    REQUIRE(m.hasOutlet(Process::PortType::Audio));
    if(!m.outlet(Process::PortType::Audio)->propagate())
      propagate(*doc, *m.outlet(Process::PortType::Audio), true);
    cable(*doc, out, *next->inlets().front());
    if(!out.propagate())
      propagate(*doc, out, true);
    auto& c = *cable_out_of(*doc, out);
    c.setEnabled(false);
    REQUIRE(m.hasOutlet(Process::PortType::Audio));

    audio_player p{*doc, m};
    const auto root = std::dynamic_pointer_cast<ossia::nodes::forward_node>(
        p.plug.baseScenario()->baseInterval().OSSIAInterval()->node);
    REQUIRE(root);
    tap all{p, root, &root->audio_out};
    tap sent{p, *next->outlets().front()};
    p.run(step);
    // The only lane does not read the input, which then goes through too
    const double level = other ? 0.25 : 1.25;
    REQUIRE(all.heard.back() == level);
    REQUIRE(sent.heard.back() == 0.);
    const auto lengths = [](const std::vector<double>& v, std::size_t from) {
      std::vector<std::pair<double, int>> res;
      for(std::size_t i = from; i < v.size(); i++)
        if(!res.empty() && res.back().first == v[i])
          res.back().second++;
        else
          res.emplace_back(v[i], 1);
      return res;
    };
    for(int i = 0; i < 6; i++)
    {
      const bool on = !c.enabled();
      CAPTURE(i, on);
      const auto from = all.heard.size() - p.buffer;
      c.setEnabled(on);
      CHECK(Process::isPropagated(out) != on);
      CHECK(m.hasOutlet(Process::PortType::Audio) == (other || !on));
      p.sync();
      p.run(step);
      CHECK(all.heard.back() == (on ? 0. : level));
      CHECK(sent.heard.back() == (on ? 0.25 : 0.));
      for(auto t : {&all, &sent})
      {
        const auto parts = lengths(t->heard, from);
        CAPTURE(t == &all, parts);
        int other = 0;
        for(std::size_t k = 1; k + 1 < parts.size(); k++)
          other += parts[k].second;
        CHECK(other <= p.buffer);
        CHECK(parts.back().second >= int(t->heard.size() - from) - 2 * p.buffer);
      }
    }
  });
}

TEST_CASE("Effect sequencer: a lane gets its output from what propagates", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    CHECK(m.outlets().empty());

    const auto child = [&](const Process::ProcessModel& host, const Key& key,
                           const QString& data = {}) -> Process::ProcessModel& {
      auto add = new Scenario::Command::AddChildProcess{host, key, data, QPointF{}};
      const auto id = add->processId();
      CommandDispatcher<>{dc.commandStack}.submit(add);
      return const_cast<Process::ProcessModel&>(host)
          .asHost()
          ->childProcesses()
          .at(id);
    };
    const auto constant = QStringLiteral(R"_(import Score
Script {
  AudioOutlet { id: out }
  tick: function(token, state) {
    var b = new Array(state.timings(token).length).fill(0.25);
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_");
    const auto js_key = Key::fromString(QString{"846a5de5-47f9-46c5-a898-013cb20951d0"});

    auto& graph = *m.graph(m.lanes()[0]);
    // Itself, or in a host of the lane that sends what is in it
    const auto nested = GENERATE(0, 1, 2);
    CAPTURE(nested);
    auto& host = nested == 0 ? graph : child(graph, nested == 1 ? laneGraphKey() : js_key);
    CHECK(m.outlets().empty());
    auto& source = child(host, js_key, constant);
    const auto it = ossia::find_if(source.outlets(), [](auto o) {
      return o->type() == Process::PortType::Audio;
    });
    REQUIRE(it != source.outlets().end());
    auto& out = **it;
    if(!out.propagate())
      propagate(*doc, out, true);
    REQUIRE(m.outlets().size() == 1);

    propagate(*doc, out, false);
    CHECK(m.outlets().empty());
    const auto silent = score::test::save_as_json(*doc);
    stack.undo();
    REQUIRE(m.outlets().size() == 1);
    const auto id = m.outlet(Process::PortType::Audio)->id();
    stack.redo();
    CHECK(m.outlets().empty());
    propagate(*doc, out, true);
    REQUIRE(m.outlets().size() == 1);
    CHECK(m.outlet(Process::PortType::Audio)->id() == id);

    // Its cable stays when nothing is sent any more
    auto next = score::test::add_process(
        *doc, QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"), {});
    REQUIRE(next);
    cable(*doc, *m.outlet(Process::PortType::Audio), *next->inlets().front());
    propagate(*doc, out, false);
    REQUIRE(m.outlets().size() == 1);
    CHECK(m.outlet(Process::PortType::Audio)->cables().size() == 1);
    stack.undo();
    stack.undo();

    for(auto copy :
        {score::test::reload_via_bytes(ctx, *doc), score::test::reload_via_json(ctx, *doc)})
    {
      REQUIRE(copy);
      auto& loaded = *qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      check_same(m, loaded);
      CHECK(loaded.outlets().size() == 1);
    }
    {
      // Of before it could be heard: the port is not saved
      auto before = silent;
      before.replace(R"("Propagate":false)", R"("Propagate":true)");
      auto copy = ctx.docManager.loadDocument(
          ctx, "before", before, JSONObject::type(),
          *ctx.interfaces<score::DocumentDelegateList>().begin());
      REQUIRE(copy);
      auto& loaded = *qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      CHECK(loaded.outlets().size() == 1);
    }

    add_gain(m, dc, "0");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    setPattern(m, dc, pattern(m, {"2222", "2222"}));
    audio_player p{*doc, m};
    p.run(step);
    CHECK(levels(p.heard, p.heard.size() / 2) == std::vector{0.25});
  });
}
#endif

TEST_CASE("Effect sequencer: a file with more than 0 dB is read as 0 dB", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto lanes = m.lanes();
    lanes[0].volume = 0.25f;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    auto json = score::test::save_as_json(*doc);
    REQUIRE(json.count("\"Volume\":0.25") == 1);
    json.replace("\"Volume\":0.25", "\"Volume\":4.0");
    auto copy = score::test::load_json(ctx, json);
    REQUIRE(copy);
    auto to = qobject_cast<Model*>(
        &score::test::base_interval(*copy).processes.at(m.id()));
    REQUIRE(to);
    CHECK(to->lanes()[0].volume == 1.f);
  });
}

TEST_CASE("Effect sequencer: saved and loaded with its lanes", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    const auto fill = [&](Model& m, const Key& fx) {
      addLane(m, -1, laneGraphKey(), {}, dc);
      addLane(m, -1, fx, {}, dc);
      auto lanes = m.lanes();
      lanes[0].name = "Echo";
      lanes[0].cut = CutMode::Input;
      lanes[0].solo = true;
      lanes[1].mix = 0.5f;
      lanes[1].pan = -0.25f;
      lanes[1].volume = 0.75f;
      lanes[1].bypassed = true;
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new EditLanes{m, lanes});
      auto p = pattern(m, {"1212", "-1--"});
      p.name = "Verse";
      auto q = pattern(m, {"----", "1111"});
      disp.submit(new EditPatterns{m, {p, q}, 1});
      disp.submit(new SetRouting{m, Routing::Parallel});
      disp.submit(new Process::SetControlValue{*m.inputLevel, 0.25f});
      m.quantization->setValue(1.f);
    };
    fill(make(*doc), audio_filter);
    fill(make(*doc), midi_scale);
    fill(make(*doc), value_filter);

    // Names, that stay the same when others are added
    const auto json = score::test::save_as_json(*doc);
    CHECK(json.contains(R"("Routing":"Parallel")"));
    CHECK(json.contains(R"("Cut":"Input")"));
    CHECK(json.contains(R"("CurrentPattern":1)"));

    for(auto* copy :
        {score::test::reload_via_bytes(ctx, *doc), score::test::reload_via_json(ctx, *doc)})
    {
      REQUIRE(copy);
      int n = 0;
      for(auto& p : score::test::base_interval(*doc).processes)
      {
        auto from = qobject_cast<Model*>(&p);
        if(!from)
          continue;
        n++;
        auto to = qobject_cast<Model*>(
            &score::test::base_interval(*copy).processes.at(p.id()));
        REQUIRE(to);
        check_same(*from, *to);
        CHECK(to->quantization->value() == from->quantization->value());
        // Still the only selector.
        to->patternSelect->setValue(0);
        CHECK(to->currentPattern() == 0);
      }
      CHECK(n == 3);
    }
  });
}

TEST_CASE("Effect sequencer: the steps have an intensity", "[effects][app]")
{
  using Process::StepField;
  using Process::StepsOf;
  CHECK(fieldName(StepField::Velocity, StepsOf::Effects) == "Intensity");
  CHECK(fieldName(StepField::Velocity, StepsOf::Notes) == "Velocity");
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    CHECK(m.velocity->name() == "Intensity");

    auto p = pattern(m, {"1111"});
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new EditPatterns{m, {p}, 0});
    p.lanes[0].trigs.resize(4);
    p.lanes[0].trigs[1].velocity = 0.5f;
    disp.submit(new EditPatterns{m, {p}, 0});
    CHECK(doc->commandStack().undoText().contains("intensity", Qt::CaseInsensitive));

    // Of a file from before, unless it was given a name
    for(const auto& [saved, read] :
        {std::pair{"Velocity", "Intensity"}, std::pair{"Force", "Force"}})
    {
      m.velocity->setName(saved);
      auto copy = score::test::reload_via_json(ctx, *doc);
      REQUIRE(copy);
      auto to = qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      REQUIRE(to);
      CHECK(to->velocity->name() == read);
    }
  });
}

TEST_CASE("Effect sequencer: presets, of it all and of one lane", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    const auto a = add_gain(m, dc, "0.25");
    add_gain(m, dc, "2");
    setPattern(m, dc, pattern(m, {"1---", "--1-"}));
    m.setRouting(Routing::Parallel);
    m.inputLevel->setValue(0.4f);
    auto lanes = m.lanes();
    lanes[0].name = "Quiet";
    lanes[0].cut = CutMode::Input;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});

    const auto preset = m.savePreset();
    auto& other = make(*doc);
    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::LoadHostPreset{other, preset, dc});
    check_same(m, other);
    CHECK(
        score::test::control_named(effect_in(other, other.lanes()[0]), "Expression").value()
        == score::test::control_named(effect_in(m, m.lanes()[0]), "Expression").value());
    stack.undo();
    CHECK(other.lanes().empty());
    CHECK(other.nodes.empty());
    CHECK(other.routing() == Routing::Series);
    stack.redo();
    check_same(m, other);

    const auto one = saveLane(m, a, dc);
    REQUIRE(!one.data.isEmpty());
    CHECK(one.name == "Quiet");
    const auto got = loadLane(m, 1, one, dc);
    REQUIRE(got != 0);
    REQUIRE(m.lanes().size() == 3);
    CHECK(m.lanes()[1].id == got);
    CHECK(m.lanes()[1].name == "Quiet");
    CHECK(m.lanes()[1].cut == CutMode::Input);
    CHECK(m.lanes()[1].graph != m.lanes()[0].graph);
    REQUIRE(m.graph(m.lanes()[1]));
    CHECK(
        score::test::control_named(effect_in(m, m.lanes()[1]), "Expression").value()
        == score::test::control_named(effect_in(m, m.lanes()[0]), "Expression").value());
    stack.undo();
    CHECK(m.lanes().size() == 2);
    CHECK(m.nodes.size() == 2);

    // In a sequencer with nothing for audio yet
    auto& empty = make(*doc);
    CHECK(empty.outlets().empty());
    CHECK(loadLane(empty, -1, one, dc) != 0);
    CHECK(empty.outlets().size() == 1);
    stack.undo();
    CHECK(empty.nodes.empty());
    CHECK(empty.outlets().empty());
    CHECK(empty.inlets().size() == 10);
  });
}

TEST_CASE("Effect sequencer: audio lanes play on their steps", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "0");
    add_gain(m, dc, "0.5");
    setPattern(m, dc, pattern(m, {"-1--", "--1-"}));

    audio_player p{*doc, m};
    p.run(4 * step);
    CHECK(p.level(0.5 * step) == 1.);
    CHECK(p.level(1.5 * step) == 0.);
    CHECK(p.level(2.5 * step) == 0.5);
    CHECK(p.level(3.5 * step) == 1.);
    CHECK(std::abs(p.change(0.) - p.at(step)) <= 1);
    CHECK(std::abs(p.change(3.5 * step) - p.at(4 * step)) > 100);

    // Edited while it plays: the steps, then the lanes.
    setPattern(m, dc, pattern(m, {"----", "1111"}));
    p.sync();
    p.run(4 * step);
    CHECK(p.level(6.5 * step) == 0.5);

    const auto c = add_gain(m, dc, "3");
    setPattern(m, dc, pattern(m, {"----", "1111", "1111"}));
    p.sync();
    p.run(4 * step);
    CHECK(p.level(10.5 * step) == Catch::Approx(1.5));

    auto lanes = m.lanes();
    lanes[1].bypassed = true;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    p.sync();
    p.run(4 * step);
    CHECK(p.level(14.5 * step) == Catch::Approx(3.));

    removeLane(m, c, dc);
    p.sync();
    p.run(4 * step);
    CHECK(p.level(18.5 * step) == 1.);

    doc->commandStack().undo();
    p.sync();
    p.run(4 * step);
    CHECK(p.level(22.5 * step) == Catch::Approx(3.));
  });
}

TEST_CASE("Effect sequencer: parallel lanes, and empty graphs", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "0.25");
    add_gain(m, dc, "0.5");
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    setPattern(m, dc, pattern(m, {"11--", "-1--"}));

    audio_player p{*doc, m};
    p.run(4 * step);
    CHECK(p.level(0.5 * step) == Catch::Approx(0.25));
    CHECK(p.level(1.5 * step) == Catch::Approx(0.75));
    CHECK(p.level(2.5 * step) == 1.);
    const auto set = [&](auto* command) {
      CommandDispatcher<>{dc.commandStack}.submit(command);
      p.sync();
      p.run(4 * step);
    };
    const auto input = [&](float v) {
      set(new Process::SetControlValue{*m.inputLevel, v});
    };
    input(0.4f);
    CHECK(p.level(4.5 * step) == Catch::Approx(0.25));
    CHECK(p.level(5.5 * step) == Catch::Approx(0.75));
    CHECK(p.level(6.5 * step) == Catch::Approx(0.4));
    input(0.f);
    CHECK(p.level(8.5 * step) == Catch::Approx(0.25));
    CHECK(p.level(10.5 * step) == 0.);
    set(new SetRouting{m, Routing::Series});
    CHECK(p.level(12.5 * step) == Catch::Approx(0.25));
    CHECK(p.level(13.5 * step) == Catch::Approx(0.125));
    CHECK(std::abs(p.level(14.5 * step)) < 1e-9);
    // Not in what a lane leaves of it
    auto lanes = m.lanes();
    lanes[0].mix = 0.5f;
    set(new EditLanes{m, lanes});
    CHECK(p.level(16.5 * step) == Catch::Approx(0.625));
    CHECK(std::abs(p.level(18.5 * step)) < 1e-9);
    for(int i = 0; i < 4; i++)
      doc->commandStack().undo();
    CHECK(m.inputLevel->value() == ossia::value{1.f});
    set(new SetRouting{m, Routing::Series});
    CHECK(p.level(21.5 * step) == Catch::Approx(0.125));
    CHECK(p.level(22.5 * step) == Catch::Approx(1.));

    // Where it is now is shown.
    dc.execTimer.start();
    for(QDeadlineTimer t{5000}; !t.hasExpired() && m.playing().lanes.empty();)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(m.playing().pattern == 0);
    CHECK(m.playing().lanes.size() == 2);
  });
}

TEST_CASE("Effect sequencer: a lane that is added brings the storage of its notes", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    REQUIRE(addLane(m, -1, midi_scale, {}, dc) != 0);
    player<ossia::midi_inlet, ossia::midi_outlet> p{*doc, m};
    p.run(0.1);
    for(int i = 0; i < 3; i++)
    {
      REQUIRE(addLane(m, -1, midi_scale, {}, dc) != 0);
      p.sync();
      p.run(0.1);
      CHECK(score::test::prepared_merges(*p.g) == 1);
    }
  });
}

TEST_CASE("Effect sequencer: what is in a lane that is off sends nothing", "[effects][exec][app]")
{
  ossia::net::generic_device dev{
      std::make_unique<ossia::net::multiplex_protocol>(), "dev"};
  auto& param = *ossia::net::create_node(dev, "/x").create_parameter(
      ossia::val_type::FLOAT);
  int got = 0;
  param.add_callback([&](const ossia::value&) { got++; });

  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto& nodal = *m.graph(m.lanes()[0]);
    // An LFO beside the way of the signal.
    auto add = new Scenario::Command::AddChildProcess{
        nodal, Key::fromString(QString{"0b1b1816-c33e-4796-a16d-5aab27fe600f"}),
        {}, QPointF{}};
    const auto id = add->processId();
    CommandDispatcher<>{dc.commandStack}.submit(add);
    auto& lfo = nodal.asHost()->childProcesses().at(id);
    setPattern(m, dc, pattern(m, {"-1--"}));

    player<ossia::value_inlet, ossia::value_outlet> p{*doc, m};
    auto& setup = p.plug.context().setup;
    p.st.register_device(&dev);
    p.st.apply_device_changes();
    auto out = setup.outlets.find(lfo.outlets().front());
    REQUIRE(out != setup.outlets.end());
    out->second.second->address = &param;

    p.run(0.9 * step);
    CHECK(got == 0);
    p.run(1. * step);
    const int during = got;
    CHECK(during > 0);
    p.run(0.3 * step);
    const int after = got;
    p.run(1. * step);
    CHECK(got == after);
  });
}

TEST_CASE("Effect sequencer: values and notes", "[effects][exec][app]")
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    {
      auto& m = make(*doc);
      const auto id = addLane(m, -1, value_filter, {}, dc);
      expression(effect_in(m, *m.lane(id)), "Expression (ExprTK)", "x + 100");
      setPattern(m, dc, pattern(m, {"-1--"}));
      player<ossia::value_inlet, ossia::value_outlet> p{*doc, m};
      std::vector<std::pair<int64_t, float>> heard;
      p.source->f = [&](auto&, ossia::value_outlet& out, const auto& tk) {
        if(tk.prev_date.impl == 0)
          out->write_value(1.f, 0);
      };
      p.sink->f = [&](ossia::value_inlet& in, auto&, const auto& tk) {
        for(auto& v : in->get_data())
          heard.emplace_back(
              v.timestamp + tk.prev_date.impl, ossia::convert<float>(v.value));
      };
      p.run(3.5 * step);
      REQUIRE(heard.size() >= 3);
      CHECK(heard.front().second == 1.f);
      CHECK(heard[1].second == 101.f);
      CHECK(std::abs(heard[1].first - p.at(step)) <= 1);
      CHECK(heard.back().second == 1.f);
      CHECK(std::abs(heard.back().first - p.at(2 * step)) <= 1);
    }
    {
      auto& m = make(*doc);
      const auto id = addLane(m, -1, midi_scale, {}, dc);
      score::test::control_named(effect_in(m, *m.lane(id)), "Transpose").setValue(1);
      setPattern(m, dc, pattern(m, {"-1--"}));
      player<ossia::midi_inlet, ossia::midi_outlet> p{*doc, m};
      ossia::midi_note_tracker sounding;
      std::vector<int> played;
      bool send = false;
      p.source->f = [&](auto&, ossia::midi_outlet& out, const auto&) {
        if(std::exchange(send, false))
          out->messages.push_back(
              libremidi::ump_from_midi1(libremidi::channel_events::note_on(1, 60, 100)));
      };
      p.sink->f = [&](ossia::midi_inlet& in, auto&, const auto&) {
        for(auto& msg : in->messages)
        {
          sounding.track(msg);
          if(((msg.data[0] >> 20) & 0xF) == 9)
            played.push_back((msg.data[0] >> 8) & 0x7F);
        }
      };
      p.run(1.2 * step);
      send = true;
      p.run(0.3 * step);
      REQUIRE(played.size() == 1);
      CHECK(played[0] != 60);
      CHECK(sounding.count() == 1);
      // Held past the end of the step.
      p.run(1. * step);
      CHECK(sounding.count() == 0);
    }
  });
}

namespace
{
void setState(score::Document& doc, const Process::ProcessModel& p, Process::NodeState s)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(new Process::SetNodeState{p, s});
}
}

TEST_CASE("Effect sequencer: bypassed, its audio goes through", "[effects][bypass][exec][app]")
{
  using enum Process::NodeState;
  const auto routing = GENERATE(Routing::Series, Routing::Parallel);
  const bool from_start = GENERATE(false, true);
  CAPTURE(int(routing), from_start);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "0.5");
    add_gain(m, dc, "0.25");
    m.setRouting(routing);
    setPattern(m, dc, pattern(m, {"1111", "1111"}));
    const double wet = routing == Routing::Series ? 0.125 : 0.75;
    if(from_start)
      setState(*doc, m, Bypassed);

    audio_player p{*doc, m};
    const auto smooth = [&](double from) {
      double largest = 0.;
      for(std::size_t i = p.at(from) + 1; i < p.heard.size(); i++)
        largest = std::max(largest, std::abs(p.heard[i] - p.heard[i - 1]));
      return largest < 0.01;
    };
    p.run(4 * step);
    if(!from_start)
    {
      CHECK(p.level(3.5 * step) == Catch::Approx(wet));
      setState(*doc, m, Bypassed);
      p.sync();
    }
    p.run(4 * step);
    CHECK(p.level(7.5 * step) == 1.);
    CHECK(smooth(3.5 * step));

    // The lanes change meanwhile: the way through stays
    const auto c = add_gain(m, dc, "3");
    p.sync();
    p.run(2 * step);
    CHECK(p.level(9.5 * step) == 1.);
    removeLane(m, c, dc);
    setState(*doc, m, On);
    p.sync();
    p.run(4 * step);
    CHECK(p.level(13.5 * step) == Catch::Approx(wet));
    CHECK(smooth(9.5 * step));
  });
}

TEST_CASE("Effect sequencer: one of its effects is bypassed", "[effects][bypass][exec][app]")
{
  using enum Process::NodeState;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    const auto a = add_gain(m, dc, "0.5");
    add_gain(m, dc, "0.25");
    setPattern(m, dc, pattern(m, {"1111", "1111"}));
    audio_player p{*doc, m};
    double date = 0.;
    const auto level = [&] {
      p.run(2 * step);
      return p.level(std::exchange(date, date + 2 * step) + 1.5 * step);
    };
    CHECK(level() == Catch::Approx(0.125));
    // The effect itself, then all of its lane
    for(Process::ProcessModel* fx : std::initializer_list<Process::ProcessModel*>{
            &effect_in(m, *m.lane(a)), m.graph(*m.lane(a))})
    {
      setState(*doc, *fx, Bypassed);
      p.sync();
      CHECK(level() == Catch::Approx(0.25));
      setState(*doc, *fx, Muted);
      p.sync();
      CHECK(level() == 0.);
      doc->commandStack().undo();
      p.sync();
      CHECK(level() == Catch::Approx(0.25));
      setState(*doc, *fx, On);
      p.sync();
      CHECK(level() == Catch::Approx(0.125));
    }
  });
}

TEST_CASE("Effect sequencer: bypassed, its values and notes go through", "[effects][bypass][exec][app]")
{
  using enum Process::NodeState;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    {
      auto& m = make(*doc);
      const auto id = addLane(m, -1, value_filter, {}, dc);
      expression(effect_in(m, *m.lane(id)), "Expression (ExprTK)", "x + 100");
      setPattern(m, dc, pattern(m, {"1111"}));
      player<ossia::value_inlet, ossia::value_outlet> p{*doc, m};
      std::vector<std::pair<int64_t, float>> heard;
      p.source->f = [&](auto&, ossia::value_outlet& out, const auto&) {
        out->write_value(1.f, 17);
      };
      p.sink->f = [&](ossia::value_inlet& in, auto&, const auto&) {
        for(auto& v : in->get_data())
          heard.emplace_back(v.timestamp, ossia::convert<float>(v.value));
      };
      p.run(1. * step);
      REQUIRE(!heard.empty());
      CHECK(heard.back().second == 101.f);

      setState(*doc, m, Bypassed);
      p.sync();
      heard.clear();
      p.run(1. * step);
      REQUIRE(!heard.empty());
      for(auto& h : heard)
        REQUIRE(h == std::pair{int64_t(17), 1.f});

      setState(*doc, m, On);
      p.sync();
      p.run(1. * step);
      CHECK(heard.back().second == 101.f);
    }
    {
      auto& m = make(*doc);
      const auto id = addLane(m, -1, midi_scale, {}, dc);
      score::test::control_named(effect_in(m, *m.lane(id)), "Transpose").setValue(1);
      setPattern(m, dc, pattern(m, {"1111"}));
      player<ossia::midi_inlet, ossia::midi_outlet> p{*doc, m};
      ossia::midi_note_tracker sounding;
      std::vector<int> played;
      int send = 0;
      p.source->f = [&](auto&, ossia::midi_outlet& out, const auto&) {
        if(const int pitch = std::exchange(send, 0))
          out->messages.push_back(libremidi::ump_from_midi1(
              libremidi::channel_events::note_on(1, pitch, 100)));
      };
      p.sink->f = [&](ossia::midi_inlet& in, auto&, const auto&) {
        for(auto& msg : in->messages)
        {
          sounding.track(msg);
          if(((msg.data[0] >> 20) & 0xF) == 9)
            played.push_back((msg.data[0] >> 8) & 0x7F);
        }
      };
      p.run(0.5 * step);
      send = 60;
      p.run(0.3 * step);
      REQUIRE(played.size() == 1);
      CHECK(played[0] != 60);
      CHECK(sounding.count() == 1);

      setState(*doc, m, Bypassed);
      p.sync();
      p.run(0.3 * step);
      CHECK(sounding.count() == 0);
      send = 62;
      p.run(0.3 * step);
      REQUIRE(played.size() == 2);
      CHECK(played[1] == 62);
      CHECK(sounding.count() == 1);

      setState(*doc, m, On);
      p.sync();
      p.run(0.3 * step);
      CHECK(sounding.count() == 0);
    }
  });
}

TEST_CASE("Effect sequencer: the graph of a lane hears of its steps", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    const auto check = [&](Model& m) {
      INFO(m.metadata().getName().toStdString());
      addLane(m, -1, laneGraphKey(), {}, dc);
      auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
      const auto ports = stepPorts(nodal);
      for(auto port : ports)
        REQUIRE(port);
      CHECK(!lanePorts(nodal).in[message]);

      // From the node of the inputs to an envelope
      auto add = new Scenario::Command::AddChildProcess{
          nodal, Key::fromString(QStringLiteral("108cfe30-8472-4699-a958-fa06eb30896a")),
          {}, QPointF{}};
      const auto id = add->processId();
      CommandDispatcher<>{dc.commandStack}.submit(add);
      auto& adsr = nodal.nodes.at(id);
      for(auto name : {"Attack", "Release"})
        score::test::control_named(adsr, name).setValue(0.001f);
      score::test::control_named(adsr, "Sustain").setValue(1.f);
      auto from = nodal.portsNode(true)->find(ports[2]->id());
      REQUIRE(from);
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, *from,
          score::test::control_named(adsr, "Hold")});
      setPattern(m, dc, pattern(m, {"-12-"}));
      auto lanes = m.lanes();
      lanes[0].cut = CutMode::Input;
      CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
      return adsr.id();
    };

    const auto run = [&]<typename In, typename Out>(Model& m, player<In, Out>*) {
      const auto id = check(m);
      auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
      player<In, Out> p{*doc, m};
      auto out = p.plug.context().setup.outlets.find(nodal.nodes.at(id).outlets()[0]);
      REQUIRE(out != p.plug.context().setup.outlets.end());
      ossia::net::generic_device dev{
          std::make_unique<ossia::net::multiplex_protocol>(), "dev"};
      auto& param = *ossia::net::create_node(dev, "/env").create_parameter(
          ossia::val_type::FLOAT);
      p.st.register_device(&dev);
      p.st.apply_device_changes();
      out->second.second->address = &param;
      const auto level = [&] { return ossia::convert<float>(param.value()); };
      p.run(0.9 * step);
      CHECK(level() < 0.1f);
      p.run(1. * step);
      CHECK(level() > 0.9f);
      p.run(0.9 * step);
      CHECK(level() > 0.9f);
      p.run(1. * step);
      CHECK(level() < 0.1f);
      out->second.second->address = {};
      p.st.unregister_device(&dev);
    };
    run(make(*doc),
        (player<ossia::audio_inlet, ossia::audio_outlet>*)nullptr);
    run(make(*doc),
        (player<ossia::value_inlet, ossia::value_outlet>*)nullptr);
    run(make(*doc),
        (player<ossia::midi_inlet, ossia::midi_outlet>*)nullptr);
  });
}

TEST_CASE("Effect sequencer: what is added to a host that moved goes there", "[effects][exec]")
{
  struct probe final : ossia::time_process
  {
    std::vector<int64_t> moved;
    void state(const ossia::token_request&) override { }
    void offset_impl(ossia::time_value) override { }
    void transport_impl(ossia::time_value d) override { moved.push_back(d.impl); }
  };
  ossia::node_graph_process host;
  const auto add = [&] {
    auto p = std::make_shared<probe>();
    host.children.add_process(p, std::make_shared<ossia::nodes::forward_node>());
    return p;
  };
  host.start();
  host.transport(ossia::time_value{1000});
  CHECK(add()->moved == std::vector<int64_t>{1000});
  host.offset(ossia::time_value{3000});
  CHECK(add()->moved == std::vector<int64_t>{3000});
  host.stop();
  host.start();
  CHECK(add()->moved == std::vector<int64_t>{0});
}

TEST_CASE("Effect sequencer: a lane added while it plays is where the others are", "[effects][exec][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    add_gain(m, dc, "1");
    setPattern(m, dc, pattern(m, {"----"}));
    audio_player p{*doc, m};
    p.run(5.5 * step);

    const auto id = addLane(m, -1, audio_filter, {}, dc);
    p.sync();
    p.run(1. * step);

    // Its steps did not wait for being drawn
    setPattern(m, dc, pattern(m, {"----", "-1--"}));
    expression(
        effect_in(m, *m.lane(id)), "Expression",
        "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * 0.5; }");
    p.sync();
    p.run(5. * step);
    CHECK(p.level(8.5 * step) == 1.);
    CHECK(p.level(9.5 * step) == 0.5);
    CHECK(p.level(10.5 * step) == 1.);
  });
}

TEST_CASE("Effect sequencer: lanes saved with a mute are loaded", "[effects][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QFile f{SCORE_TEST_EFFECT_SEQUENCER_SCORE};
    REQUIRE(f.open(QIODevice::ReadOnly));
    auto* doc = ctx.docManager.loadDocument(
        ctx, "effects", f.readAll(), JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(doc);
    auto& processes = score::test::base_interval(*doc).processes;
    REQUIRE(processes.size() == 1);
    auto* m = qobject_cast<Model*>(&*processes.begin());
    REQUIRE(m);
    REQUIRE(m->lanes().size() == 3);
    for(const auto& l : m->lanes())
    {
      CHECK(!l.bypassed);
      CHECK(!l.solo);
      CHECK(m->graph(l));
    }
    CHECK(m->lanes()[1].mix == 0.5);
    CHECK(m->lanes()[1].pan == -0.25);
    CHECK(m->lanes()[1].volume == 0.75);
    REQUIRE(m->patterns().size() == 2);
    REQUIRE(m->patterns()[0].lanes.size() == 3);
    CHECK(ossia::all_of(m->patterns()[0].lanes[0].steps, [](auto s) {
      return s == Process::StepState::On;
    }));
    CHECK(m->patterns()[0].lanes[0].trigs[0].chance == Catch::Approx(0.529411));
  });
}
