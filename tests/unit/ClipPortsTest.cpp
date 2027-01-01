// What a clip gives to what plays in it, and what plays in it gives to its track
// or to its lane.

#include "ClipsFixture.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessHost.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/Launch.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/UserPorts.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/detail/algorithms.hpp>

#include <score_test/PortsProcess.hpp>

#include <chrono>
#include <cstdio>

namespace
{
using score::test::PortsProcess;
const auto ports_key = Metadata<ConcreteKey_k, PortsProcess>::get();

template <typename F>
void withPorts(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    score::test::register_ports_process(ctx);
    Fixture fix{ctx};
    f(fix);
  });
}

void submit(Fixture& f, score::Command* cmd)
{
  REQUIRE(cmd);
  CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
}

void cable(Fixture& f, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
  submit(
      f, new Dataflow::CreateCable{
             model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from,
             to});
}

Process::ProcessModel&
addPorts(const Scenario::IntervalModel& itv, const QString& ports, Fixture& f)
{
  Scenario::Command::AddOnlyProcessToInterval cmd{itv, ports_key, ports, QPointF{}};
  return cmd.redo(const_cast<Scenario::IntervalModel&>(itv), f.ctx);
}

Process::ProcessModel& effectOf(const auto& c)
{
  for(auto& p : c.content().processes)
    if(p.concreteKey() == ports_key)
      return p;
  throw std::runtime_error("no effect");
}

Id<TrackClip> addClip(
    Fixture& f, Track::Model& t, int64_t start, const ClipSettings& s,
    const QString& ports)
{
  EditBuilder edit{f.ctx};
  const auto id = edit.create(t, samples(start), s.length, [&](TrackClip& c) {
    addPorts(c.content(), ports, f);
    auto p = c.placement();
    p.settings = s;
    c.setPlacement(p);
  });
  f.submit<Command::AddClips>(edit);
  return id;
}

score::test::answering& nodeOf(
    const score::test::OfflinePlayback& p, const Process::ProcessModel& proc)
{
  auto& all = p.plugin().context().setup.inlets;
  const auto it = all.find(proc.inlets()[0]);
  REQUIRE(it != all.end());
  const auto node = dynamic_cast<score::test::answering*>(it->second.first.get());
  REQUIRE(node);
  return *node;
}

//! What came in its first inlet in the next buffer
std::vector<float>
received(score::test::OfflinePlayback& p, const Process::ProcessModel& proc)
{
  auto& node = nodeOf(p, proc);
  node.in.clear();
  p.play(1);
  return node.in.empty() ? std::vector<float>{} : node.in[0].values;
}

std::size_t fades(const score::test::OfflinePlayback& p)
{
  return ossia::count_if(
      p.plugin().contextData()->execGraph->get_nodes(),
      [](auto n) { return n->label() == "Fade"; });
}
}

TEST_CASE("The fades of a clip reach any effect in it", "[clips][fade][execution]")
{
  const auto ports = GENERATE(
      as<QString>{}, "control,midi>midi", "control,audio>audio", "control>value",
      "control,texture>texture");
  CAPTURE(ports.toStdString());
  withPorts([&](Fixture& f) {
    auto& t = f.track();
    const auto id = addClip(
        f, t, 1000,
        {.length = samples(20000), .fadeIn = samples(5000), .fadeOut = samples(8000),
         .gain = 0.5},
        ports);
    auto& c = t.clips.at(id);
    submit(f, makeSetFadePort(c.clip(), true));
    CHECK(c.clip().canFade());
    cable(f, *fadePort(c.clip()), *effectOf(c).inlets()[0]);

    score::test::OfflinePlayback p{*f.doc};
    CHECK(received(p, effectOf(c)).empty());
    for(int64_t end = 2 * p.frames; end < 22000; end += p.frames)
    {
      CAPTURE(end);
      const auto got = received(p, effectOf(c));
      if(end - p.frames >= 21000)
      {
        CHECK(got.empty());
        continue;
      }
      REQUIRE(got.size() == 1);
      const double at = double(end - 1000);
      const double expected = std::clamp(at / 5000., 0., 1.)
                              * std::clamp((20000. - at) / 8000., 0., 1.);
      CHECK(got[0] == Catch::Approx(expected).margin(1e-4));
    }
  });
}

