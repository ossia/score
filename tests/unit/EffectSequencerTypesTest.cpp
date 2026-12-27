// An effect sequencer whose lanes use several types of ports: the ports it gets
// and loses with them, and instruments and effects played side by side.

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include "AllocCounter.hpp"

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/PortsProcess.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

using namespace EffectSequencer;
using namespace score::test::effects;
using Process::PortType;
using score::test::PortsProcess;

namespace
{
const auto ports_key = Metadata<ConcreteKey_k, PortsProcess>::get();

template <typename F>
void in_document(F f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    score::test::register_ports_process(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    f(ctx, *doc, make(*doc));
  });
}

std::string names(const auto& ports)
{
  std::string res;
  for(auto p : ports)
    // Not the controls that they all have
    if(p->id().val() >= 10 && p->name() != "Dry")
      res += (res.empty() ? "" : ",") + p->name().toStdString();
  return res;
}
std::string ins(const Process::ProcessModel& p)
{
  return names(p.inlets());
}
std::string outs(const Process::ProcessModel& p)
{
  return names(p.outlets());
}

Nodal::Model& graph(const Model& m, int lane)
{
  auto g = m.graph(m.lanes()[lane]);
  REQUIRE(g);
  return safe_cast<Nodal::Model&>(*g);
}

Process::Port& first(const auto& ports, PortType type)
{
  for(auto p : ports)
    if(p->type() == type)
      return *p;
  FAIL("no such port");
  throw;
}

Id<Process::Cable>
cable(score::Document& doc, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  const auto id = getStrongId(model.cables);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, id, Process::CableType::ImmediateGlutton, from, to});
  return id;
}
void uncable(score::Document& doc, const Process::Port& port)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  REQUIRE(port.cables().size() == 1);
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Dataflow::RemoveCable{model, port.cables()[0].find(doc.context())});
}

libremidi::ump note(bool on, int pitch, int velocity = 100)
{
  return libremidi::ump_from_midi1(
      on ? libremidi::channel_events::note_on(1, pitch, velocity)
         : libremidi::channel_events::note_off(1, pitch, 0));
}

//! What an instrument of a lane is played: notes in, sound out.
struct played
{
  struct event
  {
    double step;
    int pitch;
    bool on;
  };
  std::vector<event> events;
  std::vector<double> heard;
  std::vector<libremidi::ump> pending;
  std::vector<float> values;
  score::test::answering* synth{};

  int count(bool on) const
  {
    return std::ranges::count_if(events, [=](auto& e) { return e.on == on; });
  }
  int left() const { return count(true) - count(false); }
};

struct instrument_player
    : player_nodes<ossia::audio_inlet, ossia::midi_outlet>
    , played
    , player_base
{
  using nodes = player_nodes<ossia::audio_inlet, ossia::midi_outlet>;
  using nodes::sink;
  using nodes::source;

  //! \p in: an inlet of the process that is listened to
  instrument_player(score::Document& doc, Model& m, const Process::Inlet* in = {})
      : player_base{doc, m, nodes::source, nodes::sink}
  {
    source->f = [this](auto&, ossia::midi_outlet& out, const auto&) {
      for(auto& n : pending)
        out->messages.push_back(n);
      pending.clear();
    };
    sink->f = [this](ossia::audio_inlet& in, auto&, const auto&) {
      for(int i = 0; i < buffer; i++)
        heard.push_back(
            in->channels() > 0 && std::ssize(in->channel(0)) > i ? in->channel(0)[i]
                                                                  : 0.);
    };
    if(in)
      listen(*in);
  }
  void listen(const Process::Inlet& in)
  {
    auto& all = plug.context().setup.inlets;
    const auto it = all.find(const_cast<Process::Inlet*>(&in));
    REQUIRE(it != all.end());
    synth = dynamic_cast<score::test::answering*>(it->second.first.get());
    REQUIRE(synth);
    after = [this] {
      const double date = double(frames) / at(step);
      for(auto& in : std::exchange(synth->in, {}))
      {
        for(int p : in.off)
          events.push_back({date, p, false});
        for(int p : in.on)
          events.push_back({date, p, true});
        values.insert(values.end(), in.values.begin(), in.values.end());
      }
    };
  }
  double level(double s) const { return heard.at(at(s * step)); }
};

