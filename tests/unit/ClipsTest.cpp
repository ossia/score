// Tracks and their clips in a document: what they save, what the commands do
// and undo, and which samples come out of the whole execution.

#include "AllocCounter.hpp"
#include "ClipsFixture.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/MoveProcess.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/DuplicateInterval.hpp>
#include <Scenario/Commands/Scenario/ScenarioPasteElements.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/TimeSync/SetAutoTrigger.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/ClipPorts.hpp>
#include <Clips/FadeLine.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/OngoingEdit.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Execution/TrackComponent.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/Metadata.hpp>
#include <Clips/Track/Rows.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Media/Merger/Model.hpp>
#include <Media/Sound/SoundComponent.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/Skin.hpp>

#include <core/command/CommandStack.hpp>

#include <QElapsedTimer>
#include <QTemporaryDir>

#include <catch2/catch_all.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Movie.hpp>
#include <score_test/OfflinePlayback.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/nodes/sound.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <chrono>
#include <cmath>

#include <fmt/format.h>

#include <cstdio>
#include <random>

TEST_CASE("Tracks are saved with their clips", "[clips]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& a = f.sound(t, 1000, 48000);
    auto& b = f.sound(t, 20000, 24000);
    f.place(
        a, {.start = samples(500),
            .settings
            = {.contentStart = samples(-7),
               .length = samples(30000),
               .fadeIn = samples(10),
               .fadeOut = samples(20),
               .fadeInBefore = samples(5),
               .fadeOutAfter = samples(7),
               .fadeInBend = 0.25,
               .fadeOutBend = -0.5,
               .gain = 0.25,
               .end = EndMode::Loop},
            .layer = 3,
            .muted = true});
    b.metadata().setName("second");
    CommandDispatcher<>{f.ctx.commandStack}.submit(new SetTrackArmed{t, true});

    const auto check = [&](score::Document* other) {
      REQUIRE(other);
      Track::Model* r{};
      for(auto& p : score::test::base_interval(*other).processes)
        if(auto track = qobject_cast<Track::Model*>(&p))
          r = track;
      REQUIRE(r);
      REQUIRE(r->clips.size() == 2);
      CHECK(r->armed());
      auto& ra = r->clips.at(a.id());
      CHECK(ra.placement() == a.placement());
      CHECK(score::test::played_by(ra.content()).size() == 1);
      CHECK(ra.clip().contentDuration() == samples(48000));
      CHECK(r->clips.at(b.id()).metadata().getName() == "second");
    };
    const auto& app = score::GUIAppContext();
    const auto before = f.json();
    CHECK(before.contains("\"FadeInBefore\""));
    CHECK(before.contains("\"FadeOutAfter\""));
    CHECK(!before.contains("\"FadeInAfter\""));
    CHECK(!before.contains("\"FadeOutBefore\""));
    check(score::test::reload_via_bytes(app, *f.doc));
    auto reloaded = score::test::reload_via_json(app, *f.doc);
    check(reloaded);
    CHECK(score::test::save_as_json(*reloaded) == before);
  });
}

TEST_CASE("The gain of a clip is that of its audio output", "[clips][gain]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& u = f.track();
    auto& a = f.sound(t, 1000, 10000);
    auto& outlet = *a.content().outlet;
    auto& stack = f.doc->commandStack();
    const auto once = [](const TrackClip& clip) {
      CHECK(clip.clip().settings().gain == 0.5);
      CHECK(clip.content().outlet->gain() == 0.5);
    };

    int told = 0;
    QObject::connect(&a, &TrackClip::placementChanged, &a, [&] { told++; });
    outlet.setGain(0.25);
    CHECK(a.clip().settings().gain == 0.25);
    CHECK(told == 1);
    outlet.setGain(1.);

    auto p = a.placement();
    p.settings.gain = 0.5;
    {
      EditBuilder e{f.ctx};
      e.place(a, p);
      f.submit<Command::SetClipsGain>(e);
    }
    once(a);
    stack.undo();
    CHECK(outlet.gain() == 1.);
    CHECK(a.clip().settings().gain == 1.);
    stack.redo();
    once(a);

    SECTION("saved once")
    {
      const auto saved = f.json();
      CHECK(saved.count("\"Gain\":0.5") == 1);
      for(auto doc :
          {score::test::reload_via_json(f.ctx.app, *f.doc),
           score::test::reload_via_bytes(f.ctx.app, *f.doc)})
      {
        REQUIRE(doc);
        for(auto& proc : score::test::base_interval(*doc).processes)
          if(auto track = qobject_cast<Track::Model*>(&proc); track && !track->clips.empty())
            once(*track->clips.begin());
      }
    }
    SECTION("copied, cut and moved with the clip")
    {
      const auto check = [&](const char* what, auto edit) {
        INFO(what);
        const auto before = f.json();
        EditBuilder e{f.ctx};
        edit(e);
        f.submit<Command::AddClips>(e);
        std::size_t count = 0;
        for(const auto track : {&t, &u})
          for(const auto& clip : track->clips)
          {
            once(clip);
            count++;
          }
        stack.undo();
        CHECK(f.json() == before);
        return count;
      };
      CHECK(check("duplicate", [&](EditBuilder& e) {
              (void)duplicate(e, t, {a.id()});
            }) == 2);
      CHECK(check("split", [&](EditBuilder& e) {
              CHECK(split(e, t, a.id(), samples(4000)));
            }) == 2);
      CHECK(check("paste", [&](EditBuilder& e) {
              JSONReader r;
              copyClips(r, {&a}, samples(1000));
              CHECK(loadCopy(e, u, readJson(r.toByteArray()), samples(2000)).size() == 1);
            }) == 2);
      const auto id = a.id();
      CHECK(check("move", [&](EditBuilder& e) {
              e.move(t.clips.at(id), u, t.clips.at(id).placement());
            }) == 1);
    }
    SECTION("kept by the undo of something else")
    {
      p.start = samples(3000);
      f.place(a, p);
      outlet.setGain(0.75);
      stack.undo();
      CHECK(a.start() == samples(1000));
      CHECK(outlet.gain() == 0.75);
      stack.redo();
      CHECK(outlet.gain() == 0.75);
    }
    SECTION("one that was saved apart is not read")
    {
      outlet.setGain(1.);
      auto saved = f.json();
      REQUIRE(saved.count("\"ContentStart\"") == 1);
      saved.replace("\"ContentStart\"", "\"Gain\":0.25,\"ContentStart\"");
      auto doc = score::test::load_json(f.ctx.app, saved);
      REQUIRE(doc);
      for(auto& proc : score::test::base_interval(*doc).processes)
        if(auto track = qobject_cast<Track::Model*>(&proc); track && !track->clips.empty())
          CHECK(track->clips.begin()->clip().settings().gain == 1.);
    }
  });
}

TEST_CASE("A track keeps its own color", "[clips][color]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& interval = score::test::base_interval(*f.doc);
    CHECK(t.metadata().getColor() == interval.metadata().getColor());

    const auto id = t.id();

    // The color of a lane, which is also the one of an object just made
    for(const auto color :
        {&score::Skin::Base1, &score::Skin::Base4, &score::Skin::Emphasis3})
    {
      interval.processes.at(id).metadata().setColor(color);
      const auto check = [&](score::Document* other) {
        REQUIRE(other);
        auto& processes = score::test::base_interval(*other).processes;
        REQUIRE(processes.find(id) != processes.end());
        CHECK(processes.at(id).metadata().getColor() == score::ColorRef{color});
      };
      const auto& app = score::GUIAppContext();
      check(score::test::reload_via_json(app, *f.doc));
      check(score::test::reload_via_bytes(app, *f.doc));

      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{interval, id});
      f.doc->commandStack().undo();
      check(f.doc);
      f.doc->commandStack().redo();
      f.doc->commandStack().undo();
      check(f.doc);
    }
  });
}

TEST_CASE("A process added to an interval takes its color", "[clips][color]")
{
  inApp([](Fixture& f) {
    auto& interval = score::test::base_interval(*f.doc);
    auto add = new Scenario::Command::AddOnlyProcessToInterval{
        interval, Metadata<ConcreteKey_k, Media::Merger::Model>::get(), QString{}, QPointF{}};
    const auto merger = add->processId();
    CommandDispatcher<>{f.ctx.commandStack}.submit(add);
    auto& t = interval.processes.at(merger);
    const score::ColorRef own{&score::Skin::Emphasis3}, around{&score::Skin::Base2},
        next{&score::Skin::Base4};
    interval.metadata().setColor(around);
    CHECK(t.metadata().getColor() == around);
    t.metadata().setColor(own);

    const auto added = [&](auto add) {
      std::vector<Id<Process::ProcessModel>> before;
      for(const auto& p : interval.processes)
        before.push_back(p.id());
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
      add(m);
      m.commit();
      const auto check = [&] {
        int n = 0;
        for(const auto& p : interval.processes)
          if(!ossia::contains(before, p.id()))
          {
            CHECK(p.metadata().getColor() == around);
            n++;
          }
        CHECK(n == 1);
      };
      check();
      CHECK(interval.processes.at(t.id()).metadata().getColor() == own);
      f.doc->commandStack().undo();
      f.doc->commandStack().redo();
      check();
      f.doc->commandStack().undo();
    };
    added([&](auto& m) { m.duplicateProcess(interval, t); });
    added([&](auto& m) { m.loadProcessFromPreset(interval, static_cast<const Process::ProcessModel&>(t).savePreset()); });
    added([&](auto& m) {
      const auto json = readJson(score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(t)).toByteArray());
      m.loadProcessInSlot(interval, json);
    });
    added([&](auto& m) {
      const auto json
          = "{\"Processes\":[" + score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(t)).toByteArray() + "],\"Cables\":[]}";
      auto copy = readJson(json);
      m.pasteProcesses(
          interval, copy, ExpandMode::CannotExpand, QPointF{});
    });

    interval.metadata().setColor(next);
    CHECK(t.metadata().getColor() == next);
    auto other = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
    REQUIRE(other);
    auto& loaded = score::test::base_interval(*other);
    loaded.metadata().setColor(own);
    CHECK(loaded.processes.at(t.id()).metadata().getColor() == own);
  });
}

TEST_CASE("A date in a clip has one in the score", "[clips]")
{
  inApp([](Fixture& f) {
    auto& root = score::test::base_interval(*f.doc);
    auto& clip = f.sound(f.track(), 1000, 48000);
    f.place(
        clip,
        {.start = samples(5000),
         .settings = {.contentStart = samples(1000), .length = samples(20000)}});
    const auto at = [&](int64_t date) {
      return Scenario::dateInParent(clip.content(), samples(date), root);
    };
    CHECK(at(3000) == samples(7000));
    clip.content().duration.setSpeed(2.);
    CHECK(at(3000) == samples(6000));
    CHECK(Scenario::dateInParent(root, samples(3000), root) == samples(3000));
    clip.content().duration.setSpeed(0.);
    CHECK(!at(3000));
  });
}

TEST_CASE("A copied or moved track keeps its color", "[clips][color]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& interval = score::test::base_interval(*f.doc);
    auto& scenar = score::test::base_scenario(*f.doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{f.ctx.commandStack}.submit(create);
    auto& other = scenar.interval(id);

    const score::ColorRef own{&score::Skin::Emphasis3}, around{&score::Skin::Base2},
        there{&score::Skin::Warn1}, next{&score::Skin::Base4};
    const auto run = [&](auto fun) {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
      fun(m);
      m.commit();
    };
    interval.metadata().setColor(around);
    other.metadata().setColor(there);
    run([&](auto& m) { m.template createProcessInNewSlot<Track::Model>(other, {}); });

    // As its interval, or not
    for(const auto color : {around, own})
    {
      t.metadata().setColor(color);
      const auto json
          = score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(t))
                .toByteArray();
      const auto added = [&](Scenario::IntervalModel& to, auto add) {
        const auto before = to.processes.size();
        const auto known = to.processes.map().as_vec();
        run(add);
        const auto check = [&] {
          REQUIRE(to.processes.size() == before + 1);
          for(auto& p : to.processes)
            if(!ossia::contains(known, &p))
              CHECK(p.metadata().getColor() == color);
        };
        check();
        f.doc->commandStack().undo();
        f.doc->commandStack().redo();
        check();
        f.doc->commandStack().undo();
      };
      for(auto to : {&interval, &other})
      {
        added(*to, [&](auto& m) { m.duplicateProcess(*to, t); });
        added(*to, [&](auto& m) { m.loadProcessInSlot(*to, readJson(json)); });
        added(*to, [&](auto& m) {
          auto copy = readJson("{\"Processes\":[" + json + "],\"Cables\":[]}");
          m.pasteProcesses(*to, copy, ExpandMode::CannotExpand, QPointF{});
        });
      }
      added(other, [&](auto& m) { m.moveProcess(interval, other, t.id()); });
      CHECK(t.metadata().getColor() == color);
    }

    // Moved, it has nothing to do with the interval it was in
    t.metadata().setColor(around);
    run([&](auto& m) { m.moveProcess(interval, other, t.id()); });
    interval.metadata().setColor(next);
    CHECK(t.metadata().getColor() == around);
    t.metadata().setColor(there);
    other.metadata().setColor(own);
    CHECK(t.metadata().getColor() == own);
  });
}