TEST_CASE("The fades of a clip cost nothing when nobody listens", "[clips][fade][execution][live]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    const auto id = addClip(
        f, t, 0, {.length = samples(10 * rate), .fadeIn = samples(5 * rate)},
        "control,midi>midi");
    auto& c = t.clips.at(id);
    submit(f, makeSetFadePort(c.clip(), true));

    score::test::OfflinePlayback p{*f.doc};
    p.play(4);
    CHECK(fades(p) == 0);

    cable(f, *fadePort(c.clip()), *effectOf(c).inlets()[0]);
    p.play(2);
    CHECK(fades(p) == 1);
    const auto got = received(p, effectOf(c));
    REQUIRE(got.size() == 1);
    CHECK(got[0] == Catch::Approx(7. * p.frames / (5 * rate)).margin(1e-4));

    f.doc->commandStack().undo();
    p.play(2);
    CHECK(fades(p) == 0);
    CHECK(received(p, effectOf(c)).empty());

    f.doc->commandStack().redo();
    p.play(2);
    CHECK(received(p, effectOf(c)).size() == 1);
    submit(f, makeSetFadePort(c.clip(), false));
    p.play(2);
    CHECK(fades(p) == 0);
    f.doc->commandStack().undo();
    p.play(2);
    CHECK(fades(p) == 1);
    CHECK(received(p, effectOf(c)).size() == 1);
  });
}