constexpr double own = score::test::own_level;
}

TEST_CASE(
    "Effect sequencer: what the first previews called Step velocity is the intensity",
    "[effects][types][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    addLane(m, -1, ports_key, "midi,control>audio", doc.context());
    auto& from = graph(m, 0);
    const auto port = stepPorts(from)[3];
    REQUIRE(port);
    const auto inner = from.userPortList().counterpart(*port);
    REQUIRE(inner);
    auto& all = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).cables;
    const Process::Inlet* sink{};
    for(auto& node : from.nodes)
      for(auto in : node.inlets())
        if(!sink && in->type() == PortType::Message)
          sink = in;
    REQUIRE(sink);
    const auto id = getStrongId(all);
    CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
        score::IDocument::get<Scenario::ScenarioDocumentModel>(doc), id,
        Process::CableType::ImmediateGlutton, *inner, *sink});
    REQUIRE(all.find(id) != all.end());

    for(const auto& [saved, read] :
        {std::pair{"Step velocity", "Step intensity"}, std::pair{"Loudness", "Loudness"}})
    {
      port->setName(saved);
      REQUIRE(inner->name() == saved);
      const auto check = [&, read = read](const Nodal::Model& graph) {
        const auto there = stepPorts(graph)[3];
        REQUIRE(there);
        CHECK(there->name() == read);
        CHECK(there->id() == port->id());
        const auto in = graph.userPortList().counterpart(*there);
        REQUIRE(in);
        CHECK(in->name() == read);
        // To what the test cabled it, and to the mix
        CHECK(in->cables().size() == 2);
      };
      for(auto copy :
          {score::test::reload_via_bytes(ctx, doc), score::test::reload_via_json(ctx, doc)})
      {
        REQUIRE(copy);
        check(graph(
            safe_cast<Model&>(
                score::test::base_interval(*copy).processes.at(m.id())),
            0));
      }

      const auto preset = m.savePreset();
      auto& other = safe_cast<Model&>(*score::test::add_process(
          doc,
          QString::fromUtf8(score::uuids::toByteArray(
              Metadata<ConcreteKey_k, Model>::get().impl())),
          {}));
      other.loadPreset(preset);
      const auto there = stepPorts(graph(other, 0))[3];
      REQUIRE(there);
      CHECK(there->name() == read);
      const auto in = graph(other, 0).userPortList().counterpart(*there);
      REQUIRE(in);
      CHECK(in->name() == read);
    }
  });
}

