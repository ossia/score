// The note rack as a process: its pads edited through commands, saved, copied,
// and played by the engine in a document.

#include "AllocCounter.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Nodal/Process.hpp>

#include <score/tools/GainScale.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>

#include <NoteRack/Execution.hpp>
#include <NoteRack/PadEvents.hpp>
#include <NoteRack/PadPorts.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/NoteRack.hpp>

#include <algorithm>
#include <cmath>
#include <span>

using namespace NoteRack;
using namespace score::test::rack;
using Catch::Approx;

namespace
{
auto& cables(const score::Document& doc)
{
  return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).cables;
}

Process::Cable&
cable(score::Document& doc, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  const auto id = getStrongId(model.cables);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, id, Process::CableType::ImmediateGlutton, from, to});
  return model.cables.at(id);
}

std::vector<std::pair<int32_t, int32_t>> outletsOf(const Model& m)
{
  std::vector<std::pair<int32_t, int32_t>> res;
  for(auto o : m.outletList().outlets())
    res.emplace_back(o->id().val(), m.outletList().padOf(*o));
  return res;
}

void check_same(const Model& a, const Model& b)
{
  CHECK(a.pads() == b.pads());
  CHECK(a.gate() == b.gate());
  CHECK(outletsOf(a) == outletsOf(b));
  REQUIRE(a.nodes.size() == b.nodes.size());
  for(auto& p : a.pads())
  {
    REQUIRE(bool(a.graph(p)) == bool(b.graph(p)));
    if(a.graph(p))
      CHECK(a.graph(p)->concreteKey() == b.graph(p)->concreteKey());
  }
}

Model& rack_in(score::Document& doc, const Id<Process::ProcessModel>& id)
{
  auto to = qobject_cast<Model*>(&score::test::base_interval(doc).processes.at(id));
  REQUIRE(to);
  return *to;
}

template <typename F>
void in_document(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    f(ctx, *doc, make_rack(*doc));
  });
}

//! A value in each buffer, whatever the notes.
const auto counter = QStringLiteral(R"_(import Score
Script {
  ValueOutlet { id: out; objectName: "out" }
  property int n: 0
  tick: function(token, state) { out.value = ++n; }
})_");

//! What it gets last in a buffer, at once.
const auto relay = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: in1; objectName: "in" }
  ValueOutlet { id: out; objectName: "out" }
  tick: function(token, state) {
    if(in1.values.length > 0) out.value = in1.values[in1.values.length - 1].value;
  }
})_");

const Process::Outlet&
eventOf(const Model& m, int32_t pad, ossia::rack_event kind)
{
  const auto graph = qobject_cast<const Nodal::Model*>(m.graph(*m.pad(pad)));
  REQUIRE(graph);
  const auto port = eventPorts(*graph)[int(kind)];
  REQUIRE(port);
  const auto inner = qobject_cast<const Process::Outlet*>(graph->innerPort(*port));
  REQUIRE(inner);
  return *inner;
}

//! The first sample from there at which it is heard.
int64_t first(const std::vector<double>& v, int64_t from = 0)
{
  for(std::size_t i = from; i < v.size(); i++)
    if(std::abs(v[i]) > 1e-6)
      return i;
  return -1;
}
}

TEST_CASE("Note rack: pads are edited through commands", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    CHECK(m.inlets().size() == 1);
    CHECK(m.outlets().empty());

    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, echo, dc);
    const auto c = addPad(m, 0, 40, dc);
    REQUIRE(a != 0);
    REQUIRE(b != 0);
    REQUIRE(c != 0);
    REQUIRE(m.pads().size() == 3);
    CHECK(m.pads()[0].id == c);
    CHECK_FALSE(m.graph(*m.pad(c)));

    // One main outlet for each type of what the pads make.
    auto& outs = m.outletList();
    CHECK(m.outlets().size() == 3);
    REQUIRE(outs.main(PortType::Audio));
    REQUIRE(outs.main(PortType::Midi));
    REQUIRE(outs.main(PortType::Message));
    CHECK(outs.main(PortType::Audio)->propagate());

    // The process gets the notes of the pad, and what it makes comes out.
    const auto graph = qobject_cast<Nodal::Model*>(m.graph(*m.pad(a)));
    REQUIRE(graph);
    const auto ports = padPorts(*graph);
    REQUIRE(ports.notes);
    CHECK(ports.of(PortType::Audio).size() == 1);
    CHECK(ports.of(PortType::Message).size() == 1);
    REQUIRE(m.pad(a)->source);
    CHECK(graph->nodes.find(*m.pad(a)->source) != graph->nodes.end());
    CHECK(cables(doc).size() == 5);

    SECTION("undone and redone")
    {
      const auto pads = m.pads();
      const auto outlets = outletsOf(m);
      const auto count = cables(doc).size();
      // The rack goes too, and another comes back.
      const auto id = m.id();
      while(stack.canUndo())
        stack.undo();
      while(stack.canRedo())
        stack.redo();
      auto& again = rack_in(doc, id);
      CHECK(again.pads() == pads);
      CHECK(outletsOf(again) == outlets);
      CHECK(cables(doc).size() == count);
    }
    SECTION("removed, with their cuts")
    {
      auto p = *m.pad(b);
      p.cuts = {a, c};
      setPad(m, p, dc);
      const auto pads = m.pads();
      removePad(m, a, dc);
      CHECK(m.pads().size() == 2);
      CHECK(m.pad(b)->cuts == std::vector{c});
      CHECK(m.nodes.size() == 1);
      CHECK_FALSE(outs.main(PortType::Audio));
      stack.undo();
      CHECK(m.pads() == pads);
      REQUIRE(m.graph(*m.pad(a)));
      CHECK(outs.main(PortType::Audio));
      // Its number is not given to another.
      stack.redo();
      CHECK(addPad(m, -1, 50, dc) != a);
    }
    SECTION("what is set on an outlet is there after an undo")
    {
      auto audio = [&] { return qobject_cast<Process::AudioOutlet*>(outs.main(PortType::Audio)); };
      REQUIRE(audio());
      audio()->setGain(0.25);
      removePad(m, a, dc);
      stack.undo();
      REQUIRE(audio());
      CHECK(audio()->gain() == 0.25);
      audio()->setGain(1.);
      removePad(m, a, dc);
      CHECK_FALSE(audio());
    }
    SECTION("their notes exchanged")
    {
      swapNotes(m, a, b, dc);
      CHECK(m.pad(a)->note == 38);
      CHECK(m.pad(b)->note == 36);
      stack.undo();
      CHECK(m.pad(a)->note == 36);
      CHECK(m.pad(b)->note == 38);
    }
    SECTION("a process put in an empty pad")
    {
      REQUIRE(insertInPad(m, c, js_key, bell(1.), dc));
      REQUIRE(m.graph(*m.pad(c)));
      stack.undo();
      CHECK_FALSE(m.graph(*m.pad(c)));
      CHECK(m.nodes.size() == 2);
    }
  });
}