TEST_CASE("The fade port of a clip", "[clips][fade][undo]")
{
  withPorts([](Fixture& f) {
    auto& stack = f.doc->commandStack();
    auto& t = f.track();
    const auto id
        = addClip(f, t, 0, {.length = samples(10000)}, "control,midi>midi");
    auto& c = t.clips.at(id);
    CHECK_FALSE(c.clip().canFade());
    const auto none = f.json();
    CHECK(makeSetFadePort(c.clip(), false) == nullptr);
    submit(f, makeSetFadePort(c.clip(), true));
    REQUIRE(fadePort(c.clip()));
    CHECK(fadePort(c.clip())->name() == "Fade");
    CHECK(makeSetFadePort(c.clip(), true) == nullptr);
    cable(f, *fadePort(c.clip()), *effectOf(c).inlets()[0]);

    const auto back = [&](const QByteArray& before) {
      const auto after = f.json();
      stack.undo();
      CHECK(f.json() == before);
      stack.redo();
      CHECK(f.json() == after);
    };

    SECTION("alone")
    {
      const auto there = f.json();
      submit(f, makeSetFadePort(c.clip(), false));
      CHECK_FALSE(fadePort(c.clip()));
      CHECK_FALSE(Nodal::portsNode(c.content().processes, true));
      back(there);
      stack.undo();
      stack.undo();
      stack.undo();
      CHECK(f.json() == none);
    }
    SECTION("with the inputs of the track")
    {
      const auto alone = f.json();
      submit(f, t.userPorts()->makeAdd(true, Process::PortType::Midi, {}));
      submit(f, t.userPorts()->makeAdd(true, Process::PortType::Audio, {}));
      const auto node = Nodal::portsNode(c.content().processes, true);
      REQUIRE(node);
      REQUIRE(node->outlets().size() == 3);
      CHECK(node->outlets().back() == fadePort(c.clip()));

      auto there = f.json();
      submit(f, makeSetFadePort(c.clip(), false));
      CHECK(node->outlets().size() == 2);
      back(there);
      stack.undo();
      for(int i : {0, 1})
      {
        submit(f, t.userPorts()->makeRemove(*t.inlets()[i]));
        back(there);
        stack.undo();
        CHECK(f.json() == there);
      }
      submit(f, t.userPorts()->makeRemove(*t.inlets()[0]));
      submit(f, t.userPorts()->makeRemove(*t.inlets()[0]));
      CHECK(f.json() == alone);
    }
    SECTION("in another track, and saved")
    {
      auto& other = f.track();
      submit(f, other.userPorts()->makeAdd(true, Process::PortType::Message, {}));
      const auto before = f.json();
      EditBuilder edit{f.ctx};
      const auto copy = edit.copy(
          c, other, Placement{.start = samples(0), .settings = c.clip().settings()});
      f.submit<Command::MoveClips>(edit);
      const auto& made = other.clips.at(copy).clip();
      REQUIRE(fadePort(made));
      CHECK(fadePort(made)->cables().size() == 1);
      CHECK(other.inlets().size() == 1);
      CHECK(Nodal::portsNode(made.content().processes, true)->outlets().size() == 2);
      back(before);

      const auto all = f.json();
      for(auto doc : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                      score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
      {
        REQUIRE(doc);
        CHECK(score::test::save_as_json(*doc) == all);
      }
    }
  });
}

namespace
{
Launcher::Model& addLauncher(Fixture& f)
{
  auto proc
      = score::test::add_process(*f.doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {});
  REQUIRE(proc);
  return static_cast<Launcher::Model&>(*proc);
}

//! As a drop on a cell does
LauncherClip& drop(
    Fixture& f, Launcher::Model& l, int lane, int row, const QString& ports,
    const ClipSettings& s)
{
  Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
  Launcher::Grid grid{m, l};
  const auto [on, scene] = grid.cell({lane, row});
  const auto id = grid.edit.create(l, on, scene, s.length, [&](LauncherClip& c) {
    auto p = c.placement();
    p.settings = s;
    p.launch.quantization = 0.;
    c.setPlacement(p);
  });
  m.submit(new Command::AddClips{grid.edit.finish()});
  auto& c = l.clips.at(id);
  REQUIRE(m.createProcessInNewSlot(c.content(), ports_key, ports));
  forwardOutlets(m, c.content());
  m.commit();
  return c;
}
}

TEST_CASE("An effect dropped in a lane finds the fades of its clip", "[launcher][fade][execution]")
{
  withPorts([](Fixture& f) {
    auto& l = addLauncher(f);
    const auto empty = f.json();
    auto& c = drop(
        f, l, 0, 0, "control,audio>audio",
        {.length = samples(60 * rate), .fadeIn = samples(4096),
         .fadeOut = samples(8192)});
    REQUIRE(fadePort(c.clip()));
    CHECK(effectOf(c).inlets()[1]->cables().size() == 1);
    const auto all = f.json();
    f.doc->commandStack().undo();
    CHECK(f.json() == empty);
    f.doc->commandStack().redo();
    CHECK(f.json() == all);

    auto& clip = *l.clips.begin();
    cable(f, *fadePort(clip.clip()), *effectOf(clip).inlets()[0]);
    score::test::OfflinePlayback p{*f.doc};
    p.play(4);
    Launcher::launch(l, {.clip = clip.id(), .kind = Launcher::Request::Start});
    p.play(12);
    CHECK(received(p, effectOf(clip)) == std::vector{1.f});

    Launcher::launch(
        l, {.lane = l.lanes()[0].id, .quantization = 0.,
            .kind = Launcher::Request::StopLane});
    std::vector<float> down;
    for(int i = 0; i < 24; i++)
      for(float v : received(p, effectOf(clip)))
        down.push_back(v);
    REQUIRE(down.size() >= 15);
    CHECK(down.back() == Catch::Approx(0.f).margin(1e-4));
    CHECK(std::ranges::is_sorted(down, std::greater{}));
    CHECK(ossia::any_of(down, [](float v) { return v > 0.3f && v < 0.7f; }));
  });
}

namespace
{
//! As a drop on a track does
Id<TrackClip> drop(
    Fixture& f, Track::Model& t, int64_t start, int64_t length, const QString& ports)
{
  Scenario::Command::Macro m{new Command::DropInTrack, f.ctx};
  EditBuilder edit{f.ctx};
  const auto id = edit.create(t, samples(start), samples(length));
  m.submit(new Command::AddClips{edit.finish()});
  auto& c = t.clips.at(id);
  REQUIRE(m.createProcessInNewSlot(c.content(), ports_key, ports));
  forwardOutlets(m, c.content());
  m.commit();
  return id;
}

const Nodal::PortsModel* inputs(const auto& c)
{
  return Nodal::portsNode(c.content().processes, true);
}

const Nodal::PortsModel* outputs(const auto& c)
{
  return Nodal::portsNode(c.content().processes, false);
}

//! The values of the effect of the clip leave by this outlet
bool gives(const auto& c, const Process::Port& outlet)
{
  const auto node = outputs(c);
  const auto port = node ? node->find(outlet.id()) : nullptr;
  const auto& from = *effectOf(c).outlets()[0];
  return port && port->cables().size() == 1 && from.cables().size() == 1
         && port->cables()[0] == from.cables()[0];
}

Process::Outlet& valuesOf(const Launcher::Model& l, int lane)
{
  const auto all = l.lanePorts().inClipsOf(l.lanes()[lane].id, false);
  REQUIRE(!all.empty());
  return static_cast<Process::Outlet&>(*all[0]);
}
constexpr float own = score::test::own_value;
}

TEST_CASE("What gives values in a clip gets an outlet on its track", "[clips][outputs][undo]")
{
  withPorts([](Fixture& f) {
    auto& stack = f.doc->commandStack();
    auto& t = f.track();
    const auto empty = f.json();
    const auto a = drop(f, t, 0, 10000, ">value");
    REQUIRE(t.outlets().size() == 1);
    auto& out = *t.outlets()[0];
    CHECK(out.type() == Process::PortType::Message);
    CHECK(out.name() == "Value Out");
    CHECK(gives(t.clips.at(a), out));
    const auto one = f.json();
    const auto b = drop(f, t, 20000, 10000, ">value#1");
    CHECK(t.outlets().size() == 1);
    CHECK(gives(t.clips.at(b), out));
    // It has something else to give
    const auto c = drop(f, t, 40000, 10000, ">value,midi");
    CHECK(effectOf(t.clips.at(c)).outlets()[0]->cables().empty());
    const auto all = f.json();
    stack.undo();
    stack.undo();
    CHECK(f.json() == one);
    stack.undo();
    CHECK(f.json() == empty);
    for(int i = 0; i < 3; i++)
      stack.redo();
    CHECK(f.json() == all);

    submit(f, t.userPorts()->makeRename(*t.outlets()[0], "Level"));
    CHECK(outputs(t.clips.at(a))->inlets().back()->name() == "Level");
    submit(f, t.userPorts()->makeAdd(false, Process::PortType::Message, "Other"));
    CHECK(outputs(t.clips.at(a))->inlets().size() == 3);
    cable(f, *t.outlets()[0], *addPorts(
        score::test::base_interval(*f.doc), "control>value", f).inlets()[0]);
    const auto before = f.json();
    submit(f, t.userPorts()->makeRemove(*t.outlets()[0]));
    CHECK(outputs(t.clips.at(a))->inlets().size() == 2);
    CHECK(effectOf(t.clips.at(a)).outlets()[0]->cables().empty());
    const auto after = f.json();
    stack.undo();
    CHECK(f.json() == before);
    stack.redo();
    CHECK(f.json() == after);
    stack.undo();

    for(auto doc : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                    score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
    {
      REQUIRE(doc);
      CHECK(score::test::save_as_json(*doc) == before);
    }
  });
}

TEST_CASE("What is added to a clip is cabled where nothing is", "[clips][inputs][outputs][undo]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    auto& c = t.clips.at(drop(f, t, 0, 10000, "audio,midi>value"));
    const auto add = [&](std::vector<QString> all) {
      Scenario::Command::Macro m{new Command::DropInTrack, f.ctx};
      std::vector<Id<Process::ProcessModel>> ids;
      for(const auto& ports : all)
      {
        const auto p = m.createProcessInNewSlot(c.content(), ports_key, ports);
        REQUIRE(p);
        ids.push_back(p->id());
      }
      m.commit();
      std::vector<const Process::ProcessModel*> res;
      for(const auto& id : ids)
        res.push_back(&c.content().processes.at(id));
      return res;
    };
    const auto cabled = [](const auto& ports) {
      std::vector<bool> res;
      for(const Process::Port* p : ports)
        res.push_back(!p->cables().empty());
      return res;
    };
    using V = std::vector<bool>;
    CHECK(cabled(effectOf(c).inlets()) == V{true, true});
    CHECK(cabled(effectOf(c).outlets()) == V{true});

    const auto before = f.json();
    {
      const auto p = add({"audio>value#1"}).front();
      CHECK(cabled(p->inlets()) == V{false});
      CHECK(cabled(p->outlets()) == V{false});
    }
    f.doc->commandStack().undo();
    CHECK(f.json() == before);

    // Each side by itself
    const auto from = effectOf(c).inlets()[0]->cables()[0];
    submit(f, new Dataflow::RemoveCable{
                  score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc),
                  from.find(f.ctx)});
    {
      const auto p = add({"audio>value#1"}).front();
      CHECK(cabled(p->inlets()) == V{true});
      CHECK(cabled(p->outlets()) == V{false});
    }
    // One that sends images or notes besides what does is not sent
    const auto midi = add({">midi", ">midi#1"});
    for(const auto p : midi)
    {
      CHECK(cabled(p->outlets()) == V{true});
      CHECK_FALSE(p->outlets()[0]->propagate());
    }
    const auto third = add({">midi#2"}).front();
    CHECK(cabled(third->outlets()) == V{false});
    CHECK_FALSE(third->outlets()[0]->propagate());
    // A sound always is
    const auto sounds = add({">audio"});
    CHECK(cabled(sounds.front()->outlets()) == V{true});
    CHECK(cabled(add({">audio#1"}).front()->outlets()) == V{true});
  });
}