TEST_CASE("Effect sequencer: its ports are those that its lanes use", "[effects][types][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto start = stack.currentIndex();
    CHECK(ins(m) == "");
    CHECK(outs(m) == "");

    addLane(m, -1, ports_key, "midi,control>audio", dc);
    CHECK(stack.currentIndex() == start + 1);
    CHECK(ins(m) == "MIDI In");
    CHECK(outs(m) == "Audio Out");
    CHECK(m.signals(0) == LaneSignals{1 << midi, 1 << audio});
    CHECK(m.lanes()[0].cut == CutMode::Input);
    CHECK(static_cast<Process::AudioOutlet&>(*m.outlets()[0]).propagate());
    auto& graph0 = graph(m, 0);
    // The ports of the steps come last
    CHECK(graph0.userPortList().inlets().front()->type() == PortType::Audio);
    CHECK(graph0.userPortList().inlets().back()->name() == "Step intensity");
    SECTION("they are the same whatever their name")
    {
      const auto& ports = *graph0.userPorts();
      const auto velocity = stepPorts(graph0)[3];
      REQUIRE(velocity);
      CommandDispatcher<> dispatch{dc.commandStack};
      dispatch.submit(ports.makeRename(*velocity, "Loudness"));
      CHECK(stepPorts(graph0)[3] == velocity);
      dispatch.submit(ports.makeAdd(true, PortType::Message, "Step intensity"));
      CHECK(stepPorts(graph0)[3] == velocity);
      CHECK(lanePorts(graph0).in[message] == graph0.userPortList().inlets().back());
      for(auto copy :
          {score::test::reload_via_bytes(ctx, doc), score::test::reload_via_json(ctx, doc)})
      {
        REQUIRE(copy);
        auto& to = graph(
            safe_cast<Model&>(
                score::test::base_interval(*copy).processes.at(m.id())),
            0);
        REQUIRE(stepPorts(to)[3]);
        CHECK(stepPorts(to)[3]->name() == "Loudness");
      }
      dispatch.submit(ports.makeRemove(*velocity));
      CHECK_FALSE(stepPorts(graph0)[3]);
      dispatch.submit(makeAddStepPort(graph0, 3));
      CHECK(stepPorts(graph0)[3]);
      CHECK_FALSE(makeAddStepPort(graph0, 3));
      stack.undo();
      stack.undo();
      CHECK(stepPorts(graph0)[3]->name() == "Loudness");
      return;
    }
    // The control is not the way in of the values
    CHECK(!lanePorts(graph0).in[message]);

    addLane(m, -1, ports_key, "audio>audio", dc);
    CHECK(ins(m) == "Audio In,MIDI In");
    CHECK(outs(m) == "Audio Out");
    CHECK(m.lanes()[1].cut == CutMode::Both);
    addLane(m, -1, ports_key, "texture,value>geometry", dc);
    CHECK(ins(m) == "Audio In,MIDI In,Value In,Texture In");
    CHECK(outs(m) == "Audio Out,Geometry Out");
    // The other lanes can use them too
    for(int lane : {0, 1, 2})
      for(auto k : {audio, midi, message, texture, geometry})
      {
        CHECK(lanePorts(graph(m, lane)).in[k]);
        CHECK(lanePorts(graph(m, lane)).out[k]);
      }
    CHECK(m.signals(1) == LaneSignals{1 << audio, 1 << audio});
    const auto id = m.inlet(PortType::Texture)->id();

    const auto all = stack.currentIndex();
    removeLane(m, m.lanes()[2].id, dc);
    CHECK(ins(m) == "Audio In,MIDI In");
    CHECK(outs(m) == "Audio Out");
    stack.undo();
    CHECK(ins(m) == "Audio In,MIDI In,Value In,Texture In");
    CHECK(m.inlets()[3]->id() == id);

    while(stack.currentIndex() > start)
      stack.undo();
    CHECK(ins(m) == "");
    CHECK(outs(m) == "");
    CHECK(m.nodes.empty());
    CHECK(score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).cables.empty());
    while(stack.currentIndex() < all)
      stack.redo();
    CHECK(ins(m) == "Audio In,MIDI In,Value In,Texture In");
    CHECK(outs(m) == "Audio Out,Geometry Out");

    for(auto* copy :
        {score::test::reload_via_bytes(ctx, doc), score::test::reload_via_json(ctx, doc)})
    {
      REQUIRE(copy);
      auto to = qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      REQUIRE(to);
      CHECK(ins(*to) == ins(m));
      CHECK(outs(*to) == outs(m));
      REQUIRE(to->lanes() == m.lanes());
      for(int lane : {0, 1, 2})
        CHECK(to->signals(lane) == m.signals(lane));
    }
  });
}

