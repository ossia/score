// What leaves an interval for its parent, and the ports that the user gives to
// a Nodal process or a scenario, in documents played by the engine.

#include "AllocCounter.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Commands/ReorderCables.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Midi/MidiProcess.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>

#include <core/command/CommandStack.hpp>

#if defined(SCORE_TEST_HAS_JS)
#include <JS/Qml/EditContext.hpp>

#include <QJSEngine>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Played.hpp>
#include <score_test/Process.hpp>

using namespace score::test;
using Process::PortType;

namespace
{
using note = probe_node::note;

libremidi::ump on(int pitch, int64_t t)
{
  auto m = libremidi::from_midi1::note_on(0, pitch, 100);
  m.timestamp = t;
  return m;
}

Midi::ProcessModel&
add_midi(Scenario::Command::Macro& m, const Scenario::IntervalModel& itv, int pitch,
         double start, double length)
{
  auto p = m.createProcessInNewSlot(
      itv, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), QString{});
  REQUIRE(p);
  auto& midi = safe_cast<Midi::ProcessModel&>(*p);
  while(!midi.notes.empty())
    midi.notes.remove(*midi.notes.begin());
  midi.notes.add(new Midi::Note{
      Id<Midi::Note>{1}, Midi::NoteData{start, length, Midi::midi_size_t(pitch), 100},
      &midi});
  return midi;
}

struct Nested
{
  Scenario::ProcessModel* outer{};
  Scenario::IntervalModel* box{};
  Scenario::ProcessModel* inner{};
  Scenario::IntervalModel* inner_box{};
  Midi::ProcessModel* midi{};
};

//! A box of two seconds, in it a scenario with a box of a second, in it notes.
Nested make_nested(score::Document& doc)
{
  Nested n;
  n.outer = &base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  n.box = &m.createIntervalAfter(
      *n.outer, n.outer->startEvent().states().front(), Scenario::Point{TimeVal::fromMsecs(2000), 0.2});
  auto p = m.createProcessInNewSlot(
      *n.box, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{});
  REQUIRE(p);
  n.inner = safe_cast<Scenario::ProcessModel*>(p);
  n.inner_box = &m.createIntervalAfter(
      *n.inner, n.inner->startEvent().states().front(), Scenario::Point{TimeVal::fromMsecs(1000), 0.2});
  n.midi = &add_midi(m, *n.inner_box, 60, 0.1, 0.2);
  m.commit();
  return n;
}

Process::Port* add_port(
    score::Document& doc, Process::ProcessModel& proc, bool input, PortType t,
    const QString& name = {})
{
  auto cmd = proc.userPorts()->makeAdd(input, t, name);
  REQUIRE(cmd);
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  Process::Port* port{};
  if(input)
    port = proc.inlets().back();
  else
    port = proc.outlets().back();
  REQUIRE(proc.userPorts()->contains(*port));
  return port;
}

Process::Cable& cable(
    score::Document& doc, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  const auto id = getStrongId(model.cables);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, id, Process::CableType::ImmediateGlutton, from, to});
  return model.cables.at(id);
}

Nodal::Model& add_nodal(score::Document& doc)
{
  auto p = add_process(doc, "f5678806-c431-45c5-ae3a-fae5183380fb", {});
  REQUIRE(p);
  return safe_cast<Nodal::Model&>(*p);
}

Process::ProcessModel&
add_child(score::Document& doc, Nodal::Model& nodal, const char* uuid)
{
  auto cmd = new Scenario::Command::AddChildProcess{
      nodal, UuidKey<Process::ProcessModel>::fromString(QString::fromUtf8(uuid)),
      QString{}, QPointF{100, 100}};
  const auto id = cmd->processId();
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  return nodal.nodes.at(id);
}

const Process::Inlet& first_in(const Process::ProcessModel& p, PortType t)
{
  for(auto i : p.inlets())
    if(i->type() == t)
      return *i;
  FAIL("no such inlet");
  throw;
}
const Process::Outlet& first_out(const Process::ProcessModel& p, PortType t)
{
  for(auto i : p.outlets())
    if(i->type() == t)
      return *i;
  FAIL("no such outlet");
  throw;
}

const char* const chord = "F0904279-EA26-48DB-B0DF-F68FE3091DA1";
const char* const audio_math = "13e1f4b0-1c2c-40e6-93ad-dfc91aac5335";
const char* const value_math = "ae84e8b6-74ff-4259-aeeb-305d95cdfcab";
}