TEST_CASE("Note rack: a pad without processes is off in the picture", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    using Cells = Scenario::CellGrid;
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPad(m, -1, 38, js_key, bell(0.5), dc);
    const auto lit = [&] {
      return ossia::count_if(
          m.cellGrid().cells, [](auto& c) { return c.state == Cells::On; });
    };
    REQUIRE(lit() == 2);

    auto graph = qobject_cast<Nodal::Model*>(m.graph(*m.pad(a)));
    REQUIRE(graph);
    int changes = 0;
    QObject watch;
    m.onCellGridChanged(watch, [&] { changes++; });

    auto& process = graph->nodes.at(*m.pad(a)->source);
    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::RemoveChildProcess{*graph, process});
    REQUIRE(m.graph(*m.pad(a)));
    REQUIRE(m.isEmpty(*m.pad(a)));
    CHECK(lit() == 1);
    CHECK(changes > 0);

    changes = 0;
    doc.commandStack().undo();
    CHECK(lit() == 2);
    CHECK(changes > 0);
  });
}

TEST_CASE("Note rack: outlets of a pad keep their cables", "[noterack][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    auto& other = make_rack(doc);
    REQUIRE(addPad(other, -1, 36, js_key, echo, dc));
    const auto a = addPad(m, -1, 36, js_key, echo, dc);
    const auto b = addPad(m, -1, 37, js_key, echo, dc);
    auto& outs = m.outletList();

    addPadOutlet(m, b, PortType::Midi, dc);
    addPadOutlet(m, a, PortType::Midi, dc);
    REQUIRE(outs.own(a, PortType::Midi));
    REQUIRE(outs.own(b, PortType::Midi));
    CHECK(outs.of(a, PortType::Midi) == outs.own(a, PortType::Midi));
    const auto id = outs.own(a, PortType::Midi)->id();
    CHECK(id != outs.own(b, PortType::Midi)->id());
    // The main one, then in the order of the pads.
    CHECK(
        outletsOf(m)
        == std::vector<std::pair<int32_t, int32_t>>{
            {Outlets::mainId(PortType::Midi).val(), 0},
            {id.val(), a},
            {outs.own(b, PortType::Midi)->id().val(), b}});

    const auto wired = cable(doc, *outs.own(a, PortType::Midi), *other.inlet).id();
    const auto main = cable(doc, *outs.main(PortType::Midi), *other.inlet).id();
    const auto connected = [&](score::Document& d, const Model& m) {
      auto& all = cables(d);
      REQUIRE(all.find(wired) != all.end());
      REQUIRE(all.find(main) != all.end());
      auto own = m.outletList().own(a, PortType::Midi);
      REQUIRE(own);
      CHECK(own->id() == id);
      CHECK(&all.at(wired).source().find(d.context()) == own);
      CHECK(
          &all.at(main).source().find(d.context())
          == m.outletList().main(PortType::Midi));
      CHECK(own->cables().size() == 1);
    };
    connected(doc, m);

    removePadOutlet(m, a, PortType::Midi, dc);
    CHECK_FALSE(outs.own(a, PortType::Midi));
    CHECK(cables(doc).find(wired) == cables(doc).end());
    stack.undo();
    connected(doc, m);

    removePad(m, a, dc);
    CHECK_FALSE(outs.own(a, PortType::Midi));
    stack.undo();
    connected(doc, m);

    // A main outlet that comes later has a number of its own.
    REQUIRE(insertInPad(m, a, js_key, bell(1.), dc));
    REQUIRE(m.outlets().size() == 5);
    for(auto o : m.outlets())
      CHECK(
          ossia::count_if(m.outlets(), [&](auto p) { return p->id() == o->id(); }) == 1);
    stack.undo();
    connected(doc, m);

    // A main outlet with a cable stays, though nothing goes through it.
    removePad(m, a, dc);
    removePad(m, b, dc);
    CHECK(outs.main(PortType::Midi));
    CHECK(cables(doc).find(main) != cables(doc).end());
    stack.undo();
    stack.undo();
    connected(doc, m);

    for(auto* copy :
        {score::test::reload_via_bytes(ctx, doc),
         score::test::reload_via_json(ctx, doc)})
    {
      REQUIRE(copy);
      auto& to = rack_in(*copy, m.id());
      check_same(m, to);
      connected(*copy, to);
      // The loaded one is edited like the other.
      const auto c = addPad(to, -1, 60, js_key, echo, copy->context());
      addPadOutlet(to, c, PortType::Midi, copy->context());
      CHECK(to.outletList().own(c, PortType::Midi)->id() != id);
    }
  });
}

TEST_CASE("Note rack: a file with more than 0 dB is read as 0 dB", "[noterack][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    const auto a = addPad(m, -1, 36, doc.context());
    Pad p = *m.pad(a);
    p.volume = 0.25f;
    setPad(m, p, doc.context());
    auto json = score::test::save_as_json(doc);
    REQUIRE(json.count("\"Volume\":0.25") == 1);
    json.replace("\"Volume\":0.25", "\"Volume\":4.0");
    auto copy = score::test::load_json(ctx, json);
    REQUIRE(copy);
    CHECK(rack_in(*copy, m.id()).pad(a)->volume == 1.f);
  });
}

TEST_CASE("Note rack: everything is saved", "[noterack][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 42, dc);
    Pad p = *m.pad(a);
    p.cuts = {b};
    p.name = "Kick";
    p.color = *score::ColorRef::ColorFromString("Base1");
    p.pan = -0.5f;
    p.volume = 0.25f;
    p.sends = 72;
    p.notesAbove = 11;
    p.gate = Gate::Toggle;
    p.mute = p.solo = p.cutsItself = p.runsFreely = true;
    p.backTo = 3.5f;
    setPad(m, p, dc);
    REQUIRE(*m.pad(a) == p);
    CommandDispatcher<>{dc.commandStack}.submit(new SetGate{m, Gate::Toggle});
    addPadOutlet(m, a, PortType::Audio, dc);

    for(auto* copy :
        {score::test::reload_via_bytes(ctx, doc),
         score::test::reload_via_json(ctx, doc)})
    {
      REQUIRE(copy);
      check_same(m, rack_in(*copy, m.id()));
      CHECK(cables(*copy).size() == cables(doc).size());
    }

    const auto preset = m.savePreset();
    CHECK(preset.data.contains(R"("Gate":"Toggle")"));
    auto& other = make_rack(doc);
    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::LoadHostPreset{other, preset, dc});
    check_same(m, other);
    CHECK(cables(doc).size() == 6);
    doc.commandStack().undo();
    CHECK(other.pads().empty());
    CHECK(other.outlets().empty());
    CHECK(other.nodes.empty());
    doc.commandStack().redo();
    check_same(m, other);
  });
}

