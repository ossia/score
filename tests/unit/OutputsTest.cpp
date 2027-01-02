// What is put in a clip, a Nodal, a lane or a pad is cabled to its outputs: one cable,
// heard once, and no propagation beside it.

#include "ClipsFixture.hpp"

#include <score_test/OfflinePlayback.hpp>
#include <Scenario/Document/Interval/IntervalPorts.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessHost.hpp>

#include <Clips/ClipPorts.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Nodal/Process.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/detail/algorithms.hpp>

#include <score_test/PortsProcess.hpp>

namespace
{
using Process::PortType;
using score::test::level_of;
using score::test::PortsProcess;
const auto ports_key = Metadata<ConcreteKey_k, PortsProcess>::get();

enum class In
{
  Clip,
  Nodal,
  Lane,
  Pad
};

struct Place
{
  Fixture& f;
  In kind{};
  const Scenario::IntervalModel* content{};
  const Process::ProcessModel* host{};

  const auto& processes() const
  {
    return content ? content->processes : host->asHost()->childProcesses();
  }

  Process::ProcessModel& add(const QString& ports, QPointF pos = {100., 100.}) const
  {
    const auto before = processes().size();
    if(content)
    {
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      const auto p = m.createProcessInNewSlot(*content, ports_key, ports);
      REQUIRE(p);
      const auto id = p->id();
      m.commit();
      return const_cast<Process::ProcessModel&>(processes().at(id));
    }
    const auto p = Scenario::addChildProcess(f.ctx, *host, ports_key, ports, pos);
    REQUIRE(p);
    REQUIRE(processes().size() > before);
    return const_cast<Process::ProcessModel&>(*p);
  }

  const Process::Inlet* output(const Process::ProcessModel& p, PortType t) const
  {
    const auto ports = Dataflow::outputsAround(p);
    REQUIRE(ports);
    return ports->output(p, t);
  }
};

Nodal::Model& addNodal(Fixture& f)
{
  Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
  auto& p = m.createProcess<Nodal::Model>(
      score::test::base_interval(*f.doc), QString{}, QPointF{});
  m.commit();
  return p;
}

Place make(Fixture& f, In kind)
{
  const auto added = [&](const auto& key) {
    auto p = score::test::add_process(
        *f.doc, QString::fromUtf8(score::uuids::toByteArray(key.impl())), {});
    REQUIRE(p);
    return p;
  };
  switch(kind)
  {
    case In::Clip: {
      auto& t = f.track();
      EditBuilder edit{f.ctx};
      const auto id = edit.create(t, samples(0), samples(20 * 512), [](TrackClip&) { });
      f.submit<Command::AddClips>(edit);
      return {f, kind, &t.clips.at(id).content(), nullptr};
    }
    case In::Nodal:
      return {f, kind, nullptr, &addNodal(f)};
    case In::Lane: {
      auto& seq = static_cast<EffectSequencer::Model&>(
          *added(Metadata<ConcreteKey_k, EffectSequencer::Model>::get()));
      Scenario::Command::Macro m{new EffectSequencer::AddLaneMacro, f.ctx};
      const auto id = EffectSequencer::addLane(
          m, seq, 0, EffectSequencer::laneGraphKey(), {}, f.ctx);
      m.commit();
      const auto lane = seq.lane(id);
      REQUIRE(lane);
      return {f, kind, nullptr, seq.graph(*lane)};
    }
    case In::Pad: {
      auto& rack = static_cast<NoteRack::Model&>(
          *added(Metadata<ConcreteKey_k, NoteRack::Model>::get()));
      const auto id = NoteRack::addPad(rack, 0, 60, ports_key, QStringLiteral(">value"), f.ctx);
      const auto pad = rack.pad(id);
      REQUIRE(pad);
      const auto graph = rack.graph(*pad);
      REQUIRE(graph);
      return {f, kind, nullptr, graph};
    }
  }
  throw;
}

template <typename F>
void withPorts(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    score::test::register_ports_process(ctx);
    Fixture fix{ctx};
    f(fix);
  });
}

int cablesTo(const Process::Inlet* in, const Process::Outlet& out, Fixture& f)
{
  return in ? ossia::count_if(in->cables(), [&](const Path<Process::Cable>& p) {
    return &p.find(f.ctx).source().find(f.ctx) == &out;
  })
            : 0;
}

