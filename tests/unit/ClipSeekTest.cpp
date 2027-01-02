// A seek far on a track of many clips: the clip that is there has its nodes, and
// plays from the right sample, whatever the track is in.

#include "ClipsFixture.hpp"

#include <Process/ProcessHost.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Clips/Execution/ClipComponent.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#if defined(SCORE_TEST_HAS_JS)
#include <JS/JSProcessModel.hpp>
#endif
#include <Dataflow/Commands/EditConnection.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Nodal/Process.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>

#include <score/model/ComponentUtils.hpp>

#include <QEventLoop>
#include <QTimer>

namespace
{
const char* const nodal = "f5678806-c431-45c5-ae3a-fae5183380fb";
#if defined(SCORE_TEST_HAS_JS)
const char* const javascript = "846a5de5-47f9-46c5-a898-013cb20951d0";
#endif

Process::ProcessModel& host(Fixture& f, const char* uuid)
{
  auto p = score::test::add_process(*f.doc, uuid, {});
  REQUIRE(p);
  REQUIRE(p->asHost());
  return *p;
}

template <typename T>
T& hosted(Fixture& f, Process::ProcessModel& in)
{
  auto cmd = new Scenario::Command::AddChildProcess{
      in, Metadata<ConcreteKey_k, T>::get(), {}, QPointF{}};
  CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
  return static_cast<T&>(in.asHost()->childProcesses().at(cmd->processId()));
}

Track::Component& component(const Process::ProcessModel& p)
{
  for(auto& c : p.components())
    if(auto t = dynamic_cast<Track::Component*>(c))
      return *t;
  throw std::runtime_error("the track does not play");
}

Track::Model& trackIn(Fixture& f, const Scenario::IntervalModel& itv)
{
  Scenario::Command::AddOnlyProcessToInterval add{
      itv, Metadata<ConcreteKey_k, Track::Model>::get(), QString{}, QPointF{}};
  return longTrack(
      f, static_cast<Track::Model&>(
             add.redo(const_cast<Scenario::IntervalModel&>(itv), f.ctx)));
}

//! Where the sound is right after a seek
int64_t heardAt(score::test::OfflinePlayback& p, int64_t date)
{
  const ossia::time_value to{samples(date).impl};
  p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
  p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
  return position(p.play(1)[0]);
}

ossia::time_value modelDate(const score::test::OfflinePlayback& p, int64_t n)
{
  return p.plugin().context().time(samples(n));
}
}