TEST_CASE("Note rack: pads are copied and pasted", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, echo, dc);
    const auto c = addPad(m, -1, 40, dc);
    auto p = *m.pad(a);
    p.cuts = {b, c};
    setPad(m, p, dc);

    const auto copy = copyPads(m, {a, b}, dc);
    const auto pasted = pastePads(m, 1, copy, dc);
    REQUIRE(pasted.size() == 2);
    REQUIRE(m.pads().size() == 5);
    CHECK(m.pads()[1].id == pasted[0]);
    CHECK(m.pads()[2].id == pasted[1]);
    // Free notes; it cuts the one it was copied with, and the other one still
    CHECK(m.pads()[1].note == 37);
    CHECK(m.pads()[2].note == 39);
    CHECK(m.pads()[1].cuts == std::vector{pasted[1], c});
    REQUIRE(m.graph(m.pads()[1]));
    CHECK(m.graph(m.pads()[1]) != m.graph(*m.pad(a)));
    CHECK(m.nodes.size() == 4);
    CHECK(cables(doc).size() == 10);
    doc.commandStack().undo();
    CHECK(m.pads().size() == 3);
    CHECK(m.nodes.size() == 2);
    CHECK(cables(doc).size() == 5);
    doc.commandStack().redo();
    CHECK(m.pads().size() == 5);

    auto& other = make_rack(doc);
    REQUIRE(pastePads(other, -1, copy, dc).size() == 2);
    CHECK(other.pads()[0].note == 36);
    CHECK(other.pads()[0].cuts == std::vector{other.pads()[1].id});
    CHECK(other.outletList().main(PortType::Audio));

    CHECK(pastePads(other, -1, "nothing", dc).empty());
    CHECK(pastePads(other, -1, "{\"Pads\":3}", dc).empty());
  });
}

TEST_CASE("Note rack: a pad that is cut and pasted has its outlets again", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, echo, dc);
    auto p = *m.pad(a);
    p.cuts = {b};
    p.name = "Kick";
    setPad(m, p, dc);
    addPadOutlet(m, a, PortType::Audio, dc);
    const auto own = [&](int32_t id) {
      return qobject_cast<Process::AudioOutlet*>(m.outletList().own(id, PortType::Audio));
    };
    REQUIRE(own(a));
    own(a)->setGain(0.25);
    const auto name = own(a)->name();

    const auto copy = copyPads(m, {a}, dc);
    const auto before = m.outlets().size();
    removePad(m, a, dc);
    REQUIRE(m.outletList().own(b).empty());
    const auto count = m.outlets().size();
    const auto pasted = pastePads(m, 0, copy, dc);
    REQUIRE(pasted.size() == 1);
    CHECK(m.pad(pasted[0])->note == 36);
    CHECK(m.pad(pasted[0])->cuts == std::vector{b});
    REQUIRE(own(pasted[0]));
    CHECK(m.outlets().size() == before);
    CHECK(own(pasted[0])->name() == name);
    CHECK(own(pasted[0])->gain() == 0.25);

    // It is still named after the pad
    auto q = *m.pad(pasted[0]);
    q.name = "Snare";
    setPad(m, q, dc);
    CHECK(own(pasted[0])->name().startsWith("Snare"));
    doc.commandStack().undo();

    doc.commandStack().undo();
    CHECK(m.outlets().size() == count);
    CHECK(m.pads().size() == 1);
    doc.commandStack().redo();
    REQUIRE(own(pasted[0]));
    CHECK(own(pasted[0])->gain() == 0.25);

    // Beside the first one: each has its own
    const auto twice = pastePads(m, -1, copy, dc);
    REQUIRE(twice.size() == 1);
    REQUIRE(own(twice[0]));
    CHECK(own(twice[0])->id() != own(pasted[0])->id());
  });
}

TEST_CASE("Note rack: the preset of a pad is one of a rack too", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPad(m, -1, 38, dc);
    auto p = *m.pad(a);
    p.name = "Snare";
    setPad(m, p, dc);

    const auto preset = savePad(m, a, dc);
    CHECK(isPadPreset(preset));
    CHECK(preset.name == "Snare");
    CHECK_FALSE(isPadPreset(m.savePreset()));
    CHECK(savePad(m, 100, dc).data.isEmpty());

    auto& other = make_rack(doc);
    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::LoadHostPreset{other, preset, dc});
    REQUIRE(other.pads().size() == 1);
    CHECK(other.pads()[0].name == "Snare");
    CHECK(other.nodes.size() == 1);
    doc.commandStack().undo();
    CHECK(other.pads().empty());
    CHECK(other.nodes.empty());
  });
}

TEST_CASE("Note rack: pads play, and cut each other", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.25), dc);
    auto p = *m.pad(b);
    p.cuts = {a};
    setPad(m, p, dc);

    player r{doc, m};
    auto& audio = r.main(PortType::Audio).audio;
    auto& values = r.main(PortType::Message).values;
    r.run(2);
    CHECK(first(audio) == -1);

    // On its sample, without a ramp.
    r.on(36, 100, 90);
    r.off(36, 150);
    const auto hit = r.frames + 100;
    r.run(2);
    CHECK(first(audio) == hit);
    CHECK(audio[hit] == Approx(0.5));
    // It goes on once the note is released.
    CHECK(audio[r.frames - 1] == Approx(0.5));
    REQUIRE(!values.empty());
    CHECK(ossia::convert<int>(values.back().second) == 90);
    CHECK(values.back().first == hit);

    r.on(38, 50);
    const auto cut = r.frames + 50;
    r.run(4);
    CHECK(audio[cut - 1] == Approx(0.5));
    CHECK(audio[cut] == Approx(0.75).margin(0.01));
    CHECK(audio[cut + int(r.st.sampleRate * 0.0025)] < 0.7);
    CHECK(audio[cut + int(r.st.sampleRate * 0.0025)] > 0.3);
    CHECK(audio[cut + int(r.st.sampleRate * 0.006)] == Approx(0.25));
  });
}

