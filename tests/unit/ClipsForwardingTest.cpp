// What goes in and out of the clips of a track besides sound: notes, scenes of
// the interval around, and the states at their ends.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Audio/Settings/Model.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Midi/MidiProcess.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Launcher/Performance.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Played.hpp>
#include <score_test/Process.hpp>
#include <score_test/Stepper.hpp>

using namespace Clips;
using namespace score::test;
using note = probe_node::note;
using values = Stepper::values;

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");

struct Fixture
{
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  Track::Model& track{make()};

  Track::Model& make()
  {
    auto proc = add_process(doc, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", {});
    REQUIRE(proc);
    return static_cast<Track::Model&>(*proc);
  }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx.commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }

  TrackClip& clip(TimeVal start, TimeVal content)
  {
    EditBuilder edit{ctx};
    const auto id = edit.create(track, start, content);
    submit<Command::AddClips>(edit.finish());
    return track.clips.at(id);
  }
  void place(TrackClip& c, const Placement& p)
  {
    EditBuilder edit{ctx};
    edit.place(c, p);
    submit<Command::MoveClips>(edit.finish());
  }

  Process::ProcessModel& fill(TrackClip& c, const UuidKey<Process::ProcessModel>& key)
  {
    Scenario::Command::Macro m{new Command::DropInTrack, ctx};
    auto p = m.createProcessInNewSlot(c.content(), key, {});
    REQUIRE(p);
    forwardOutlets(m, c.content());
    m.commit();
    return *p;
  }

  //! In parts of the content
  void notes(TrackClip& c, int pitch, double start, double length)
  {
    auto& midi = safe_cast<Midi::ProcessModel&>(
        fill(c, Metadata<ConcreteKey_k, Midi::ProcessModel>::get()));
    while(!midi.notes.empty())
      midi.notes.remove(*midi.notes.begin());
    midi.notes.add(new Midi::Note{
        Id<Midi::Note>{1}, Midi::NoteData{start, length, Midi::midi_size_t(pitch), 100},
        &midi});
  }

  Process::ProcessModel& published()
  {
    auto p = add_process(doc, smooth_uuid, {});
    REQUIRE(p);
    submit<Process::SetProcessScriptable>(*p, true);
    return *p;
  }

  State::AddressAccessor address(const QString& s) const
  {
    auto a = State::parseAddressAccessor(s);
    REQUIRE(a);
    return *a;
  }
  State::AddressAccessor of(const Process::Port& p) const
  {
    auto a = LocalTree::scriptableAddress(p);
    REQUIRE(a.isSet());
    return State::AddressAccessor{a};
  }

  void set(const Scenario::StateModel& state, State::MessageList messages)
  {
    submit<Scenario::Command::AddMessagesToState>(state, std::move(messages));
  }
};

template <typename F>
void inApp(F&& f)
{
  run_in_app([&](const score::GUIApplicationContext& app) {
    auto doc = new_document(app);
    REQUIRE(doc);
    Fixture fix{*doc};
    f(fix);
  });
}

TimeVal ms(double t)
{
  return TimeVal::fromMsecs(t);
}
ossia::value val(float f)
{
  return ossia::value{f};
}
}