TEST_CASE("Seek far in a track that another process hosts", "[clips][seek][host]")
{
  inApp([](Fixture& f) {
#if defined(SCORE_TEST_HAS_JS)
    const auto uuid = GENERATE(nodal, javascript);
#else
    const auto uuid = nodal;
#endif
    CAPTURE(uuid);
    auto& h = host(f, uuid);
    SECTION("directly")
    {
      longTrack(f, hosted<Track::Model>(f, h));
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      CHECK(heardAt(p, 60 * rate + 100) == 100);
      p.play(4);
      CHECK(heardAt(p, 20 * rate + 200) == 200);
    }
    SECTION("deeper")
    {
      longTrack(f, hosted<Track::Model>(f, hosted<Nodal::Model>(f, h)));
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      CHECK(heardAt(p, 60 * rate + 100) == 100);
    }
    SECTION("a host that loops, and does not start at its beginning")
    {
      longTrack(f, hosted<Track::Model>(f, h));
      h.setLoops(true);
      h.setLoopDuration(samples(50 * rate));
      h.setStartOffset(samples(10 * rate));
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      CHECK(heardAt(p, 130 * rate + 100) == 100);
    }
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Seek far in a track that a script started by itself", "[clips][seek][host]")
{
  inApp([](Fixture& f) {
    auto& h = host(f, javascript);
    auto& js = static_cast<JS::ProcessModel&>(h);
    REQUIRE(js.setProgram(JS::QmlSource{R"_(import Score
Script {
  autoStartChildren: false
  property int ticks: 0
  tick: function(token, state) {
    if(++ticks === 300)
      Self.children[0].start();
  }
})_", {}}).valid);
    js.programChanged();
    js.inletsChanged();
    js.outletsChanged();
    auto& t = longTrack(f, hosted<Track::Model>(f, h));
    score::test::OfflinePlayback p{*f.doc};
    // Heard from its beginning, somewhere after three seconds
    int64_t start = -1;
    for(int64_t date = 0; date < 8 * rate && start < 0; date += p.frames)
    {
      const auto out = p.play(1);
      for(int i = 0; i < p.frames && start < 0; i++)
        if(position(out[i]) == 0)
          start = date + i;
    }
    CAPTURE(start);
    REQUIRE(start > 2 * rate);
    p.play(20);
    const auto date = start + 60 * rate + 100;
    const ossia::time_value to{samples(date).impl};
    p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
    CHECK(component(t).hasNodesAt(modelDate(p, 60 * rate + 100)));
    p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
    CHECK(position(p.play(1)[0]) == 100);
  });
}
#endif

TEST_CASE("Seek far in a track of an effect sequencer", "[clips][seek][host]")
{
  inApp([](Fixture& f) {
    auto& seq = static_cast<EffectSequencer::Model&>(
        host(f, "9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5"));
    REQUIRE(EffectSequencer::addLane(seq, -1, EffectSequencer::laneGraphKey(), {}, f.ctx) != 0);
    auto graph = seq.graph(seq.lanes().back());
    REQUIRE(graph);
    auto& t = longTrack(f, hosted<Track::Model>(f, *graph));
    score::test::OfflinePlayback p{*f.doc};
    p.play(2);
    auto& track = component(t);
    REQUIRE(!track.hasNodesAt(modelDate(p, 60 * rate + 100)));
    p.plugin().baseScenario()->baseInterval().aboutToSeek(modelDate(p, 60 * rate + 100));
    CHECK(track.hasNodesAt(modelDate(p, 60 * rate + 100)));
  });
}

TEST_CASE("The date a seek leads to inside of a clip is the one that plays", "[clips][seek]")
{
  inApp([](Fixture& f) {
    auto& outer = f.track();
    EditBuilder edit{f.ctx};
    const auto id = edit.create(outer, samples(10 * rate), samples(60 * rate));
    f.submit<Command::AddClips>(edit);
    auto& c = outer.clips.at(id);
    auto placed = c.placement();
    trackIn(f, c.content());

    SECTION("a content that starts before its beginning, and loops")
    {
      placed.settings.contentStart = samples(-20 * rate);
      placed.settings.length = samples(300 * rate);
      placed.settings.end = EndMode::Loop;
      f.place(c, placed);
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      // -20 s + 10 s, in a loop of 60 s
      CHECK(heardAt(p, (10 + 10) * rate + 100) == 100);
      CHECK(heardAt(p, (10 + 190) * rate + 100) == 100);
    }
    SECTION("a content with its own speed")
    {
      placed.settings.length = samples(300 * rate);
      f.place(c, placed);
      const_cast<Scenario::IntervalModel&>(c.content()).duration.setSpeed(2.);
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      // Not stretched: it played 50 samples in what are 100 of the content
      CHECK(heardAt(p, (10 + 25) * rate + 50) == 50);
    }
  });
}

TEST_CASE("What a seek prepares counts the speeds of all that a clip is in", "[clips][seek][tempo]")
{
  inApp([](Fixture& f) {
    const double speed = GENERATE(0.5, 1., 2.);
    const double own = GENERATE(1., 2.);
    const bool locked = GENERATE(false, true);
    const bool nested = GENERATE(false, true);
    CAPTURE(speed, own, locked, nested);
    auto& root = score::test::base_interval(*f.doc);
    root.duration.setSpeed(speed);

    const auto clipIn = [&](Track::Model& t) -> TrackClip& {
      EditBuilder edit{f.ctx};
      const auto id = edit.create(t, samples(0), samples(600 * rate));
      f.submit<Command::AddClips>(edit);
      return t.clips.at(id);
    };
    auto* track = &f.track();
    if(nested)
    {
      auto& around = clipIn(*track);
      const_cast<Scenario::IntervalModel&>(around.content()).duration.setSpeed(1.5);
      track = &trackIn(f, around.content());
    }
    auto& c = clipIn(*track);
    auto& content = const_cast<Scenario::IntervalModel&>(c.content());
    content.duration.setSpeed(own);
    if(locked)
    {
      Scenario::Command::AddOnlyProcessToInterval add{
          content, Metadata<ConcreteKey_k, Scenario::TempoProcess>::get(), QString{},
          QPointF{}};
      add.redo(content, f.ctx);
      REQUIRE(content.tempoCurve());
    }
    longTrack(f, trackIn(f, content));

    score::test::OfflinePlayback p{*f.doc};
    p.play(2);
    const double around = nested ? 1.5 : 1.;
    const double factor = locked ? own / (speed * around) : own;
    const auto& ctx = p.plugin().context();
    const auto wanted = ctx.time(samples(40 * rate + 100));
    const auto prepared = ClipComponent::contentDate(
        c.clip(), ossia::time_value{int64_t(wanted.impl / factor)}, ctx);
    CHECK(std::abs(prepared.impl - wanted.impl) <= 4);

    // Where the engine goes, one buffer later
    heardAt(p, std::llround((40 * rate + 100) / (factor * around)));
    const auto playing = score::findComponent<Execution::IntervalComponent>(content.components());
    REQUIRE(playing);
    const double ticked = ctx.time(samples(p.frames)).impl * factor * speed * around;
    const auto reached = playing->OSSIAInterval()->get_date().impl;
    CHECK(std::abs(double(reached) - ticked - double(wanted.impl)) <= 20000.);
  });
}

TEST_CASE("Where a loop around a track sends it is ready from the start", "[clips][seek][loop]")
{
  inApp([](Fixture& f) {
    SECTION("a clip that begins far in its content")
    {
      auto& outer = f.track();
      EditBuilder edit{f.ctx};
      const auto id = edit.create(outer, samples(0), samples(41 * rate));
      f.submit<Command::AddClips>(edit);
      auto& c = outer.clips.at(id);
      auto placed = c.placement();
      auto& t = trackIn(f, c.content());
      placed.settings.contentStart = samples(40 * rate);
      placed.settings.length = samples(300 * rate);
      placed.settings.end = EndMode::Loop;
      f.place(c, placed);
      score::test::OfflinePlayback p{*f.doc};
      // It goes on from 40 s for 1 s, then from 0
      const auto out = p.play(int(2 * rate / p.frames));
      CHECK(position(out[100]) == 100);
      CHECK(position(out[rate + 100]) == 100);
      CHECK(component(t).hasNodesAt(modelDate(p, 40 * rate + 100)));
    }
    SECTION("a host that loops from an offset")
    {
      auto& h = host(f, nodal);
      auto& t = longTrack(f, hosted<Track::Model>(f, h));
      h.setLoops(true);
      h.setLoopDuration(samples(10 * rate));
      h.setStartOffset(samples(40 * rate));
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      CHECK(component(t).hasNodesAt(modelDate(p, 40 * rate + 100)));
      heardAt(p, 9 * rate + rate / 2);
      const auto out = p.play(int(rate / p.frames) + 1);
      // Back at 40 s, half a second later
      bool heard = false;
      for(float v : out)
        heard |= position(v) == 0;
      CHECK(heard);
    }
  });
}

TEST_CASE("A track in a clip that takes the place of another starts where that one is", "[clips][seek][launcher]")
{
  inApp([](Fixture& f) {
    auto& l = static_cast<Launcher::Model&>(*score::test::add_process(
        *f.doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {}));
    std::vector<Id<Process::Scene>> scenes;
    Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
    Launcher::Grid grid{m, l};
    for(int row : {0, 1})
    {
      const auto [lane, scene] = grid.cell({0, row});
      scenes.push_back(scene);
      grid.edit.create(l, lane, scene, samples(80 * rate), [&](LauncherClip& c) {
        auto p = c.placement();
        p.settings.end = EndMode::Loop;
        p.launch.quantization = 0.;
        p.launch.legato = row == 1;
        c.setPlacement(p);
      });
    }
    m.submit(new Command::AddClips{grid.edit.finish()});
    m.commit();
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Scenario::Command::SetSceneSettings{
        score::test::base_interval(*f.doc), 0., std::chrono::milliseconds{0}});
    for(auto& c : l.clips)
      if(c.scene() == scenes[1])
        trackIn(f, c.content());

    score::test::OfflinePlayback p{*f.doc};
    Launcher::launchScene(l, scenes[0]);
    // 20 s and a little
    constexpr int buffers = 1880;
    p.play(buffers);
    // The interface follows the lane with a timer
    QEventLoop wait;
    QTimer::singleShot(200, &wait, &QEventLoop::quit);
    wait.exec();
    Launcher::launchScene(l, scenes[1]);
    // It fades in over the first
    const auto out = p.play(2);
    CHECK(position(out[p.frames]) == (buffers + 1) * p.frames - 20 * rate);
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Short loops of a sequencer and of a rack miss no pass", "[clips][effects][noterack][loop]")
{
  inApp([](Fixture& f) {
    constexpr int loop = 16;
    // In a clip that loops, or looping on their own
    const bool in_clip = GENERATE(true, false);
    CAPTURE(in_clip);
    const Scenario::IntervalModel* in{};
    if(in_clip)
    {
      auto& t = f.track();
      EditBuilder edit{f.ctx};
      const auto id = edit.create(
          t, samples(0), samples(loop), [&](TrackClip& c) { f.addSound(c); });
      f.submit<Command::AddClips>(edit);
      auto& c = t.clips.at(id);
      f.place(c, {.settings = {.length = samples(1000000), .end = EndMode::Loop}});
      in = &c.content();
    }
    else
    {
      in = &score::test::base_interval(*f.doc);
    }
    const auto add = [&](const auto& key) -> Process::ProcessModel& {
      Scenario::Command::AddOnlyProcessToInterval add{*in, key, QString{}, QPointF{}};
      auto& p = add.redo(const_cast<Scenario::IntervalModel&>(*in), f.ctx);
      if(!in_clip)
      {
        p.setLoopDuration(samples(loop));
        p.setLoops(true);
      }
      return p;
    };
    auto& seq = static_cast<EffectSequencer::Model&>(
        add(Metadata<ConcreteKey_k, EffectSequencer::Model>::get()));
    auto& rack = static_cast<NoteRack::Model&>(
        add(Metadata<ConcreteKey_k, NoteRack::Model>::get()));
    const auto js = UuidKey<Process::ProcessModel>::fromString(QString{javascript});
    const auto silence = QStringLiteral(R"_(import Score
Script {
  AudioInlet { id: input; objectName: "in" }
  AudioOutlet { id: out; objectName: "out" }
})_");
    const auto more = [&] {
      REQUIRE(EffectSequencer::addLane(seq, -1, js, silence, f.ctx));
      REQUIRE(NoteRack::addPad(rack, -1, 36, js, {}, f.ctx));
    };
    more();
    // Its steps are off: what comes in goes through
    EffectSequencer::Pattern off;
    off.length = 4;
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new EffectSequencer::EditPatterns{seq, {off}});
    if(in_clip)
    {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
      for(auto& p : in->processes)
        if(auto snd = qobject_cast<Media::Sound::ProcessModel*>(&p))
        {
          snd->outlet->setPropagate(false);
          CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
              model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
              *snd->outlet, *seq.inlet(Process::PortType::Audio)});
        }
    }

    score::test::OfflinePlayback p{*f.doc};
    REQUIRE(p.frames / loop > int(ossia::graph_node::split_requests));
    const auto refused = [&] {
      uint32_t n = 0;
      for(auto node : p.plugin().context().execGraph->get_nodes())
        n += node->refused_requests();
      return n;
    };
    p.play(8);
    CHECK(refused() == 0);
    // Those that are made while it plays
    more();
    p.play(8);
    CHECK(refused() == 0);
    if(in_clip)
    {
      const auto out = p.play(2);
      int wrong = 0;
      for(std::size_t i = 0; i < out.size(); i++)
        wrong += position(out[i]) != int64_t(i % loop);
      CHECK(wrong == 0);
    }
  });
}
#endif