TEST_CASE("The processes of a copied interval keep their colors", "[clips][color]")
{
  inApp([](Fixture& f) {
    auto& scenar = score::test::base_scenario(*f.doc);
    const score::ColorRef own{&score::Skin::Emphasis3}, around{&score::Skin::Base4};
    const CommandDispatcher<> disp{f.ctx.commandStack};
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
    const auto id = create->createdInterval();
    disp.submit(create);
    auto& itv = scenar.interval(id);
    auto add = new Scenario::Command::AddOnlyProcessToInterval{
        itv, Metadata<ConcreteKey_k, Track::Model>::get(), QString{}, QPointF{}};
    const auto proc = add->processId();
    disp.submit(add);
    itv.metadata().setColor(around);
    itv.processes.at(proc).metadata().setColor(own);

    const auto copied = [&](score::Command* cmd) {
      std::vector<Id<Scenario::IntervalModel>> before;
      for(const auto& i : scenar.intervals)
        before.push_back(i.id());
      disp.submit(cmd);
      const auto check = [&] {
        int n = 0;
        for(const auto& i : scenar.intervals)
          if(!ossia::contains(before, i.id()))
            for(const auto& p : i.processes)
            {
              CHECK(i.metadata().getColor() == around);
              CHECK(p.metadata().getColor() == own);
              n++;
            }
        CHECK(n == 1);
      };
      check();
      f.doc->commandStack().undo();
      CHECK(scenar.intervals.size() == before.size());
      f.doc->commandStack().redo();
      check();
      f.doc->commandStack().undo();
    };
    copied(new Scenario::Command::DuplicateInterval{scenar, itv});
    JSONReader r;
    Scenario::copyWholeScenario(r, scenar);
    copied(new Scenario::Command::ScenarioPasteElements{
        scenar, readJson(r.toByteArray()), Scenario::Point{TimeVal::fromMsecs(3000), 0.5}});
  });
}

TEST_CASE("Undoing the move of a process gives back its color", "[clips][color]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& interval = score::test::base_interval(*f.doc);
    auto& target = f.sound(t, 0, 48000).content();
    const auto id = f.track().id();
    const score::ColorRef own{&score::Skin::Emphasis3};
    const auto color = [](const Scenario::IntervalModel& itv, const auto& proc) {
      return itv.processes.at(proc).metadata().getColor();
    };
    interval.processes.at(id).metadata().setColor(own);

    const auto moved = [&](auto* cmd) {
      const auto to = cmd->newProcessId();
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
      CHECK(color(target, to) == own);
      f.doc->commandStack().undo();
      CHECK(color(interval, id) == own);
    };
    moved(new Scenario::Command::MoveProcess{interval, target, id});
    moved(new Scenario::Command::ReparentProcess{
        interval.processes.at(id), target, std::nullopt});
  });
}

TEST_CASE("What loops in a clip is a part of its content", "[clips][loop]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 1000, 10000);
    const auto& clip = c.clip();
    const auto loop = [](int64_t from, int64_t to) {
      return ContentLoop{samples(from), samples(to)};
    };
    const auto set = [&](ContentLoop l) {
      auto s = clip.settings();
      clip.setLoop(s, l);
      return s;
    };

    CHECK(clip.loop() == loop(0, 10000));
    CHECK(!clip.settings().hasLoop());
    CHECK(!f.json().contains("\"LoopStart\""));

    // Told to loop, it repeats what it shows
    auto s = clip.settings();
    clip.startLooping(s);
    CHECK(!s.hasLoop());
    s = clip.settings();
    s.contentStart = samples(2000);
    s.length = samples(3000);
    clip.startLooping(s);
    CHECK(s.end == EndMode::Loop);
    CHECK(clip.loop(s) == loop(2000, 5000));
    s.contentStart = samples(8000);
    clip.startLooping(s);
    CHECK(clip.loop(s) == loop(2000, 5000));

    // Inside of the content
    CHECK(clip.loop(set(loop(-100, 4000))) == loop(0, 4000));
    CHECK(clip.loop(set(loop(9000, 12000))) == loop(9000, 10000));
    CHECK(!set(loop(0, 10000)).hasLoop());
    CHECK(!set(loop(12000, 13000)).hasLoop());
    CHECK(!set({}).hasLoop());

    CHECK(loop(4000, 6000).fold(samples(1000)) == samples(1000));
    CHECK(loop(4000, 6000).fold(samples(5000)) == samples(5000));
    CHECK(loop(4000, 6000).fold(samples(6000)) == samples(4000));
    CHECK(loop(4000, 6000).fold(samples(9000)) == samples(5000));
    CHECK(loop(4000, 6000).fold(samples(-100)) == samples(-100));
    CHECK(loop(0, 6000).fold(samples(-100)) == samples(5900));

    // As a drag does: one step
    const auto before = f.json();
    const auto bin = f.binary();
    {
      OngoingEdit drag{f.ctx, [] {}};
      for(const int64_t to : {5000, 6000, 7000})
      {
        EditBuilder edit{f.ctx};
        auto p = c.placement();
        p.settings = set(loop(4000, to));
        p.settings.end = EndMode::Loop;
        edit.place(c, p);
        drag.update<Command::SetClipsLoop>(edit);
      }
      drag.commit();
    }
    CHECK(clip.loop() == loop(4000, 7000));
    const auto after = f.json();
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
    CHECK(f.binary() == bin);
    f.doc->commandStack().redo();
    CHECK(f.json() == after);

    for(auto other :
        {score::test::reload_via_bytes(f.ctx.app, *f.doc),
         score::test::reload_via_json(f.ctx.app, *f.doc)})
    {
      REQUIRE(other);
      CHECK(score::test::save_as_json(*other) == after);
    }

    // Cut in its third pass, then where it plays for the first time
    const auto cut = [&](int64_t at) {
      EditBuilder edit{f.ctx};
      const auto id = split(edit, t, c.id(), samples(1000 + at));
      REQUIRE(id);
      f.submit<Command::SplitClips>(edit);
      const auto s = t.clips.at(*id).clip().settings();
      f.doc->commandStack().undo();
      return s;
    };
    f.place(c, {.start = samples(1000), .settings = [&] {
      auto s = clip.settings();
      s.length = samples(20000);
      return s;
    }()});
    CHECK(cut(11000).contentStart == samples(5000));
    CHECK(clip.loop(cut(11000)) == loop(4000, 7000));
    CHECK(cut(3000).contentStart == samples(3000));

    // What is never heard is what the full view dims
    using Ranges = std::vector<std::pair<TimeVal, TimeVal>>;
    CHECK(clip.unplayed() == Ranges{{samples(7000), samples(10000)}});
    f.place(c, {.start = samples(1000), .settings = [&] {
      auto s = clip.settings();
      s.contentStart = samples(6000);
      s.length = samples(2000);
      return s;
    }()});
    CHECK(
        clip.unplayed()
        == Ranges{{{}, samples(4000)}, {samples(5000), samples(6000)}, {samples(7000), samples(10000)}});
  });
}

TEST_CASE("Every edit of clips is undone to the byte", "[clips][undo]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& u = f.track();
    auto& a = f.sound(t, 0, 48000);
    auto& b = f.sound(t, 24000, 48000);
    f.sound(t, 100000, 9600);
    f.place(
        a, {.settings
            = {.length = samples(48000),
               .fadeIn = samples(20000),
               .fadeOut = samples(24000)}});

    const auto check = [&](const char* what, auto&& fill, auto command) {
      INFO(what);
      using Cmd = std::remove_pointer_t<decltype(command)>;
      const auto json = f.json();
      const auto bin = f.binary();
      EditBuilder edit{f.ctx};
      fill(edit);
      f.submit<Cmd>(edit);
      const auto after = f.json();
      CHECK(after != json);
      f.doc->commandStack().undoQuiet();
      CHECK(f.json() == json);
      CHECK(f.binary() == bin);
      f.doc->commandStack().redoQuiet();
      CHECK(f.json() == after);
      f.doc->commandStack().undoQuiet();
      CHECK(f.json() == json);
    };

    const auto pa = a.placement();
    check("trim start", [&](EditBuilder& e) {
      e.place(a, trimmedStart(pa, samples(100), a.clip()));
    }, (Command::TrimClips*)nullptr);
    check("trim end", [&](EditBuilder& e) {
      e.place(a, trimmedEnd(pa, samples(100)));
    }, (Command::TrimClips*)nullptr);
    check("slip", [&](EditBuilder& e) {
      auto p = pa;
      p.settings.contentStart = samples(33);
      e.place(a, p);
    }, (Command::SlipClips*)nullptr);
    check("split", [&](EditBuilder& e) {
      CHECK(split(e, t, a.id(), samples(12345)));
    }, (Command::SplitClips*)nullptr);
    check("split in the fade out", [&](EditBuilder& e) {
      CHECK(split(e, t, a.id(), samples(40000)));
    }, (Command::SplitClips*)nullptr);
    check("trim below", [&](EditBuilder& e) {
      trimBelow(e, t, {b.id()});
    }, (Command::TrimBelowClips*)nullptr);
    check("crossfade", [&](EditBuilder& e) {
      crossfade(e, t, {a.id(), b.id()});
    }, (Command::CrossfadeClips*)nullptr);
    check("duplicate", [&](EditBuilder& e) {
      CHECK(duplicate(e, t, {a.id(), b.id()}).size() == 2);
    }, (Command::DuplicateClips*)nullptr);
    check("insert", [&](EditBuilder& e) {
      makeRoom(e, t, samples(30000), samples(1000), {});
    }, (Command::InsertClips*)nullptr);
    // From here on, undoing makes the clips again
    const auto ida = a.id(), idb = b.id();
    check("another track", [&](EditBuilder& e) {
      e.move(t.clips.at(ida), u, pa);
    }, (Command::MoveClips*)nullptr);
    check("remove", [&](EditBuilder& e) {
      e.remove(t.clips.at(ida));
      e.remove(t.clips.at(idb));
    }, (Command::RemoveClips*)nullptr);
  });
}

TEST_CASE("Trims, splits and crossfades put the clips where they say", "[clips]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& a = f.sound(t, 1000, 10000);
    auto& b = f.sound(t, 4000, 2000);
    {
      EditBuilder e{f.ctx};
      trimBelow(e, t, {b.id()});
      f.submit<Command::TrimBelowClips>(e);
    }
    REQUIRE(t.clips.size() == 3);
    auto clips = t.clipsByDate();
    CHECK(clips[0]->start() == samples(1000));
    CHECK(clips[0]->end() == samples(4000));
    CHECK(clips[1] == &b);
    CHECK(clips[2]->start() == samples(6000));
    CHECK(clips[2]->end() == samples(11000));
    CHECK(clips[2]->clip().settings().contentStart == samples(5000));
    CHECK(a.clip().contentDuration() == samples(10000));

    f.place(b, {.start = samples(3000), .settings = b.clip().settings()});
    EditBuilder e{f.ctx};
    crossfade(e, t, {a.id(), b.id()});
    f.submit<Command::CrossfadeClips>(e);
    CHECK(a.clip().settings().fadeOut == samples(1000));
    CHECK(b.clip().settings().fadeIn == samples(1000));
    CHECK(b.clip().settings().crossfade);
    CHECK(!a.clip().settings().crossfade);

    const auto crossed = [](score::Document* doc) {
      REQUIRE(doc);
      const auto json = QString::fromUtf8(score::test::save_as_json(*doc));
      return json.count("\"Crossfade\"");
    };
    CHECK(crossed(f.doc) == 1);
    CHECK(crossed(score::test::reload_via_json(f.ctx.app, *f.doc)) == 1);
    CHECK(crossed(score::test::reload_via_bytes(f.ctx.app, *f.doc)) == 1);

    f.place(b, {.start = samples(3000), .settings = [&] {
      auto s = b.clip().settings();
      s.fadeIn = TimeVal::zero();
      return s;
    }()});
    CHECK(!b.clip().settings().crossfade);
  });
}

TEST_CASE("A sound out of any track is played from the first sample", "[clips][execution][offline]")
{
  inApp([](Fixture& f) {
    auto snd = static_cast<Media::Sound::ProcessModel*>(score::test::add_process(
        *f.doc, score::uuids::toByteArray(
                    Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get().impl()),
        f.file));
    REQUIRE(snd);
    snd->setStretchMode(ossia::audio_stretch_mode::None);
    score::test::OfflinePlayback p{*f.doc};
    const auto out = p.play(4);
    CHECK(position(out[0]) == 0);
    CHECK(position(out[2000]) == 2000);
  });
}

TEST_CASE("A trimmed, slipped and looped clip plays the right samples", "[clips][execution]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 3000);
    f.place(
        c, {.start = samples(1300),
            .settings
            = {.contentStart = samples(2000), .length = samples(7000), .end = EndMode::Loop}});

    score::test::OfflinePlayback p{*f.doc};
    REQUIRE(p.rate == rate);
    const auto out = p.play(30);
    int wrong = 0;
    for(int64_t i = 0; i < std::ssize(out); i++)
    {
      const int64_t expected
          = i < 1300 || i >= 8300 ? -1 : (2000 + i - 1300) % 3000;
      if(position(out[i]) != expected && wrong++ < 5)
        UNSCOPED_INFO(i << ": " << position(out[i]) << " / " << expected);
    }
    CHECK(wrong == 0);
  });
}