TEST_CASE("The notes of a clip leave its track", "[clips][forward][exec]")
{
  inApp([](Fixture& f) {
    auto& c = f.clip(ms(500), ms(1000));
    f.notes(c, 60, 0.1, 0.4);

    SECTION("at their date, and are released where the clip ends")
    {
      f.place(c, {.start = ms(500), .settings = {.length = ms(300)}});
      Played play{f.doc};
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers(2 * r / Played::buffer);
      REQUIRE(base->notes.size() == 2);
      CHECK(base->notes[0] == note{6 * r / 10, true, 60});
      // On the last sample of the clip
      CHECK(base->notes[1] == note{8 * r / 10 - 1, false, 60});
    }
    SECTION("and go on in the second clip when the first is split inside of them")
    {
      EditBuilder edit{f.ctx};
      REQUIRE(split(edit, f.track, c.id(), ms(800)));
      f.submit<Command::SplitClips>(edit.finish());
      Played play{f.doc};
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers(2 * r / Played::buffer);
      REQUIRE(base->notes.size() == 4);
      CHECK(base->notes[0] == note{6 * r / 10, true, 60});
      CHECK(base->notes[1] == note{8 * r / 10 - 1, false, 60});
      CHECK(base->notes[2] == note{8 * r / 10, true, 60});
      CHECK(base->notes[3] == note{r, false, 60});
    }
    SECTION("by an outlet of the track")
    {
      REQUIRE(f.track.outlets().size() == 1);
      auto& out = *f.track.outlets().back();
      f.submit<Process::SetPropagate>(out, false);
      CHECK_FALSE(f.track.userPorts()->canAdd(false, Process::PortType::Midi));

      Played play{f.doc};
      auto here = play.probe(out);
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers(2 * r / Played::buffer);
      REQUIRE(here->notes.size() == 2);
      CHECK(here->notes[0] == note{6 * r / 10, true, 60});
      CHECK(here->notes[1] == note{r, false, 60});
      CHECK(base->notes.empty());
    }
    SECTION("once, when they are cabled to its outputs too")
    {
      auto& midi = *ossia::find_if(
          c.content().processes, [](const auto& p) { return !p.madeByParent(); });
      const auto in = output(c.clip(), Process::PortType::Midi);
      REQUIRE(in);
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(f.doc);
      f.submit<Dataflow::CreateCable>(
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *midi.outlets()[0], *in);
      Played play{f.doc};
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers(2 * r / Played::buffer);
      REQUIRE(base->notes.size() == 2);
      CHECK(base->notes[0] == note{6 * r / 10, true, 60});
    }
    SECTION("from a clip added while it plays")
    {
      Played play{f.doc};
      auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
      const int r = play.rate();
      play.buffers(r / 4 / Played::buffer);
      f.notes(f.clip(ms(400), ms(1000)), 72, 0., 0.05);
      play.sync();
      play.buffers(2 * r / Played::buffer);
      REQUIRE(base->notes.size() == 4);
      CHECK(base->notes[0] == note{4 * r / 10, true, 72});
      CHECK(base->notes[1] == note{45 * r / 100, false, 72});
      CHECK(base->notes[2] == note{6 * r / 10, true, 60});
    }
  });
}