Process::Cable& cableOf(const Process::Outlet& out, Fixture& f)
{
  REQUIRE(out.cables().size() == 1);
  return out.cables().front().find(f.ctx);
}

double level(Fixture& f)
{
  score::test::OfflinePlayback p{*f.doc};
  const auto all = p.play(6);
  return all[4 * p.frames + p.frames / 2];
}

void cable(Fixture& f, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
  CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
      model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
}

//! Around the first difference, for the message of a failure
std::string difference(const QByteArray& a, const QByteArray& b)
{
  const auto at = std::mismatch(a.begin(), a.end(), b.begin(), b.end()).first - a.begin();
  const auto from = std::max<qsizetype>(0, at - 300);
  return a == b ? std::string{}
                : a.mid(from, 500).toStdString() + "\n---\n" + b.mid(from, 500).toStdString();
}

void checkUndo(Fixture& f, const QByteArray& before)
{
  auto& stack = f.doc->commandStack();
  const auto after = f.json();
  stack.undo();
  CHECK(difference(f.json(), before) == "");
  stack.redo();
  CHECK(difference(f.json(), after) == "");
}
}

TEST_CASE("What is put where there are outputs is cabled to them", "[outputs][undo]")
{
  withPorts([](Fixture& f) {
    const auto place = make(f, GENERATE(In::Clip, In::Nodal, In::Lane, In::Pad));
    CAPTURE(int(place.kind));
    for(const auto* ports : {">audio", ">audio#1", "audio>audio#2"})
    {
      const auto before = f.json();
      const auto steps = f.doc->commandStack().size();
      auto& p = place.add(ports);
      CHECK(f.doc->commandStack().size() == steps + 1);
      const auto& out = *p.outlets()[0];
      CAPTURE(ports);
      CHECK_FALSE(out.propagate());
      CHECK_FALSE(Process::isPropagated(out));
      CHECK(Process::isMarkedPropagated(out));
      CHECK(cablesTo(place.output(p, PortType::Audio), out, f) == 1);
      checkUndo(f, before);
    }
  });
}

TEST_CASE("Other types are cabled when nothing gives them yet", "[outputs]")
{
  withPorts([](Fixture& f) {
    const auto place = make(f, GENERATE(In::Clip, In::Nodal, In::Pad));
    CAPTURE(int(place.kind));
    for(const auto& [ports, type] :
        {std::pair{">midi", PortType::Midi}, std::pair{">texture", PortType::Texture},
         std::pair{">geometry", PortType::Geometry}})
    {
      CAPTURE(ports);
      auto& first = *place.add(ports).outlets()[0];
      const auto to = place.output(static_cast<Process::ProcessModel&>(*first.parent()), type);
      REQUIRE(to);
      CHECK(cablesTo(to, first, f) == 1);
      auto& second = *place.add(ports).outlets()[0];
      CHECK(second.cables().empty());
      CHECK_FALSE(second.propagate());
    }
  });
}

TEST_CASE("What is cabled to the outputs is heard once", "[outputs][execution]")
{
  withPorts([](Fixture& f) {
    const auto kind = GENERATE(In::Clip, In::Nodal);
    const auto place = make(f, kind);
    CAPTURE(int(kind));
    auto& one = place.add(">audio");
    CHECK(level(f) == Catch::Approx(level_of(0)));
    place.add(">audio#1");
    CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1)));
    // It gives its own level, whatever it hears
    place.add("audio>audio#2");
    CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1) + level_of(2)));

    const auto& out = *one.outlets()[0];
    SECTION("its cable off is silence")
    {
      cableOf(out, f).setEnabled(false);
      CHECK_FALSE(Process::isMarkedPropagated(out));
      CHECK(level(f) == Catch::Approx(level_of(1) + level_of(2)));
      cableOf(out, f).setEnabled(true);
      CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1) + level_of(2)));
    }
    SECTION("its cable removed is silence")
    {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Dataflow::RemoveCable{model, cableOf(out, f)});
      CHECK_FALSE(out.propagate());
      CHECK(level(f) == Catch::Approx(level_of(1) + level_of(2)));
      f.doc->commandStack().undo();
      CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1) + level_of(2)));
    }
    SECTION("Propagate by hand is the cable")
    {
      const auto with = f.json();
      Process::setPropagates(out, false, f.ctx);
      CHECK(out.cables().empty());
      CHECK_FALSE(out.propagate());
      checkUndo(f, with);
      const auto without = f.json();
      CHECK(level(f) == Catch::Approx(level_of(1) + level_of(2)));
      Process::setPropagates(out, true, f.ctx);
      CHECK(cablesTo(place.output(one, PortType::Audio), out, f) == 1);
      CHECK_FALSE(out.propagate());
      CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1) + level_of(2)));
      checkUndo(f, without);
    }
  });
}