TEST_CASE("A note leaves a nested interval at its date", "[forward][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto n = make_nested(doc);

    SECTION("only when its outlet propagates, as it does not by default")
    {
      CHECK_FALSE(n.midi->outlet->propagate());
      Played play{doc};
      CHECK(play.forwarding_nodes() == 0);
      auto base = play.probe(
          play.base_node(),
          play.base_out(ossia::midi_port::which));
      play.buffers(200);
      CHECK(base->notes.empty());
    }

    SECTION("through every parent, to the root")
    {
      CommandDispatcher<>{doc.context().commandStack}.submit(
          new Process::SetPropagate{*n.midi->outlet, true});
      Played play{doc};
      auto base = play.probe(
          play.base_node(),
          play.base_out(ossia::midi_port::which));
      play.buffers(200);

      const int r = play.rate();
      REQUIRE(base->notes.size() == 2);
      CHECK(base->notes[0] == note{r / 10, true, 60});
      CHECK(base->notes[1] == note{3 * r / 10, false, 60});
    }

    SECTION("and when it is asked to while playing, or not any more")
    {
      Played play{doc};
      auto base = play.probe(
          play.base_node(),
          play.base_out(ossia::midi_port::which));
      CommandDispatcher<> disp{doc.context().commandStack};
      disp.submit(new Process::SetPropagate{*n.midi->outlet, true});
      play.sync();
      const int r = play.rate();
      play.buffers((r / 5) / Played::buffer);
      REQUIRE(base->notes.size() == 1);
      CHECK(base->notes[0] == note{r / 10, true, 60});

      doc.context().document.commandStack().undo();
      play.sync();
      play.buffers(200);
      // The cable goes away with its note
      REQUIRE(base->notes.size() == 2);
      CHECK_FALSE(base->notes[1].on);
    }

    SECTION("or by an outlet given to the scenario while it plays")
    {
      CommandDispatcher<> disp{doc.context().commandStack};
      disp.submit(new Process::SetPropagate{*n.midi->outlet, true});
      Played play{doc};
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers((r / 5) / Played::buffer);
      REQUIRE(base->notes.size() == 1);

      auto out = safe_cast<Process::Outlet*>(
          add_port(doc, *n.inner, false, PortType::Midi));
      play.sync();
      auto here = play.probe(*out);
      play.buffers(200);
      // What it no longer sends up is stopped there; its own outlet has the rest
      REQUIRE(base->notes.size() == 2);
      CHECK_FALSE(base->notes[1].on);
      CHECK(base->notes[1].date < 3 * r / 10);
      REQUIRE(here->notes.size() == 1);
      CHECK(here->notes[0] == note{3 * r / 10, false, 60});
    }

    SECTION("or by an outlet of the scenario, which keeps it unless it propagates")
    {
      CommandDispatcher<> disp{doc.context().commandStack};
      disp.submit(new Process::SetPropagate{*n.midi->outlet, true});
      auto out = safe_cast<Process::Outlet*>(
          add_port(doc, *n.inner, false, PortType::Midi));
      CHECK_FALSE(n.inner->userPorts()->canAdd(false, PortType::Midi));
      CHECK_FALSE(n.inner->userPorts()->canAdd(false, PortType::Audio));
      CHECK_FALSE(n.inner->userPorts()->canAdd(true, PortType::Midi));

      Played play{doc};
      auto here = play.probe(*out);
      auto base = play.probe(
          play.base_node(),
          play.base_out(ossia::midi_port::which));
      const int r = play.rate();

      SECTION("kept")
      {
        play.buffers(200);
        REQUIRE(here->notes.size() == 2);
        CHECK(here->notes[0] == note{r / 10, true, 60});
        CHECK(base->notes.empty());
      }
      SECTION("propagated")
      {
        disp.submit(new Process::SetPropagate{*out, true});
        play.sync();
        play.buffers(200);
        CHECK(here->notes.size() == 2);
        REQUIRE(base->notes.size() == 2);
        CHECK(base->notes[0] == note{r / 10, true, 60});
      }
      SECTION("removed while playing")
      {
        doc.context().document.commandStack().undo();
        play.sync();
        play.buffers(200);
        REQUIRE(base->notes.size() == 2);
        CHECK(base->notes[0] == note{r / 10, true, 60});
      }
    }
  });
}

TEST_CASE("A muted or stopped nested interval holds no note", "[forward][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto n = make_nested(doc);
    n.midi->outlet->setPropagate(true);
    Played play{doc};
    auto base = play.probe(
        play.base_node(),
        play.base_out(ossia::midi_port::which));
    const int r = play.rate();
    play.buffers((r / 5) / Played::buffer);
    REQUIRE(base->notes.size() == 1);

    SECTION("muted")
    {
      n.inner_box->setMuted(true);
      play.sync();
    }
    SECTION("its parent muted")
    {
      n.box->setMuted(true);
      play.sync();
    }
    SECTION("cut")
    {
      auto& itvs = play.plug.baseScenario()->baseInterval();
      itvs.OSSIAInterval()->transport(
          ossia::time_value{int64_t(1.5 * ossia::flicks_per_second<double>)});
    }
    play.buffers(4);
    // Every node it went through may stop it
    REQUIRE(base->notes.size() >= 2);
    for(std::size_t i = 1; i < base->notes.size(); i++)
    {
      CHECK_FALSE(base->notes[i].on);
      CHECK(base->notes[i].pitch == 60);
    }
  });
}