TEST_CASE("The values of the clips leave their track", "[clips][outputs][execution][live]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    drop(f, t, 0, 2048, ">value#1");
    drop(f, t, 4096, 2048, ">value#2");
    auto& to = addPorts(score::test::base_interval(*f.doc), "control>value", f);
    cable(f, *t.outlets()[0], *to.inlets()[0]);

    score::test::OfflinePlayback p{*f.doc};
    for(int i = 0; i < 4; i++)
      CHECK(received(p, to) == std::vector{own + 1});
    for(int i = 0; i < 4; i++)
      CHECK(received(p, to).empty());
    for(int i = 0; i < 4; i++)
      CHECK(received(p, to) == std::vector{own + 2});
    CHECK(received(p, to).empty());

    // While it plays
    drop(f, t, 0, 10 * rate, ">value#3");
    p.play(2);
    CHECK(received(p, to) == std::vector{own + 3});
    submit(f, t.userPorts()->makeRemove(*t.outlets()[0]));
    p.play(2);
    CHECK(received(p, to).empty());
    f.doc->commandStack().undo();
    p.play(2);
    CHECK(received(p, to) == std::vector{own + 3});
  });
}

TEST_CASE("The outputs of a clip are after what is dropped in it", "[clips][outputs]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    drop(f, t, 0, 10000, ">value");
    auto& c = t.clips.at(drop(f, t, 20000, 10000, "control,audio>audio"));
    const auto& effect = effectOf(c);
    REQUIRE(outputs(c));
    REQUIRE(inputs(c));
    CHECK(inputs(c)->position().x() < effect.position().x());
    CHECK(effect.position().x() + 50. < outputs(c)->position().x());
  });
}