TEST_CASE("Note rack: a pad leaves the main outlet while it plays", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    REQUIRE(addPad(m, -1, 38, js_key, bell(0.25), dc));

    player r{doc, m};
    const auto& interval = *score::test::base_interval(doc).outlet;
    // Its number can be that of an outlet of the rack.
    std::vector<double> all;
    auto sink = std::make_shared<lambda_node<ossia::audio_inlet, ossia::value_outlet>>();
    sink->f = [&](ossia::audio_inlet& in, auto&, const auto&) {
      all.push_back(
          in->channels() > 0 && !in->channel(0).empty() ? in->channel(0).back() : 0.);
    };
    r.connect(interval, sink, sink->root_inputs()[0]);
    r.output_of(-1).node = sink;
    auto& main = r.main(PortType::Audio).audio;
    r.on(36);
    r.on(38);
    r.run(2);
    CHECK(main.back() == Approx(0.75));

    addPadOutlet(m, a, PortType::Audio, dc);
    const auto own = m.outletList().own(a, PortType::Audio);
    REQUIRE(own);
    r.sync();
    r.listen(*own);
    r.run(2);
    CHECK(main.back() == Approx(0.25));
    CHECK(r.of(own).audio.back() == Approx(0.5));
    // The interval gets both.
    CHECK(all.back() == Approx(0.75));

    const auto id = own->id().val();
    doc.commandStack().undo();
    r.sync();
    r.outputs.erase(id);
    r.run(2);
    CHECK(main.back() == Approx(0.75));
  });
}

TEST_CASE("Note rack: a type that comes into use while it plays", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    player r{doc, m};
    r.on(36);
    r.run(2);
    REQUIRE(insertInPad(m, a, js_key, echo, dc));
    REQUIRE(m.outletList().main(PortType::Midi));
    r.sync();
    r.listen(*m.outletList().main(PortType::Midi));
    r.run(1);
    // What plays goes on.
    CHECK(r.main(PortType::Audio).audio.back() == Approx(0.5));
    r.on(36);
    r.run(2);
    CHECK(r.main(PortType::Midi).count(0x90, 36) == 1);

    // And another pad.
    REQUIRE(addPad(m, -1, 40, js_key, bell(0.125), dc));
    r.sync();
    r.on(40);
    r.run(2);
    CHECK(r.main(PortType::Audio).audio.back() == Approx(0.625));
  });
}

TEST_CASE("Note rack: settings while it plays", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, echo, dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    player r{doc, m};
    auto& midi = r.main(PortType::Midi);
    auto& audio = r.main(PortType::Audio).audio;
    const auto edit = [&](int32_t pad, auto f) {
      auto p = *m.pad(pad);
      f(p);
      setPad(m, p, dc);
      r.sync();
    };

    // The end of a note goes where its start went.
    r.on(36);
    r.run(1);
    CHECK(midi.count(0x90, 36) == 1);
    edit(a, [](Pad& p) {
      p.note = 50;
      p.sends = 72;
    });
    r.off(36);
    r.run(1);
    CHECK(midi.count(0x80, 36) == 1);
    r.on(36);
    r.on(50);
    r.off(50, 20);
    r.run(2);
    CHECK(midi.count(0x90, 36) == 1);
    CHECK(midi.count(0x90, 72) == 1);
    CHECK(midi.count(0x80, 72) == 1);

    // Without a note of its own to send, it follows the one it answers to
    edit(a, [](Pad& p) { p.sends.reset(); });
    r.on(50);
    r.off(50, 20);
    r.run(2);
    CHECK(midi.count(0x90, 50) == 1);
    edit(a, [](Pad& p) { p.note = 52; });
    r.on(52);
    r.off(52, 20);
    r.run(2);
    CHECK(midi.count(0x90, 52) == 1);
    doc.commandStack().undo();
    CHECK(m.pad(a)->sentNote() == 50);
    doc.commandStack().redo();

    r.on(38);
    r.run(2);
    CHECK(audio.back() == Approx(0.5));
    // In decibels, up to 0
    edit(b, [](Pad& p) { p.volume = score::gainFromText("-12 dB").value(); });
    r.run(3);
    CHECK(audio.back() == Approx(0.5 * std::pow(10., -12. / 20.)));
    edit(b, [](Pad& p) { p.volume = 4.f; });
    r.run(3);
    CHECK(audio.back() == Approx(0.5));
    edit(b, [](Pad& p) { p.volume = 0.5f; });
    r.run(3);
    CHECK(audio.back() == Approx(0.25));

    // Silent at once, tail included.
    edit(b, [](Pad& p) { p.mute = true; });
    r.run(3);
    CHECK(audio.back() == 0.);
    r.on(38);
    r.run(2);
    CHECK(audio.back() == 0.);
    doc.commandStack().undo();
    r.sync();
    r.on(38);
    r.run(2);
    CHECK(audio.back() == Approx(0.25));

    edit(a, [](Pad& p) { p.solo = true; });
    r.run(3);
    CHECK(audio.back() == 0.);
  });
}

TEST_CASE("Note rack: a pad removed while it sounds fades", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    REQUIRE(addPad(m, -1, 38, js_key, bell(0.25), dc));
    REQUIRE(addPad(m, -1, 39, js_key, echo, dc));
    player r{doc, m};
    auto& audio = r.main(PortType::Audio).audio;
    r.on(36);
    r.run(2);
    removePad(m, a, dc);
    r.sync();
    const auto at = r.frames;
    r.run(1);
    // An edit that comes meanwhile does not cut the fade.
    REQUIRE(addPad(m, 0, 41, js_key, bell(1.), dc));
    r.sync();
    r.run(2);
    CHECK(audio[at] == Approx(0.5).margin(0.01));
    const auto rate = r.st.sampleRate;
    for(int i = 1; i < int(rate * 0.005); i++)
    {
      INFO(i);
      CHECK(audio[at + i] == Approx(0.5 * (1. - i / (rate * 0.005))).margin(0.01));
    }
    CHECK(audio.back() == 0.);

    // The mixes it had are gone after a while, the others still play.
    QDeadlineTimer wait{400};
    while(!wait.hasExpired())
      r.sync();
    r.on(38);
    r.run(2);
    CHECK(audio.back() == Approx(0.25));
    doc.commandStack().undo();
    doc.commandStack().undo();
    r.sync();
    r.on(36);
    r.run(2);
    CHECK(audio.back() == Approx(0.75));
  });
}