TEST_CASE("Propagate by hand sends the other types up too", "[outputs]")
{
  withPorts([](Fixture& f) {
    auto& nodal = addNodal(f);
    Place place{f, In::Nodal, nullptr, &nodal};
    place.add(">midi");
    auto& second = *place.add(">midi").outlets()[0];
    Process::setPropagates(second, true, f.ctx);
    CHECK(second.cables().size() == 1);
    auto& shader = *place.add("texture>texture").outlets()[0];
    Process::setPropagates(shader, false, f.ctx);
    f.doc->commandStack().undo();
    CHECK(shader.cables().size() == 1);
    auto& itv = score::test::base_interval(*f.doc);
    CHECK(Dataflow::outletsLeaving(itv, PortType::Texture).empty());
  });
}

TEST_CASE("The outputs are left with a move and a copy", "[outputs][undo][execution]")
{
  withPorts([](Fixture& f) {
    const auto place = make(f, GENERATE(In::Clip, In::Nodal));
    CAPTURE(int(place.kind));
    auto& itv = score::test::base_interval(*f.doc);
    itv.setSmallViewVisible(true);
    auto& p = place.add(">audio");
    const auto before = f.json();

    SECTION("moved to an ordinary interval it propagates")
    {
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      if(place.content)
        m.moveProcess(*place.content, itv, p.id());
      else
        m.submit(new Scenario::Command::ReparentProcess{p, itv, QPointF{}});
      m.commit();
      const auto it = ossia::find_if(
          itv.processes, [](const auto& p) { return p.concreteKey() == ports_key; });
      REQUIRE(it != itv.processes.end());
      CHECK(it->outlets()[0]->propagate());
      CHECK(it->outlets()[0]->cables().empty());
      checkUndo(f, before);
      CHECK(level(f) == Catch::Approx(level_of(0)));
    }
    SECTION("moved to another one with outputs it is cabled there")
    {
      auto& other = addNodal(f);
      const auto there = f.json();
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      m.submit(new Scenario::Command::ReparentProcess{p, other, QPointF{}});
      m.commit();
      const auto it = ossia::find_if(
          other.nodes, [](const auto& p) { return p.concreteKey() == ports_key; });
      REQUIRE(it != other.nodes.end());
      const auto& out = *it->outlets()[0];
      CHECK_FALSE(out.propagate());
      CHECK(cablesTo(other.userPortList().output(*it, PortType::Audio), out, f) == 1);
      checkUndo(f, there);
      CHECK(level(f) == Catch::Approx(level_of(0)));
    }
    SECTION("copied, it propagates where there are none")
    {
      f.ctx.selectionStack.pushNewSelection({&p});
      JSONReader r;
      REQUIRE(Scenario::copySelectedProcesses(r, f.ctx));
      auto copy = readJson(r.toByteArray());
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      m.pasteProcesses(itv, copy, ExpandMode::GrowShrink, {});
      m.commit();
      const auto it = ossia::find_if(
          itv.processes, [](const auto& p) { return p.concreteKey() == ports_key; });
      REQUIRE(it != itv.processes.end());
      CHECK(it->outlets()[0]->propagate());
      checkUndo(f, before);
      CHECK(level(f) == Catch::Approx(2. * level_of(0)));
    }
    SECTION("copied in the same place, it is cabled there")
    {
      if(place.content)
      {
        Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
        m.duplicateProcess(*place.content, p);
        m.commit();
      }
      else
      {
        f.ctx.selectionStack.pushNewSelection({&p});
        JSONReader r;
        REQUIRE(Scenario::copySelectedProcesses(r, f.ctx));
        auto copy = readJson(r.toByteArray());
        Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
        m.submit(new Scenario::Command::PasteChildProcesses{copy, *place.host, {}});
        m.commit();
      }
      CHECK(place.output(p, PortType::Audio)->cables().size() == 2);
      checkUndo(f, before);
      CHECK(level(f) == Catch::Approx(2. * level_of(0)));
    }
  });
}

