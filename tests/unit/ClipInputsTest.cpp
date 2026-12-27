// What comes in the clips of tracks and launchers from outside of them.

#include "AllocCounter.hpp"
#include "ClipsFixture.hpp"
#include <score_test/Events.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/PresetTree.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/Launch.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/UserPorts.hpp>
#include <Media/Merger/Model.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/detail/algorithms.hpp>

#include <chrono>
#include <cstdio>

namespace
{
Process::ProcessModel& addMerger(TrackClip& c, const score::DocumentContext& ctx)
{
  Scenario::Command::AddOnlyProcessToInterval cmd{
      c.content(), Metadata<ConcreteKey_k, Media::Merger::Model>::get(), QString{},
      QPointF{}};
  return cmd.redo(c.content(), ctx);
}

template <typename T>
T* processIn(const Scenario::IntervalModel& itv)
{
  for(auto& p : itv.processes)
    if(p.concreteKey() == Metadata<ConcreteKey_k, T>::get())
      return static_cast<T*>(&p);
  return nullptr;
}

void cable(Fixture& f, const Process::Port& from, const Process::Port& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
  CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
      model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
}

void submit(Fixture& f, score::Command* cmd)
{
  REQUIRE(cmd);
  CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
}

//! A sound which only goes where it is cabled
Process::Outlet& outside(Fixture& f)
{
  auto& itv = score::test::base_interval(*f.doc);
  Scenario::Command::AddOnlyProcessToInterval cmd{
      itv, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.file, QPointF{}};
  auto& snd = static_cast<Media::Sound::ProcessModel&>(cmd.redo(itv, f.ctx));
  snd.setStretchMode(ossia::audio_stretch_mode::None);
  snd.outlets()[0]->setPropagate(false);
  return *snd.outlets()[0];
}

const Nodal::PortsModel* inputs(const auto& c)
{
  return Nodal::portsNode(c.content().processes, true);
}

//! How many inlets of what it is in: the level of its fades is not one.
int heard(const auto& c)
{
  const auto node = inputs(c);
  return node ? int(node->outlets().size()) - bool(fadePort(c.clip())) : 0;
}

//! As a drop on a track does
Id<TrackClip> dropEffect(Fixture& f, Track::Model& t, int64_t start, int64_t length)
{
  Scenario::Command::Macro m{new Command::DropInTrack, f.ctx};
  EditBuilder edit{f.ctx};
  const auto id = edit.create(t, samples(start), samples(length));
  m.submit(new Command::AddClips{edit.finish()});
  auto& c = t.clips.at(id);
  REQUIRE(m.createProcessInNewSlot(
      c.content(), Metadata<ConcreteKey_k, Media::Merger::Model>::get(), {}));
  forwardOutlets(m, c.content());
  m.commit();
  return id;
}

bool hears(const auto& c, const Process::Port& inlet)
{
  const auto node = inputs(c);
  const auto effect = processIn<Media::Merger::Model>(c.content());
  const auto port = node ? node->find(inlet.id()) : nullptr;
  return port && effect && port->cables().size() == 1
         && effect->inlets()[0]->cables().size() == 1
         && port->cables()[0] == effect->inlets()[0]->cables()[0];
}

//! Where the samples come from, over a range that has to be continuous
bool plays(const std::vector<float>& out, int64_t from, int64_t to, int64_t shift)
{
  for(auto i = from; i < to; i++)
    if(position(out[i]) != i + shift)
      return false;
  return true;
}
bool silent(const std::vector<float>& out, int64_t from, int64_t to)
{
  return std::all_of(out.begin() + from, out.begin() + to, [](float v) { return v == 0.f; });
}
}

TEST_CASE("An effect put on a track gets the inlet it needs", "[clips][inputs][undo]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    const auto empty = f.json();
    const auto a = dropEffect(f, t, 0, 10000);
    REQUIRE(t.inlets().size() == 1);
    CHECK(t.inlets()[0]->type() == Process::PortType::Audio);
    CHECK(t.inlets()[0]->name() == "Audio In");
    CHECK(hears(t.clips.at(a), *t.inlets()[0]));
    CHECK(t.kind() == t.clips.at(a).clip().firstProcess()->prettyShortName());

    const auto one = f.json();
    const auto b = dropEffect(f, t, 20000, 10000);
    CHECK(t.inlets().size() == 1);
    CHECK(hears(t.clips.at(b), *t.inlets()[0]));
    const auto two = f.json();

    auto& stack = f.doc->commandStack();
    stack.undo();
    CHECK(f.json() == one);
    stack.undo();
    CHECK(f.json() == empty);
    stack.redo();
    stack.redo();
    CHECK(f.json() == two);

    auto copy = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
    REQUIRE(copy);
    CHECK(score::test::save_as_json(*copy) == two);
    copy = score::test::reload_via_bytes(score::GUIAppContext(), *f.doc);
    REQUIRE(copy);
    CHECK(score::test::save_as_json(*copy) == two);
  });
}