TEST_CASE("Note rack: toggled, a pad holds its notes and its sound", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, echo, dc);
    // Plays without any note
    const auto b = addPad(m, -1, 38, js_key, QStringLiteral(R"_(import Score
Script {
  AudioOutlet { id: out; objectName: "out" }
  tick: function(token, state) {
    var b = new Array(state.timings(token).length).fill(0.5);
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_"), dc);
    // From the rack for one, its own for the other
    CommandDispatcher<>{dc.commandStack}.submit(new SetGate{m, Gate::Toggle});
    auto p = *m.pad(b);
    p.gate = Gate::Toggle;
    setPad(m, p, dc);

    player r{doc, m};
    auto& midi = r.main(PortType::Midi);
    auto& audio = r.main(PortType::Audio).audio;
    // What the script sends is at the start of the buffer
    const auto hit = [&](int note) {
      r.on(note);
      r.off(note, 20);
      r.run(3);
    };
    hit(36);
    CHECK(midi.count(0x90, 36) == 1);
    CHECK(midi.count(0x80, 36) == 0);
    hit(36);
    CHECK(midi.count(0x90, 36) == 1);
    CHECK(midi.count(0x80, 36) == 1);

    CHECK(audio.back() == 0.);
    hit(38);
    CHECK(audio.back() == Approx(0.5));
    hit(38);
    CHECK(audio.back() == 0.);

    // The rack says otherwise while it holds
    hit(36);
    CHECK(midi.count(0x80, 36) == 1);
    doc.commandStack().undo();
    doc.commandStack().undo();
    REQUIRE(m.gate() == Gate::Hold);
    r.sync();
    r.run(1);
    CHECK(midi.count(0x80, 36) == 2);
    hit(36);
    CHECK(midi.count(0x80, 36) == 3);
  });
}

TEST_CASE("Note rack: held, only what takes no note ends with the key", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto noise = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: gate; objectName: "gate" }
  AudioOutlet { id: out; objectName: "out" }
  tick: function(token, state) {
    var b = new Array(state.timings(token).length).fill(0.5);
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_");
    addPad(m, -1, 36, js_key, noise, dc);
    // As a sampler: it rings whatever the end of the note
    addPad(m, -1, 38, js_key, bell(0.25), dc);
    // It is told of the end: what it does then is its own
    const auto told = addPad(m, -1, 40, js_key, noise, dc);
    cable(
        doc, eventOf(m, told, ossia::rack_event::gate),
        *m.graph(*m.pad(told))->asHost()->childProcesses().at(*m.pad(told)->source)
             .inlets().front());
    // What only looks at it decides nothing: a display, and one after another
    const auto watched = addPad(m, -1, 42, js_key, noise, dc);
    const auto look = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: in1; objectName: "in" }
  ValueOutlet { id: out1; objectName: "out" }
  tick: function(token, state) { out1.value = in1.value; }
})_");
    std::vector<const Process::ProcessModel*> displays;
    for(int i = 0; i < 2; i++)
    {
      Scenario::Command::Macro macro{new InsertInPadMacro, dc};
      displays.push_back(macro.createChildProcess(
          *m.graph(*m.pad(watched)), js_key, look, QPointF{}));
      macro.commit();
      REQUIRE(displays.back());
    }
    cable(
        doc, eventOf(m, watched, ossia::rack_event::gate), *displays[0]->inlets().front());
    cable(doc, *displays[0]->outlets().front(), *displays[1]->inlets().front());

    player r{doc, m};
    auto& audio = r.main(PortType::Audio).audio;
    const auto play = [&](int note) {
      r.on(note);
      r.run(3);
      const double held = audio.back();
      r.off(note);
      r.run(6);
      return std::pair{held, audio.back()};
    };
    CHECK(play(36) == std::pair{0.5, 0.});
    CHECK(play(38) == std::pair{0.25, 0.25});
    CHECK(play(40) == std::pair{0.75, 0.75});
    CHECK(play(42) == std::pair{1.25, 0.75});

    // Until it does something with it
    auto& acts = cable(
        doc, *displays[1]->outlets().front(),
        *m.graph(*m.pad(watched))->asHost()->childProcesses().at(*m.pad(watched)->source)
             .inlets().front());
    r.sync();
    CHECK(play(42) == std::pair{1.25, 1.25});

    // A cable that is off tells it nothing
    acts.setEnabled(false);
    r.sync();
    CHECK(play(42) == std::pair{1.25, 0.75});
    acts.setEnabled(true);
    r.sync();
    CHECK(play(42) == std::pair{1.25, 1.25});
  });
}

TEST_CASE("Note rack: values are held, toggled, or go back", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, counter, dc);
    auto p = *m.pad(a);
    p.backTo = -1;
    setPad(m, p, dc);

    player r{doc, m};
    auto& values = r.main(PortType::Message).values;
    r.run(4);
    CHECK(values.empty());
    r.on(36);
    r.run(3);
    CHECK(values.size() >= 3);
    r.off(36, 10);
    r.run(1);
    CHECK(ossia::convert<int>(values.back().second) == -1);
    auto count = values.size();
    r.run(3);
    CHECK(values.size() == count);

    p.gate = Gate::Toggle;
    p.backTo = ossia::value{};
    setPad(m, p, dc);
    r.sync();
    r.on(36);
    r.off(36, 10);
    r.run(4);
    CHECK(values.size() >= count + 4);
    r.on(36);
    r.off(36, 10);
    r.run(1);
    count = values.size();
    CHECK(ossia::convert<int>(values.back().second) != -1);
    r.run(3);
    CHECK(values.size() == count);
  });
}

TEST_CASE("Note rack: nothing is left of the last time it played", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPadOutlet(m, a, PortType::Message, dc);
    for(int i = 0; i < 2; i++)
    {
      player r{doc, m};
      auto& audio = r.main(PortType::Audio).audio;
      r.run(3);
      CHECK(first(audio) == -1);
      r.on(36);
      r.run(2);
      CHECK(audio.back() == Approx(0.5));
      CHECK_FALSE(r.of(m.outletList().own(a, PortType::Message)).values.empty());
      CHECK(r.main(PortType::Message).values.empty());
      // Edited just before it stops: what was to come does not come after.
      removePad(m, a, dc);
      doc.commandStack().undo();
    }
  });
}