TEST_CASE("An effect put after a sound takes its place at the outputs", "[outputs][undo]")
{
  withPorts([](Fixture& f) {
    const auto place = make(f, GENERATE(In::Clip, In::Nodal, In::Lane, In::Pad));
    CAPTURE(int(place.kind));
    auto& sound = *place.add(">audio").outlets()[0];
    auto& effect = place.add("audio>audio#1");
    const auto before = f.json();
    Dataflow::onCreateCable(f.ctx, sound, *effect.inlets()[0]);
    CHECK(sound.cables().size() == 1);
    CHECK(cablesTo(effect.inlets()[0], sound, f) == 1);
    CHECK(cablesTo(place.output(effect, PortType::Audio), *effect.outlets()[0], f) == 1);
    checkUndo(f, before);
  });
}

TEST_CASE("A Nodal shows its sound in its inputs and outputs", "[outputs][nodal][undo]")
{
  withPorts([](Fixture& f) {
    const auto empty = f.json();
    auto& nodal = addNodal(f);
    const auto in = nodal.portsNode(true);
    const auto out = nodal.portsNode(false);
    REQUIRE(in);
    REQUIRE(out);
    REQUIRE(in->outlets().size() == 1);
    REQUIRE(out->inlets().size() == 1);
    CHECK(in->outlets()[0]->name() == "Audio In");
    CHECK(out->inlets()[0]->name() == "Audio Out");
    CHECK(nodal.innerPort(*nodal.inlet) == in->outlets()[0]);
    CHECK(nodal.innerPort(*nodal.outlet) == out->inlets()[0]);
    CHECK(nodal.userPortList().empty());

    CommandDispatcher<>{f.ctx.commandStack}.submit(
        nodal.userPorts()->makeAdd(false, PortType::Audio, {}));
    CHECK(out->inlets().size() == 2);
    CHECK(out->inlets()[0]->id().val() == 0);
    CHECK(out->inlets()[1]->id().val() != 0);
    f.doc->commandStack().undo();

    for(auto doc : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                    score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
    {
      REQUIRE(doc);
      CHECK(score::test::save_as_json(*doc) == f.json());
    }
    f.doc->commandStack().undo();
    CHECK(f.json() == empty);
  });
}

TEST_CASE("What comes to a Nodal goes to what takes it, or straight out", "[outputs][nodal][execution][live]")
{
  withPorts([](Fixture& f) {
    auto& itv = score::test::base_interval(*f.doc);
    Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
    auto& source = *m.createProcessInNewSlot(itv, ports_key, QStringLiteral(">audio"));
    m.commit();
    auto& nodal = addNodal(f);
    cable(f, *source.outlets()[0], *nodal.inlet);
    REQUIRE_FALSE(source.outlets()[0]->propagate());
    CHECK(level(f) == Catch::Approx(level_of(0)));

    Place place{f, In::Nodal, nullptr, &nodal};
    auto& effect = place.add("audio>audio#1");
    CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1)));
    const auto& inner = *nodal.portsNode(true)->outlets()[0];

    SECTION("from the start")
    {
      cable(f, inner, *effect.inlets()[0]);
      CHECK(level(f) == Catch::Approx(level_of(1)));
      f.doc->commandStack().undo();
      CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1)));
    }
    SECTION("while it plays")
    {
      score::test::OfflinePlayback p{*f.doc};
      const auto now = [&] {
        p.play(3);
        return p.last()[p.frames / 2];
      };
      CHECK(now() == Catch::Approx(level_of(0) + level_of(1)));
      cable(f, inner, *effect.inlets()[0]);
      CHECK(now() == Catch::Approx(level_of(1)));
      f.doc->commandStack().undo();
      CHECK(now() == Catch::Approx(level_of(0) + level_of(1)));
      f.doc->commandStack().redo();
      CHECK(now() == Catch::Approx(level_of(1)));
    }
    SECTION("through, once")
    {
      cable(f, inner, *nodal.portsNode(false)->inlets()[0]);
      CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1)));
    }
  });
}

namespace
{
//! Without the nodes of the ports
void asBefore(rapidjson::Value& v, rapidjson::Document::AllocatorType& alloc)
{
  const auto key
      = score::uuids::toByteArray(Metadata<ConcreteKey_k, Nodal::PortsModel>::get().impl());
  if(v.IsObject())
  {
    for(auto& member : v.GetObject())
      asBefore(member.value, alloc);
  }
  else if(v.IsArray())
  {
    for(auto it = v.Begin(); it != v.End();)
    {
      const auto uuid = it->IsObject() && it->HasMember("uuid") && (*it)["uuid"].IsString()
                        && key == (*it)["uuid"].GetString();
      if(uuid)
        it = v.Erase(it);
      else
        asBefore(*it++, alloc);
    }
  }
}
}