TEST_CASE("What enters a Nodal process leaves it in the same buffer", "[nodal][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    for(auto t : {PortType::Audio, PortType::Midi, PortType::Message})
    {
      add_port(doc, nodal, true, t);
      add_port(doc, nodal, false, t);
    }
    REQUIRE(nodal.inlets().size() == 4);
    REQUIRE(nodal.outlets().size() == 4);
    auto in = nodal.portsNode(true);
    auto out = nodal.portsNode(false);
    REQUIRE(in);
    REQUIRE(out);
    REQUIRE(nodal.nodes.size() == 2);
    REQUIRE(in->outlets().size() == 3);
    REQUIRE(in->inlets().empty());
    REQUIRE(out->inlets().size() == 3);

    // Through a process inside for each type
    const char* effects[]{audio_math, chord, value_math};
    const PortType types[]{PortType::Audio, PortType::Midi, PortType::Message};
    for(int i = 0; i < 3; i++)
    {
      auto& fx = add_child(doc, nodal, effects[i]);
      if(effects[i] != chord)
        for(auto inl : fx.inlets())
          if(auto c = qobject_cast<Process::ControlInlet*>(inl);
             c && c->name().startsWith("Expr"))
            c->setValue(
                effects[i] == value_math
                    ? std::string{"x + 1"}
                    : std::string{"for (var i := 0; i < x[]; i += 1) { out[i] := x[i] / 2; }"});
      cable(doc, *in->outlets()[i], first_in(fx, types[i]));
      cable(doc, first_out(fx, types[i]), *out->inlets()[i]);
    }

    // Straight from one side to the other
    auto& straight_in = *add_port(doc, nodal, true, PortType::Message);
    auto& straight_out = *add_port(doc, nodal, false, PortType::Message);
    cable(doc, *in->find(straight_in.id()), *out->find(straight_out.id()));

    Played play{doc};
    auto src = play.add<source_node>();
    for(int i = 0; i < 4; i++)
      play.feed(src, *nodal.inlets()[i + 1]);
    auto straight = play.probe(*nodal.outlets()[4]);
    auto audio = play.probe(*nodal.outlets()[1]);
    auto midi = play.probe(*nodal.outlets()[2]);
    auto value = play.probe(*nodal.outlets()[3]);

    play.buffers(4);
    value->values.clear();
    src->next_midi.push_back(on(60, 100));
    src->next_values.emplace_back(4.f, 37);
    src->level = 0.5;
    play.buffers(1);

    const int64_t start = 4 * Played::buffer;
    REQUIRE(!midi->notes.empty());
    CHECK(midi->notes[0].date == start + 100);
    REQUIRE(value->values.size() == 1);
    CHECK(value->values[0].first == 5.f);
    CHECK(value->values[0].second >= start);
    REQUIRE(straight->values.size() == 1);
    CHECK(straight->values[0] == std::pair{4.f, start + 37});
    CHECK(audio->samples[start - 1] == 0.);
    CHECK(audio->samples[start] == 0.25);
    CHECK(audio->samples[start + Played::buffer - 1] == 0.25);
  });
}

TEST_CASE("A Nodal process saved without ports sounds as it did", "[nodal][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    auto& generator = add_child(doc, nodal, "eae294b3-afeb-4fba-bbe4-337998d3748a");
    for(auto inl : generator.inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(inl);
         c && c->name().startsWith("Expr"))
        c->setValue(std::string{"for (var i := 0; i < out[]; i += 1) { out[i] := 0.125; }"});
    const_cast<Process::Outlet&>(first_out(generator, PortType::Audio)).setPropagate(true);

    // As in the released files: no key of the ports.
    const auto json = save_as_json(doc);
    REQUIRE_FALSE(json.contains("\"Ports\""));
    REQUIRE_FALSE(json.contains("NodalPorts"));
    auto again = reload_via_json(ctx, doc);
    REQUIRE(again);
    Nodal::Model* loaded{};
    for(auto& p : base_interval(*again).processes)
      if(auto m = qobject_cast<Nodal::Model*>(&p))
        loaded = m;
    REQUIRE(loaded);
    CHECK(loaded->inlets().size() == 1);
    CHECK(loaded->outlets().size() == 1);
    CHECK(loaded->nodes.size() == 1);

    Played play{*again};
    auto src = play.add<source_node>();
    play.feed(src, *loaded->inlets()[0]);
    auto out = play.probe(*loaded->outlets()[0]);
    play.buffers(4);
    src->level = 0.5;
    play.buffers(1);
    const int64_t start = 4 * Played::buffer;
    CHECK(out->samples[start - 1] == 0.125);
    CHECK(out->samples[start] == 0.625);
    CHECK(out->samples[start + Played::buffer - 1] == 0.625);
  });
}