TEST_CASE("Note rack: what a closed pad has sends nothing", "[noterack][app]")
{
  ossia::net::generic_device dev{
      std::make_unique<ossia::net::multiplex_protocol>(), "dev"};
  auto& param
      = *ossia::net::create_node(dev, "/x").create_parameter(ossia::val_type::FLOAT);
  int got = 0;
  param.add_callback([&](const ossia::value&) { got++; });
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, counter, dc);
    // Without cables: one that has some does not write to its address.
    const auto add = [&](Process::ProcessModel& host) -> auto& {
      auto cmd
          = new Scenario::Command::AddChildProcess{host, js_key, counter, QPointF{}};
      const auto id = cmd->processId();
      CommandDispatcher<>{dc.commandStack}.submit(cmd);
      return host.asHost()->childProcesses().at(id);
    };
    auto& alone = add(m);
    auto& in_pad = add(*m.graph(*m.pad(a)));

    player r{doc, m};
    r.st.register_device(&dev);
    r.st.apply_device_changes();
    const auto address = [&](const Process::ProcessModel& p) -> auto& {
      auto out = r.plug.context().setup.outlets.find(p.outlets().front());
      REQUIRE(out != r.plug.context().setup.outlets.end());
      return out->second.second->address;
    };
    address(in_pad) = &param;
    r.run(4);
    CHECK(got == 0);
    r.on(36);
    r.run(3);
    CHECK(got >= 2);
    r.off(36);
    r.run(1);
    const int after = got;
    r.run(3);
    CHECK(got == after);

    // In no pad at all.
    address(in_pad) = {};
    address(alone) = &param;
    r.on(36);
    r.run(3);
    CHECK(got == after);
  });
}

#if defined(SCORE_TEST_FX)
TEST_CASE("Note rack: a document that plays one allocates nothing", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const Key midi_scale
        = Key::fromString(QString{"06b33b83-bb67-4f7a-9980-f5d66e4266c5"});
    for(int i = 0; i < 16; i++)
      REQUIRE(addPad(m, -1, 36 + i, midi_scale, {}, dc));
    auto pads = m.pads();
    for(auto& p : pads)
      p.sends = 60;
    for(int i = 0; i < 128; i++)
    {
      Pad p;
      p.id = 100 + i;
      p.note = i;
      p.cuts = {pads[i % 16].id};
      pads.push_back(p);
    }
    CommandDispatcher<>{dc.commandStack}.submit(new EditPads{m, pads});

    player r{doc, m};
    int got = 0;
    r.outputs.clear();
    r.connect<ossia::midi_inlet>(
        *m.outletList().main(PortType::Midi),
        [&](ossia::midi_inlet& in) { got += in->messages.size(); });
    r.pending.reserve(64);
    const auto play = [&](int count) {
      for(int k = 0; k < count; k++)
      {
        for(int i = 0; i < 4; i++)
        {
          r.on(36 + (k + i) % 16, 10 * i);
          r.off(36 + (k + i) % 16, 10 * i + 100);
        }
        r.run(1);
      }
    };
    play(500);
    const int before = got;
    int allocations{};
    {
      alloc_counter::scope s;
      play(500);
      allocations = s.allocations();
    }
    CHECK(allocations == 0);
    // Four starts of one pitch, which ends with the last of them.
    CHECK(got - before == 2500);
  });
}
#endif

TEST_CASE("Note rack: a pad that is added brings the storage of its notes", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addPad(m, -1, 36, js_key, echo, dc);
    player r{doc, m};
    r.run(2);
    for(int note : {37, 38, 39})
    {
      addPad(m, -1, note, js_key, echo, dc);
      r.sync();
      r.run(1);
      CHECK(score::test::prepared_merges(*r.g) == 1);
    }
  });
}

TEST_CASE("Note rack: a pad played from its view ends once its note has changed", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    dc.execTimer.start();
    player r{doc, m};
    r.sync();
    const auto open = [&](bool on) {
      return score::test::wait_until([&] {
        return m.lights().pads.size() == 1 && m.lights().pads[0].open == on;
      }, 3000);
    };
    r.run(1);
    REQUIRE(m.play(a, 100));
    r.sync();
    r.run(1);
    REQUIRE(open(true));

    auto pads = m.pads();
    pads[0].note = 37;
    CommandDispatcher<>{dc.commandStack}.submit(new EditPads{m, pads});
    r.sync();
    r.run(1);
    REQUIRE(m.play(a, 0));
    r.sync();
    r.run(1);
    CHECK(open(false));
  });
}

TEST_CASE("Note rack: a pad is played from its view, and lights up", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 36, js_key, bell(0.25), dc);
    CHECK(!m.play(a, 100));
    dc.execTimer.start();
    const auto commands = doc.commandStack().size();

    player r{doc, m};
    auto& audio = r.main(PortType::Audio).audio;
    auto& values = r.main(PortType::Message).values;
    r.sync();
    CHECK(m.isPlaying());
    const auto lit = [&] {
      std::vector<uint8_t> res;
      for(auto& light : m.lights().pads)
        res.push_back(light.hit);
      return res;
    };
    const auto lights = [&](std::vector<uint8_t> v) {
      return score::test::wait_until([&] { return lit() == v; }, 3000);
    };
    CHECK(lights({0, 0}));
    CHECK(!m.play(1234, 100));
    r.run(1);

    REQUIRE(m.play(b, 90));
    r.sync();
    const auto hit = r.frames;
    r.run(2);
    // From the start of the next buffer, and not the other pad of this note
    CHECK(first(audio) == hit);
    CHECK(audio[hit] == Approx(0.25));
    REQUIRE(values.size() == 1);
    CHECK(ossia::convert<int>(values.back().second) == 90);
    CHECK(lights({0, 255}));
    score::test::run_events_for(300);
    CHECK(lit() == std::vector<uint8_t>{0, 255});
    CHECK(m.lights().pads[1].open);

    REQUIRE(m.play(b, 0));
    r.sync();
    r.run(1);
    CHECK(lights({0, 0}));
    CHECK(doc.commandStack().size() == commands);

    // A short hit is seen too
    r.on(36, 10);
    r.off(36, 12);
    r.run(1);
    CHECK(score::test::wait_until([&] { return m.lights().pads[0].hit == 255; }, 3000));
    CHECK(lights({0, 0}));

    // One that no pad has shows for a while
    r.on(90, 10);
    r.off(90, 100);
    r.run(1);
    const auto missed = [&] { return m.lights().unanswered; };
    CHECK(score::test::wait_until([&] { return missed()[90] > 0; }, 3000));
    CHECK(missed()[91] == 0);
    CHECK(missed()[36] == 0);
    CHECK(score::test::wait_until([&] { return missed()[90] == 0; }, 3000));
  });
}