TEST_CASE("Effect sequencer: a cable outside keeps its port", "[effects][types][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    auto& keys = *score::test::add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(ports_key.impl())), ">midi");
    auto& strip = *score::test::add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(ports_key.impl())), "audio>");
    const auto dropped = stack.currentIndex();
    addLane(m, -1, ports_key, "midi>audio", dc);
    cable(doc, *keys.outlets()[0], *m.inlet(PortType::Midi));
    cable(doc, *m.outlet(PortType::Audio), *strip.inlets()[0]);
    const auto cables = [&] {
      return keys.outlets()[0]->cables().size() + strip.inlets()[0]->cables().size();
    };
    CHECK(cables() == 2);

    // Inside
    auto& synth = effect_in(m, m.lanes()[0]);
    const auto before = stack.currentIndex();
    uncable(doc, *synth.inlets()[0]);
    CHECK(m.signals(0) == LaneSignals{0, 1 << audio});
    CHECK(ins(m) == "MIDI In");
    CHECK(cables() == 2);
    uncable(doc, *synth.outlets()[0]);
    CHECK(outs(m) == "Audio Out");
    CHECK(cables() == 2);
    while(stack.currentIndex() > before)
      stack.undo();
    CHECK(m.signals(0) == LaneSignals{1 << midi, 1 << audio});

    removeLane(m, m.lanes()[0].id, dc);
    CHECK(ins(m) == "MIDI In");
    CHECK(outs(m) == "Audio Out");
    CHECK(cables() == 2);
    // Saved with the cables, but without a lane that says why
    {
      auto copy = score::test::reload_via_json(ctx, doc);
      REQUIRE(copy);
      auto to = qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      REQUIRE(to);
      CHECK(ins(*to) == "MIDI In");
      REQUIRE(to->inlet(PortType::Midi)->cables().size() == 1);
      CHECK(to->outlet(PortType::Audio)->cables().size() == 1);
    }
    uncable(doc, *keys.outlets()[0]);
    CHECK(ins(m) == "");
    CHECK(outs(m) == "Audio Out");
    stack.undo();
    CHECK(ins(m) == "MIDI In");
    CHECK(cables() == 2);
    stack.undo();
    REQUIRE(m.lanes().size() == 1);
    const auto all = stack.currentIndex();

    // To before the drop that made the ports, and back
    while(stack.currentIndex() > dropped)
      stack.undo();
    CHECK(ins(m) == "");
    CHECK(cables() == 0);
    while(stack.currentIndex() < all)
      stack.redo();
    CHECK(ins(m) == "MIDI In");
    CHECK(cables() == 2);
  });
}

TEST_CASE("Effect sequencer: an effect added before the outputs of its lane does not take their place", "[effects][types][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& g = safe_cast<Nodal::Model&>(*score::test::add_process(
        doc,
        QString::fromUtf8(score::uuids::toByteArray(laneGraphKey().impl())), {}));
    const auto submit = [&](score::Command* cmd) {
      REQUIRE(cmd);
      CommandDispatcher<>{dc.commandStack}.submit(cmd);
    };
    submit(g.userPorts()->makeAdd(true, PortType::Audio, {}));
    auto& moved = *score::test::add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(ports_key.impl())),
        "audio>audio");
    submit(new Scenario::Command::ReparentProcess{moved, g, QPointF{}});
    submit(g.userPorts()->makeAdd(false, PortType::Audio, {}));
    REQUIRE(g.portsNode(false));
    CHECK(g.nodes.size() == 3);
    CHECK(!g.portsNode(false)->inlets().empty());
    doc.commandStack().undo();
    CHECK(g.nodes.size() == 2);
    doc.commandStack().redo();
    CHECK(g.nodes.size() == 3);
  });
}