TEST_CASE("Nodal ports are edited while it plays", "[nodal][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    auto& stack = doc.context().document.commandStack();
    Played play{doc};
    auto src = play.add<source_node>();
    play.buffers(4);

    auto outer_in = add_port(doc, nodal, true, PortType::Midi, "keys");
    auto outer_out = add_port(doc, nodal, false, PortType::Midi, "notes");
    CHECK(outer_in->name() == "keys");
    CHECK(nodal.portsNode(true)->outlets()[0]->name() == "keys");
    auto& c = cable(
        doc, *nodal.portsNode(true)->outlets()[0], *nodal.portsNode(false)->inlets()[0]);
    const auto cable_id = c.id();
    play.sync();

    auto attach = [&] {
      play.feed(src, *nodal.inlets()[1]);
      return play.probe(*nodal.outlets()[1]);
    };
    auto probe = attach();
    auto passes = [&](probe_node& p) {
      p.notes.clear();
      src->next_midi.push_back(on(64, 10));
      const auto start = play.frames;
      play.buffers(1);
      return p.notes == std::vector<note>{{start + 10, true, 64}};
    };
    CHECK(passes(*probe));

    // Another port: the first keeps on
    auto more = add_port(doc, nodal, true, PortType::Audio);
    play.sync();
    CHECK(passes(*probe));
    CHECK(nodal.portsNode(true)->outlets().size() == 2);

    // Renamed
    {
      auto cmd = nodal.userPorts()->makeRename(*outer_in, "piano");
      REQUIRE(cmd);
      CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
      CHECK(outer_in->name() == "piano");
      CHECK(nodal.portsNode(true)->outlets()[0]->name() == "piano");
      stack.undo();
      CHECK(nodal.portsNode(true)->outlets()[0]->name() == "keys");
    }

    // Removed with its cable, and back
    CommandDispatcher<>{doc.context().commandStack}.submit(
        nodal.userPorts()->makeRemove(*outer_in));
    play.sync();
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    CHECK(model.cables.find(cable_id) == model.cables.end());
    CHECK(nodal.inlets().size() == 2);
    CHECK(nodal.inlets()[1] == more);
    play.buffers(2);
    CHECK_FALSE(passes(*probe));
    src->next_midi.clear();

    stack.undo();
    play.sync();
    REQUIRE(nodal.inlets().size() == 3);
    CHECK(nodal.inlets()[1]->name() == "keys");
    CHECK(model.cables.find(cable_id) != model.cables.end());
    play.feed(src, *nodal.inlets()[1]);
    CHECK(passes(*probe));

    // The last port of a side takes its node away, which comes back the same
    nodal.portsNode(false)->setPosition({321., 123.});
    CommandDispatcher<>{doc.context().commandStack}.submit(
        nodal.userPorts()->makeRemove(*outer_out));
    play.sync();
    CHECK(nodal.portsNode(false) == nullptr);
    play.buffers(2);
    stack.undo();
    play.sync();
    REQUIRE(nodal.portsNode(false));
    CHECK(nodal.portsNode(false)->position() == QPointF{321., 123.});
    CHECK(passes(*play.probe(*nodal.outlets()[1])));

    // Everything undone and done again
    while(stack.canUndo())
      stack.undo();
    play.sync();
    play.buffers(2);
    while(stack.canRedo())
      stack.redo();
    play.sync();
    play.buffers(2);
  });
}

TEST_CASE("Nodal ports are edited right before it stops", "[nodal][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    auto a = add_port(doc, nodal, false, PortType::Audio);
    add_port(doc, nodal, false, PortType::Midi);
    for(int i = 0; i < 4; i++)
    {
      Played play{doc};
      play.buffers(2);
      CommandDispatcher<>{doc.context().commandStack}.submit(
          nodal.userPorts()->makeRemove(*a));
      add_port(doc, nodal, false, PortType::Audio);
      a = add_port(doc, nodal, false, PortType::Audio);
    }
    CHECK(nodal.outlets().size() == 7);
  });
}

TEST_CASE("The nodes of the ports cannot be removed nor moved by themselves", "[nodal][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    add_port(doc, nodal, true, PortType::Midi);
    auto node = nodal.portsNode(true);
    REQUIRE(node);
    CHECK(Process::ownedByHost(*node));
    CHECK_FALSE(Scenario::Command::ReparentProcess::canMove(*node, base_interval(doc)));
  });
}