TEST_CASE("Note rack: a pad says what its notes do", "[noterack][app]")
{
  using enum ossia::rack_event;
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto graph = qobject_cast<Nodal::Model*>(m.graph(*m.pad(a)));
    REQUIRE(graph);
    QStringList names;
    for(auto port : graph->portsNode(true)->outlets())
      names << port->name();
    CHECK(
        names
        == QStringList{"MIDI In", "Note on", "Note off", "Note gate", "Note velocity"});
    CHECK(padPorts(*graph).notes == graph->userPortList().inlets().front());
    // The user can call them otherwise
    const auto renamed = eventPorts(*graph)[int(velocity)];
    REQUIRE(renamed);
    CommandDispatcher<>{dc.commandStack}.submit(
        graph->userPorts()->makeRename(*renamed, "Loudness"));
    CHECK(eventPorts(*graph)[int(velocity)] == renamed);

    const auto to = insertInPad(m, a, js_key, relay, dc);
    REQUIRE(to);
    auto& in = *to->inlets().front();
    player r{doc, m};
    const auto at = r.plug.context().setup.inlets.find(m.inlet.get());
    auto rack = std::dynamic_pointer_cast<ossia::note_rack_node>(at->second.first);
    REQUIRE(rack);
    const auto taken = [&] {
      std::vector<int> res;
      for(int k = 0; k < ossia::rack_event_count; k++)
        if(rack->pads().pads[0].pad->events[k])
          res.push_back(k);
      return res;
    };
    CHECK(taken().empty());

    // Cabled while it plays
    auto& velocity = eventOf(m, a, ossia::rack_event::velocity);
    cable(doc, velocity, in);
    r.sync();
    CHECK(taken() == std::vector{int(ossia::rack_event::velocity)});
    std::vector<std::pair<int64_t, float>> said;
    r.connect<ossia::value_inlet>(velocity, [&](ossia::value_inlet& in) {
      for(auto& v : in->get_data())
        said.emplace_back(r.frames + v.timestamp, ossia::convert<float>(v.value));
    });
    r.on(36, 10, 127);
    r.off(36, 20);
    r.on(36, 200, 0x40);
    const auto from = r.frames;
    r.run(1);
    REQUIRE(said.size() == 2);
    CHECK(said[0] == std::pair{from + 10, 1.f});
    CHECK(said[1].first == from + 200);
    CHECK(said[1].second == Approx(64 / 127.).margin(1e-4));
    // In the same buffer up to the end
    const auto& values = r.main(PortType::Message).values;
    CHECK(ossia::any_of(values, [](auto& v) {
      return ossia::convert<float>(v.second) == Approx(64 / 127.).margin(1e-4);
    }));

    doc.commandStack().undo();
    r.sync();
    CHECK(taken().empty());
    r.on(36, 10);
    r.run(1);
    CHECK(said.size() == 2);
  });
}

TEST_CASE("Note rack: the gate of a pad ends with it", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, relay, dc);
    auto& to = *m.graph(*m.pad(a))->asHost();
    auto& script = to.childProcesses().at(*m.pad(a)->source);
    auto& gate = eventOf(m, a, ossia::rack_event::gate);
    cable(doc, gate, *script.inlets().front());
    player r{doc, m};
    std::vector<bool> said;
    r.connect<ossia::value_inlet>(gate, [&](ossia::value_inlet& in) {
      for(auto& v : in->get_data())
        said.push_back(ossia::convert<bool>(v.value));
    });
    r.on(36, 10);
    r.run(2);
    CHECK(said == std::vector{true});
    auto p = *m.pad(a);
    SECTION("muted")
    {
      p.mute = true;
      setPad(m, p, dc);
      r.sync();
      r.run(2);
      CHECK(said == std::vector{true, false});
    }
    SECTION("removed")
    {
      removePad(m, a, dc);
      r.sync();
      r.run(2);
      CHECK(m.pads().empty());
    }
    SECTION("toggled")
    {
      r.off(36, 0);
      p.gate = Gate::Toggle;
      setPad(m, p, dc);
      r.sync();
      r.run(2);
      CHECK(said == std::vector{true});
      r.on(36, 10);
      r.off(36, 20);
      r.run(2);
      CHECK(said == std::vector{true, false});
    }
  });
}