TEST_CASE("A clip that loops is heard until its end, whatever was done to it", "[clips][execution][loop]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 3000);
    auto& snd = static_cast<Media::Sound::ProcessModel&>(*score::test::played_by(c.content()).front());
    // What is heard at each sample of the clip, which starts at 1300
    const auto check = [&](int64_t length, auto&& expected) {
      score::test::OfflinePlayback p{*f.doc};
      const auto out = p.play(32);
      int wrong = 0;
      for(int64_t i = 0; i < std::ssize(out); i++)
      {
        const int64_t in = i - 1300;
        const int64_t e = in < 0 || in >= length ? -1 : expected(in);
        if(position(out[i]) != e && wrong++ < 5)
          UNSCOPED_INFO(i << ": " << position(out[i]) << " / " << e);
      }
      CHECK(wrong == 0);
    };
    const auto put = [&](TimeVal contentStart, int64_t length, EndMode end) {
      f.place(
          c, {.start = samples(1300),
              .settings
              = {.contentStart = contentStart, .length = samples(length), .end = end}});
    };
    const auto cut = [&](int64_t at) {
      EditBuilder edit{f.ctx};
      REQUIRE(split(edit, t, c.id(), samples(at)));
      f.submit<Command::SplitClips>(edit);
    };
    const auto pass = [](int64_t i) { return (2000 + i) % 3000; };

    SECTION("it stops with its content unless told to loop")
    {
      put(samples(2000), 10000, EndMode::Stop);
      check(10000, [&](int64_t i) { return i < 1000 ? 2000 + i : -1; });
    }
    SECTION("cut in its second pass, then in the third")
    {
      put(samples(2000), 10000, EndMode::Loop);
      cut(1300 + 5000);
      cut(1300 + 3500);
      CHECK(t.clips.size() == 3);
      check(10000, pass);
    }
    SECTION("its start trimmed past a whole pass, then back")
    {
      put(samples(2000), 10000, EndMode::Loop);
      EditBuilder edit{f.ctx};
      const auto trimmed = trimmedStart(c.placement(), samples(1300 + 4500), c.clip());
      edit.place(c, trimmed);
      f.submit<Command::TrimClips>(edit);
      check(10000, [&](int64_t i) { return i < 4500 ? -1 : pass(i); });
      f.place(c, trimmedStart(c.placement(), samples(1300), c.clip()));
      check(10000, pass);
    }
    SECTION("its start pulled to the left, before the one of its content")
    {
      f.place(
          c, {.start = samples(5300),
              .settings
              = {.contentStart = samples(500), .length = samples(6000), .end = EndMode::Loop}});
      const auto longer = trimmedStart(c.placement(), samples(1300), c.clip());
      CHECK(longer.settings.contentStart == samples(2500));
      f.place(c, longer);
      check(10000, [](int64_t i) { return (2500 + i) % 3000; });
    }
    SECTION("a part of it, after what is before it")
    {
      const auto part = [](int64_t i) { return i < 1500 ? i : 1000 + (i - 1500) % 500; };
      f.place(
          c, {.start = samples(1300),
              .settings
              = {.length = samples(10000),
                 .loopStart = samples(1000),
                 .loopLength = samples(500),
                 .end = EndMode::Loop}});
      check(10000, part);
      cut(1300 + 5200);
      cut(1300 + 700);
      CHECK(t.clips.size() == 3);
      check(10000, part);
    }
    SECTION("its start before the one of its content")
    {
      put(samples(-1000), 10000, EndMode::Loop);
      check(10000, pass);
    }
    SECTION("told to loop while it plays past its content")
    {
      put({}, 60000, EndMode::Stop);
      score::test::OfflinePlayback p{*f.doc};
      CHECK(position(p.play(16).back()) == -1);
      put({}, 60000, EndMode::Loop);
      p.play(2);
      const auto out = p.play(4);
      CHECK(position(out[0]) == (18 * p.frames - 1300) % 3000);
      CHECK(position(out.back()) == (22 * p.frames - 1 - 1300) % 3000);
    }
    SECTION("a sound that loops by itself in what the clip repeats")
    {
      snd.setLoops(true);
      snd.setLoopDuration(samples(700));
      put({}, 10000, EndMode::Loop);
      check(10000, [](int64_t i) { return (i % 3000) % 700; });
      put({}, 10000, EndMode::Stop);
      check(10000, [](int64_t i) { return i < 3000 ? i % 700 : -1; });
    }
    SECTION("a sound at another tempo than its own")
    {
      snd.setStretchMode(ossia::audio_stretch_mode::Repitch);
      snd.setNativeTempo(60.);
      put({}, 9000, EndMode::Loop);
      score::test::OfflinePlayback p{*f.doc};
      const auto out = p.play(24);
      // Twice as fast, and the same at each pass once the resampler is filled
      CHECK(std::abs(position(out[1300 + 2000]) - 4000) < 200);
      for(int64_t i = 500; i < 2900; i += 100)
      {
        INFO(i);
        CHECK(std::abs(position(out[1300 + 3000 + i]) - position(out[1300 + i])) < 64);
        CHECK(std::abs(position(out[1300 + 6000 + i]) - position(out[1300 + i])) < 64);
      }
      CHECK(position(out[1300 + 9200]) == -1);
    }
  });
}

TEST_CASE("A clip is heard as its line is drawn", "[clips][execution][fades]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 9000);
    const auto [in, out] = GENERATE(
        std::pair{0., 0.}, std::pair{0.5, -0.5}, std::pair{-1., 1.},
        std::pair{0., 0.3});
    CAPTURE(in, out);
    const auto heard = [&](const ClipSettings& s) {
      f.place(c, {.start = samples(1300), .settings = s});
      score::test::OfflinePlayback p{*f.doc};
      return p.play(24);
    };
    const auto plain = heard({.length = samples(9000)});
    const ClipSettings s{
        .length = samples(9000),
        .fadeIn = samples(3000),
        .fadeOut = samples(4000),
        .fadeInBend = in,
        .fadeOutBend = out,
        .gain = 0.7};
    const auto faded = heard(s);
    REQUIRE(faded.size() == plain.size());
    // A pixel for each sample
    const FadeLine line{s, {0., 0., 9000., 1.}, double(samples(1).impl)};
    int wrong = 0, compared = 0;
    for(int i = 0; i < 9000; i++)
    {
      const auto at = std::size_t(1300 + i);
      REQUIRE(at < plain.size());
      if(!(plain[at] > 0.f))
        continue;
      compared++;
      const double expected = plain[at] * line.gain(i);
      if(std::abs(faded[at] - expected) > 1e-6 && wrong++ < 5)
        UNSCOPED_INFO(i << ": " << faded[at] << " / " << expected);
    }
    CHECK(wrong == 0);
    CHECK(compared > 8000);
  });
}

TEST_CASE("The points of the line of a clip", "[clips][fades]")
{
  const auto at = [](double t) { return TimeVal::fromMsecs(t); };
  const double zoom = double(at(1).impl);
  const QRectF area{100., 20., 400., 80.};
  ClipSettings s{.length = at(400)};
  using enum FadePoint;

  const FadeLine none{s, area, zoom};
  CHECK(none.flat());
  CHECK(none.point(In) == QPointF{107., 20.});
  CHECK(none.point(Out) == QPointF{493., 20.});
  CHECK(none.point(Volume) == QPointF{300., 20.});
  CHECK(!none.point(InBend));
  CHECK(!none.point(Volume, FadePoints::Ends));
  CHECK(!none.point(In, FadePoints::Nothing));

  s.fadeIn = at(100);
  s.fadeOut = at(200);
  s.gain = 0.5;
  const FadeLine line{s, area, zoom};
  CHECK(!line.flat());
  CHECK(line.point(In) == QPointF{200., 60.});
  CHECK(line.point(Out) == QPointF{300., 60.});
  CHECK(!line.point(InBend));
  CHECK(!line.point(OutBend));
  CHECK(line.point(Volume) == QPointF{250., 60.});
  CHECK(line.hit({150., 80.}, FadePoints::All) == None);
  CHECK(line.hit({207., 53.}, FadePoints::All) == In);
  CHECK(line.hit({208., 60.}, FadePoints::All) == None);
  CHECK(line.hit({250., 60.}, FadePoints::Ends) == None);
  CHECK(line.slope({125., 90.}) == InBend);
  CHECK(line.slope({125., 60.}) == None);
  CHECK(line.slope({450., 90.}) == OutBend);
  CHECK(line.slope({250., 60.}) == None);

  // Short, in a tall view: each pixel of the slope is far below the one before
  {
    ClipSettings steep{.length = at(400)};
    steep.fadeIn = at(9);
    steep.fadeOut = at(5);
    const FadeLine tall{steep, {100., 20., 400., 900.}, zoom};
    for(double y = 40.; y < 900.; y += 7.)
    {
      const double t = (920. - y) / 900.;
      for(const double beside : {-3.7, -0.5, 0., 2.4})
      {
        CAPTURE(y, beside);
        CHECK(tall.slope({100. + 9. * t + beside, y}) == (beside + 9. * t < 0. || beside + 9. * t > 9. ? None : InBend));
        CHECK(tall.slope({500. - 5. * t + beside, y}) == (beside - 5. * t > 0. || beside - 5. * t < -5. ? None : OutBend));
      }
    }
    CHECK(tall.slope({140., 470.}) == None);
  }

  // As much as the segment of an automation, up for higher
  for(const auto slope : {InBend, OutBend})
  {
    CHECK(line.bend(slope, 10.) == Catch::Approx(-0.25));
    CHECK(line.bend(slope, -20.) == Catch::Approx(0.5));
    CHECK(line.bend(slope, 500.) == -1.);
    CHECK(line.bend(slope, -500.) == 1.);
  }
  const auto bent = dragged(s, {.point = InBend, .bend = line.bend(InBend, -10.)});
  CHECK(bent.fadeInBend == Catch::Approx(0.25));
  CHECK(FadeLine{bent, area, zoom}.at(150.).y() < 80.);

  CHECK(dragged(s, {.point = In, .time = at(50)}).fadeIn == at(150));
  CHECK(dragged(s, {.point = In, .time = at(500)}).fadeIn == at(200));
  CHECK(dragged(s, {.point = Out, .time = at(50)}).fadeOut == at(150));
  // 0 dB at most
  CHECK(dragged(s, {.point = Volume, .gain = 3.}).gain == 1.);
  CHECK(dragged(s, {.point = Volume, .gain = -3.}).gain == 0.);
  CHECK(withFirstValue(s, Volume).gain == 1.);
  CHECK(withFirstValue(s, In).fadeIn == TimeVal::zero());

  CHECK(fadePoints({59., 90.}) == FadePoints::Nothing);
  CHECK(fadePoints({60., 23.}) == FadePoints::Nothing);
  CHECK(fadePoints({60., 47.}) == FadePoints::Ends);
  CHECK(fadePoints({60., 48.}) == FadePoints::All);
}

TEST_CASE("A clip cut inside of a fade is heard as before", "[clips][execution][fades]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 9000);
    const bool loops = GENERATE(false, true);
    const double speed = GENERATE(1., 0.5);
    const double bend = GENERATE(0., 0.6);
    CAPTURE(loops, speed, bend);
    score::test::base_interval(*f.doc).duration.setSpeed(speed);
    f.place(
        c, {.start = samples(1300),
            .settings
            = {.length = samples(loops ? 20000 : 9000),
               .fadeIn = samples(3000),
               .fadeOut = samples(4000),
               .fadeInBend = bend,
               .fadeOutBend = -bend,
               .gain = 0.5,
               .end = loops ? EndMode::Loop : EndMode::Stop}});
    const auto end = c.end();
    const auto heard = [&] {
      score::test::OfflinePlayback p{*f.doc};
      return p.play(100);
    };
    const auto whole = heard();
    CHECK(ossia::any_of(whole, [](float v) { return v > 0.f; }));
    const auto same = [&] {
      const auto now = heard();
      REQUIRE(now.size() == whole.size());
      int wrong = 0;
      for(std::size_t i = 0; i < now.size(); i++)
        if(std::abs(now[i] - whole[i]) > 1e-9f && wrong++ < 5)
          UNSCOPED_INFO(i << ": " << now[i] << " / " << whole[i]);
      CHECK(wrong == 0);
    };
    const auto cut = [&](TimeVal at) {
      for(auto clip : t.clipsByDate())
      {
        if(clip->start() >= at || clip->end() <= at)
          continue;
        EditBuilder edit{f.ctx};
        REQUIRE(split(edit, t, clip->id(), at));
        f.submit<Command::SplitClips>(edit);
        return;
      }
      FAIL("no clip there");
    };

    SECTION("in the fade in")
    {
      cut(samples(1300 + 1000));
      same();
      cut(samples(1300 + 2000));
      same();
      CHECK(t.clips.size() == 3);
    }
    SECTION("in the fade out")
    {
      cut(end - samples(1000));
      same();
      cut(end - samples(3000));
      same();
      CHECK(t.clips.size() == 3);
    }
    SECTION("reached by a seek")
    {
      const auto from = [&](TimeVal date) {
        score::test::OfflinePlayback p{*f.doc};
        p.play(2);
        const ossia::time_value to{date.impl};
        p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
        p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
        return p.play(4);
      };
      const TimeVal dates[]{samples(1300 + 2100), end - samples(900)};
      const std::vector<float> before[]{from(dates[0]), from(dates[1])};
      cut(samples(1300 + 1000));
      cut(end - samples(3000));
      cut(end - samples(1000));
      for(int i : {0, 1})
      {
        const auto now = from(dates[i]);
        REQUIRE(now.size() == before[i].size());
        // The first buffer after a seek fades in from where it was
        for(std::size_t s = 0; s < now.size(); s++)
          if(std::abs(now[s] - before[i][s]) > 1e-9f)
          {
            CAPTURE(i, s, now[s], before[i][s]);
            FAIL_CHECK("not the same");
            break;
          }
      }
    }
    SECTION("copied and saved")
    {
      cut(samples(1300 + 1000));
      cut(end - samples(1000));
      const auto halves = t.clipsByDate();
      REQUIRE(halves.size() == 3);
      const auto& app = score::GUIAppContext();
      for(auto other : {score::test::reload_via_json(app, *f.doc),
                        score::test::reload_via_bytes(app, *f.doc)})
      {
        REQUIRE(other);
        for(auto& p : score::test::base_interval(*other).processes)
          if(auto track = qobject_cast<Track::Model*>(&p))
            for(auto h : halves)
              CHECK(track->clips.at(h->id()).placement() == h->placement());
      }
      EditBuilder edit{f.ctx};
      const auto copies = duplicate(edit, t, {halves[0]->id(), halves[2]->id()});
      f.submit<Command::DuplicateClips>(edit);
      REQUIRE(copies.size() == 2);
      CHECK(t.clips.at(copies[0]).clip().settings() == halves[0]->clip().settings());
      CHECK(t.clips.at(copies[1]).clip().settings() == halves[2]->clip().settings());
    }
  });
}