TEST_CASE("A Nodal without inputs and outputs is as it was", "[outputs][nodal][execution]")
{
  withPorts([](Fixture& f) {
    // As 3.9.1 saves it: the arrow, and no nodes of the ports
    auto& made = addNodal(f);
    Scenario::Command::AddChildProcess{made, ports_key, ">audio", {}}.redo(f.ctx);
    auto json = readJson(f.json());
    asBefore(json, json.GetAllocator());
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> writer{buf};
    json.Accept(writer);
    f.doc = score::test::load_json(
        score::GUIAppContext(), QByteArray(buf.GetString(), buf.GetSize()), "as-3.9.1");
    REQUIRE(f.doc);
    const auto& ctx = f.doc->context();

    auto& itv = score::test::base_interval(*f.doc);
    const auto it = ossia::find_if(
        itv.processes, [](auto& p) { return qobject_cast<Nodal::Model*>(&p); });
    REQUIRE(it != itv.processes.end());
    auto& nodal = static_cast<Nodal::Model&>(*it);
    REQUIRE(nodal.nodes.size() == 1);
    const auto& sound = *nodal.nodes.begin()->outlets()[0];
    CHECK(Process::isPropagated(sound));
    const auto saved = score::test::save_as_json(*f.doc);
    CHECK_FALSE(saved.contains("NodalPorts"));
    CHECK(level(f) == Catch::Approx(level_of(0)));

    // The port comes with what needs it
    const auto other
        = Scenario::addChildProcess(ctx, nodal, ports_key, ">audio#1", {});
    REQUIRE(other);
    REQUIRE(nodal.portsNode(false));
    REQUIRE(other->outlets()[0]->cables().size() == 1);
    CHECK(nodal.portsNode(false)->inlets()[0]->cables().size() == 1);
    CHECK_FALSE(other->outlets()[0]->propagate());
    CHECK(Process::isPropagated(sound));
    CHECK(level(f) == Catch::Approx(level_of(0) + level_of(1)));
  });
}

namespace
{
score::test::answering& executed(const Process::ProcessModel& p, Fixture& f)
{
  auto& setup = f.doc->context().plugin<Execution::DocumentPlugin>().context().setup;
  const auto it = setup.inlets.find(p.inlets()[0]);
  REQUIRE(it != setup.inlets.end());
  const auto node = dynamic_cast<score::test::answering*>(it->second.first.get());
  REQUIRE(node);
  return *node;
}
}