TEST_CASE("Playing does not allocate once under way", "[forward][nodal][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto n = make_nested(doc);
    n.midi->outlet->setPropagate(true);
    auto& nodal = add_nodal(doc);
    for(auto t : {PortType::Audio, PortType::Midi, PortType::Message})
    {
      auto& in = *add_port(doc, nodal, true, t);
      auto& out = *add_port(doc, nodal, false, t);
      cable(
          doc, *nodal.portsNode(true)->find(in.id()),
          *nodal.portsNode(false)->find(out.id()));
      safe_cast<Process::Outlet&>(out).setPropagate(true);
    }

    Played play{doc};
    auto src = play.add<source_node>();
    for(int i = 1; i <= 3; i++)
      play.feed(src, *nodal.inlets()[i]);
    src->next_midi.reserve(16);
    src->next_values.reserve(16);
    src->level = 0.5;

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    auto one = [&](int i) {
      src->next_midi.push_back(i & 1 ? libremidi::from_midi1::note_off(0, 60, 0) : on(60, 3));
      src->next_values.emplace_back(float(i), 5);
      play.one_buffer();
    };
    for(int i = 0; i < 100; i++)
      one(i);
    int allocations{};
    {
      alloc_counter::scope s;
      for(int i = 0; i < 100; i++)
        one(i);
      allocations = s.allocations();
    }
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    CHECK(allocations == 0);
  });
}

TEST_CASE("Ports, propagation and cable order are saved when used", "[forward][nodal][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto n = make_nested(doc);
    auto& nodal = add_nodal(doc);
    const auto plain = save_as_json(doc);
    CHECK_FALSE(plain.contains("\"Ports\""));
    CHECK_FALSE(plain.contains("\"Order\""));

    n.midi->outlet->setPropagate(true);
    add_port(doc, *n.inner, false, PortType::Midi, "from inside");
    auto& in = *add_port(doc, nodal, true, PortType::Midi, "keys");
    auto& out = *add_port(doc, nodal, false, PortType::Midi, "notes");
    auto& inner_in = *nodal.portsNode(true)->find(in.id());
    auto& inner_out = safe_cast<Process::Inlet&>(*nodal.portsNode(false)->find(out.id()));
    auto& a = cable(doc, inner_in, inner_out);
    auto& fx = add_child(doc, nodal, chord);
    cable(doc, inner_in, first_in(fx, PortType::Midi));
    auto& b = cable(doc, first_out(fx, PortType::Midi), inner_out);

    CHECK(Process::orderedCables(inner_out, doc.context()) == std::vector{&a, &b});
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Process::ReorderCables{inner_out, {&b, &a}, doc.context()});
    CHECK(Process::orderedCables(inner_out, doc.context()) == std::vector{&b, &a});
    doc.context().document.commandStack().undo();
    CHECK(Process::orderedCables(inner_out, doc.context()) == std::vector{&a, &b});
    CHECK(a.order() == 0);
    doc.context().document.commandStack().redo();

    for(auto again : {reload_via_json(ctx, doc), reload_via_bytes(ctx, doc)})
    {
      REQUIRE(again);
      auto& root = base_interval(*again);
      Nodal::Model* nodal2{};
      for(auto& p : root.processes)
        if(auto m = qobject_cast<Nodal::Model*>(&p))
          nodal2 = m;
      REQUIRE(nodal2);
      REQUIRE(nodal2->inlets().size() == 2);
      CHECK(nodal2->inlets()[1]->name() == "keys");
      CHECK(nodal2->inlets()[1]->id() == in.id());
      CHECK(nodal2->inlets()[1]->type() == PortType::Midi);
      REQUIRE(nodal2->portsNode(true));
      REQUIRE(nodal2->portsNode(false));
      CHECK(nodal2->nodes.size() == 3);
      REQUIRE(nodal2->portsNode(true)->outlets().size() == 1);
      auto& target = *nodal2->portsNode(false)->inlets()[0];
      auto order = Process::orderedCables(target, again->context());
      REQUIRE(order.size() == 2);
      CHECK(order[0]->id() == b.id());
      CHECK(order[1]->id() == a.id());

      int propagating = 0, forwarded = 0;
      for(auto m : root.findChildren<Midi::ProcessModel*>())
        propagating += m->outlet->propagate();
      CHECK(propagating == 1);
      for(auto s : root.findChildren<Scenario::ProcessModel*>())
        for(auto o : s->forwardedPorts().outlets())
        {
          forwarded++;
          CHECK(o->name() == "from inside");
          CHECK(o->type() == PortType::Midi);
          CHECK(s->outlets().size() == 2);
        }
      CHECK(forwarded == 1);
    }
  });
}