namespace
{
double gainAt(const ClipSettings& s, double t)
{
  const auto of = [](double done, double fade, double total) {
    return fade > 0. ? std::clamp(done / total, 0., 1.) : 1.;
  };
  const double in = (s.fadeIn + s.fadeInAfter).impl;
  const double out = (s.fadeOut + s.fadeOutBefore).impl;
  return of(double(s.fadeInBefore.impl) + t, in, double(s.fadeInBefore.impl) + in)
         * of(double((s.length + s.fadeOutAfter).impl) - t, out,
              double(s.fadeOutAfter.impl) + out);
}
}

TEST_CASE("The parts of a clip keep the course of its fades", "[clips][fades]")
{
  const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
  const ClipSettings s{.length = ms(100), .fadeIn = ms(40), .fadeOut = ms(30)};
  CHECK(s.part(ms(0), ms(100)) == s);
  CHECK(s.part(ms(10), ms(100)).part(ms(0), ms(10)) == s.part(ms(10), ms(20)));

  Placement p{.start = ms(1000), .settings = s.part(ms(0), ms(10)).bounded()};
  CHECK(p.settings.fadeIn == ms(10));
  CHECK(p.settings.fadeInAfter == ms(30));
  CHECK(p.settings.fadeOut == ms(0));
  // Shorter or longer, it is the same fade
  CHECK(trimmedEnd(p, ms(1005)).settings.fadeInAfter == ms(35));
  CHECK(trimmedEnd(p, ms(1025)).settings.fadeIn == ms(25));
  CHECK(trimmedEnd(p, ms(1060)).settings.fadeIn == ms(40));
  CHECK(trimmedEnd(p, ms(1060)).settings.fadeInAfter == ms(0));
  // A whole one again
  p.settings.setFadeIn(ms(4));
  CHECK(p.settings == ClipSettings{.length = ms(10), .fadeIn = ms(4)});

  std::mt19937 rnd{1};
  const auto upTo = [&](int64_t n) {
    return TimeVal{std::uniform_int_distribution<int64_t>{0, n}(rnd)};
  };
  for(int i = 0; i < 2000; i++)
  {
    ClipSettings c{.length = TimeVal{1000}};
    c.fadeIn = upTo(1000);
    c.fadeOut = upTo(1000 - c.fadeIn.impl);
    TimeVal from{}, to = c.length;
    ClipSettings now = c;
    for(int k = 0; k < 3; k++)
    {
      const auto a = upTo(now.length.impl - 1);
      const auto b = a + TimeVal{1} + upTo(now.length.impl - a.impl - 1);
      now = now.part(a, b).bounded();
      REQUIRE(now == now.bounded());
      REQUIRE(now.fadeIn + now.fadeOut <= now.length);
      to = from + b;
      from = from + a;
      for(const double t : {0., 0.3, 0.5, 1.})
      {
        const double in = t * double(now.length.impl);
        CAPTURE(i, k, from.impl, to.impl, t);
        REQUIRE(std::abs(gainAt(now, in) - gainAt(c, double(from.impl) + in)) < 1e-9);
      }
    }
  }
}

TEST_CASE("A crossfade that is cut can be made again", "[clips][fades][rows]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& a = f.sound(t, 0, 6000);
    auto& b = f.sound(t, 4000, 6000);
    const auto cross = [&](const ClipIds& ids) {
      EditBuilder e{f.ctx};
      crossfade(e, t, ids);
      f.submit<Command::CrossfadeClips>(e);
    };
    cross({a.id(), b.id()});
    std::optional<Id<TrackClip>> rest;
    {
      EditBuilder e{f.ctx};
      rest = split(e, t, a.id(), samples(5000));
      REQUIRE(rest);
      f.submit<Command::SplitClips>(e);
    }
    CHECK(a.clip().settings().fadeOut == samples(1000));
    CHECK(a.clip().settings().fadeOutAfter == samples(1000));
    // Both pieces cross the other one
    std::vector<Track::RowItem> items;
    for(const auto& c : t.clips)
      items.push_back(Track::rowItem(c.placement(), c.id().val(), &c));
    Track::RowLayout{}(items);
    const auto item = [&](const Id<TrackClip>& id) {
      return *ossia::find_if(items, [&](const auto& i) { return i.id == id.val(); });
    };
    REQUIRE(item(a.id()).next >= 0);
    CHECK(items[item(a.id()).next].id == b.id().val());
    REQUIRE(item(*rest).next >= 0);
    CHECK(items[item(*rest).next].id == b.id().val());
    for(const auto& i : items)
      CHECK(std::pair{i.row, i.rows} == std::pair{0, 1});
    CHECK(!item(a.id()).inside);
    CHECK(item(*rest).inside);

    cross({a.id(), b.id()});
    CHECK(a.clip().settings()
          == ClipSettings{.length = samples(5000), .fadeOut = samples(1000)});
    CHECK(b.clip().settings()
          == ClipSettings{
              .length = samples(6000), .fadeIn = samples(1000), .crossfade = true});
  });
}

TEST_CASE("Overlapping clips add up, and edits are heard while playing", "[clips][execution]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& a = f.sound(t, 0, 40000);
    f.sound(t, 0, 40000);

    score::test::OfflinePlayback p{*f.doc};
    auto out = p.play(4);
    CHECK(out[1000] == 2 * value(1000));

    f.place(a, {.start = {}, .settings = {.length = samples(40000)}, .muted = true});
    p.play(1);
    out = p.play(1);
    CHECK(position(out[0]) == 5 * p.frames);

    f.doc->commandStack().undo();
    p.play(2);
    out = p.play(1);
    CHECK(out[0] == Catch::Approx(2 * value(8 * p.frames)));

    // Clips which go away while they play, and come back
    {
      EditBuilder e{f.ctx};
      for(auto& c : t.clips)
        e.remove(c);
      f.submit<Command::RemoveClips>(e);
    }
    p.play(1);
    out = p.play(1);
    CHECK(out[0] == 0.f);
    f.doc->commandStack().undo();
    p.play(2);
    out = p.play(1);
    CHECK(out[0] == Catch::Approx(2 * value(13 * p.frames)));
  });
}

TEST_CASE("A track has an audio outlet once a clip gives audio", "[clips][execution][forward]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    CHECK(t.outlets().empty());
    f.sound(t, 0, 80000);
    REQUIRE(t.outlets().size() == 1);
    const auto id = t.outlets()[0]->id();
    CHECK(t.outlets()[0]->type() == Process::PortType::Audio);
    CHECK(t.outlets()[0]->propagate());
    auto& stack = f.doc->commandStack();
    stack.undo();
    CHECK(t.outlets().empty());
    stack.redo();
    REQUIRE(t.outlets().size() == 1);
    CHECK(t.outlets()[0]->id() == id);

    // A second one goes out of the same, which stays without them
    auto& b = f.sound(t, 80000, 100);
    CHECK(t.outlets().size() == 1);
    {
      EditBuilder e{f.ctx};
      e.remove(b);
      f.submit<Command::RemoveClips>(e);
    }
    CHECK(t.outlets().size() == 1);

    const auto submit = [&](score::Command* cmd) {
      REQUIRE(cmd);
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    };
    const auto audible = [](const auto& out) { return std::abs(out[100]) > 0.; };
    SECTION("silent from the start")
    {
      submit(new Process::SetPropagate{*t.outlets()[0], false});
      score::test::OfflinePlayback p{*f.doc};
      p.play(4);
      CHECK(!audible(p.play(1)));
      submit(new Process::SetPropagate{*t.outlets()[0], true});
      p.play(2);
      CHECK(audible(p.play(1)));
      submit(new Process::SetPropagate{*t.outlets()[0], false});
      p.play(2);
      CHECK(!audible(p.play(1)));
    }
    SECTION("without it, what it plays goes on to the interval")
    {
      submit(t.userPorts()->makeRemove(*t.outlets()[0]));
      REQUIRE(t.outlets().empty());
      score::test::OfflinePlayback p{*f.doc};
      p.play(4);
      CHECK(audible(p.play(1)));
      submit(t.userPorts()->makeAdd(false, Process::PortType::Audio, {}));
      REQUIRE(t.outlets().size() == 1);
      submit(new Process::SetPropagate{*t.outlets()[0], false});
      p.play(2);
      CHECK(!audible(p.play(1)));
      stack.undo();
      stack.undo();
      p.play(2);
      CHECK(audible(p.play(1)));
    }
  });
}

TEST_CASE("A crossfade is cut while it plays", "[clips][execution][fades][split]")
{
  // The second starts at 20000, the first ends at 40000
  const bool first = GENERATE(true, false);
  const int at = GENERATE(24000, 30000, 36000);
  const bool video = GENERATE(false, true);
  QTemporaryDir movies;
  const auto movie = score::test::movie(
      movies.path(), "sound.mp4",
      {"-f", "lavfi", "-i", "color=red:s=64x48:r=25:d=2", "-f", "lavfi", "-i",
       "sine=440:r=48000:d=2", "-c:v", "mpeg4", "-c:a", "aac"});
  if(video && movie.isEmpty())
    SKIP("no ffmpeg");
  const auto heard = [&](bool cuts) {
    std::vector<float> res;
    inApp([&](Fixture& f) {
      if(video)
        f.file = movie;
      auto& t = f.track();
      auto& a = f.sound(t, 0, 60000);
      auto& b = f.sound(t, 20000, 60000);
      f.place(a, {.settings = {.length = samples(40000)}});
      f.place(b, {.start = samples(20000), .settings = {.length = samples(40000)}});
      EditBuilder e{f.ctx};
      crossfade(e, t, {a.id(), b.id()});
      f.submit<Command::CrossfadeClips>(e);

      score::test::OfflinePlayback p{*f.doc};
      const auto until = [&](int date) {
        const auto out = p.play((date - int(res.size())) / p.frames);
        res.insert(res.end(), out.begin(), out.end());
      };
      until(30000);
      if(cuts)
      {
        EditBuilder e{f.ctx};
        REQUIRE(split(e, t, (first ? a : b).id(), samples(at)));
        f.submit<Command::SplitClips>(e);
      }
      until(38000);
      if(cuts)
        f.doc->commandStack().undo();
      until(60000);
    });
    return res;
  };
  const auto whole = heard(false);
  const auto cut = heard(true);
  REQUIRE(whole.size() == cut.size());
  REQUIRE(whole.size() > 55000);
  std::vector<std::string> different;
  for(std::size_t i = 0; i < whole.size(); i++)
    if(std::abs(whole[i] - cut[i]) > 1e-4f)
      different.push_back(fmt::format("{}: {}, was {}", i, cut[i], whole[i]));
  CAPTURE(first, at, video, different.size());
  if(video)
    CHECK(std::ranges::any_of(whole, [](float x) { return std::abs(x) > 0.05f; }));
  if(different.size() > 40)
    different.erase(different.begin() + 20, different.end() - 20);
  CHECK(different == std::vector<std::string>{});
}

TEST_CASE("Playing clips allocates nothing", "[clips][execution][alloc]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    for(int i = 0; i < 12; i++)
      f.sound(t, i * 1100, 3000);
    // Many passes in a buffer
    auto& shortLoop = f.sound(t, 0, 40);
    f.place(
        shortLoop, {.settings
                    = {.length = samples(20000),
                       .fadeIn = samples(100),
                       .gain = 0.5,
                       .end = EndMode::Loop}});

    score::test::OfflinePlayback p{*f.doc};
    // The buffers get their size the first time each clip plays
    p.play(40);
    p.enqueue([&itv = p.interval()] { itv.transport(ossia::time_value{0}); });
    p.play(1);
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

TEST_CASE("Short loops one in the other allocate nothing", "[clips][execution][alloc][loop]")
{
  inApp([](Fixture& f) {
    const int outer_loop = GENERATE(1, 20, 1000);
    CAPTURE(outer_loop);
    auto& outer = f.track();
    EditBuilder edit{f.ctx};
    const auto id = edit.create(outer, samples(0), samples(outer_loop));
    f.submit<Command::AddClips>(edit);
    auto& c = outer.clips.at(id);
    Scenario::Command::AddOnlyProcessToInterval add{
        c.content(), Metadata<ConcreteKey_k, Track::Model>::get(), QString{}, QPointF{}};
    auto& inner = static_cast<Track::Model&>(add.redo(c.content(), f.ctx));
    auto& snd = f.sound(inner, 0, 3);
    f.place(
        snd, {.settings = {.length = samples(outer_loop), .end = EndMode::Loop}});
    f.place(c, {.settings = {.length = samples(1000000), .end = EndMode::Loop}});

    score::test::OfflinePlayback p{*f.doc};
    p.play(20);
    int allocations = 0;
    p.asAudio([&] {
      alloc_counter::scope count;
      for(int i = 0; i < 30; i++)
        p.tick();
      allocations = count.allocations();
    });
    CHECK(allocations == 0);
    const auto out = p.play(4);
    int wrong = 0;
    for(std::size_t i = 0; i < out.size(); i++)
      wrong += position(out[i])
               != int64_t((50 * p.frames + i) % outer_loop) % 3;
    CHECK(wrong == 0);
  });
}

TEST_CASE("Going elsewhere in a document plays the clips there", "[clips][execution][seek]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 3000);
    f.place(
        c, {.start = samples(1300),
            .settings
            = {.contentStart = samples(2000), .length = samples(90000), .end = EndMode::Loop}});

    score::test::OfflinePlayback p{*f.doc};
    p.play(3);
    for(const bool transport : {false, true})
    {
      INFO("transport " << transport);
      const ossia::time_value to{samples(50000).impl};
      p.enqueue([&itv = p.interval(), to, transport] {
        if(transport)
          itv.transport(to);
        else
          itv.offset(to);
      });
      const auto out = p.play(4);
      int wrong = 0;
      for(int64_t i = 0; i < std::ssize(out); i++)
      {
        const int64_t expected = (2000 + 50000 + i - 1300) % 3000;
        if(position(out[i]) != expected && wrong++ < 5)
          UNSCOPED_INFO(i << ": " << position(out[i]) << " / " << expected);
      }
      CHECK(wrong == 0);
    }
  });
}