TEST_CASE("What goes through an interval has ports, as its sound", "[outputs][interval][undo][execution]")
{
  withPorts([](Fixture& f) {
    const bool live = GENERATE(false, true);
    auto& root = score::test::base_interval(*f.doc);
    Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
    auto& scenar = score::test::base_scenario(*f.doc);
    auto& box = m.createIntervalAfter(
        scenar, scenar.startEvent().states().front(),
        {TimeVal::fromMsecs(60000.), 0.3});
    auto& inside = *m.createProcessInNewSlot(box, ports_key, QStringLiteral(">midi"));
    auto& listener = *m.createProcessInNewSlot(root, ports_key, QStringLiteral("midi>"));
    m.commit();
    const auto setPropagate = [&](const Process::Outlet& o, bool b) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Process::SetPropagate{o, b});
    };
    setPropagate(*inside.outlets()[0], true);

    CHECK(Scenario::showsPorts(box, PortType::Midi));
    CHECK_FALSE(Scenario::showsPorts(box, PortType::Texture));
    auto& out = *box.otherOutlets[0];
    auto& in = *box.otherInlets[0];
    CHECK(out.type() == PortType::Midi);
    CHECK(out.propagate());
    CHECK_FALSE(f.json().contains("OtherPorts"));

    const auto before = f.json();
    const auto hears = [&](score::test::OfflinePlayback& p) {
      std::size_t notes = 0;
      for(int i = 0; i < 4; i++)
      {
        p.play(1);
        notes += executed(listener, f).in[0].on.size() + executed(listener, f).in[0].off.size();
      }
      return notes > 0;
    };
    const auto connect = [&](const Process::Port& from, const Process::Port& to) {
      cable(f, from, to);
      QApplication::processEvents();
    };

    SECTION("out")
    {
      if(!live)
        connect(out, *listener.inlets()[0]);
      score::test::OfflinePlayback p{*f.doc};
      if(live)
      {
        CHECK_FALSE(hears(p));
        connect(out, *listener.inlets()[0]);
      }
      CHECK(hears(p));
    }
    SECTION("in, and out with the rest")
    {
      setPropagate(*inside.outlets()[0], false);
      auto source = score::test::add_process(
          *f.doc, QString::fromUtf8(score::uuids::toByteArray(ports_key.impl())), ">midi");
      REQUIRE(source);
      connect(out, *listener.inlets()[0]);
      if(!live)
        connect(*source->outlets()[0], in);
      score::test::OfflinePlayback p{*f.doc};
      if(live)
      {
        CHECK_FALSE(hears(p));
        connect(*source->outlets()[0], in);
      }
      CHECK(hears(p));
      return;
    }
    SECTION("saved with its cable, and undone")
    {
      connect(out, *listener.inlets()[0]);
      const auto json = f.json();
      CHECK(json.contains("OtherPorts"));
      checkUndo(f, before);
      auto other = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
      REQUIRE(other);
      CHECK(difference(score::test::save_as_json(*other), json) == "");
      auto bytes = score::test::reload_via_bytes(score::GUIAppContext(), *f.doc);
      REQUIRE(bytes);
      CHECK(difference(score::test::save_as_json(*bytes), json) == "");
      // All of it goes and comes back
      Selection sel;
      sel.append(box);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::RemoveSelection{
              score::test::base_scenario(*f.doc), sel});
      CHECK_FALSE(f.json().contains("OtherPorts"));
      f.doc->commandStack().undo();
      auto& back = *score::test::base_scenario(*f.doc).intervals.begin();
      CHECK(back.otherOutlets[0]->cables().size() == 1);
      f.doc->commandStack().redo();
      f.doc->commandStack().undo();
    }
    SECTION("what stays in it")
    {
      setPropagate(out, false);
      CHECK(Dataflow::outletsLeaving(root, PortType::Midi).empty());
      CHECK(Dataflow::outletsLeaving(box, PortType::Midi).size() == 1);
      checkUndo(f, before);
    }
  });
}

TEST_CASE("The graph of a lane or of a pad goes with it", "[effects][noterack][undo]")
{
  withPorts([](Fixture& f) {
    const auto place = make(f, GENERATE(In::Lane, In::Pad));
    CAPTURE(int(place.kind));
    const auto graph = place.host;
    const auto id = graph->id();
    const auto holder = Process::parentProcess(graph);
    REQUIRE(holder);
    const auto entries = [&] {
      if(const auto seq = qobject_cast<const EffectSequencer::Model*>(holder))
        return seq->lanes().size();
      return safe_cast<const NoteRack::Model*>(holder)->pads().size();
    };
    REQUIRE(entries() == 1);
    const auto before = f.json();
    for(auto& editor : f.ctx.app.interfaces<score::ObjectEditorList>())
      if(editor.remove(
             Selection::fromList({const_cast<Process::ProcessModel*>(graph)}), f.ctx, score::RemovalLinks::Reconnect))
        break;
    CHECK(entries() == 0);
    CHECK(holder->asHost()->childProcesses().find(id)
          == holder->asHost()->childProcesses().end());
    checkUndo(f, before);
  });
}

TEST_CASE("A preset of a Nodal gives back the level of its outlets", "[outputs][nodal][presets]")
{
  withPorts([](Fixture& f) {
    auto& nodal = addNodal(f);
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        nodal.userPorts()->makeAdd(false, PortType::Audio, {}));
    auto& out = safe_cast<Process::AudioOutlet&>(*nodal.outlets().back());
    out.setGain(0.25);
    out.setUpmix(1, 4);
    Process::ProcessModel& process = nodal;
    const auto preset = process.savePreset();
    out.setGain(0.75);
    out.setUpmix(0, 0);
    process.loadPreset(preset);
    REQUIRE(nodal.outlets().back() == &out);
    CHECK(out.gain() == 0.25);
    CHECK(out.upmixMode() == 1);
    CHECK(out.upmixChannels() == 4);
  });
}