TEST_CASE("A preset of a Nodal process carries its ports", "[nodal][preset][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& stack = doc.context().document.commandStack();
    auto& from = add_nodal(doc);
    auto& in = *add_port(doc, from, true, PortType::Midi, "keys");
    auto& out = *add_port(doc, from, false, PortType::Midi, "notes");
    cable(
        doc, *from.portsNode(true)->find(in.id()), *from.portsNode(false)->find(out.id()));
    const auto preset = static_cast<Process::ProcessModel&>(from).savePreset();

    auto& to = add_nodal(doc);
    add_port(doc, to, true, PortType::Audio, "other");
    Played play{doc};
    play.buffers(2);

    CHECK_FALSE(Scenario::Command::hostPresetKeepsChildren(to, preset));
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Scenario::Command::LoadHostPreset{to, preset, doc.context()});
    play.sync();

    auto check = [&] {
      REQUIRE(to.inlets().size() == 2);
      CHECK(to.inlets()[1]->name() == "keys");
      REQUIRE(to.outlets().size() == 2);
      CHECK(to.nodes.size() == 2);
      auto src = play.add<source_node>();
      play.feed(src, *to.inlets()[1]);
      auto p = play.probe(*to.outlets()[1]);
      src->next_midi.push_back(on(50, 7));
      const auto start = play.frames;
      play.buffers(1);
      CHECK(p->notes == std::vector<note>{{start + 7, true, 50}});
    };
    check();

    stack.undo();
    play.sync();
    play.buffers(2);
    REQUIRE(to.inlets().size() == 2);
    CHECK(to.inlets()[1]->name() == "other");
    CHECK(to.outlets().size() == 1);
    CHECK(to.nodes.size() == 1);

    stack.redo();
    play.sync();
    check();
  });
}

TEST_CASE("A preset of a scenario carries its outputs", "[forward][preset][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& stack = doc.context().document.commandStack();
    auto n = make_nested(doc);
    const Process::ProcessModel& from = *n.inner;
    CHECK_FALSE(QString::fromUtf8(from.savePreset().data).contains("\"Ports\""));
    n.midi->outlet->setPropagate(true);
    add_port(doc, *n.inner, false, PortType::Midi, "from inside");
    const auto preset = from.savePreset();

    auto p = add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(
                 Metadata<ConcreteKey_k, Scenario::ProcessModel>::get().impl())), {});
    auto& to = safe_cast<Scenario::ProcessModel&>(*p);
    CHECK(to.presetChangesPorts(preset));
    const auto count = to.outlets().size();
    const auto& loaders = ctx.interfaces<Process::LoadPresetCommandFactoryList>();
    auto cmd = loaders.make(&Process::LoadPresetCommandFactory::make, to, preset, doc.context());
    REQUIRE(cmd);
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
    auto check = [&] {
      REQUIRE(to.forwardedPorts().outlets().size() == 1);
      CHECK(to.forwardedPorts().outlets()[0]->name() == "from inside");
      CHECK(to.forwardedPorts().outlets()[0]->type() == PortType::Midi);
      CHECK(to.outlets().size() == count + 1);
      CHECK_FALSE(to.presetChangesPorts(preset));
    };
    check();
    stack.undo();
    CHECK(to.forwardedPorts().empty());
    CHECK(to.outlets().size() == count);
    stack.redo();
    check();

    // Over other outputs, one with a cable
    auto& nodal = add_nodal(doc);
    auto& in = *add_port(doc, nodal, true, PortType::Midi, "in");
    cable(doc, *to.outlets().back(), in);
    CHECK(in.cables().size() == 1);
    if(!to.userPorts()->canAdd(false, PortType::Texture))
      return;
    add_port(doc, to, false, PortType::Texture, "more");
    REQUIRE(to.presetChangesPorts(preset));
    CommandDispatcher<>{doc.context().commandStack}.submit(
        loaders.make(&Process::LoadPresetCommandFactory::make, to, preset, doc.context()));
    check();
    CHECK(in.cables().size() == to.outlets().back()->cables().size());
    stack.undo();
    REQUIRE(to.forwardedPorts().outlets().size() == 2);
    REQUIRE(in.cables().size() == 1);
    CHECK(to.forwardedPorts().outlets()[0]->cables() == in.cables());
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Scripts add, rename and remove ports and order cables", "[nodal][js][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& stack = doc.context().document.commandStack();
    auto& nodal = add_nodal(doc);

    QJSEngine engine;
    engine.globalObject().setProperty("Editor", engine.newQObject(new JS::EditJsContext));
    QJSEngine::setObjectOwnership(&nodal, QJSEngine::CppOwnership);
    engine.globalObject().setProperty("nodal", engine.newQObject(&nodal));
    auto run = [&](const char* code) {
      const auto r = engine.evaluate(QString::fromUtf8(code));
      INFO(r.toString().toStdString());
      CHECK_FALSE(r.isError());
      return r;
    };

    run("var keys = Editor.addPort(nodal, true, 'midi', 'keys');");
    REQUIRE(nodal.inlets().size() == 2);
    CHECK(nodal.inlets()[1]->name() == "keys");
    CHECK(nodal.inlets()[1]->type() == PortType::Midi);
    run("Editor.setName(keys, 'notes');");
    CHECK(nodal.inlets()[1]->name() == "notes");
    stack.undo();
    CHECK(nodal.inlets()[1]->name() == "keys");
    run("Editor.remove(keys);");
    CHECK(nodal.inlets().size() == 1);
    stack.undo();
    CHECK(nodal.inlets().size() == 2);

    // The port of the process itself, an unknown type
    QJSEngine::setObjectOwnership(nodal.inlets()[0], QJSEngine::CppOwnership);
    engine.globalObject().setProperty("audio", engine.newQObject(nodal.inlets()[0]));
    (void)engine.evaluate("Editor.remove(audio);");
    (void)engine.evaluate("Editor.addPort(nodal, true, 'smell', 'x');");
    CHECK(nodal.inlets().size() == 2);

    auto& a = *add_port(doc, nodal, false, PortType::Midi, "a");
    auto& b = *add_port(doc, nodal, false, PortType::Midi, "b");
    auto& other = add_nodal(doc);
    auto& in = *add_port(doc, other, true, PortType::Midi, "in");
    auto& ca = cable(doc, a, in);
    auto& cb = cable(doc, b, in);
    auto expose = [&](const char* name, QObject* o) {
      QJSEngine::setObjectOwnership(o, QJSEngine::CppOwnership);
      engine.globalObject().setProperty(name, engine.newQObject(o));
    };
    expose("inlet", &in);
    expose("ca", &ca);
    expose("cb", &cb);
    run("Editor.orderCables(inlet, [cb, ca]);");
    CHECK(cb.order() < ca.order());
    CHECK(ca.order() < 0);
    stack.undo();
    CHECK(ca.order() == 0);
    CHECK(cb.order() == 0);
  });
}
#endif