TEST_CASE("Only the clips about to play have nodes on a long track", "[clips][execution][lazy]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    for(int i = 0; i < 40; i++)
      edit.create(t, samples(i * 2 * rate), samples(rate), [&](TrackClip& c) {
        f.addSound(c);
      });
    f.submit<Command::AddClips>(edit);

    score::test::OfflinePlayback p{*f.doc};
    const auto& comp = [&]() -> Track::Component& {
      for(auto& [id, proc] : p.plugin().baseScenario()->baseInterval().processes())
        if(auto c = dynamic_cast<Track::Component*>(proc.get()))
          return *c;
      throw std::runtime_error("no track");
    }();
    const auto first = comp.clipsWithNodes();
    CHECK(first >= 3);
    CHECK(first < 6);
    CHECK(position(p.play(1)[0]) == 0);

    // The nodes follow: a clip which had none plays
    p.enqueue([&itv = p.interval()] {
      itv.transport(ossia::time_value{samples(60 * rate).impl});
    });
    QElapsedTimer waited;
    waited.start();
    float seen = 0.f;
    int64_t date = 60 * rate - p.frames;
    while(seen == 0.f && waited.elapsed() < 5000)
    {
      // Not faster than the nodes can come: the track has an end
      score::test::spin(5);
      seen = p.play(1)[0];
      date += p.frames;
    }
    CHECK(position(seen) == date % (2 * rate));
    CHECK(comp.clipsWithNodes() < 12);

    // Many at once, not about to play: a few in each pass of the event loop
    const auto before = comp.clipsWithNodes();
    EditBuilder more{f.ctx};
    for(int i = 0; i < 40; i++)
      more.create(
          t, samples(date + 3 * rate + i * 100), samples(100),
          [&](TrackClip& clip) { f.addSound(clip); });
    f.submit<Command::AddClips>(more);
    CHECK(comp.clipsWithNodes() <= before + 8);
    waited.restart();
    while(comp.clipsWithNodes() < 40 && waited.elapsed() < 10000)
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(comp.clipsWithNodes() >= 40);
  });
}

TEST_CASE("Far on a long track, a clip is ready when a seek is asked", "[clips][execution][lazy][seek]")
{
  inApp([](Fixture& f) {
    SECTION("it plays from the first sample")
    {
      longTrack(f, f.track());
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      const ossia::time_value to{samples(60 * rate + 100).impl};
      p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
      p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
      p.asAudio([&] { p.tick(); });
      const auto out = p.play(1);
      CHECK(position(out[0]) == 100 + p.frames);
      // It comes back to what it had
      p.play(20);
      CHECK(executionOf(p.plugin()).clipsWithNodes() < 14);
    }
    SECTION("in a track inside of a clip")
    {
      auto& outer = f.track();
      EditBuilder edit{f.ctx};
      const auto id = edit.create(outer, samples(10 * rate), samples(100 * rate));
      f.submit<Command::AddClips>(edit);
      auto& c = outer.clips.at(id);
      auto placed = c.placement();
      placed.settings.contentStart = samples(2 * rate);
      placed.settings.length = samples(98 * rate);
      f.place(c, placed);
      Scenario::Command::AddOnlyProcessToInterval add{
          c.content(), Metadata<ConcreteKey_k, Track::Model>::get(), QString{}, QPointF{}};
      longTrack(f, static_cast<Track::Model&>(add.redo(c.content(), f.ctx)));

      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      // 60 s into the track
      const ossia::time_value to{samples((60 - 2 + 10) * rate + 100).impl};
      p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
      p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
      CHECK(position(p.play(1)[0]) == 100);
    }
    SECTION("the transport and the start of playback ask for it")
    {
      longTrack(f, f.track());
      auto& ctx = score::GUIAppContext();
      auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
      auto& plug = f.ctx.plugin<Execution::DocumentPlugin>();
      const auto ready = [&](int clip) {
        const auto date = plug.context().time(
            samples(clip * 2 * rate + 10));
        return executionOf(plug).hasNodesAt(date);
      };
      exec.request_play_from_here(samples(40 * rate + 100));
      REQUIRE(score::test::spin_until([&] { return plug.isPlaying(); }));
      CHECK(ready(20));
      CHECK(!ready(35));
      exec.request_transport_from_localtree(samples(70 * rate + 100));
      CHECK(ready(35));
      exec.request_stop();
      score::test::spin(100);
    }
  });
}

TEST_CASE("Delay of a clip after a far seek", "[.benchmark][clips][seek]")
{
  inApp([](Fixture& f) {
    longTrack(f, f.track());
    for(const bool asked : {true, false})
    {
      std::vector<double> late;
      for(int run = 0; run < 12; run++)
      {
        score::test::OfflinePlayback p{*f.doc};
        const auto buffer = std::chrono::nanoseconds(int64_t(1e9 * p.frames / p.rate));
        auto next = std::chrono::steady_clock::now();
        const auto paced = [&] {
          next += buffer;
          const auto v = p.play(1)[0];
          while(std::chrono::steady_clock::now() < next)
            QApplication::processEvents(QEventLoop::AllEvents, 1);
          return v;
        };
        // Anywhere in the period of the timer of the GUI
        for(int i = 0; i < 20 + run; i++)
          paced();
        const ossia::time_value to{samples((20 + run) * 2 * rate + 100).impl};
        if(asked)
          p.plugin().baseScenario()->baseInterval().aboutToSeek(to);
        p.enqueue([&itv = p.interval(), to] { itv.transport(to); });
        int buffers = 0;
        while(paced() == 0.f && buffers < 100)
          buffers++;
        late.push_back(1000. * buffers * p.frames / p.rate);
      }
      ossia::sort(late);
      std::printf(
          "BENCH seek asked by %s: the clip is late by median %.1f ms, max %.1f ms\n",
          asked ? "the interface" : "the engine", late[late.size() / 2], late.back());
    }
  });
}

#if defined(OSSIA_ENABLE_RUBBERBAND)
TEST_CASE("Sounds of clips are ready to start again, at any depth", "[clips][execution][restart]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& clip = f.sound(t, 1000, rate);
    auto& direct
        = static_cast<Media::Sound::ProcessModel&>(*score::test::played_by(clip.content()).front());
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto scenar = static_cast<Scenario::ProcessModel*>(m.createProcessInNewSlot(
        clip.content(), Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}));
    REQUIRE(scenar);
    auto& box = m.createIntervalAfter(
        *scenar, scenar->startEvent().states().front(), {samples(rate / 2), 0.2});
    auto nested = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.file));
    REQUIRE(nested);
    auto outside = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        score::test::base_interval(*f.doc),
        Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.file));
    REQUIRE(outside);
    m.commit();
    const auto hq = ossia::audio_stretch_mode::RubberBandStandardHQ;
    for(auto sound : {&direct, nested, outside})
    {
      sound->setNativeTempo(120.);
      sound->setStretchMode(hq);
    }

    score::test::OfflinePlayback p{*f.doc};
    p.play(2);
    const auto spare = [](const Media::Sound::ProcessModel& snd) {
      auto comp = score::findComponent<Execution::ProcessComponent>(snd.components());
      REQUIRE(comp);
      auto node = std::dynamic_pointer_cast<ossia::sound_node>(comp->node);
      REQUIRE(node);
      return node->m_resampler.spare() != nullptr;
    };
    CHECK(spare(direct));
    CHECK(spare(*nested));
    CHECK_FALSE(spare(*outside));

    // One more while it plays
    Scenario::Command::Macro more{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto late = static_cast<Media::Sound::ProcessModel*>(more.createProcessInNewSlot(
        box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.file));
    REQUIRE(late);
    late->setNativeTempo(120.);
    late->setStretchMode(hq);
    more.commit();
    p.play(2);
    CHECK(spare(*late));
  });
}
#endif

TEST_CASE("A document with tracks is closed while it plays", "[clips][execution]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    for(int i = 0; i < 20; i++)
      f.sound(t, i * 3000, 9000);
    auto& ctx = score::GUIAppContext();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    REQUIRE(score::test::spin_until(
        [&] { return f.ctx.plugin<Execution::DocumentPlugin>().isPlaying(); }));
    score::test::spin(200);
    ctx.docManager.forceCloseDocument(ctx, *f.doc);
    score::test::spin(200);
  });
}

TEST_CASE("Bars inside of a clip are those of what it is placed on", "[clips][metrics]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 0, 3 * rate);
    f.place(
        c, {.start = samples(rate),
            .settings = {.contentStart = samples(rate / 2), .length = samples(rate)}});
    auto& root = score::test::base_interval(*f.doc);
    const auto [parent, signature, delta] = Scenario::closestParentWithMusicalMetrics(&c.content());
    CHECK(parent == &root);
    CHECK(delta == samples(rate - rate / 2));
  });
}

TEST_CASE("A clip without processes sends its states", "[clips][execution][state]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    const auto id = edit.create(t, samples(5000), samples(5000));
    f.submit<Command::AddClips>(edit);
    auto& cue = t.clips.at(id).clip();
    const auto set = [&](const Scenario::StateModel& state, float value) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::AddMessagesToState{
              state,
              {State::Message{*State::parseAddressAccessor("audio:/out/main"), value}}});
    };
    set(cue.startState(), 0.25f);
    set(cue.endState(), 0.75f);
    CHECK(cue.isCue());

    score::test::OfflinePlayback p{*f.doc};
    auto& device = p.plugin().audioProto()->get_device();
    auto node = ossia::net::find_node(device.get_root_node(), "/out/main");
    REQUIRE(node);
    const auto value
        = [&] { return ossia::convert<float>(node->get_parameter()->value()); };
    const auto before = value();
    p.play(9);
    CHECK(value() == before);
    p.play(1);
    CHECK(value() == 0.25f);
    p.play(9);
    CHECK(value() == 0.25f);
    p.play(1);
    CHECK(value() == 0.75f);
  });
}

TEST_CASE("Clips are copied with what they hold, cables included", "[clips][copy]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& u = f.track();
    auto& a = f.sound(t, 1000, 5000);
    auto& b = f.sound(t, 9000, 5000);
    f.place(a, {.start = samples(1000), .settings = {.length = samples(4000), .gain = 0.5}});

    JSONReader r;
    copyClips(r, {&a, &b}, samples(1000));
    const auto json = readJson(r.toByteArray());
    REQUIRE(isCopy(json));
    CHECK_FALSE(isCopy(readJson("{\"Clips\": 3}")));
    CHECK_FALSE(isCopy(readJson("[]")));

    const auto before = f.json();
    EditBuilder e{f.ctx};
    const auto ids = loadCopy(e, u, json, samples(2000));
    f.submit<Command::AddClips>(e);
    REQUIRE(ids.size() == 2);
    const auto& pa = u.clips.at(ids[0]);
    CHECK(pa.start() == samples(2000));
    CHECK(pa.clip().settings() == a.clip().settings());
    CHECK(score::test::played_by(pa.content()).size() == 1);
    CHECK(u.clips.at(ids[1]).start() == samples(10000));
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
  });
}

TEST_CASE("Clips cut several times and presets keep the cables", "[clips][copy][preset]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    const auto merger = [&](const Scenario::IntervalModel& itv) -> Process::ProcessModel& {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          itv, Metadata<ConcreteKey_k, Media::Merger::Model>::get(), QString{}, QPointF{}};
      return cmd.redo(const_cast<Scenario::IntervalModel&>(itv), f.ctx);
    };
    auto& outside = *score::test::add_process(
        *f.doc, "fa02fc21-80ab-41e7-a3c9-5d2fa34ecda7", {});
    const auto id = [&] {
      EditBuilder edit{f.ctx};
      const auto id = edit.create(t, samples(0), samples(90000), [&](TrackClip& c) {
        f.addSound(c);
        merger(c.content());
      });
      f.submit<Command::AddClips>(edit);
      return id;
    }();
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
    const auto cable = [&](const Process::Port& from, const Process::Port& to) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
    };
    const auto processes = [](const TrackClip& c) {
      std::pair<Process::ProcessModel*, Process::ProcessModel*> res{};
      for(auto p : score::test::played_by(c.content()))
        (p->inlets().size() == 8 ? res.second : res.first) = p;
      return res;
    };
    auto [sound, effect] = processes(t.clips.at(id));
    cable(*sound->outlets()[0], *effect->inlets()[0]);
    cable(*effect->outlets()[0], *outside.inlets()[0]);

    const auto cabled = [&](const TrackClip& c) {
      auto [snd, fx] = processes(c);
      return snd->outlets()[0]->cables().size() == 1
             && fx->inlets()[0]->cables().size() == 1
             && fx->outlets()[0]->cables().size() == 1;
    };
    const auto json = f.json();

    SECTION("two clips over a long one")
    {
      const bool cue = GENERATE(false, true);
      if(cue)
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Scenario::Command::AddMessagesToState{
                t.clips.at(id).clip().endState(),
                {State::Message{*State::parseAddressAccessor("audio:/out/main"), 0.5f}}});
      const auto before = f.json();
      EditBuilder edit{f.ctx};
      const auto x = edit.create(t, samples(20000), samples(5000));
      const auto y = edit.create(t, samples(60000), samples(5000));
      trimBelow(edit, t, {x, y});
      f.submit<Command::OverwriteClips>(edit);
      CHECK(t.clips.size() == 5);
      CHECK(model.cables.size() == 6);
      CHECK(outside.inlets()[0]->cables().size() == 3);
      for(auto& c : t.clips)
        if(c.id() != x && c.id() != y)
          CHECK(cabled(c));
      f.doc->commandStack().undo();
      CHECK(f.json() == before);
    }
    SECTION("undoing a preset")
    {
      auto& other = f.track();
      f.sound(other, 500, 1000);
      const auto before = f.json();
      REQUIRE(Process::loadPreset(t, static_cast<Process::ProcessModel&>(other).savePreset(), f.ctx));
      CHECK(t.clips.size() == 1);
      CHECK(model.cables.empty());
      f.doc->commandStack().undo();
      CHECK(f.json() == before);
      CHECK(cabled(t.clips.at(id)));
      f.doc->commandStack().redo();
      CHECK(model.cables.empty());
    }
    SECTION("the preset of the track itself")
    {
      REQUIRE(Process::loadPreset(t, static_cast<Process::ProcessModel&>(t).savePreset(), f.ctx));
      CHECK(t.clips.size() == 1);
      auto [snd, fx] = processes(t.clips.at(id));
      CHECK(fx->inlets()[0]->cables().size() == 1);
      f.doc->commandStack().undo();
      CHECK(f.json() == json);
    }
  });
}