TEST_CASE("Clips hear what is cabled to their track", "[clips][inputs][execution]")
{
  inApp([](Fixture& f) {
    auto& source = outside(f);
    auto& t = f.track();
    dropEffect(f, t, 1000, 3000);
    dropEffect(f, t, 6000, 3000);
    cable(f, source, *t.inlets()[0]);

    score::test::OfflinePlayback p{*f.doc};
    const auto out = p.play(24);
    // This effect always plays whole buffers
    CHECK(silent(out, 0, 512));
    CHECK(plays(out, 1000, 4000, 0));
    CHECK(silent(out, 4096, 5632));
    CHECK(plays(out, 6000, 9000, 0));
    CHECK(silent(out, 9216, int64_t(out.size())));
  });
}

TEST_CASE("The inlets of a track change while it plays", "[clips][inputs][execution][live]")
{
  inApp([](Fixture& f) {
    auto& source = outside(f);
    auto& t = f.track();
    score::test::OfflinePlayback p{*f.doc};
    int64_t at = 0;
    const auto play = [&](int n) {
      auto out = p.play(n);
      at += int64_t(n) * p.frames;
      return out;
    };
    play(4);

    dropEffect(f, t, 0, 3 * rate);
    cable(f, source, *t.inlets()[0]);
    play(4);
    auto from = at;
    auto out = play(4);
    CHECK(plays(out, 0, int64_t(out.size()), from));

    // Another one before it, which is not used
    submit(f, t.userPorts()->makeAdd(true, Process::PortType::Audio, "Other"));
    submit(f, t.userPorts()->makeAdd(true, Process::PortType::Midi, {}));
    play(2);
    from = at;
    out = play(4);
    CHECK(plays(out, 0, int64_t(out.size()), from));

    submit(f, t.userPorts()->makeRemove(*t.inlets()[0]));
    play(2);
    out = play(2);
    CHECK(silent(out, 0, int64_t(out.size())));

    f.doc->commandStack().undo();
    play(2);
    from = at;
    out = play(4);
    CHECK(plays(out, 0, int64_t(out.size()), from));

    int allocations = 0;
    p.asAudio([&] {
      alloc_counter::scope count;
      for(int i = 0; i < 30; i++)
        p.tick();
      allocations = count.allocations();
    });
    CHECK(allocations == 0);
  });
}

TEST_CASE("An inlet of a track comes back with its cables", "[clips][inputs][undo]")
{
  inApp([](Fixture& f) {
    auto& source = outside(f);
    auto& t = f.track();
    const auto a = dropEffect(f, t, 0, 10000);
    const auto b = dropEffect(f, t, 20000, 10000);
    f.sound(t, 40000, 1000);
    submit(f, t.userPorts()->makeAdd(true, Process::PortType::Message, "Speed"));
    cable(f, source, *t.inlets()[0]);
    submit(f, t.userPorts()->makeRename(*t.inlets()[0], "Mic"));
    CHECK(inputs(t.clips.at(a))->outlets()[0]->name() == "Mic");
    for(auto& c : t.clips)
      CHECK(heard(c) == 2);

    for(const int i : {0, 1})
    {
      const auto before = f.json();
      submit(f, t.userPorts()->makeRemove(*t.inlets()[i]));
      for(auto& c : t.clips)
        CHECK(heard(c) == 1);
      const auto after = f.json();
      f.doc->commandStack().undo();
      CHECK(f.json() == before);
      f.doc->commandStack().redo();
      CHECK(f.json() == after);
      f.doc->commandStack().undo();
    }
    CHECK(hears(t.clips.at(b), *t.inlets()[0]));
    submit(f, t.userPorts()->makeRemove(*t.inlets()[0]));
    submit(f, t.userPorts()->makeRemove(*t.inlets()[0]));
    for(auto& c : t.clips)
      CHECK(heard(c) == 0);
  });
}