TEST_CASE("Bypassing a Nodal process lets its ports through by type", "[nodal][bypass][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& nodal = add_nodal(doc);
    // Not in the same order on both sides
    auto& audio_in = *add_port(doc, nodal, true, PortType::Audio);
    auto& midi_in = *add_port(doc, nodal, true, PortType::Midi);
    auto& value_in = *add_port(doc, nodal, true, PortType::Message);
    auto& value_out = *add_port(doc, nodal, false, PortType::Message);
    auto& midi_out = *add_port(doc, nodal, false, PortType::Midi);
    auto& audio_out = *add_port(doc, nodal, false, PortType::Audio);
    auto in = nodal.portsNode(true);
    auto out = nodal.portsNode(false);

    struct
    {
      const char* effect;
      PortType type;
      Process::Port &in, &out;
    } ways[]{
        {audio_math, PortType::Audio, audio_in, audio_out},
        {chord, PortType::Midi, midi_in, midi_out},
        {value_math, PortType::Message, value_in, value_out}};
    for(auto& w : ways)
    {
      auto& fx = add_child(doc, nodal, w.effect);
      for(auto inl : fx.inlets())
        if(auto c = qobject_cast<Process::ControlInlet*>(inl);
           c && c->name().startsWith("Expr"))
          c->setValue(
              w.type == PortType::Message
                  ? std::string{"x + 1"}
                  : std::string{"for (var i := 0; i < x[]; i += 1) { out[i] := x[i] / 2; }"});
      cable(doc, *in->find(w.in.id()), first_in(fx, w.type));
      cable(doc, first_out(fx, w.type), *out->find(w.out.id()));
    }

    const bool from_start = GENERATE_COPY(false, true);
    CAPTURE(from_start);
    CommandDispatcher<> disp{doc.context().commandStack};
    const auto set = [&](Process::NodeState s) {
      disp.submit(new Process::SetNodeState{nodal, s});
    };
    if(from_start)
      set(Process::NodeState::Bypassed);

    Played play{doc};
    auto src = play.add<source_node>();
    for(auto& w : ways)
      play.feed(src, safe_cast<const Process::Inlet&>(w.in));
    auto audio = play.probe(safe_cast<const Process::Outlet&>(audio_out));
    auto midi = play.probe(safe_cast<const Process::Outlet&>(midi_out));
    auto value = play.probe(safe_cast<const Process::Outlet&>(value_out));
    src->level = 0.5;

    // The audio level and the value heard for 4, and the notes that start
    struct heard
    {
      double level;
      std::vector<float> values;
      std::size_t notes;
    };
    const auto send = [&] {
      midi->notes.clear();
      src->next_midi.push_back(on(60, 100));
      play.buffers(1);
      value->values.clear();
      src->next_values.emplace_back(4.f, 37);
      play.buffers(1);
      heard h{audio->samples.back(), {}, 0};
      for(auto& [v, t] : value->values)
        h.values.push_back(v);
      for(auto& n : midi->notes)
        h.notes += n.on;
      return h;
    };
    const auto check_bypassed = [&] {
      const auto h = send();
      CHECK(h.level == 0.5);
      CHECK(h.values == std::vector{4.f});
      CHECK(h.notes == 1);
      REQUIRE(!midi->notes.empty());
      CHECK(midi->notes.back().pitch == 60);
    };
    const auto check_running = [&] {
      const auto h = send();
      CHECK(h.level == 0.25);
      CHECK(h.values == std::vector{5.f});
      CHECK(h.notes > 1);
    };
    const auto held = [&](const Process::Port& p) {
      auto& o = *play.plug.context().setup.outlets.at(
          safe_cast<Process::Outlet*>(const_cast<Process::Port*>(&p))).second;
      return static_cast<ossia::midi_outlet&>(o).held.count();
    };

    play.buffers(20);
    if(!from_start)
    {
      check_running();
      set(Process::NodeState::Bypassed);
      play.sync();
      const auto from = audio->samples.size();
      play.buffers(20);
      // No jump from one level to the other, nothing held
      for(std::size_t i = from; i < audio->samples.size(); i++)
        REQUIRE(std::abs(audio->samples[i] - audio->samples[i - 1]) < 0.01);
      CHECK(held(midi_out) == 0);
    }
    check_bypassed();
    CHECK(held(midi_out) == 1);

    // Its ports change: the first ones of each type are still those
    {
      auto& more = *add_port(doc, nodal, true, PortType::Audio);
      play.sync();
      play.buffers(20);
      check_bypassed();
      doc.context().document.commandStack().undo();
      (void)more;
      play.sync();
      play.buffers(20);
      check_bypassed();
    }

    set(Process::NodeState::On);
    play.sync();
    const auto from = audio->samples.size();
    play.buffers(20);
    for(std::size_t i = from; i < audio->samples.size(); i++)
      REQUIRE(std::abs(audio->samples[i] - audio->samples[i - 1]) < 0.01);
    CHECK(held(midi_out) == 0);
    check_running();

    set(Process::NodeState::Muted);
    play.sync();
    play.buffers(20);
    const auto h = send();
    CHECK(h.level == 0.);
    CHECK(h.values.empty());
    CHECK(h.notes == 0);
  });
}