TEST_CASE("A clip whose nodes come late sends its states", "[clips][execution][state][lazy]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    EditBuilder edit{f.ctx};
    for(int i = 0; i < 40; i++)
      edit.create(t, samples(i * 2 * rate), samples(rate));
    const auto id = edit.create(t, samples(100 * rate), samples(rate));
    f.submit<Command::AddClips>(edit);
    auto& cue = t.clips.at(id).clip();
    const auto set = [&](const Scenario::StateModel& state, float value) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::AddMessagesToState{
              state,
              {State::Message{*State::parseAddressAccessor("audio:/out/main"), value}}});
    };
    set(cue.startState(), 0.25f);
    set(cue.endState(), 0.75f);

    score::test::OfflinePlayback p{*f.doc};
    auto& device = p.plugin().audioProto()->get_device();
    auto node = ossia::net::find_node(device.get_root_node(), "/out/main");
    REQUIRE(node);
    const auto value
        = [&] { return ossia::convert<float>(node->get_parameter()->value()); };
    p.play(1);
    const auto before = value();
    // The buffer after the seek has the start of the clip
    p.enqueue([&itv = p.interval()] {
      itv.transport(ossia::time_value{samples(100 * rate - 700).impl});
    });
    p.asAudio([&] { p.tick(); });
    CHECK(value() == before);
    p.asAudio([&] { p.tick(); });
    CHECK(value() == 0.25f);
    // Its end, once it has its nodes
    p.play(rate / p.frames + 2);
    CHECK(value() == 0.75f);
  });
}

TEST_CASE("Cost of many clips", "[.benchmark][clips]")
{
  const auto [trackCount, clipCount] = GENERATE(
      std::pair{0, 0}, std::pair{1, 1000}, std::pair{50, 20}, std::pair{50, 100});
  inApp([=](Fixture& f) {
    using clock = std::chrono::steady_clock;
    const auto msSince = [](clock::time_point t) {
      return std::chrono::duration<double, std::milli>(clock::now() - t).count();
    };
    for(int i = 0; i < trackCount; i++)
    {
      auto& t = f.track();
      EditBuilder edit{f.ctx};
      // A clip every half second, two at a time
      for(int c = 0; c < clipCount; c++)
        edit.create(
            t, samples(int64_t(c) * rate / 2 + i * 37), samples(rate),
            [&](TrackClip& clip) { f.addSound(clip); });
      f.submit<Command::AddClips>(edit);
    }

    const auto json = f.json();
    auto t0 = clock::now();
    auto other = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
    REQUIRE(other);
    const double load = msSince(t0);

    t0 = clock::now();
    // The one shown, which has the audio device
    score::test::OfflinePlayback p{*other};
    p.play(1);
    const double start = msSince(t0);
    p.play(100);

    // While clips play, with the GUI running in between as it does
    const int seconds = clipCount ? std::min(20, clipCount / 2) : 20;
    const int ticks = (seconds - 1) * rate / p.frames - 100;
    std::vector<double> us;
    us.reserve(ticks);
    const auto began = clock::now();
    const std::chrono::duration<double> period{p.frames / double(rate)};
    for(int i = 0; i < ticks; i++)
    {
      // At the pace of a sound card: the timers of the GUI follow the clock
      while(clock::now() - began < i * period)
        QApplication::processEvents(QEventLoop::AllEvents, 1);
      p.asAudio([&] {
        const auto t = clock::now();
        p.tick();
        us.push_back(
            std::chrono::duration<double, std::micro>(clock::now() - t).count());
      });
    }
    ossia::sort(us);
    std::size_t nodes = p.plugin().contextData()->execGraph
                            ? p.plugin().contextData()->execGraph->get_nodes().size()
                            : 0;
    std::printf(
        "BENCH %d x %d: load %.0f ms, start %.0f ms, %zu nodes, tick of %d frames: "
        "median %.1f us, p99 %.1f us, max %.1f us\n",
        trackCount, clipCount, load, start, nodes, p.frames, us[us.size() / 2],
        us[us.size() * 99 / 100], us.back());
  });
}

TEST_CASE("Cost of a row of clips which start at once", "[.benchmark][clips][row]")
{
  const auto offset = GENERATE(0, 5000);
  const auto [name, mode] = GENERATE(
      std::pair{"none", ossia::audio_stretch_mode::None},
      std::pair{"standard", ossia::audio_stretch_mode::RubberBandStandard},
      std::pair{"HQ", ossia::audio_stretch_mode::RubberBandStandardHQ});
  inApp([=](Fixture& f) {
    using clock = std::chrono::steady_clock;
    constexpr int row = 32;
    for(int i = 0; i < row; i++)
    {
      auto& c = f.sound(f.track(), rate, rate);
      auto& snd
          = static_cast<Media::Sound::ProcessModel&>(*score::test::played_by(c.content()).front());
      snd.setNativeTempo(110.);
      snd.setStretchMode(mode);
      f.place(
          c, {.start = samples(rate),
              .settings
              = {.contentStart = samples(offset),
                 .length = samples(60 * rate),
                 .end = EndMode::Loop}});
    }
    score::test::OfflinePlayback p{*f.doc};
    p.play(1);
    // Until everything is prepared
    for(const auto t = clock::now(); clock::now() - t < std::chrono::seconds(3);)
      QApplication::processEvents(QEventLoop::AllEvents, 5);

    const int ticks = 8 * rate / p.frames;
    std::vector<double> us(ticks);
    const auto began = clock::now();
    const std::chrono::duration<double> period{p.frames / double(rate)};
    for(int i = 0; i < ticks; i++)
    {
      while(clock::now() - began < i * period)
        QApplication::processEvents(QEventLoop::AllEvents, 1);
      p.asAudio([&] {
        const auto t = clock::now();
        p.tick();
        us[i] = std::chrono::duration<double, std::micro>(clock::now() - t).count();
      });
    }
    // The first start, then each pass
    const auto worst = [&](double from, double to) {
      return *std::max_element(
          us.begin() + int(from * rate / p.frames), us.begin() + int(to * rate / p.frames));
    };
    const double first = worst(0.9, 1.1);
    const double later = worst(1.5, 7.9);
    ossia::sort(us);
    std::printf(
        "BENCH row of %d, %s, from sample %d: first start %.0f us, later max %.0f us, "
        "median %.0f us, buffer %.0f us\n",
        row, name, offset, first, later, us[us.size() / 2],
        1e6 * p.frames / double(rate));
  });
}

namespace
{
Track::RowItem row(int id, double start, double end, int layer = 0)
{
  return {.start = TimeVal::fromMsecs(start), .end = TimeVal::fromMsecs(end),
          .id = id, .layer = layer};
}
void crossed(Track::RowItem& a, Track::RowItem& b)
{
  a.fadeOut = b.fadeIn = a.end - b.start;
}
//! row / rows of each, by identifier
std::vector<std::pair<int, int>> rowsOf(std::vector<Track::RowItem> items)
{
  Track::RowLayout{}(items);
  std::ranges::sort(items, {}, &Track::RowItem::id);
  std::vector<std::pair<int, int>> res;
  for(const auto& i : items)
    res.emplace_back(i.row, i.rows);
  return res;
}
using RowPairs = std::vector<std::pair<int, int>>;
}

TEST_CASE("Clips which overlap have a row each", "[clips][rows]")
{
  // Alone, or end to end: the whole height
  CHECK(rowsOf({row(1, 0, 10), row(2, 10, 20), row(3, 30, 40)})
        == RowPairs{{0, 1}, {0, 1}, {0, 1}});
  // The most recent above, unless their layers say otherwise
  CHECK(rowsOf({row(1, 0, 10), row(2, 5, 15)}) == RowPairs{{1, 2}, {0, 2}});
  CHECK(rowsOf({row(1, 0, 10, 1), row(2, 5, 15)}) == RowPairs{{0, 2}, {1, 2}});
  // The first and the last do not overlap: they share a row
  CHECK(rowsOf({row(1, 0, 10), row(2, 5, 25, 1), row(3, 20, 30), row(4, 40, 50)})
        == RowPairs{{1, 2}, {0, 2}, {1, 2}, {0, 1}});
  // A cue at the start of a clip, and one after another
  CHECK(rowsOf({row(1, 0, 10),
                Track::rowItem({.start = TimeVal::fromMsecs(0)}, 2)})
        == RowPairs{{1, 2}, {0, 2}});
  CHECK(rowsOf({}).empty());
}

TEST_CASE("Clips which crossfade stay in their row", "[clips][rows]")
{
  auto a = row(1, 0, 10), b = row(2, 8, 20), c = row(3, 18, 30);
  crossed(a, b);
  crossed(b, c);
  CHECK(rowsOf({a, b, c}) == RowPairs{{0, 1}, {0, 1}, {0, 1}});
  a.layer = 7;
  CHECK(rowsOf({a, b, c}) == RowPairs{{0, 1}, {0, 1}, {0, 1}});
  a.layer = 0;

  // Only one fades
  auto half = a;
  half.fadeOut = TimeVal::zero();
  CHECK(rowsOf({half, b}) == RowPairs{{1, 2}, {0, 2}});
  // What is above or below of one of them moves all of them
  CHECK(rowsOf({a, b, c, row(4, 25, 28, 1)})
        == RowPairs{{1, 2}, {1, 2}, {1, 2}, {0, 2}});
  CHECK(rowsOf({a, b, c, row(4, 25, 28, -1)})
        == RowPairs{{0, 2}, {0, 2}, {0, 2}, {1, 2}});
  // Where they cross
  CHECK(rowsOf({a, b, c, row(4, 8, 9, 1)})
        == RowPairs{{1, 2}, {1, 2}, {1, 2}, {0, 2}});
  // Something is between them
  auto up = b;
  up.layer = 2;
  CHECK(rowsOf({a, up, row(4, 7, 9, 1)}) == RowPairs{{2, 3}, {0, 3}, {1, 3}});
}

TEST_CASE("The pieces of a crossfade stay in its row", "[clips][rows]")
{
  const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
  auto a = row(1, 0, 10), b = row(2, 6, 20);
  crossed(a, b);
  const auto cut = [&](Track::RowItem& i, int id, double at) {
    auto rest = i;
    const auto t = ms(at);
    i.end = rest.start = t;
    rest.id = id;
    if(i.fadeIn > TimeVal::zero())
    {
      const auto done = t - i.start;
      rest.fadeInBefore = done;
      rest.fadeIn = i.fadeInAfter = i.fadeIn - done;
      i.fadeIn = done;
    }
    if(i.fadeOut > TimeVal::zero())
    {
      const auto left = rest.end - t;
      i.fadeOut = i.fadeOut - left;
      rest.fadeOutBefore = i.fadeOutBefore + i.fadeOut;
      i.fadeOutAfter = rest.fadeOut = left;
    }
    return rest;
  };
  const RowPairs one3(3, {0, 1}), one4(4, {0, 1});
  auto a1 = a, b1 = b;
  const auto a2 = cut(a1, 3, 8);
  CHECK(rowsOf({a1, b, a2}) == one3);
  const auto b2 = cut(b1, 4, 8);
  CHECK(rowsOf({a, b1, b2}) == one3);
  CHECK(rowsOf({a1, b1, a2, b2}) == one4);
  auto early = b;
  const auto late = cut(early, 4, 7);
  CHECK(rowsOf({a1, early, a2, late}) == one4);
  // Twice
  auto a3 = a2;
  const auto a4 = cut(a3, 5, 9);
  CHECK(rowsOf({a1, b1, a3, b2, a4}) == RowPairs(5, {0, 1}));

  // What piles up still has its row
  CHECK(rowsOf({a1, b1, a2, b2, row(5, 7, 9, 1)})
        == RowPairs{{1, 2}, {1, 2}, {1, 2}, {1, 2}, {0, 2}});
  CHECK(rowsOf({a1, b1, a2, b2, row(5, 7, 9, -1)})
        == RowPairs{{0, 2}, {0, 2}, {0, 2}, {0, 2}, {1, 2}});
  // A piece moved, or put above, is another clip
  auto moved = b2;
  moved.start = moved.start + ms(1);
  moved.end = moved.end + ms(1);
  CHECK(rowsOf({a, b1, moved})[1] != rowsOf({a, b1, moved})[0]);
  auto above = b1;
  above.layer = 1;
  CHECK(rowsOf({a, above, b2})[1] != rowsOf({a, above, b2})[0]);
  // Something is between the pieces
  auto low = row(1, 0, 10);
  low.fadeOut = ms(4);
  const auto high = cut(low, 3, 8);
  CHECK(rowsOf({low, row(2, 5, 9), high})[0] != rowsOf({low, row(2, 5, 9), high})[2]);
}