//! Whatever the notes.
const auto constant = QStringLiteral(R"_(import Score
Script {
  AudioOutlet { id: out }
  tick: function(token, state) {
    var b = new Array(state.timings(token).length).fill(0.25);
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_");

TEST_CASE("Note rack: what propagates in a pad plays there", "[noterack][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto graph = qobject_cast<Nodal::Model*>(m.graph(*m.pad(a)));
    auto& source = graph->nodes.at(*m.pad(a)->source);
    auto& out = *padPorts(source).of(PortType::Audio).front();
    REQUIRE(out.cables().size() == 1);
    auto& to = out.cables().front().find(dc).sink().find(dc);
    const auto propagate = [&](bool on) {
      CommandDispatcher<>{dc.commandStack}.submit(new Process::SetPropagate{out, on});
    };
    const auto uncable = [&] {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
      CommandDispatcher<>{dc.commandStack}.submit(
          new Dataflow::RemoveCable{model, out.cables().front().find(dc)});
    };
    const auto levels = [](const std::vector<double>& heard, std::size_t from) {
      std::vector<double> res{heard.begin() + from, heard.end()};
      res.erase(std::unique(res.begin(), res.end()), res.end());
      return res;
    };
    propagate(true);
    CHECK_FALSE(Process::isPropagated(out));

    SECTION("with the cable, and without it")
    {
      player r{doc, m};
      r.on(36);
      r.run(8);
      auto& heard = r.main(PortType::Audio).audio;
      const auto from = heard.size() - 1;
      REQUIRE(heard.back() == Approx(0.5));
      const double level = heard.back();
      uncable();
      CHECK(Process::isPropagated(out));
      r.sync();
      r.run(8);
      cable(doc, out, to);
      r.sync();
      r.run(8);
      stack.undo();
      r.sync();
      r.run(8);
      stack.undo();
      r.sync();
      r.run(8);
      CHECK(levels(heard, from) == std::vector{level});

      uncable();
      propagate(false);
      r.sync();
      r.run(8);
      CHECK(heard.back() == 0.);
    }
    SECTION("with the cable turned off")
    {
      auto& c = out.cables().front().find(dc);
      player r{doc, m};
      r.on(36);
      r.run(8);
      auto& heard = r.main(PortType::Audio).audio;
      const auto from = heard.size() - 1;
      const double level = heard.back();
      REQUIRE(level == Approx(0.5));
      for(bool on : {false, true, false, true})
      {
        c.setEnabled(on);
        CHECK(Process::isPropagated(out) != on);
        r.sync();
        r.run(8);
      }
      CHECK(levels(heard, from) == std::vector{level});

      c.setEnabled(false);
      propagate(false);
      r.sync();
      r.run(8);
      CHECK(heard.back() == 0.);
    }
    SECTION("the outlet of the rack follows")
    {
      // A graph without an audio output
      const auto b = addPad(m, -1, 38, js_key, echo, dc);
      removePad(m, a, dc);
      REQUIRE(m.pad(b));
      REQUIRE(m.graph(*m.pad(b)));
      CHECK_FALSE(m.outletList().main(PortType::Audio));
      auto add = new Scenario::Command::AddChildProcess{
          *m.graph(*m.pad(b)), js_key, constant, QPointF{}};
      const auto id = add->processId();
      CommandDispatcher<>{dc.commandStack}.submit(add);
      auto& tone = *m.graph(*m.pad(b))->asHost()->childProcesses().at(id).outlets().front();
      const auto set = [&](bool on) {
        CommandDispatcher<>{dc.commandStack}.submit(new Process::SetPropagate{tone, on});
      };
      set(false);
      CHECK_FALSE(m.outletList().main(PortType::Audio));
      set(true);
      REQUIRE(m.outletList().main(PortType::Audio));
      const auto main = m.outletList().main(PortType::Audio)->id();
      stack.undo();
      CHECK_FALSE(m.outletList().main(PortType::Audio));

      player r{doc, m};
      r.on(38);
      r.run(4);
      stack.redo();
      r.sync();
      REQUIRE(m.outletList().main(PortType::Audio));
      CHECK(m.outletList().main(PortType::Audio)->id() == main);
      r.listen(*m.outletList().main(PortType::Audio));
      r.on(38);
      r.run(8);
      CHECK(r.main(PortType::Audio).audio.back() == Approx(0.25));
      auto p = *m.pad(b);
      p.volume = 0.5f;
      setPad(m, p, dc);
      r.sync();
      r.run(8);
      CHECK(r.main(PortType::Audio).audio.back() == Approx(0.125));
    }
    SECTION("the outlet of the rack follows a cable that is turned on and off")
    {
      const auto b = addPad(m, -1, 38, js_key, echo, dc);
      removePad(m, a, dc);
      REQUIRE(m.graph(*m.pad(b)));
      auto add = new Scenario::Command::AddChildProcess{
          *m.graph(*m.pad(b)), js_key, constant, QPointF{}};
      const auto id = add->processId();
      CommandDispatcher<>{dc.commandStack}.submit(add);
      auto& tone = *m.graph(*m.pad(b))->asHost()->childProcesses().at(id).outlets().front();
      auto next = score::test::add_process(
          doc, QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"), {});
      REQUIRE(next);
      auto& c = cable(doc, tone, *next->inlets().front());
      if(!tone.propagate())
        CommandDispatcher<>{dc.commandStack}.submit(new Process::SetPropagate{tone, true});
      c.setEnabled(false);
      REQUIRE(m.outletList().main(PortType::Audio));

      player r{doc, m};
      r.on(38);
      r.run(8);
      REQUIRE(r.main(PortType::Audio).audio.back() == Approx(0.25));
      for(int i = 0; i < 4; i++)
      {
        c.setEnabled(!c.enabled());
        r.sync();
        CHECK(bool(m.outletList().main(PortType::Audio)) == !c.enabled());
        if(!c.enabled())
          r.listen(*m.outletList().main(PortType::Audio));
        const auto from = r.frames;
        r.run(9);
        if(c.enabled())
          continue;
        const auto& heard = r.main(PortType::Audio).audio;
        REQUIRE(heard.size() == std::size_t(r.frames));
        CHECK(
            ossia::all_of(
                std::span{heard}.subspan(from + r.buffer),
                [](double v) { return v == Approx(0.25); }));
      }
      auto p = *m.pad(b);
      p.volume = 0.5f;
      setPad(m, p, dc);
      r.sync();
      r.run(8);
      CHECK(r.main(PortType::Audio).audio.back() == Approx(0.125));
    }
    SECTION("what the rack plays goes back in one of its pads")
    {
      using enum Process::CableType;
      const auto type = GENERATE(ImmediateGlutton, DelayedGlutton);
      CAPTURE(type);
      auto next = score::test::add_process(
          doc, QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"), {});
      REQUIRE(next);
      const auto b = addPad(m, -1, 38, js_key, bell(0.25), dc);
      REQUIRE(b);
      auto fx = insertInPad(
          m, a, UuidKey<Process::ProcessModel>::fromString(
                    QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335")), {}, dc);
      REQUIRE(fx);
      score::test::control_named(*fx, "Expression")
          .setValue(std::string{
              "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * 0.5; }"});
      auto& fx_out = *fx->outlets().front();
      while(!fx_out.cables().empty())
      {
        auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
        CommandDispatcher<>{dc.commandStack}.submit(
            new Dataflow::RemoveCable{model, fx_out.cables().front().find(dc)});
      }
      cable(doc, fx_out, *next->inlets().front());
      if(!fx_out.propagate())
        CommandDispatcher<>{dc.commandStack}.submit(
            new Process::SetPropagate{fx_out, true});
      cable(doc, *m.outletList().main(PortType::Audio), *fx->inlets().front())
          .setType(type);
      player r{doc, m};
      r.on(38);
      r.run(16);
      auto& heard = r.main(PortType::Audio).audio;
      CHECK(heard.size() == std::size_t(r.frames));
      REQUIRE(!heard.empty());
      CHECK(heard.back() == Approx(0.25));
    }
    SECTION("saved")
    {
      uncable();
      for(auto copy :
          {score::test::reload_via_bytes(score::GUIAppContext(), doc),
           score::test::reload_via_json(score::GUIAppContext(), doc)})
      {
        REQUIRE(copy);
        auto& loaded = rack_in(*copy, m.id());
        check_same(m, loaded);
        CHECK(loaded.outletList().main(PortType::Audio));
      }
    }
  });
}