TEST_CASE("A Nodal process in a bypassed one gives nothing", "[nodal][bypass][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto& outer = add_nodal(doc);
    auto& inner = safe_cast<Nodal::Model&>(
        add_child(doc, outer, "f5678806-c431-45c5-ae3a-fae5183380fb"));
    auto& in = *add_port(doc, inner, true, PortType::Audio);
    auto& out = *add_port(doc, inner, false, PortType::Audio);
    cable(
        doc, *inner.portsNode(true)->find(in.id()),
        *inner.portsNode(false)->find(out.id()));

    Played play{doc};
    auto src = play.add<source_node>();
    play.feed(src, safe_cast<const Process::Inlet&>(in));
    auto audio = play.probe(safe_cast<const Process::Outlet&>(out));
    src->level = 0.5;
    play.buffers(4);
    CHECK(audio->samples.back() == 0.5);

    CommandDispatcher<> disp{doc.context().commandStack};
    using enum Process::NodeState;
    // Whatever its own state
    for(auto own : {On, Bypassed})
    {
      if(own == Bypassed)
      {
        disp.submit(new Process::SetNodeState{inner, own});
        play.sync();
        play.buffers(20);
        CHECK(audio->samples.back() == 0.5);
      }
      disp.submit(new Process::SetNodeState{outer, Bypassed});
      play.sync();
      play.buffers(20);
      CHECK(audio->samples.back() == 0.);
      disp.submit(new Process::SetNodeState{outer, On});
      play.sync();
      play.buffers(20);
      CHECK(audio->samples.back() == 0.5);
    }
  });
}

TEST_CASE("A bypassed scenario sends no MIDI out of its intervals", "[forward][bypass][exec][app]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto n = make_nested(doc);
    n.midi->outlet->setPropagate(true);
    Played play{doc};
    auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
    const int r = play.rate();
    CommandDispatcher<> disp{doc.context().commandStack};

    SECTION("a note that plays is stopped")
    {
      play.buffers((r / 5) / Played::buffer);
      REQUIRE(base->notes.size() == 1);
      disp.submit(new Process::SetNodeState{*n.inner, Process::NodeState::Bypassed});
      play.sync();
      play.buffers(4);
      REQUIRE(base->notes.size() >= 2);
      for(std::size_t i = 1; i < base->notes.size(); i++)
        CHECK(base->notes[i] == note{base->notes[i].date, false, 60});
      auto& root = static_cast<ossia::midi_outlet&>(play.base_out(ossia::midi_port::which));
      CHECK(root.held.empty());
    }
    SECTION("and none starts")
    {
      disp.submit(new Process::SetNodeState{*n.inner, Process::NodeState::Bypassed});
      play.sync();
      play.buffers(100);
      CHECK(base->notes.empty());
    }
    SECTION("nor out of the scenario around")
    {
      disp.submit(new Process::SetNodeState{*n.outer, Process::NodeState::Bypassed});
      play.sync();
      play.buffers(100);
      CHECK(base->notes.empty());
    }
  });
}