TEST_CASE("The rows of any clips follow their layers", "[clips][rows]")
{
  std::mt19937 rnd{42};
  Track::RowLayout layout;
  for(int run = 0; run < 400; run++)
  {
    const bool fades = run % 2;
    const int n = 1 + rnd() % 40;
    std::vector<Track::RowItem> items;
    for(int i = 0; i < n; i++)
    {
      const int start = rnd() % 200, length = 1 + rnd() % 60;
      auto item = row(i, start, start + length, int(rnd() % 5) - 2);
      if(fades)
      {
        const int in = rnd() % (length + 1);
        item.fadeIn = TimeVal::fromMsecs(in);
        item.fadeOut = TimeVal::fromMsecs(rnd() % (length - in + 1));
      }
      items.push_back(item);
    }
    layout(items);
    INFO(run);
    REQUIRE(std::ranges::is_sorted(items, Track::isBelow));

    std::vector<int> longest(n, 1);
    bool good = true;
    for(int i = 0; i < n; i++)
    {
      good &= items[i].row >= 0 && items[i].row < items[i].rows;
      for(int j = 0; j < i; j++)
      {
        if(!Track::overlap(items[i], items[j]))
          continue;
        longest[i] = std::max(longest[i], longest[j] + 1);
        good &= items[i].cluster == items[j].cluster && items[i].rows == items[j].rows;
        if(items[i].next == j || items[i].previous == j)
          good &= items[i].row == items[j].row;
        else
          good &= items[i].row < items[j].row;
      }
    }
    CHECK(good);
    if(!fades)
      for(const auto& item : items)
      {
        int most = 0;
        for(int i = 0; i < n; i++)
          if(items[i].cluster == item.cluster)
            most = std::max(most, longest[i]);
        if(most != item.rows)
          FAIL("more rows than needed");
      }
  }
}

TEST_CASE("Clips pass above and below each other", "[clips][rows]")
{
  using Track::Restacked;
  const auto layers = [](std::vector<Track::RowItem> items) {
    std::ranges::sort(items, {}, &Track::RowItem::id);
    std::vector<int> res;
    for(const auto& i : items)
      res.push_back(i.layer);
    return res;
  };
  const auto at = [](const Track::RowItem& i) {
    return Restacked{i.id, i.start, i.end};
  };
  const auto order = [](std::vector<Track::RowItem> items) {
    std::ranges::sort(items, Track::isBelow);
    std::vector<int> res;
    for(const auto& i : items)
      res.push_back(i.id);
    return res;
  };
  using Ints = std::vector<int>;

  std::vector stack{row(1, 0, 10), row(2, 0, 10), row(3, 0, 10), row(4, 50, 60)};
  SECTION("one row at a time, there and back")
  {
    const std::vector moved{at(stack[0])};
    CHECK(restack(stack, moved, 1));
    CHECK(order(stack) == Ints{2, 4, 1, 3});
    CHECK(restack(stack, moved, 1));
    CHECK(order(stack) == Ints{2, 4, 3, 1});
    CHECK(!restack(stack, moved, 1));
    CHECK(restack(stack, moved, -1));
    CHECK(restack(stack, moved, -1));
    CHECK(rowsOf(stack) == RowPairs{{2, 3}, {1, 3}, {0, 3}, {0, 1}});
    CHECK(!restack(stack, moved, -1));
    // What is elsewhere keeps its layer
    CHECK(layers(stack)[3] == 0);
  }
  SECTION("all the way")
  {
    const std::vector moved{at(stack[2])};
    CHECK(restack(stack, moved, -7));
    CHECK(layers(stack) == Ints{0, 0, -1, 0});
  }
  SECTION("several keep their order")
  {
    const std::vector moved{at(stack[0]), at(stack[1])};
    CHECK(restack(stack, moved, 1));
    CHECK(rowsOf(stack) == RowPairs{{1, 3}, {0, 3}, {2, 3}, {0, 1}});
    CHECK(restack(stack, moved, -1));
    CHECK(rowsOf(stack) == RowPairs{{2, 3}, {1, 3}, {0, 3}, {0, 1}});
  }
  SECTION("over something else: above it, still below what it was below of")
  {
    // 1 is below 2; 4 is more recent
    std::vector items{row(1, 0, 10), row(2, 5, 40), row(4, 20, 30)};
    const std::vector moved{at(items[0])};
    items[0].start = TimeVal::fromMsecs(15);
    items[0].end = TimeVal::fromMsecs(25);
    restack(items, moved, 0);
    CHECK(rowsOf(items) == RowPairs{{2, 3}, {1, 3}, {0, 3}});

    std::vector alone{row(1, 0, 10), row(2, 20, 40)};
    alone[0].end = TimeVal::fromMsecs(25);
    const std::vector from{Restacked{1, TimeVal::zero(), TimeVal::fromMsecs(10)}};
    CHECK(!restack(alone, from, 0));
    CHECK(rowsOf(alone) == RowPairs{{0, 2}, {1, 2}});
    CHECK(layers(alone) == Ints{1, 0});
  }
  SECTION("nothing there")
  {
    const std::vector moved{at(stack[3])};
    CHECK(!restack(stack, moved, 3));
    CHECK(layers(stack) == Ints{0, 0, 0, 0});
  }
}

TEST_CASE("Cost of the rows of many clips", "[.benchmark][clips][rows]")
{
  Track::RowLayout layout;
  for(const int n : {100, 1000, 10000})
    for(const int length : {15, 100000000})
    {
      std::vector<Track::RowItem> items;
      for(int i = 0; i < n; i++)
        items.push_back(row(i, i * 10, i * 10 + length));
      const auto t = std::chrono::steady_clock::now();
      for(int i = 0; i < 10; i++)
        layout(items);
      std::printf(
          "BENCH rows of %d clips, %s: %.3f ms\n", n,
          length < 100 ? "two by two" : "all stacked",
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - t)
                  .count()
              / 10.);
    }
}

TEST_CASE("What is put on a track lands above", "[clips][rows]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto& ctx = doc->context();
    auto& t = *static_cast<Track::Model*>(score::test::add_process(
        *doc, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", {}));
    const auto ms = [](double v) { return TimeVal::fromMsecs(v); };
    const auto submit = [&](EditBuilder& e) {
      CommandDispatcher<>{ctx.commandStack}.submit(new Command::AddClips{e.finish()});
    };
    EditBuilder first{ctx};
    const auto low = first.create(t, ms(0), ms(100));
    const auto high = first.create(t, ms(50), ms(100));
    auto p = first.placementOf(t, high);
    p.layer = 4;
    first.place(t, high, p);
    submit(first);

    EditBuilder e{ctx};
    const auto a = e.create(t, ms(90), ms(100));
    const auto b = e.create(t, ms(120), ms(100));
    const auto apart = e.create(t, ms(500), ms(100));
    placeAbove(e, t, ClipIds{a, b});
    placeAbove(e, t, ClipIds{apart});
    CHECK(e.placementOf(t, a).layer == 5);
    CHECK(e.placementOf(t, b).layer == 5);
    CHECK(e.placementOf(t, apart).layer == 0);
    submit(e);

    // Only what is under is trimmed
    EditBuilder trim{ctx};
    trimBelow(trim, t, ClipIds{high});
    CHECK(trim.placementOf(t, low).end() == ms(50));
    CHECK(trim.placementOf(t, a) == t.clips.at(a).placement());
    CHECK(trim.clips(t).size() == 5);
  });
}

TEST_CASE("A clip whose condition is false is skipped", "[clips][execution][condition]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 1000, 3000);
    const auto condition = [&](State::Expression e) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::SetCondition{c.clip().startEvent(), std::move(e)});
    };
    const auto sounds = [](const std::vector<float>& v) {
      return ossia::any_of(v, [](float s) { return s != 0.f; });
    };
    const auto heard = [&] {
      score::test::OfflinePlayback p{*f.doc};
      return sounds(p.play(10));
    };
    CHECK(heard());
    condition(State::defaultFalseExpression());
    CHECK(!heard());

    condition(State::defaultTrueExpression());
    CHECK(heard());
    f.doc->commandStack().undo();
    CHECK(!heard());

    // Changed while the score plays
    f.doc->commandStack().undo();
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      condition(State::defaultFalseExpression());
      CHECK(!sounds(p.play(9)));
    }
    f.doc->commandStack().undo();
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      condition(State::defaultFalseExpression());
      f.doc->commandStack().undo();
      CHECK(sounds(p.play(8)));
    }
    {
      score::test::OfflinePlayback p{*f.doc};
      condition(State::defaultFalseExpression());
      p.play(3);
      f.doc->commandStack().undo();
      CHECK(!sounds(p.play(4)));
    }
    {
      score::test::OfflinePlayback p{*f.doc};
      CHECK(sounds(p.play(3)));
      condition(State::defaultFalseExpression());
      p.play(1);
      CHECK(sounds(p.play(1)));
    }

    const auto id = c.id();
    auto copy = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
    REQUIRE(copy);
    for(auto& p : score::test::base_interval(*copy).processes)
      if(auto track = qobject_cast<Track::Model*>(&p))
        CHECK(
            track->clips.at(id).clip().startEvent().condition()
            == State::defaultFalseExpression());
  });
}

TEST_CASE("The ends of a clip have the conditions of a box", "[clips][condition]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& clip = f.sound(t, 1300, 5000).clip();
    auto& root = score::test::base_interval(*f.doc);
    auto& scenario = *qobject_cast<Scenario::ProcessModel*>(score::test::add_process(
        *f.doc, "de035912-5b03-49a8-bc4d-b2cba68e21d9", {}));
    const auto submit = [&](auto* cmd) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    };
    const auto after = [&](const Scenario::StateModel& from, int64_t end) -> auto& {
      auto cmd = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          scenario, from.id(), samples(end), 0.3, false};
      const auto id = cmd->createdState();
      submit(cmd);
      return scenario.state(id);
    };
    auto& boxStart = after(
        scenario.state(scenario.startEvent().states().front()), 1300);
    auto& boxEnd = after(boxStart, 6300);
    CHECK(Scenario::parentEvent(boxStart, scenario).date() == samples(1300));

    const auto level = *State::parseAddressAccessor("audio:/out/main");
    using plan = std::function<void(score::test::OfflinePlayback&, std::vector<float>&)>;
    // What the ends send, buffer by buffer
    const auto trace = [&](bool box, std::optional<bool> start, std::optional<bool> end,
                           Scenario::OffsetBehavior offset, const plan& play) {
      auto& first = box ? boxStart : clip.startState();
      auto& last = box ? boxEnd : clip.endState();
      auto& container = box ? static_cast<const Scenario::ScenarioInterface&>(scenario)
                            : static_cast<const Scenario::ScenarioInterface&>(clip);
      const auto before = f.doc->commandStack().currentIndex();
      const auto set = [&](Scenario::StateModel& state, float value, std::optional<bool> c) {
        submit(new Scenario::Command::AddMessagesToState{
            state, {State::Message{level, value}}});
        auto& event = Scenario::parentEvent(state, container);
        if(c)
          submit(new Scenario::Command::SetCondition{
              event,
              *c ? State::defaultTrueExpression() : State::defaultFalseExpression()});
        submit(new Scenario::Command::SetOffsetBehavior{event, offset});
      };
      set(first, 0.25f, start);
      set(last, 0.75f, end);
      std::vector<float> res;
      {
        score::test::OfflinePlayback p{*f.doc};
        auto node = ossia::net::find_node(
            p.plugin().audioProto()->get_device().get_root_node(), "/out/main");
        REQUIRE(node);
        node->get_parameter()->push_value(1.f);
        play(p, res);
      }
      while(f.doc->commandStack().currentIndex() > before)
        f.doc->commandStack().undo();
      return res;
    };
    const auto run = [](score::test::OfflinePlayback& p, std::vector<float>& res, int n) {
      auto node = ossia::net::find_node(
          p.plugin().audioProto()->get_device().get_root_node(), "/out/main");
      for(int i = 0; i < n; i++)
      {
        p.play(1);
        res.push_back(ossia::convert<float>(node->get_parameter()->value()));
      }
    };
    const auto offset = [&](int64_t to) -> plan {
      return [=](auto& p, auto& res) {
        run(p, res, 1);
        p.enqueue([&itv = p.interval(), to] {
          itv.offset(ossia::time_value{samples(to).impl});
        });
        run(p, res, 16);
      };
    };
    const std::pair<const char*, plan> plans[]{
        {"through", [&](auto& p, auto& res) { run(p, res, 20); }},
        {"into", offset(3000)},
        {"after", offset(8000)},
        {"loop", [&](auto& p, auto& res) {
      for(Process::ProcessModel* proc :
          {static_cast<Process::ProcessModel*>(&t),
           static_cast<Process::ProcessModel*>(&scenario)})
      {
        proc->setLoopDuration(samples(8192));
        proc->setLoops(true);
      }
      run(p, res, 40);
      t.setLoops(false);
      scenario.setLoops(false);
    }}};

    using enum Scenario::OffsetBehavior;
    const std::optional<bool> values[]{std::nullopt, true, false};
    for(const auto& [name, play] : plans)
      for(const auto behavior : {True, False, Expression})
        for(const auto start : values)
          for(const auto end : values)
          {
            CAPTURE(name, int(behavior), start.value_or(true), end.value_or(true));
            const auto expected = trace(true, start, end, behavior, play);
            CHECK(trace(false, start, end, behavior, play) == expected);
            if(name == std::string_view{"through"})
            {
              CHECK(ossia::contains(expected, 0.25f) == start.value_or(true));
              CHECK(
                  ossia::contains(expected, 0.75f)
                  == (start.value_or(true) && end.value_or(true)));
            }
          }
  });
}