TEST_CASE("The values of a clip leave from where it goes", "[clips][outputs][copy][undo]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    auto& c = t.clips.at(drop(f, t, 0, 10000, ">value"));
    auto& to = addPorts(score::test::base_interval(*f.doc), "control>value", f);
    cable(f, *t.outlets()[0], *to.inlets()[0]);
    auto& other = f.track();
    const auto before = f.json();
    const bool moved = GENERATE(false, true);
    const Placement place{
        .start = samples(500), .settings = {.length = samples(10000)}};
    EditBuilder edit{f.ctx};
    const auto id = moved ? edit.move(c, other, place) : edit.copy(c, other, place);
    f.submit<Command::MoveClips>(edit);
    REQUIRE(other.outlets().size() == 1);
    CHECK(gives(other.clips.at(id), *other.outlets()[0]));
    CHECK(to.inlets()[0]->cables().size() == 2);
    const auto after = f.json();
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
    f.doc->commandStack().redo();
    CHECK(f.json() == after);
  });
}

namespace
{
Process::Outlet& soundOf(const TrackClip& c)
{
  for(auto& p : c.content().processes)
    if(!p.madeByParent())
      return *p.outlets()[0];
  throw std::runtime_error("no sound");
}
}

TEST_CASE("A clip has the outputs of its track", "[clips][outputs][execution][live]")
{
  using Process::PortType;
  withPorts([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 20 * 512);
    {
      EditBuilder edit{f.ctx};
      auto p = c.placement();
      p.settings.gain = 0.5;
      p.settings.setFadeIn(samples(2000));
      edit.place(c, p);
      f.submit<Command::FadeClips>(edit);
    }
    REQUIRE(t.outlets().size() == 1);
    const auto out = [&] { return output(c.clip(), PortType::Audio); };
    REQUIRE(out());
    CHECK(out()->name() == t.outlets()[0]->name());
    CHECK(out()->cables().empty());
    CHECK(!output(c.clip(), PortType::Midi));
    auto& sound = soundOf(c);
    REQUIRE(sound.propagate());

    const auto play = [&] {
      score::test::OfflinePlayback p{*f.doc};
      return p.play(8);
    };
    const auto before = play();
    CHECK(ossia::any_of(before, [](float v) { return std::abs(v) > 0.; }));

    SECTION("which are heard once, with the fades")
    {
      cable(f, sound, *out());
      CHECK(!sound.propagate());
      CHECK(!Process::isPropagated(sound));
      CHECK(leaves(c.content(), PortType::Audio));
      CHECK(play() == before);
      // As the previews saved it
      submit(f, new Process::SetPropagate{sound, true});
      CHECK(!Process::isPropagated(sound));
      CHECK(leaves(c.content(), PortType::Audio));
      CHECK(play() == before);
      f.doc->commandStack().undo();
      f.doc->commandStack().undo();
      CHECK(Process::isPropagated(sound));
      CHECK(play() == before);
    }
    SECTION("which change while it plays")
    {
      score::test::OfflinePlayback p{*f.doc};
      const auto next = [&](int at) {
        p.play(1);
        const auto got = p.play(1);
        CHECK(got == std::vector<float>(
                  before.begin() + (at + 1) * p.frames, before.begin() + (at + 2) * p.frames));
      };
      p.play(1);
      cable(f, sound, *out());
      next(1);
      submit(f, new Process::SetPropagate{sound, true});
      next(3);
      f.doc->commandStack().undo();
      f.doc->commandStack().undo();
      next(5);
    }
    SECTION("and go with the outlet of the track")
    {
      cable(f, sound, *out());
      const auto with = f.json();
      submit(f, t.userPorts()->makeRemove(*t.outlets()[0]));
      CHECK(!outputs(c));
      CHECK(sound.cables().empty());
      // Without outputs it goes up by itself
      CHECK(Process::isPropagated(sound));
      CHECK(play() == before);
      f.doc->commandStack().undo();
      CHECK(f.json() == with);
      submit(f, t.userPorts()->makeRename(*t.outlets()[0], "Main"));
      CHECK(out()->name() == "Main");
      f.doc->commandStack().undo();
      CHECK(f.json() == with);
      for(auto doc : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                      score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
      {
        REQUIRE(doc);
        CHECK(score::test::save_as_json(*doc) == with);
      }
    }
    SECTION("which it brings to another track")
    {
      cable(f, sound, *out());
      submit(f, new Process::SetPropagate{sound, false});
      auto& other = f.track();
      const auto there = f.json();
      const bool moved = GENERATE(false, true);
      const Placement place{
          .start = samples(0), .settings = {.length = samples(20 * 512)}};
      EditBuilder edit{f.ctx};
      const auto id = moved ? edit.move(c, other, place) : edit.copy(c, other, place);
      f.submit<Command::MoveClips>(edit);
      REQUIRE(other.outlets().size() == 1);
      CHECK(other.outlets()[0]->type() == PortType::Audio);
      const auto inner = output(other.clips.at(id).clip(), PortType::Audio);
      REQUIRE(inner);
      CHECK(inner->cables().size() == 1);
      const auto after = f.json();
      f.doc->commandStack().undo();
      CHECK(f.json() == there);
      f.doc->commandStack().redo();
      CHECK(f.json() == after);
    }
    SECTION("without a slot of its own")
    {
      CHECK(ossia::none_of(
          c.content().smallView(), [](const Scenario::Slot& s) { return s.nodal; }));
    }
  });
}