TEST_CASE("Effect sequencer: a cable dropped on the + makes a port of its type", "[effects][types][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto start = stack.currentIndex();
    addLane(m, -1, ports_key, "midi,audio>audio,value", dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto& g = graph(m, 0);
    auto add = new Scenario::Command::AddChildProcess{
        g, ports_key, "geometry,midi>texture", QPointF{}};
    const auto id = add->processId();
    CommandDispatcher<>{dc.commandStack}.submit(add);
    auto& fx = g.nodes.at(id);
    CHECK(outs(m) == "Audio Out,Value Out");

    auto before = stack.currentIndex();
    cableToLane(g, *fx.outlets()[0], {}, dc);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(outs(m) == "Audio Out,Value Out,Texture Out");
    CHECK(lanePorts(graph(m, 1)).out[texture]);
    CHECK(m.signals(0).gives == ((1 << audio) | (1 << message) | (1 << texture)));
    cableToLane(g, *fx.inlets()[0], {}, dc);
    CHECK(ins(m) == "Audio In,MIDI In,Geometry In");
    // To the one there is
    const auto count = g.userPortList().inlets().size();
    cableToLane(g, *fx.inlets()[1], {}, dc);
    CHECK(g.userPortList().inlets().size() == count);
    CHECK(fx.inlets()[1]->cables().size() == 1);
    // Twice does nothing
    before = stack.currentIndex();
    cableToLane(g, *fx.inlets()[1], {}, dc);
    CHECK(stack.currentIndex() == before);

    // The end of a cable that is moved there: from the first inlet to an effect
    auto other = insertEffect(g, ports_key, "geometry>geometry", dc);
    REQUIRE(other);
    uncable(doc, *fx.inlets()[0]);
    uncable(doc, *other->inlets()[0]);
    const auto id2 = cable(doc, *other->outlets()[0], *fx.inlets()[0]);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    Process::Cable* moved = &model.cables.at(id2);
    cableToLane(g, *fx.inlets()[0], {&moved, 1}, dc);
    CHECK(other->outlets()[0]->cables().empty());
    REQUIRE(fx.inlets()[0]->cables().size() == 1);
    CHECK(
        fx.inlets()[0]->cables()[0].find(dc).source().find(dc).parent()
        == g.portsNode(true));

    while(stack.currentIndex() > start)
      stack.undo();
    CHECK(ins(m) == "");
    while(stack.canRedo())
      stack.redo();
    CHECK(ins(m) == "Audio In,MIDI In,Geometry In");
  });
}

TEST_CASE("Effect sequencer: held notes play an instrument at each step", "[effects][types][exec][app]")
{
  const bool ratchet = GENERATE(false, true);
  CAPTURE(ratchet);
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "midi>audio", dc);
    addLane(m, -1, ports_key, "audio>audio#1", dc);
    auto p0 = pattern(m, {"-1-122--", "--------"}, 8);
    if(ratchet)
    {
      auto& t = p0.lane(m.lanes()[0].id).trigs[1];
      t.ratchet = 3;
      t.gate = 0.5f;
    }
    setPattern(m, dc, p0);
    auto& synth = effect_in(m, m.lanes()[0]);
    instrument_player p{doc, m, synth.inlets()[0]};
    p.pending = {note(true, 60), note(true, 64), note(true, 67)};
    p.run(0.9 * step);
    CHECK(p.events.empty());
    p.run(1.5 * step);
    const int hits = ratchet ? 3 : 1;
    CHECK(p.count(true) == 3 * hits);
    CHECK(p.count(false) == 3 * hits);
    CHECK(p.events.front().step == Catch::Approx(1.).margin(0.1));
    // Over the input, that is not silenced: it rings
    CHECK(p.level(1.5) == own);
    CHECK(p.level(2.3) == own);

    p.events.clear();
    p.run(1. * step);
    CHECK(p.count(true) == 3);
    CHECK(p.left() == 3);
    // Released outside meanwhile: it ends there
    p.pending = {note(false, 64)};
    p.run(0.5 * step);
    CHECK(p.left() == 2);
    // Cut in the middle of a step
    auto lanes = m.lanes();
    lanes[0].bypassed = true;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    p.sync();
    p.run(0.2 * step);
    CHECK(p.left() == 0);
  });
}