TEST_CASE("A track gets the outlets for what its clips forward", "[clips][forward]")
{
  inApp([](Fixture& f) {
    using Process::PortType;
    const auto types = [](const Process::ProcessModel& p) {
      std::vector<PortType> res;
      for(auto o : p.outlets())
        res.push_back(o->type());
      return res;
    };
    // The effect gives values
    const std::vector values{PortType::Message};
    const std::vector notes{PortType::Message, PortType::Midi};
    const std::vector copied{PortType::Midi, PortType::Message};

    CHECK(f.track.outlets().empty());

    auto& c = f.clip(ms(0), ms(1000));
    f.fill(c, UuidKey<Process::ProcessModel>::fromString(smooth_uuid));
    CHECK(types(f.track) == values);
    const auto before = save_as_json(f.doc);
    f.fill(c, Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    CHECK(types(f.track) == notes);
    // What was cabled around the track still gets it
    CHECK(f.track.outlets()[1]->propagate());
    const auto after = save_as_json(f.doc);
    auto& stack = f.doc.commandStack();
    stack.undo();
    CHECK(save_as_json(f.doc) == before);
    stack.redo();
    CHECK(save_as_json(f.doc) == after);

    SECTION("a clip copied to another track")
    {
      auto& other = f.make();
      const auto empty = save_as_json(f.doc);
      EditBuilder edit{f.ctx};
      edit.copy(c, other, {.start = ms(0), .settings = {.length = ms(500)}});
      f.submit<Command::PasteClips>(edit.finish());
      CHECK(types(other) == copied);
      const auto pasted = save_as_json(f.doc);
      stack.undo();
      CHECK(save_as_json(f.doc) == empty);
      stack.redo();
      CHECK(save_as_json(f.doc) == pasted);

      // As the command which comes back after a crash
      QByteArray data = stack.command(stack.size() - 1)->serialize();
      Command::PasteClips same;
      same.deserialize(data);
      stack.undo();
      same.redo(f.ctx);
      CHECK(save_as_json(f.doc) == pasted);
      same.undo(f.ctx);
      CHECK(save_as_json(f.doc) == empty);
    }
    SECTION("only one, which stays when the clip goes")
    {
      f.fill(f.clip(ms(2000), ms(100)), Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
      EditBuilder edit{f.ctx};
      edit.remove(c);
      f.submit<Command::RemoveClips>(edit.finish());
      CHECK(types(f.track) == notes);
    }
    SECTION("not for what does not leave the clip")
    {
      auto& other = f.make();
      for(auto& p : c.content().processes)
        for(auto o : p.outlets())
          if(o->type() == PortType::Midi)
            f.submit<Process::SetPropagate>(*o, false);
      EditBuilder edit{f.ctx};
      edit.copy(c, other, {.start = ms(0), .settings = {.length = ms(500)}});
      f.submit<Command::PasteClips>(edit.finish());
      CHECK(types(other) == values);
    }
  });
}

TEST_CASE("An outlet that comes with a clip while it plays", "[clips][forward][exec]")
{
  inApp([](Fixture& f) {
    Played play{f.doc};
    const int r = play.rate();
    play.buffers(r / 4 / Played::buffer);
    f.notes(f.clip(ms(400), ms(1000)), 72, 0., 0.05);
    REQUIRE(f.track.outlets().size() == 1);
    play.sync();
    auto here = play.probe(*f.track.outlets()[0]);
    play.buffers(2 * r / Played::buffer);
    REQUIRE(here->notes.size() == 2);
    CHECK(here->notes[0].pitch == 72);
    CHECK(here->notes[0].on);
    CHECK_FALSE(here->notes[1].on);
  });
}

TEST_CASE("What a launcher sends by a cable is sent by its record", "[clips][forward][exec]")
{
  inApp([](Fixture& f) {
    auto& c = f.clip(ms(0), ms(1000));
    f.notes(c, 64, 0.1, 0.4);
    auto proc = add_process(f.doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {});
    REQUIRE(proc);
    auto& launcher = static_cast<Launcher::Model&>(*proc);
    {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      Launcher::Grid grid{m, launcher};
      const auto [lane, scene] = grid.cell({0, 0});
      CellPlacement p;
      p.lane = lane;
      p.scene = scene;
      p.settings.length = ms(1000);
      p.launch.quantization = 0.;
      grid.edit.copy(c, launcher, p);
      m.submit(new Command::AddClips{grid.edit.finish()});
      m.commit();
    }
    REQUIRE(launcher.outlets().size() == 1);
    CHECK(launcher.outlets()[0]->type() == Process::PortType::Midi);

    auto pitch = add_process(f.doc, "29ce484f-cb56-4501-af79-88768fa261c3", {});
    REQUIRE(pitch);
    auto& model = static_cast<Scenario::ScenarioDocumentModel&>(f.doc.model().modelDelegate());
    f.submit<Dataflow::CreateCable>(
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *launcher.outlets()[0], *pitch->inlets()[0]);

    const auto heard = [&](bool launched) {
      Played play{f.doc};
      auto here = play.probe(*pitch->outlets()[0]);
      if(launched)
      {
        Launcher::launch(launcher, {.clip = launcher.clips.begin()->id()});
        play.sync();
      }
      play.buffers(play.rate() / Played::buffer);
      return here->values;
    };
    CHECK(heard(false).empty());
    const auto live = heard(true);
    REQUIRE(live.size() == 1);
    CHECK(live[0].first == 64.f);

    const auto before = save_as_json(f.doc);
    Launcher::Performance p;
    p.lanes = launcher.lanes();
    const auto& clip = *launcher.clips.begin();
    p.clips.push_back({clip.id(), clip.placement(), {}});
    p.played.push_back({.clip = 0, .lane = clip.lane(), .length = ms(1000)});
    REQUIRE(Launcher::writePerformance(launcher, p).size() == 1);
    CHECK(model.cables.size() == 2);
    const auto after = save_as_json(f.doc);
    CHECK(heard(false) == live);

    f.doc.commandStack().undo();
    CHECK(save_as_json(f.doc) == before);
    f.doc.commandStack().redo();
    CHECK(save_as_json(f.doc) == after);
  });
}

TEST_CASE("The outlets of a track are saved when it has some", "[clips][forward]")
{
  inApp([](Fixture& f) {
    const auto without = save_as_json(f.doc);
    auto cmd = f.track.userPorts()->makeAdd(false, Process::PortType::Texture, "Image");
    REQUIRE(cmd);
    CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    const auto with = save_as_json(f.doc);
    CHECK(with != without);

    const auto& app = score::GUIAppContext();
    const auto check = [&](score::Document* other) {
      REQUIRE(other);
      for(auto& p : base_interval(*other).processes)
        if(auto track = qobject_cast<Track::Model*>(&p))
        {
          REQUIRE(track->outlets().size() == 1);
          CHECK(track->outlets()[0]->type() == Process::PortType::Texture);
          CHECK(track->outlets()[0]->name() == "Image");
          CHECK(track->userPorts()->contains(*track->outlets()[0]));
          return;
        }
      FAIL("no track");
    };
    check(reload_via_bytes(app, f.doc));
    auto json = reload_via_json(app, f.doc);
    check(json);
    CHECK(save_as_json(*json) == with);

    f.doc.commandStack().undo();
    CHECK(save_as_json(f.doc) == without);
  });
}

TEST_CASE(
    "What follows the scenes inside of a clip of a track follows those around it, or those of "
    "the clip if it has its own",
    "[clips][scenes][exec]")
{
  inApp([](Fixture& f) {
    auto& root = base_interval(f.doc);
    const double rate = f.ctx.app.settings<Audio::Settings::Model>().getRate();
    const auto samples = [&](double n) { return Stepper::samples(n, rate); };
    auto& c = f.clip(samples(300), samples(600));
    auto& proc = f.fill(c, UuidKey<Process::ProcessModel>::fromString(smooth_uuid));
    auto& amount = control_named(proc, "Amount");

    auto& content = c.clip().content();
    for(const char* name : {"Verse", "Chorus"})
      f.submit<Scenario::Command::AddScene>(root, QString::fromLatin1(name));
    REQUIRE(content.sceneLevel() == Scenario::SceneLevel::Parent);
    const bool own = GENERATE(false, true);
    const auto scenes = root.scenes()->scenes;
    if(!own)
    {
      Process::SceneFollow follow;
      follow.setScenes(score::IDocument::unsafe_path(root), *root.scenes());
      follow.values.insert({scenes[0].id, 0.1f});
      follow.values.insert({scenes[1].id, 0.2f});
      f.submit<Process::SetSceneFollow>(amount, std::move(follow));
      Stepper play{f.doc};
      values got;
      play.between = [&] { got = play.received(amount); };
      for(int scene : {1, 0})
      {
        root.sceneRequested(
            {.scene = scene,
             .quantization = 0.,
             .asker = Process::SceneAsker::Interface});
        play.tick();
        REQUIRE(!got.empty());
        CHECK(
            got.back()
            == std::pair<int64_t, ossia::value>{
                scene ? 300 : 0, val(scene ? 0.2f : 0.1f)});
      }
      return;
    }

    // The same scenes around the clip and in it
    f.submit<Scenario::Command::SetSceneLevel>(content, Scenario::SceneLevel::Own);
    f.submit<Scenario::Command::AddSceneMarker>(content, samples(400), scenes[1].id);
    Process::SceneFollow follow;
    follow.setScenes(score::IDocument::unsafe_path(content), *content.scenes());
    follow.values.insert({scenes[0].id, 0.1f});
    follow.values.insert({scenes[1].id, 0.2f});
    f.submit<Process::SetSceneFollow>(amount, std::move(follow));

    Stepper play{f.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    root.sceneRequested(
        {.scene = 1, .quantization = 0., .asker = Process::SceneAsker::Interface});
    play.tick();
    REQUIRE(!got.empty());
    CHECK(got.back() == std::pair<int64_t, ossia::value>{300, val(0.1f)});
    play.tick();
    REQUIRE(!got.empty());
    CHECK(got.front() == std::pair<int64_t, ossia::value>{700 - 512, val(0.2f)});
  });
}

TEST_CASE("The states of clips reach the controls of what plays", "[clips][state][exec]")
{
  inApp([](Fixture& f) {
    auto& amount = control_named(f.published(), "Amount");
    const double rate = f.ctx.app.settings<Audio::Settings::Model>().getRate();
    const auto samples = [&](double n) { return Stepper::samples(n, rate); };
    auto& c = f.clip(samples(700), samples(1000));
    f.set(c.clip().startState(), {{f.of(amount), 0.25f}});
    f.set(c.clip().endState(), {{f.of(amount), 0.75f}});

    Stepper play{f.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    const bool with_values = GENERATE(true, false);
    const auto go = [&](double sample) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      auto& itv = *play.plug.baseScenario()->baseInterval().OSSIAInterval();
      const auto date = play.plug.context().time(samples(sample));
      with_values ? itv.offset(date) : itv.transport(date);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };

    SECTION("at their sample")
    {
      play.tick();
      CHECK(got.empty());
      play.tick();
      CHECK(got == values{{700 - 512, val(0.25f)}});
      play.tick();
      CHECK(got.empty());
      play.tick();
      CHECK(got == values{{1700 - 3 * 512, val(0.75f)}});
    }
    SECTION("after a seek into the clip")
    {
      play.tick();
      go(1000);
      play.tick();
      CHECK(got == (with_values ? values{{0, val(0.25f)}} : values{}));
    }
    SECTION("after a seek past it")
    {
      play.tick();
      go(48000);
      play.tick();
      CHECK(got == (with_values ? values{{0, val(0.75f)}} : values{}));
      play.tick();
      CHECK(got.empty());
    }
  });
}

TEST_CASE(
    "The states of a clip added, then removed, while playing", "[clips][state][exec]")
{
  inApp([](Fixture& f) {
    auto& amount = control_named(f.published(), "Amount");
    const double rate = f.ctx.app.settings<Audio::Settings::Model>().getRate();
    const auto samples = [&](double n) { return Stepper::samples(n, rate); };
    auto& before = f.clip(samples(3000), samples(100));
    f.set(before.clip().startState(), {{f.of(amount), 0.1f}});

    Stepper play{f.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();
    play.gui();

    auto& c = f.clip(samples(1100), samples(400));
    f.set(c.clip().startState(), {{f.of(amount), 0.25f}});
    f.set(c.clip().endState(), {{f.of(amount), 0.75f}});
    play.gui();
    play.tick();
    CHECK(got.empty());
    play.gui();
    const bool removed = GENERATE(false, true);
    INFO("removed " << removed);
    if(removed)
    {
      for(int i = 0; i < 3; i++)
        f.doc.commandStack().undo();
      play.gui();
    }
    play.tick();
    CHECK(
        got
        == (removed ? values{}
                    : values{{1100 - 1024, val(0.25f)}, {1500 - 1024, val(0.75f)}}));

    // The states of the clip that stays are its own
    play.gui();
    play.tick();
    play.tick();
    CHECK(got.empty());
    play.tick();
    CHECK(got == values{{3000 - 5 * 512, val(0.1f)}});
  });
}

TEST_CASE("The interface shows the values which the clips give back", "[clips][state][exec][seek]")
{
  inApp([](Fixture& f) {
    auto& amount = control_named(f.published(), "Amount");
    const double rate = f.ctx.app.settings<Audio::Settings::Model>().getRate();
    const auto samples = [&](double n) { return Stepper::samples(n, rate); };
    std::vector<ossia::value> shown;
    QObject::connect(
        &amount, &Process::ControlInlet::executionValueChanged, &amount,
        [&](const ossia::value& v) { shown.push_back(v); });

    // Few: they all have nodes. Many: those far away do not.
    const int many = GENERATE(0, 40);
    INFO("clips " << many);
    for(int i = 0; i < many; i++)
      f.clip(samples(i * 10), samples(5));
    auto& c = f.clip(samples(100 * rate), samples(rate));
    f.set(c.clip().startState(), {{f.of(amount), 0.25f}});
    f.set(c.clip().endState(), {{f.of(amount), 0.75f}});

    Stepper play{f.doc};
    // The track may change what it plays before the interface is told
    const bool changes = many > 0 && GENERATE(false, true);
    INFO("changes " << changes);
    const auto go = [&](double sample) {
      const auto date = play.plug.context().time(samples(sample));
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      play.plug.baseScenario()->baseInterval().OSSIAInterval()->offset(date);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      shown.clear();
      play.tick();
      if(changes)
        play.plug.baseScenario()->baseInterval().aboutToSeek(date);
      play.gui();
    };
    play.tick();
    go(100.5 * rate);
    REQUIRE(!shown.empty());
    CHECK(shown.back() == val(0.25f));
    go(200 * rate);
    REQUIRE(!shown.empty());
    CHECK(shown.back() == val(0.75f));
    // The clip starts in this tick
    go(100 * rate - 100);
    REQUIRE(!shown.empty());
    CHECK(shown.back() == val(0.25f));
    // Before it, there is no value to give back: the process may still report
    // the one that it has
    go(50 * rate);
    CHECK(ossia::all_of(shown, [](const ossia::value& v) { return v == val(0.25f); }));
  });
}