TEST_CASE("A clip has the outputs of its lane", "[launcher][outputs][undo]")
{
  using Process::PortType;
  withPorts([](Fixture& f) {
    auto& l = addLauncher(f);
    auto& stack = f.doc->commandStack();
    const ClipSettings s{.length = samples(rate), .end = EndMode::Loop};
    const auto a = drop(f, l, 0, 0, ">audio", s).id();
    const auto b = drop(f, l, 1, 0, ">midi", s).id();
    const auto has = [&](const auto& id, PortType type) {
      return output(l.clips.at(id).clip(), type) != nullptr;
    };
    CHECK(has(a, PortType::Audio));
    CHECK(!has(a, PortType::Midi));
    CHECK(has(b, PortType::Midi));
    CHECK(output(l.clips.at(a).clip(), PortType::Audio)->name() == "Audio");

    const auto before = f.json();
    const bool cabled = GENERATE(false, true);
    // It was when it was dropped. Without, as the previews saved it.
    if(!cabled)
    {
      Process::setPropagates(*effectOf(l.clips.at(a)).outlets()[0], false, f.ctx);
      submit(
          f, new Process::SetPropagate{*effectOf(l.clips.at(a)).outlets()[0], true});
    }
    const auto there = f.json();

    // The outlets of the other lane are its outputs, with the one that it needs
    EditBuilder edit{f.ctx};
    auto p = l.clips.at(a).placement();
    p.lane = l.lanes()[1].id;
    p.scene = l.clips.at(b).scene();
    edit.remove(l.clips.at(b));
    edit.place(l.clips.at(a), p);
    f.submit<Command::MoveClips>(edit);
    CHECK(has(a, PortType::Audio));
    CHECK(has(a, PortType::Midi));
    CHECK(output(l.clips.at(a).clip(), PortType::Audio)->cables().size() == cabled);
    const auto after = f.json();
    stack.undo();
    CHECK(f.json() == there);
    stack.redo();
    CHECK(f.json() == after);
    stack.undo();
    if(!cabled)
    {
      stack.undo();
      stack.undo();
    }
    CHECK(f.json() == before);

    // Those that the menu of the node offers are for the lane
    const auto offered
        = l.lanePorts().newOutletsFor(*outputs(l.clips.at(a)));
    CHECK(offered.size() == 4);
    CHECK(!l.lanePorts().canAddFor(l.clips.at(a).content(), false, PortType::Audio));
    REQUIRE(l.lanePorts().canAddFor(l.clips.at(a).content(), false, PortType::Texture));
    submit(f, l.lanePorts().makeOutletFor(l.clips.at(a).content(), PortType::Texture, {}));
    CHECK(has(a, PortType::Texture));
    CHECK(!has(b, PortType::Texture));
    stack.undo();
    CHECK(f.json() == before);
  });
}