TEST_CASE("Effect sequencer: no note is left when a type goes, nor at the end", "[effects][types][exec][app]")
{
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "midi>audio", dc);
    addLane(m, -1, ports_key, ">audio#1", dc);
    setPattern(m, dc, pattern(m, {"1222", "1222"}));
    auto& synth = effect_in(m, m.lanes()[0]);
    instrument_player p{doc, m, synth.inlets()[0]};
    p.pending = {note(true, 60), note(true, 64)};
    p.run(0.5 * step);
    CHECK(p.left() == 2);
    CHECK(p.level(0.4) == own + own / 2);

    // Its input is not cabled anymore: it is not played, the rest goes on
    uncable(doc, *synth.inlets()[0]);
    CHECK(ins(m) == "");
    p.sync();
    p.run(0.5 * step);
    CHECK(p.left() == 0);
    CHECK(p.level(0.9) == own + own / 2);
    doc.commandStack().undo();
    CHECK(ins(m) == "MIDI In");
    p.sync();
    p.run(0.5 * step);
    p.pending = {note(true, 72)};
    p.run(0.3 * step);
    CHECK(p.left() > 0);

    // No lane gives audio
    for(auto out : {synth.outlets()[0], effect_in(m, m.lanes()[1]).outlets()[0]})
    {
      uncable(doc, *out);
      out->setPropagate(false);
    }
    CHECK(outs(m) == "");
    p.sync();
    p.run(0.5 * step);
    CHECK(p.heard.back() == 0.);
    doc.commandStack().undo();
    doc.commandStack().undo();
    p.sync();
    p.run(0.5 * step);
    CHECK(p.heard.back() == own + own / 2);

    CHECK(p.left() > 0);
    REQUIRE(p.synth->silenced == 0);
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    p.plug.baseScenario()->baseInterval().OSSIAInterval()->stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    p.run(1. * step);
    CHECK((p.left() == 0 || p.synth->silenced > 0));
  });
}

TEST_CASE("Effect sequencer: sources in the same step add up", "[effects][types][exec][app]")
{
  const auto routing = GENERATE(Routing::Series, Routing::Parallel);
  CAPTURE(int(routing));
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "midi>audio", dc);
    addLane(m, -1, ports_key, ">audio,midi#1", dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    m.setRouting(routing);
    // The third one has nothing cabled: it changes nothing
    setPattern(m, dc, pattern(m, {"1-1-", "--11", "1111"}));
    auto& synth = effect_in(m, m.lanes()[0]);
    CHECK(outs(m) == "Audio Out,MIDI Out");
    CHECK(m.signals(2) == LaneSignals{});
    instrument_player p{doc, m, synth.inlets()[0]};
    auto lanes = m.lanes();
    lanes[0].cut = CutMode::Both;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    p.sync();
    p.pending = {note(true, 60)};
    p.run(4 * step);
    CHECK(p.level(0.5) == own);
    CHECK(p.level(1.5) == 0.);
    CHECK(p.level(2.5) == own + own / 2);
    CHECK(p.level(3.5) == own / 2);

    // The mix of a source is how much of it there is
    lanes[1].mix = 0.5f;
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    p.sync();
    p.run(4 * step);
    CHECK(p.level(6.5) == Catch::Approx(own + own / 4));
  });
}

TEST_CASE("Effect sequencer: the intensity of the steps is cabled to the mix", "[effects][types][app]")
{
  in_document([](auto& ctx, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "value>value", dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    const auto cabled = [&](Nodal::Model& g, const score::DocumentContext& dc) {
      REQUIRE(mixPort(g));
      CHECK(mixPort(g)->name() == "Mix");
      CHECK(cabledMixPort(g) == mixPort(g));
      const auto to = g.innerPort(*mixPort(g));
      REQUIRE(to->cables().size() == 1);
      CHECK(
          &to->cables()[0].find(dc).source().find(dc)
          == g.innerPort(*stepPorts(g)[3]));
    };
    for(int lane : {0, 1})
    {
      auto& g = graph(m, lane);
      cabled(g, dc);
      // It is not the way out of the values, and comes after it
      CHECK(lanePorts(g).out[message]);
      CHECK(lanePorts(g).out[message] != mixPort(g));
      CHECK(g.userPortList().outlets().back() == mixPort(g));
      CHECK_FALSE(makeAddMixPort(g));
    }
    // Neither is it one of the sequencer
    CHECK(outs(m) == "Value Out");
    CHECK(m.signals(1) == LaneSignals{});

    for(auto copy :
        {score::test::reload_via_bytes(ctx, doc), score::test::reload_via_json(ctx, doc)})
    {
      REQUIRE(copy);
      auto& to = safe_cast<Model&>(
          score::test::base_interval(*copy).processes.at(m.id()));
      cabled(graph(to, 0), copy->context());
    }

    auto& g = graph(m, 0);
    uncable(doc, *g.innerPort(*mixPort(g)));
    CHECK_FALSE(cabledMixPort(g));
    CommandDispatcher<> dispatch{dc.commandStack};
    dispatch.submit(g.userPorts()->makeRemove(*mixPort(g)));
    CHECK_FALSE(mixPort(g));
    dispatch.submit(makeAddMixPort(g));
    CHECK(mixPort(g));
    CHECK_FALSE(cabledMixPort(g));
    for(int i = 0; i < 3; i++)
      doc.commandStack().undo();
    cabled(g, dc);
  });
}