TEST_CASE("A clip hears the same on another track", "[clips][inputs][copy]")
{
  inApp([](Fixture& f) {
    auto& source = outside(f);
    auto& t = f.track();
    const auto a = dropEffect(f, t, 0, 10000);
    submit(f, t.userPorts()->makeAdd(true, Process::PortType::Message, "Speed"));
    cable(f, source, *t.inlets()[0]);
    auto& other = f.track();
    const auto before = f.json();
    const Placement place{
        .start = samples(500), .settings = {.length = samples(10000)}};

    SECTION("which has no inlet")
    {
      const bool moved = GENERATE(false, true);
      EditBuilder edit{f.ctx};
      const auto id = moved ? edit.move(t.clips.at(a), other, place)
                            : edit.copy(t.clips.at(a), other, place);
      f.submit<Command::MoveClips>(edit);
      // Only the one that was used
      REQUIRE(other.inlets().size() == 1);
      CHECK(other.inlets()[0]->cables().size() == 1);
      CHECK(source.cables().size() == 2);
      CHECK(hears(other.clips.at(id), *other.inlets()[0]));
      CHECK(heard(other.clips.at(id)) == 1);
    }
    SECTION("which has others")
    {
      submit(f, other.userPorts()->makeAdd(true, Process::PortType::Midi, {}));
      submit(f, other.userPorts()->makeAdd(true, Process::PortType::Audio, "Mic"));
      EditBuilder edit{f.ctx};
      const auto id = edit.copy(t.clips.at(a), other, place);
      f.submit<Command::MoveClips>(edit);
      CHECK(other.inlets().size() == 2);
      CHECK(hears(other.clips.at(id), *other.inlets()[1]));
      CHECK(heard(other.clips.at(id)) == 2);
      f.doc->commandStack().undo();
      f.doc->commandStack().undo();
    }
    SECTION("or on the same one")
    {
      EditBuilder edit{f.ctx};
      const auto id = edit.copy(t.clips.at(a), t, place);
      f.submit<Command::MoveClips>(edit);
      CHECK(t.inlets().size() == 2);
      CHECK(hears(t.clips.at(id), *t.inlets()[0]));
      CHECK(heard(t.clips.at(id)) == 2);
    }
    SECTION("from a preset")
    {
      REQUIRE(Process::loadPreset(
          other, static_cast<Process::ProcessModel&>(t).savePreset(), f.ctx));
      REQUIRE(other.inlets().size() == 1);
      CHECK(hears(*other.clips.begin(), *other.inlets()[0]));
    }
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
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
LauncherClip& dropEffect(Fixture& f, Launcher::Model& l, int lane, int row)
{
  Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
  Launcher::Grid grid{m, l};
  const auto [on, scene] = grid.cell({lane, row});
  const auto id = grid.edit.create(l, on, scene, samples(rate), [](LauncherClip& c) {
    auto p = c.placement();
    p.settings.end = EndMode::Loop;
    p.launch.quantization = 0.;
    c.setPlacement(p);
  });
  m.submit(new Command::AddClips{grid.edit.finish()});
  auto& c = l.clips.at(id);
  REQUIRE(m.createProcessInNewSlot(
      c.content(), Metadata<ConcreteKey_k, Media::Merger::Model>::get(), {}));
  forwardOutlets(m, c.content());
  m.commit();
  return c;
}

Process::Inlet& inletOf(const Launcher::Model& l, int lane, int n = 0)
{
  const auto all = l.lanePorts().inletsOf(l.lanes()[lane].id);
  REQUIRE(ossia::valid_index(n, all));
  return *all[n];
}
}

TEST_CASE("An effect put in a lane gets the inlet it needs", "[launcher][inputs][undo]")
{
  inApp([](Fixture& f) {
    auto& l = addLauncher(f);
    auto& stack = f.doc->commandStack();
    const auto empty = f.json();
    auto& a = dropEffect(f, l, 0, 0);
    REQUIRE(l.inlets().size() == 3);
    CHECK(hears(a, inletOf(l, 0)));
    const auto lane = Launcher::laneName(l.lanes(), l.lanes()[0]);
    CHECK(inletOf(l, 0).name() == lane + " Audio In");
    CHECK(inputs(a)->outlets()[0]->name() == "Audio In");

    const auto one = f.json();
    auto& b = dropEffect(f, l, 0, 1);
    CHECK(l.inlets().size() == 3);
    CHECK(hears(b, inletOf(l, 0)));
    auto& c = dropEffect(f, l, 1, 0);
    CHECK(l.inlets().size() == 4);
    CHECK(hears(c, inletOf(l, 1)));
    CHECK(heard(c) == 1);

    const auto all = f.json();
    for(int i = 0; i < 2; i++)
      stack.undo();
    CHECK(f.json() == one);
    stack.undo();
    CHECK(f.json() == empty);
    for(int i = 0; i < 3; i++)
      stack.redo();
    CHECK(f.json() == all);

    for(auto copy : {score::test::reload_via_json(score::GUIAppContext(), *f.doc),
                     score::test::reload_via_bytes(score::GUIAppContext(), *f.doc)})
    {
      REQUIRE(copy);
      CHECK(score::test::save_as_json(*copy) == all);
    }
  });
}

TEST_CASE("The inlets of a lane follow it", "[launcher][inputs][undo]")
{
  inApp([](Fixture& f) {
    using namespace Launcher;
    auto& source = outside(f);
    auto& l = addLauncher(f);
    const auto a = dropEffect(f, l, 0, 0).id();
    const auto b = dropEffect(f, l, 1, 0).id();
    cable(f, source, inletOf(l, 0));
    cable(f, source, inletOf(l, 1));
    const auto lane = l.lanes()[0].id;
    const auto before = f.json();
    EditBuilder edit{f.ctx};

    SECTION("when it is renamed")
    {
      changeLane(edit, l, lane, [](Lane& l) { l.name = "Voice"; });
      f.submit<Command::EditLanes>(edit);
      CHECK(inletOf(l, 0).name() == "Voice Audio In");
      CHECK(inputs(l.clips.at(a))->outlets()[0]->name() == "Audio In");
      submit(f, l.userPorts()->makeRename(inletOf(l, 0), "Voice Mic"));
      CHECK(inputs(l.clips.at(a))->outlets()[0]->name() == "Mic");
      f.doc->commandStack().undo();
    }
    SECTION("when it is moved")
    {
      moveLane(edit, l, lane, 1);
      f.submit<Command::EditLanes>(edit);
      CHECK(l.lanePorts().laneOf(*l.inlets()[2]) == l.lanes()[0].id);
      CHECK(l.lanePorts().laneOf(*l.inlets()[3]) == lane);
      CHECK(hears(l.clips.at(a), inletOf(l, 1)));
    }
    SECTION("when it is copied")
    {
      duplicateLane(edit, l, lane);
      f.submit<Command::EditLanes>(edit);
      REQUIRE(l.lanes().size() == 3);
      CHECK(l.inlets().size() == 5);
      CHECK(inletOf(l, 1).cables().size() == 1);
      CHECK(source.cables().size() == 3);
      const auto copy = l.at(l.lanes()[1].id, l.clips.at(a).scene());
      REQUIRE(copy);
      CHECK(hears(*copy, inletOf(l, 1)));
    }
    SECTION("when it is removed")
    {
      removeLane(edit, l, lane);
      f.submit<Command::EditLanes>(edit);
      CHECK(l.inlets().size() == 3);
      CHECK(source.cables().size() == 1);
      CHECK(hears(l.clips.at(b), inletOf(l, 0)));
    }
    SECTION("when one is removed")
    {
      submit(f, l.userPorts()->makeRemove(inletOf(l, 0)));
      CHECK(heard(l.clips.at(a)) == 0);
      CHECK(heard(l.clips.at(b)) == 1);
      CHECK(source.cables().size() == 1);
      f.doc->commandStack().undo();
      CHECK(f.json() == before);
      f.doc->commandStack().redo();
    }
    SECTION("when one is added")
    {
      auto cmd = l.lanePorts().makeAdd(lane, true, Process::PortType::Audio, "Key");
      submit(f, cmd);
      CHECK(l.lanePorts().laneOf(*l.inlets()[3]) == lane);
      CHECK(heard(l.clips.at(a)) == 2);
      CHECK(heard(l.clips.at(b)) == 1);
    }
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
  });
}

TEST_CASE("A clip hears the inlets of the lane it goes to", "[launcher][inputs][copy]")
{
  inApp([](Fixture& f) {
    using namespace Launcher;
    auto& source = outside(f);
    auto& l = addLauncher(f);
    const auto a = dropEffect(f, l, 0, 0).id();
    dropEffect(f, l, 1, 1);
    dropEffect(f, l, 2, 2);
    cable(f, source, inletOf(l, 0));
    submit(f, l.userPorts()->makeRemove(inletOf(l, 2)));
    const auto before = f.json();
    EditBuilder edit{f.ctx};
    auto p = l.clips.at(a).placement();

    SECTION("which has one")
    {
      p.lane = l.lanes()[1].id;
      edit.place(l.clips.at(a), p);
      f.submit<Command::MoveClips>(edit);
      CHECK(hears(l.clips.at(a), inletOf(l, 1)));
      CHECK(l.inlets().size() == 4);
    }
    SECTION("which has none")
    {
      p.lane = l.lanes()[2].id;
      edit.place(l.clips.at(a), p);
      f.submit<Command::MoveClips>(edit);
      CHECK(l.inlets().size() == 5);
      CHECK(hears(l.clips.at(a), inletOf(l, 2)));
      CHECK(source.cables().size() == 2);
    }
    SECTION("or those of a track")
    {
      auto& t = f.track();
      const auto id = edit.copy(
          l.clips.at(a), t,
          Placement{.start = samples(0), .settings = {.length = samples(1000)}});
      f.submit<Command::AddClips>(edit);
      REQUIRE(t.inlets().size() == 1);
      CHECK(t.inlets()[0]->name() == "Audio In");
      CHECK(hears(t.clips.at(id), *t.inlets()[0]));
      CHECK(source.cables().size() == 2);
      return;
    }
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
  });
}

TEST_CASE("The clips of a lane hear what is cabled to it", "[launcher][inputs][execution]")
{
  inApp([](Fixture& f) {
    auto& source = outside(f);
    auto& l = addLauncher(f);
    auto& a = dropEffect(f, l, 0, 0);
    auto& b = dropEffect(f, l, 1, 0);
    cable(f, source, inletOf(l, 0));

    score::test::OfflinePlayback p{*f.doc};
    int64_t at = 0;
    const auto play = [&](int n) {
      auto out = p.play(n);
      at += int64_t(n) * p.frames;
      return out;
    };
    CHECK(silent(play(4), 0, 4 * 512));

    Launcher::launch(l, {.clip = b.id(), .kind = Launcher::Request::Start});
    play(4);
    CHECK(silent(play(4), 0, 4 * 512));

    Launcher::launch(l, {.clip = a.id(), .kind = Launcher::Request::Start});
    play(4);
    auto from = at;
    CHECK(plays(play(4), 0, 4 * 512, from));

    Launcher::launch(l, {.lane = l.lanes()[0].id, .quantization = 0., .kind = Launcher::Request::StopLane});
    play(8);
    CHECK(silent(play(4), 0, 4 * 512));
  });
}

TEST_CASE("The cables inside of a clip whose nodes come late are there", "[clips][execution][lazy]")
{
  inApp([](Fixture& f) {
    auto& t = longTrack(f, f.track());
    auto clips = t.clipsByDate();
    for(auto c : {clips[0], clips[12]})
    {
      auto& merger = addMerger(*c, f.ctx);
      auto& sound = *processIn<Media::Sound::ProcessModel>(c->content());
      cable(f, *sound.outlets()[0], *merger.inlets()[0]);
      static_cast<Process::AudioOutlet&>(*sound.outlets()[0]).setPropagate(false);
      static_cast<Process::AudioOutlet&>(*merger.outlets()[0]).setPropagate(true);
    }

    score::test::OfflinePlayback p{*f.doc};
    std::vector<float> out;
    for(int i = 0; i < 26; i++)
    {
      const auto second = p.play(rate / p.frames);
      out.insert(out.end(), second.begin(), second.end());
      // Not faster than the nodes can come
      score::test::run_events_for(40);
    }
    CHECK(position(out[1000]) == 1000);
    CHECK(position(out[24 * rate + 1000]) == 1000);
  });
}

TEST_CASE("Cost of effects in clips", "[.benchmark][clips][inputs]")
{
  const int count = GENERATE(1, 8, 64);
  const bool shared = GENERATE(false, true);
  inApp([=](Fixture& f) {
    using clock = std::chrono::steady_clock;
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    for(int i = 0; i < count; i++)
      edit.create(t, samples(0), samples(60 * rate), [&](TrackClip& c) {
        f.addSound(c);
        addMerger(c, f.ctx);
      });
    f.submit<Command::AddClips>(edit);
    if(shared)
    {
      submit(f, t.userPorts()->makeAdd(true, Process::PortType::Audio, {}));
      cable(f, outside(f), *t.inlets()[0]);
    }
    for(auto& c : t.clips)
      if(shared)
        cable(
            f, *inputs(c)->outlets()[0],
            *processIn<Media::Merger::Model>(c.content())->inlets()[0]);
      else
        cable(
          f, *processIn<Media::Sound::ProcessModel>(c.content())->outlets()[0],
          *processIn<Media::Merger::Model>(c.content())->inlets()[0]);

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
    }
    ossia::sort(us);
    std::printf(
        "BENCH %d clips, %s: median %.1f us, p99 %.1f us, max %.1f us, %zu nodes\n", count,
        shared ? "one input" : "no input",
        us[us.size() / 2], us[us.size() * 99 / 100], us.back(),
        p.plugin().contextData()->execGraph->get_nodes().size());
  });
}