TEST_CASE("The lanes have outlets for values", "[launcher][outputs][undo]")
{
  withPorts([](Fixture& f) {
    using namespace Launcher;
    auto& stack = f.doc->commandStack();
    auto& l = addLauncher(f);
    const auto empty = f.json();
    const ClipSettings s{.length = samples(rate), .end = EndMode::Loop};
    const auto a = drop(f, l, 0, 0, ">value#1", s).id();
    const auto b = drop(f, l, 1, 0, ">value#2", s).id();
    CHECK(gives(l.clips.at(a), valuesOf(l, 0)));
    CHECK(gives(l.clips.at(b), valuesOf(l, 1)));
    const auto name = laneName(l.lanes(), l.lanes()[0]);
    CHECK(valuesOf(l, 0).name() == name + " Value Out");
    CHECK(outputs(l.clips.at(a))->inlets()[0]->name() == "Value Out");
    stack.undo();
    stack.undo();
    CHECK(f.json() == empty);
    stack.redo();
    stack.redo();

    auto& to = addPorts(score::test::base_interval(*f.doc), "control>value", f);
    drop(f, l, 2, 1, ">value#3", s);
    cable(f, valuesOf(l, 0), *to.inlets()[0]);
    const auto before = f.json();
    EditBuilder edit{f.ctx};
    const auto lane = l.lanes()[0].id;

    SECTION("when it is renamed")
    {
      changeLane(edit, l, lane, [](Lane& l) { l.name = "Voice"; });
      f.submit<Command::EditLanes>(edit);
      CHECK(valuesOf(l, 0).name() == "Voice Value Out");
      CHECK(outputs(l.clips.at(a))->inlets()[0]->name() == "Value Out");
    }
    SECTION("when it is copied")
    {
      duplicateLane(edit, l, lane);
      f.submit<Command::EditLanes>(edit);
      const auto copy = l.at(l.lanes()[1].id, l.clips.at(a).scene());
      REQUIRE(copy);
      CHECK(gives(*copy, valuesOf(l, 1)));
      CHECK(to.inlets()[0]->cables().size() == 2);
    }
    SECTION("when it is removed")
    {
      removeLane(edit, l, lane);
      f.submit<Command::EditLanes>(edit);
      CHECK(to.inlets()[0]->cables().empty());
      CHECK(gives(l.clips.at(b), valuesOf(l, 0)));
    }
    SECTION("when a clip changes lanes")
    {
      auto p = l.clips.at(a).placement();
      p.lane = l.lanes()[2].id;
      edit.place(l.clips.at(a), p);
      f.submit<Command::MoveClips>(edit);
      CHECK(gives(l.clips.at(a), valuesOf(l, 2)));
      // It has its own outlet, which goes nowhere
      CHECK(to.inlets()[0]->cables().size() == 1);
    }
    SECTION("when one is removed")
    {
      submit(f, l.userPorts()->makeRemove(valuesOf(l, 0)));
      CHECK(!outputs(l.clips.at(a)));
      CHECK(outputs(l.clips.at(b)));
    }
    SECTION("when others are added")
    {
      submit(f, l.lanePorts().makeAdd(lane, false, Process::PortType::Message, "More"));
      submit(f, l.lanePorts().makeAdd(lane, false, Process::PortType::Message, {}));
      CHECK(outputs(l.clips.at(a))->inlets().size() == 3);
      CHECK(outputs(l.clips.at(b))->inlets().size() == 1);
      const auto all = l.lanePorts().inClipsOf(lane, false);
      REQUIRE(all.size() == 3);
      const auto there = f.json();
      submit(f, l.userPorts()->makeRemove(*all[1]));
      stack.undo();
      CHECK(f.json() == there);
      stack.undo();
    }
    const auto after = f.json();
    stack.undo();
    CHECK(f.json() == before);
    stack.redo();
    CHECK(f.json() == after);
    for(auto doc : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                    score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
    {
      REQUIRE(doc);
      CHECK(score::test::save_as_json(*doc) == after);
    }
  });
}

TEST_CASE("The values of the clips leave their lane", "[launcher][outputs][execution]")
{
  withPorts([](Fixture& f) {
    auto& l = addLauncher(f);
    const ClipSettings s{.length = samples(rate), .end = EndMode::Loop};
    const auto a = drop(f, l, 0, 0, ">value#1", s).id();
    const auto b = drop(f, l, 1, 0, ">value#2", s).id();
    auto& to = addPorts(score::test::base_interval(*f.doc), "control>value", f);
    cable(f, valuesOf(l, 0), *to.inlets()[0]);

    score::test::OfflinePlayback p{*f.doc};
    p.play(4);
    CHECK(received(p, to).empty());
    Launcher::launch(l, {.clip = b, .kind = Launcher::Request::Start});
    p.play(4);
    CHECK(received(p, to).empty());
    Launcher::launch(l, {.clip = a, .kind = Launcher::Request::Start});
    p.play(4);
    CHECK(received(p, to) == std::vector{own + 1});
    Launcher::launch(
        l, {.lane = l.lanes()[0].id, .quantization = 0.,
            .kind = Launcher::Request::StopLane});
    p.play(4);
    CHECK(received(p, to).empty());
  });
}

TEST_CASE("An automation in a clip waits for its address", "[clips][outputs]")
{
  withPorts([](Fixture& f) {
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    const auto id = edit.create(t, samples(0), samples(rate));
    f.submit<Command::AddClips>(edit);
    Scenario::Command::Macro m{new Command::DropInTrack, f.ctx};
    REQUIRE(m.createProcessInNewSlot(
        t.clips.at(id).content(),
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f")),
        {}));
    forwardOutlets(m, t.clips.at(id).content());
    m.commit();
    CHECK(t.outlets().empty());
  });
}

TEST_CASE("Cost of the ports of clips", "[.benchmark][clips]")
{
  const int count = GENERATE(1, 8, 64);
  const std::string mode = GENERATE(
      as<std::string>{}, "none", "a fade", "a cabled fade", "a value out",
      "a cabled value out");
  withPorts([&](Fixture& f) {
    using clock = std::chrono::steady_clock;
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    const bool out = mode.ends_with("value out");
    for(int i = 0; i < count; i++)
      edit.create(t, samples(0), samples(60 * rate), [&](TrackClip& c) {
        addPorts(c.content(), out ? ">value#1" : "control>value#1", f);
      });
    f.submit<Command::AddClips>(edit);
    auto& to = addPorts(score::test::base_interval(*f.doc), "control>value", f);
    if(mode != "none" && !out)
      for(auto& c : t.clips)
      {
        submit(f, makeSetFadePort(c.clip(), true));
        if(mode.starts_with("a cabled"))
          cable(f, *fadePort(c.clip()), *effectOf(c).inlets()[0]);
      }
    if(mode == "a cabled value out")
    {
      submit(f, t.userPorts()->makeAdd(false, Process::PortType::Message, {}));
      cable(f, *t.outlets()[0], *to.inlets()[0]);
      for(auto& c : t.clips)
        cable(f, *effectOf(c).outlets()[0], *outputs(c)->inlets()[0]);
    }

    score::test::OfflinePlayback p{*f.doc};
    p.play(200);
    const int ticks = 3000;
    std::vector<double> us;
    us.reserve(ticks);
    for(int i = 0; i < ticks; i++)
    {
      if(i % 10 == 0)
        QApplication::processEvents();
      p.asAudio([&] {
        const auto from = clock::now();
        p.tick();
        us.push_back(
            std::chrono::duration<double, std::micro>(clock::now() - from).count());
      });
      if(i % 10 == 0)
        for(auto n : p.plugin().contextData()->execGraph->get_nodes())
          if(auto a = dynamic_cast<score::test::answering*>(n))
            a->in.clear();
    }
    ossia::sort(us);
    std::printf(
        "BENCH %d clips, %s: median %.1f us, p99 %.1f us, max %.1f us, %zu nodes\n", count,
        mode.c_str(), us[us.size() / 2], us[us.size() * 99 / 100], us.back(),
        p.plugin().contextData()->execGraph->get_nodes().size());
  });
}