TEST_CASE("Effect sequencer: a lane is heard as much as its Mix says", "[effects][types][exec][app]")
{
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "midi>audio", dc);
    auto& synth = effect_in(m, m.lanes()[0]);
    auto& g = graph(m, 0);
    auto p0 = pattern(m, {"1111"});
    p0.lane(m.lanes()[0].id).trigs[1].velocity = 0.25f;
    p0.lane(m.lanes()[0].id).trigs[3].velocity = 0.75f;
    setPattern(m, dc, p0);
    instrument_player p{doc, m, synth.inlets()[0]};
    p.pending = {note(true, 60)};
    p.run(4 * step);
    CHECK(p.level(0.5) == own);
    CHECK(p.level(1.5) == own / 4);
    CHECK(p.level(3.5) == own * 3 / 4);

    // While it plays
    uncable(doc, *g.innerPort(*mixPort(g)));
    p.sync();
    p.run(4 * step);
    CHECK(p.level(5.5) == own);
    CHECK(p.level(7.5) == own);
    doc.commandStack().undo();
    p.sync();
    p.run(4 * step);
    CHECK(p.level(9.5) == own / 4);

    // From something else: the gate, which is on
    uncable(doc, *g.innerPort(*mixPort(g)));
    cable(doc, *g.innerPort(*stepPorts(g)[2]), *g.innerPort(*mixPort(g)));
    p.sync();
    p.run(4 * step);
    CHECK(p.level(13.5) == own);
  });
}

TEST_CASE("Effect sequencer: the strength of a step reaches a control with any type", "[effects][types][exec][app]")
{
  const auto ports = GENERATE(
      as<QString>{}, "control,midi>audio", "control,audio>audio", "control,midi>midi",
      "control,value>value", "control,texture>texture", "control,geometry>texture");
  CAPTURE(ports.toStdString());
  in_document([&](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, ports, dc);
    auto& fx = effect_in(m, m.lanes()[0]);
    auto& g = graph(m, 0);
    cable(doc, *g.portsNode(true)->find(stepPorts(g)[3]->id()), *fx.inlets()[0]);
    CHECK(ins(m).find("Step") == std::string::npos);
    auto p0 = pattern(m, {"-1-1"});
    p0.lane(m.lanes()[0].id).trigs[1].velocity = 0.25f;
    p0.lane(m.lanes()[0].id).trigs[3].velocity = 0.75f;
    setPattern(m, dc, p0);
    instrument_player p{doc, m, fx.inlets()[0]};
    p.run(2 * step);
    REQUIRE(!p.values.empty());
    CHECK(p.values.back() == 0.25f);
    p.run(2 * step);
    CHECK(p.values.back() == 0.75f);
  });
}