TEST_CASE("The ends of a clip have the triggers of a box", "[clips][trigger]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& clip = f.sound(t, 1300, 5000).clip();
    auto& scenario = *qobject_cast<Scenario::ProcessModel*>(score::test::add_process(
        *f.doc, "de035912-5b03-49a8-bc4d-b2cba68e21d9", {}));
    const auto submit = [&](auto* cmd) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    };
    const auto after = [&](const Scenario::StateModel& from, int64_t end) -> auto& {
      auto cmd = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          scenario, from.id(), samples(end), 0.3, false};
      const auto id = cmd->createdState();
      submit(cmd);
      return scenario.state(id);
    };
    auto& boxStart = after(
        scenario.state(scenario.startEvent().states().front()), 1300);
    auto& boxEnd = after(boxStart, 6300);
    auto& content = scenario.interval(*boxEnd.previousInterval());
    auto& lead = scenario.interval(*boxStart.previousInterval()).duration;

    const auto level = *State::parseAddressAccessor("audio:/out/main");
    const auto& triggers
        = f.ctx.app.interfaces<Scenario::Command::TriggerCommandFactoryList>();
    const auto addTrigger = [&](const Scenario::TimeSyncModel& s) {
      using fac = Scenario::Command::TriggerCommandFactory;
      submit(triggers.make(&fac::make_addTriggerCommand, s));
    };
    struct Press
    {
      int buffer{};
      bool end{};
    };
    struct Case
    {
      bool start{}, end{};
      int64_t max{};
      std::vector<Press> presses;
      //! Undone in this buffer
      int undo{-1};
      std::size_t sent{};
    };
    // Between two buffers, not on the bars
    for(auto sync :
        {&clip.startTimeSync(), &clip.endTimeSync(),
         const_cast<Scenario::TimeSyncModel*>(&Scenario::parentTimeSync(boxStart, scenario)),
         const_cast<Scenario::TimeSyncModel*>(&Scenario::parentTimeSync(boxEnd, scenario))})
      sync->setMusicalSync(0.);
    const auto trace = [&](bool box, const Case& c) {
      auto& first = box ? boxStart : clip.startState();
      auto& last = box ? boxEnd : clip.endState();
      auto& container = box ? static_cast<const Scenario::ScenarioInterface&>(scenario)
                            : static_cast<const Scenario::ScenarioInterface&>(clip);
      auto& duration = (box ? content : clip.content()).duration;
      const auto before = f.doc->commandStack().currentIndex();
      submit(new Scenario::Command::AddMessagesToState{
          first, {State::Message{level, 0.25f}}});
      submit(new Scenario::Command::AddMessagesToState{
          last, {State::Message{level, 0.75f}}});
      auto& start = Scenario::parentTimeSync(first, container);
      auto& end = Scenario::parentTimeSync(last, container);
      if(c.start)
      {
        addTrigger(start);
        if(box)
        {
          // A clip has nothing before it, where the trigger could come sooner
          lead.setMinNull(false);
          lead.setMinDuration(samples(1300));
        }
      }
      if(c.end)
      {
        addTrigger(end);
        CHECK(!duration.isRigid());
        CHECK(duration.isMinNull());
        CHECK(duration.isMaxInfinite());
        if(c.max > 0)
        {
          duration.setMaxInfinite(false);
          duration.setMaxDuration(samples(c.max));
        }
      }
      std::vector<float> res;
      {
        score::test::OfflinePlayback p{*f.doc};
        auto node = ossia::net::find_node(
            p.plugin().audioProto()->get_device().get_root_node(), "/out/main");
        REQUIRE(node);
        node->get_parameter()->push_value(1.f);
        for(int i = 0; i < 24; i++)
        {
          for(const auto& press : c.presses)
            if(press.buffer == i)
              (press.end ? end : start).triggeredByGui();
          if(c.undo == i)
            f.doc->commandStack().undo();
          p.play(1);
          res.push_back(ossia::convert<float>(node->get_parameter()->value()));
        }
      }
      while(f.doc->commandStack().currentIndex() > before)
        f.doc->commandStack().undo();
      CHECK(duration.isRigid());
      return res;
    };

    const Case cases[]{
        {.start = true},
        {.start = true, .presses = {{1, false}}},
        {.start = true, .presses = {{6, false}}, .sent = 2},
        {.end = true, .sent = 1},
        {.end = true, .max = 7000, .sent = 2},
        {.end = true, .presses = {{5, true}}, .sent = 2},
        {.end = true, .presses = {{15, true}}, .sent = 2},
        {.end = true, .max = 7000, .presses = {{15, true}}, .sent = 2},
        {.start = true, .end = true, .presses = {{4, false}, {9, true}}, .sent = 2}};
    for(const auto& c : cases)
    {
      CAPTURE(&c - cases);
      const auto expected = trace(true, c);
      CHECK(trace(false, c) == expected);
      CHECK(ossia::contains(expected, 0.25f) == (c.sent > 0));
      CHECK(ossia::contains(expected, 0.75f) == (c.sent > 1));
    }

    // Taken back while the score plays: the clip ends, or starts, there
    for(const auto& c : {Case{.start = true, .undo = 8}, Case{.end = true, .undo = 5}})
    {
      const auto got = trace(false, c);
      CHECK(ossia::contains(got, 0.25f));
      CHECK(ossia::contains(got, 0.75f));
    }
  });
}

TEST_CASE("A clip which goes on makes way for the next one", "[clips][execution][trigger]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 512, 2048);
    f.sound(t, 6000, 2048);
    f.place(c, {.start = samples(512),
                .settings = {.length = samples(1024), .end = EndMode::Loop}});
    using fac = Scenario::Command::TriggerCommandFactory;
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        f.ctx.app.interfaces<Scenario::Command::TriggerCommandFactoryList>().make(
            &fac::make_addTriggerCommand, c.clip().endTimeSync()));
    const auto silent = [](const std::vector<float>& v, int from, int to) {
      return std::all_of(
          v.begin() + from, v.begin() + to, [](float s) { return s == 0.f; });
    };
    const auto played = [&] {
      score::test::OfflinePlayback p{*f.doc};
      return p.play(20);
    };
    const auto res = played();
    REQUIRE(res.size() >= 10000);
    CHECK(silent(res, 0, 512));
    CHECK(!silent(res, 5900, 6000));
    CHECK(!silent(res, 6000, 6100));
    CHECK(silent(res, 8100, 10000));
    f.doc->commandStack().undo();
    CHECK(silent(played(), 1600, 6000));
  });
}

TEST_CASE("The triggers of a clip are saved, and cut with it", "[clips][trigger]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 1000, 4000);
    const auto id = c.id();
    using fac = Scenario::Command::TriggerCommandFactory;
    const auto& triggers
        = f.ctx.app.interfaces<Scenario::Command::TriggerCommandFactoryList>();
    const auto rigid = f.json();
    for(auto sync : {&c.clip().startTimeSync(), &c.clip().endTimeSync()})
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          triggers.make(&fac::make_addTriggerCommand, *sync));
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        triggers.make(&fac::make_removeTriggerCommand, c.clip().endTimeSync()));
    CHECK(c.content().duration.isRigid());
    f.doc->commandStack().undo();
    CHECK(c.clip().endTimeSync().active());
    CHECK(c.content().duration.isMinNull());
    CHECK(c.content().duration.isMaxInfinite());
    const auto before = f.json();

    EditBuilder edit{f.ctx};
    const auto rest = split(edit, t, id, samples(3000));
    REQUIRE(rest);
    f.submit<Command::SplitClips>(edit);
    auto& left = t.clips.at(id).clip();
    auto& right = t.clips.at(*rest).clip();
    CHECK(left.startTimeSync().active());
    CHECK(!left.endTimeSync().active());
    CHECK(left.content().duration.isRigid());
    CHECK(!right.startTimeSync().active());
    CHECK(right.endTimeSync().active());
    CHECK(!right.content().duration.isRigid());
    f.doc->commandStack().undo();
    CHECK(f.json() == before);

    auto copy = score::test::reload_via_json(score::GUIAppContext(), *f.doc);
    REQUIRE(copy);
    for(auto& p : score::test::base_interval(*copy).processes)
      if(auto track = qobject_cast<Track::Model*>(&p))
      {
        auto& saved = track->clips.at(id).clip();
        CHECK(saved.startTimeSync().active());
        CHECK(saved.endTimeSync().active());
        CHECK(saved.content().duration.isMaxInfinite());
      }
    f.doc->commandStack().undo();
    f.doc->commandStack().undo();
    CHECK(f.json() == rigid);
  });
}

TEST_CASE("The trigger of a clip has an address", "[clips][execution][trigger]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& sync = f.sound(t, 1000, 3000).clip().startTimeSync();
    using fac = Scenario::Command::TriggerCommandFactory;
    CommandDispatcher<> disp{f.ctx.commandStack};
    disp.submit(f.ctx.app.interfaces<Scenario::Command::TriggerCommandFactoryList>().make(
        &fac::make_addTriggerCommand, sync));
    disp.submit<Scenario::Command::SetTimeSyncScriptable>(sync, true);
    sync.setMusicalSync(0.);
    auto node = ossia::net::find_node(
        f.ctx.plugin<LocalTree::DocumentPlugin>().device().get_root_node(),
        "/triggers/" + sync.metadata().getName().toStdString());
    REQUIRE(node);
    score::test::OfflinePlayback p{*f.doc};
    const auto sounds = [](const std::vector<float>& v) {
      return ossia::any_of(v, [](float s) { return s != 0.f; });
    };
    CHECK(!sounds(p.play(12)));
    node->get_parameter()->push_value(ossia::impulse{});
    CHECK(sounds(p.play(4)));
  });
}

TEST_CASE("The condition of a clip has an address", "[clips][execution][condition]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 1000, 3000);
    auto& event = c.clip().startEvent();
    CommandDispatcher<> disp{f.ctx.commandStack};
    const auto name = event.metadata().getName();
    const auto node = [&] {
      auto& device = f.ctx.plugin<LocalTree::DocumentPlugin>().device();
      return ossia::net::find_node(
          device.get_root_node(), "/conditions/" + name.toStdString());
    };
    CHECK(!node());
    disp.submit<Scenario::Command::SetEventScriptable>(event, true);
    REQUIRE(node());

    const auto expression = State::parseExpression(
        QStringLiteral("{ %%1% == true }")
            .arg(LocalTree::scriptableAddress(event).toString()));
    REQUIRE(expression);
    disp.submit<Scenario::Command::SetCondition>(event, State::Expression{*expression});
    const auto heard = [&](bool go) {
      score::test::OfflinePlayback p{*f.doc};
      node()->get_parameter()->push_value(go);
      return ossia::any_of(p.play(10), [](float s) { return s != 0.f; });
    };
    CHECK(!heard(false));
    CHECK(heard(true));

    f.doc->commandStack().undo();
    f.doc->commandStack().undo();
    CHECK(!node());
  });
}

TEST_CASE("A clip that is cut keeps its conditions", "[clips][condition]")
{
  inApp([](Fixture& f) {
    auto& t = f.track();
    auto& c = f.sound(t, 1000, 4000);
    const auto id = c.id();
    const auto condition = State::defaultFalseExpression();
    for(auto event : {&c.clip().startEvent(), &c.clip().endEvent()})
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::SetCondition{*event, State::Expression{condition}});
    const auto before = f.json();
    EditBuilder edit{f.ctx};
    const auto rest = split(edit, t, id, samples(3000));
    REQUIRE(rest);
    f.submit<Command::SplitClips>(edit);
    auto& left = t.clips.at(id).clip();
    auto& right = t.clips.at(*rest).clip();
    CHECK(left.startEvent().active());
    CHECK(!left.endEvent().active());
    CHECK(right.startEvent().active());
    CHECK(right.endEvent().active());
    f.doc->commandStack().undo();
    CHECK(f.json() == before);
  });
}

TEST_CASE("Undoing the resize of a content gives back its cables and bounds", "[unit][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    Fixture f{app};
    auto& clip = f.sound(f.track(), 0, 4 * rate);
    auto& content = clip.content();
    auto& stack = f.doc->commandStack();
    const auto submit = [&](score::Command* cmd) {
      REQUIRE(cmd);
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    };
    submit(makeSetFadePort(clip.clip(), true));
    submit(new Scenario::Command::SetRigidity{content, false});
    submit(new Scenario::Command::SetMinDuration{content, samples(rate), false});
    submit(new Scenario::Command::SetMaxDuration{content, samples(5 * rate), false});
    const auto fade = fadePort(clip.clip());
    REQUIRE(fade);
    const auto sound = ossia::find_if(content.processes, [](const auto& p) {
      return qobject_cast<const Media::Sound::ProcessModel*>(&p);
    });
    REQUIRE(sound != content.processes.end());
    const auto outlet = qobject_cast<Process::AudioOutlet*>(sound->outlets().front());
    REQUIRE(outlet);
    auto& model
        = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*f.doc);
    submit(new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, *fade,
        *outlet->gainInlet});

    const auto& d = content.duration;
    const auto bounds
        = [&] { return std::array{d.defaultDuration(), d.minDuration(), d.maxDuration()}; };
    const auto connected = [&] {
      if(model.cables.size() != 1)
        return false;
      const auto& cable = *model.cables.begin();
      const auto from = cable.source().try_find(f.ctx);
      const auto to = cable.sink().try_find(f.ctx);
      return from && from == fadePort(clip.clip()) && to && from->cables().size() == 1
             && to->cables().size() == 1;
    };
    const auto before = bounds();
    REQUIRE(connected());

    submit(app.interfaces<Scenario::IntervalResizerList>().make(
        content, samples(2 * rate), ExpandMode::Scale, LockMode::Free));
    CHECK(d.defaultDuration() == samples(2 * rate));
    const auto shorter = bounds();
    for(int i = 0; i < 2; i++)
    {
      stack.undo();
      CHECK(connected());
      CHECK(bounds() == before);
      stack.redo();
      CHECK(connected());
      CHECK(bounds() == shorter);
    }
    stack.undo();

    auto loaded = score::test::reload_via_json(app, *f.doc);
    REQUIRE(loaded);
    CHECK(
        score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*loaded)
            .cables.size()
        == 1);
  });
}