TEST_CASE("Effect sequencer: bypassed, each type goes through", "[effects][types][bypass][exec][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addLane(m, -1, ports_key, "midi>midi,audio", dc);
    setPattern(m, dc, pattern(m, {"1111"}));
    REQUIRE(m.bypassPorts());
    CHECK(m.bypassPorts()->inlet == m.inlet(PortType::Midi));
    CHECK(m.otherBypassPorts().empty());
    addLane(m, -1, ports_key, "audio>audio", dc);
    REQUIRE(m.bypassPorts());
    CHECK(m.bypassPorts()->inlet == m.inlet(PortType::Audio));
    REQUIRE(m.otherBypassPorts().size() == 1);
    CHECK(m.otherBypassPorts()[0].inlet == m.inlet(PortType::Midi));

    player<ossia::midi_inlet, ossia::midi_outlet> p{doc, m};
    std::vector<int> played;
    bool send{};
    p.source->f = [&](auto&, ossia::midi_outlet& out, const auto&) {
      if(std::exchange(send, false))
        out->messages.push_back(note(true, 60));
    };
    p.sink->f = [&](ossia::midi_inlet& in, auto&, const auto&) {
      for(auto& msg : in->messages)
        if(((msg.data[0] >> 20) & 0xF) == 9)
          played.push_back((msg.data[0] >> 8) & 0x7F);
    };
    p.run(0.5 * step);
    CHECK(ossia::contains(played, score::test::own_pitch));
    CommandDispatcher<>{dc.commandStack}.submit(
        new Process::SetNodeState{m, Process::NodeState::Bypassed});
    p.sync();
    p.run(0.5 * step);
    played.clear();
    send = true;
    p.run(0.5 * step);
    CHECK(played == std::vector{60});
  });
}

TEST_CASE("Effect sequencer: an effect takes the place of one of other types", "[effects][types][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    // An arpeggiator, then a synth: the notes of the first go to the second, and
    // still leave
    addLane(m, -1, ports_key, "midi>midi", dc);
    auto& g = graph(m, 0);
    auto synth = insertEffect(g, ports_key, "midi>audio", dc);
    REQUIRE(synth);
    auto& arp = effect_in(m, m.lanes()[0]);
    REQUIRE(synth->inlets()[0]->cables().size() == 1);
    CHECK(
        synth->inlets()[0]->cables()[0].find(dc).source().find(dc).parent() == &arp);
    CHECK(m.signals(0) == LaneSignals{1 << midi, (1 << midi) | (1 << audio)});
    auto reverb = insertEffect(g, ports_key, "audio>audio", dc);
    REQUIRE(reverb);
    CHECK(
        reverb->inlets()[0]->cables()[0].find(dc).source().find(dc).parent() == synth);
    CHECK(m.signals(0) == LaneSignals{1 << midi, (1 << midi) | (1 << audio)});
    CHECK(ins(m) == "MIDI In");

    // The one in the middle goes: nothing is made up between two types
    Scenario::removeIntervalProcesses({synth}, Scenario::RemovalLinks::Reconnect, dc);
    CHECK(reverb->inlets()[0]->cables().empty());
    CHECK(reverb->outlets()[0]->cables().size() == 1);
    doc.commandStack().undo();
    CHECK(reverb->inlets()[0]->cables().size() == 1);
  });
}

TEST_CASE("Effect sequencer: instruments that play allocate nothing", "[effects][types][rt][app]")
{
  in_document([](auto&, score::Document& doc, Model& m) {
    auto& dc = doc.context();
    for(int i = 0; i < 4; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    addLanePorts(m, PortType::Midi, dc);
    addLanePorts(m, PortType::Audio, dc);
    for(int i = 0; i < 4; i++)
    {
      auto& g = graph(m, i);
      const std::size_t k = i % 2 ? audio : midi;
      cable(
          doc, *g.portsNode(true)->find(lanePorts(g).in[k]->id()),
          *g.portsNode(false)->find(lanePorts(g).out[k]->id()));
    }
    CHECK(ins(m) == "Audio In,MIDI In");
    setPattern(m, dc, pattern(m, {"1-1-", "-1-1", "11--", "1-12"}));

    instrument_player p{doc, m};
    p.heard.reserve(10'000'000);
    p.pending.reserve(64);
    p.sink->f = [&](ossia::audio_inlet&, auto&, const auto&) { };
    p.pending.push_back(note(true, 60));
    p.run(8 * step);
    int allocations{}, frees{};
    {
      alloc_counter::scope s;
      p.run(16 * step);
      allocations = s.allocations();
      frees = s.frees();
    }
    CHECK(allocations == 0);
    CHECK(frees == 0);
  });
}
