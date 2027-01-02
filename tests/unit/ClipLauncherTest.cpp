// Launchers in a document: what they save, what the commands do and undo, where
// their clips are heard, and what a performance becomes in tracks.

#include "AllocCounter.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/PresetTree.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Commands/State/RemoveStateProcess.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/DuplicateInterval.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Execution/LauncherComponent.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Launcher/Performance.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Media/Merger/Model.hpp>
#include <Midi/MidiProcess.hpp>
#include <Media/Sound/SoundComponent.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/tools/GainScale.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include <catch2/catch_all.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/OfflinePlayback.hpp>
#include <score_test/Played.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include <ossia/dataflow/nodes/sound.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <algorithm>
#include <cmath>

using namespace Clips;

namespace
{
constexpr int rate = 48000;

TimeVal samples(int64_t n)
{
  return TimeVal{n * ossia::flicks_per_second<int64_t> / rate};
}

//! What a sample of the test file is: its own position, exactly.
float value(int64_t n)
{
  return float(n + 1) / float(1 << 22);
}

int64_t position(float v)
{
  return std::llround(double(v) * (1 << 22)) - 1;
}

//! `sign`: to tell one from another
QString writeRamp(
    const QTemporaryDir& dir, int frames, const char* name = "ramp.wav", float sign = 1.f)
{
  QByteArray out;
  const auto u32 = [&](quint32 v) { out.append((const char*)&v, 4); };
  const auto u16 = [&](quint16 v) { out.append((const char*)&v, 2); };
  out.append("RIFF");
  u32(36 + frames * 4);
  out.append("WAVEfmt ");
  u32(16);
  u16(3); // float
  u16(1);
  u32(rate);
  u32(rate * 4);
  u16(4);
  u16(32);
  out.append("data");
  u32(frames * 4);
  for(int i = 0; i < frames; i++)
  {
    const float f = sign * value(i);
    out.append((const char*)&f, 4);
  }
  const auto path = dir.filePath(name);
  score::test::write_file(path, out);
  return path;
}

void audioSettings(const score::GUIApplicationContext& ctx)
{
  auto& set = ctx.settings<Audio::Settings::Model>();
  set.setRate(rate);
  set.setBufferSize(512);
  set.changed();
}

struct Fixture
{
  explicit Fixture(const score::GUIApplicationContext& app)
      : app{app}
      , doc{(audioSettings(app), score::test::new_document(app))}
      , ctx{doc->context()}
      , file{writeRamp(dir, 4 * rate)}
      , launcher{add(*doc)}
  {
  }

  static Launcher::Model& add(score::Document& d)
  {
    auto proc
        = score::test::add_process(d, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {});
    REQUIRE(proc);
    return static_cast<Launcher::Model&>(*proc);
  }
  static Launcher::Model* find(score::Document& d)
  {
    for(auto& p : score::test::base_interval(d).processes)
      if(auto l = qobject_cast<Launcher::Model*>(&p))
        return l;
    return nullptr;
  }
  std::vector<Track::Model*> tracks()
  {
    std::vector<Track::Model*> res;
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto t = qobject_cast<Track::Model*>(&p))
        res.push_back(t);
    return res;
  }

  void addSound(LauncherClip& c)
  {
    Scenario::Command::AddOnlyProcessToInterval cmd{
        c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), file,
        QPointF{}};
    auto& snd = static_cast<Media::Sound::ProcessModel&>(cmd.redo(c.content(), ctx));
    snd.setStretchMode(ossia::audio_stretch_mode::None);
  }

  template <typename F>
  void macro(F&& f)
  {
    Scenario::Command::Macro m{new Command::EditLauncher, ctx};
    f(m);
    m.commit();
  }

  //! `content` samples of the file from its beginning, which loop
  LauncherClip& sound(int lane, int row, int64_t content)
  {
    Id<LauncherClip> id;
    macro([&](auto& m) {
      Launcher::Grid grid{m, launcher};
      const auto [l, s] = grid.cell({lane, row});
      id = grid.edit.create(
          launcher, l, s, samples(content), [&](LauncherClip& c) {
        addSound(c);
        auto p = c.placement();
        p.settings.end = EndMode::Loop;
        p.launch.quantization = 0.;
        c.setPlacement(p);
      });
      m.submit(new Command::AddClips{grid.edit.finish()});
    });
    return launcher.clips.at(id);
  }

  //! The scenes, and what stops a lane, do not wait for a bar.
  void now()
  {
    CommandDispatcher<>{ctx.commandStack}.submit(new Scenario::Command::SetSceneSettings{
        score::test::base_interval(*doc), 0., std::chrono::milliseconds{0}});
  }

  template <typename Cmd>
  void submit(EditBuilder& edit)
  {
    CommandDispatcher<>{ctx.commandStack}.submit(new Cmd{edit.finish()});
  }

  Process::AudioOutlet& audioOut(const Id<Lane>& lane)
  {
    auto o = launcher.lanePorts().find(lane, Process::PortType::Audio);
    REQUIRE(o);
    return static_cast<Process::AudioOutlet&>(*o);
  }

  QByteArray json() { return score::test::save_as_json(*doc); }
  QByteArray binary() { return doc->saveAsByteArray(); }

  const score::GUIApplicationContext& app;
  QTemporaryDir dir;
  score::Document* doc{};
  const score::DocumentContext& ctx;
  QString file;
  Launcher::Model& launcher;
};

template <typename F>
void inApp(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Fixture fix{ctx};
    f(fix);
  });
}

LaunchTrigger expression(const char* text)
{
  auto e = State::parseExpression(QString::fromUtf8(text));
  REQUIRE(e);
  return {*std::move(e)};
}

rapidjson::Document copied(std::vector<LauncherClip*> clips)
{
  JSONReader r;
  copyCells(r, std::move(clips));
  return readJson(r.toByteArray());
}

bool same(const QByteArray& a, const QByteArray& b)
{
  if(a == b)
    return true;
  const auto i = std::ranges::mismatch(a, b).in1 - a.begin();
  UNSCOPED_INFO(
      "at " << i << "\n  " << a.mid(std::max<qsizetype>(0, i - 100), 200).toStdString()
            << "\n  " << b.mid(std::max<qsizetype>(0, i - 100), 200).toStdString());
  return false;
}

void gui(score::Document& doc)
{
  auto& plug = doc.context().plugin<Execution::DocumentPlugin>();
  plug.contextData()->processEditCommands();
  QApplication::processEvents();
  QMetaObject::invokeMethod(&doc.context().execTimer, "timeout");
  QApplication::processEvents();
}
}

static Process::AudioOutlet& audioOut(const Track::Model& track)
{
  for(const auto o : track.outlets())
    if(const auto audio = qobject_cast<Process::AudioOutlet*>(o))
      return *audio;
  FAIL("no audio outlet");
  throw;
}

TEST_CASE("Launchers are saved with their lanes, clips and scenes", "[launcher]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 48000);
    auto& b = f.sound(2, 1, 24000);
    REQUIRE(f.launcher.lanes().size() == 3);
    REQUIRE(f.launcher.rows().size() == 2);
    {
      EditBuilder e{f.ctx};
      auto p = a.placement();
      p.launch = {
          .quantization = 4.,
          .lateTolerance = std::chrono::milliseconds{30},
          .follow = {.clip = b.id(), .chance = 0.5, .loops = 3, .kind = FollowKind::Clip},
          .trigger = expression("{ %keys:/1/on/36% impulse }"),
          .release = expression("{ %keys:/1/off/36% impulse }"),
          .mode = LaunchMode::Gate,
          .atClipEnd = true,
          .legato = true};
      p.settings.gain = 0.5;
      e.place(a, p);
      const auto lane = f.launcher.lanes()[1].id;
      Launcher::changeLane(e, f.launcher, lane, [](Lane& l) {
        l.name = "Drone";
        l.gain = 0.7;
        l.ignoresScenes = true;
      });
      Launcher::keepPlaying(e, f.launcher, lane, b.scene(), true);
      e.setFirstNote(f.launcher, 60);
      f.submit<Command::EditClips>(e);
    }

    const auto check = [&](score::Document* other) {
      REQUIRE(other);
      auto r = f.find(*other);
      REQUIRE(r);
      REQUIRE(r->clips.size() == 2);
      CHECK(r->lanes() == f.launcher.lanes());
      CHECK(r->rows() == f.launcher.rows());
      CHECK(r->firstNote() == 60);
      REQUIRE(r->inlets().size() == 2);
      CHECK(r->inlets()[1] == r->notes.get());
      CHECK(r->notes->id() == f.launcher.notes->id());
      CHECK(r->clips.at(a.id()).placement() == a.placement());
      CHECK(score::test::played_by(r->clips.at(a.id()).content()).size() == 1);
      CHECK(r->clips.at(b.id()).placement() == b.placement());
    };
    const auto before = f.json();
    check(score::test::reload_via_bytes(f.app, *f.doc));
    auto reloaded = score::test::reload_via_json(f.app, *f.doc);
    check(reloaded);
    CHECK(same(score::test::save_as_json(*reloaded), before));
  });
}

TEST_CASE("Every edit of a launcher is undone to the byte", "[launcher][undo]")
{
  inApp([](Fixture& f) {
    using namespace Launcher;
    auto& l = f.launcher;
    f.sound(0, 0, 48000);
    f.sound(0, 1, 48000);
    f.sound(1, 0, 48000);
    const auto ids = [&] {
      std::vector<Id<LauncherClip>> res;
      for(auto c : byId(l))
        res.push_back(c->id());
      return res;
    }();
    const auto clip = [&](int i) { return &l.clips.at(ids[i]); };

    const auto check = [&](const char* what, auto&& fill) {
      INFO(what);
      const auto json = f.json();
      const auto bin = f.binary();
      f.macro(fill);
      const auto after = f.json();
      CHECK((after != json));
      f.doc->commandStack().undoQuiet();
      CHECK(same(f.json(), json));
      CHECK((f.binary() == bin));
      f.doc->commandStack().redoQuiet();
      CHECK(same(f.json(), after));
      f.doc->commandStack().undoQuiet();
      CHECK(same(f.json(), json));
    };
    using M = Scenario::Command::Macro;
    const auto lanes = [&](auto change) {
      return [&, change](M& m) {
        EditBuilder e{f.ctx};
        change(e);
        m.submit(new Command::EditLanes{e.finish()});
      };
    };

    const auto trigger = [&](const char* text) {
      return [&, text](M& m) {
        EditBuilder e{f.ctx};
        auto p = clip(0)->placement();
        p.launch.trigger = expression(text);
        e.place(*clip(0), p);
        m.submit(new Command::SetClipsLaunch{e.finish()});
      };
    };
    check("a trigger", trigger("{ %keys:/1/on/36% impulse }"));
    check("a trigger of several terms",
          trigger("{ { %a:/b% > 1 } and { %a:/c% == true } }"));
    check("move over another", [&](M& m) {
      moveClips(m, l, {clip(0)}, {1, 0}, false);
      CHECK(l.clips.size() == 2);
      CHECK(l.at(l.lanes()[1].id, l.rows()[0].scene)->id() == ids[0]);
    });
    check("move together, out of the grid", [&](M& m) {
      moveClips(m, l, {clip(0), clip(1)}, {2, 2}, false);
      CHECK(l.clips.size() == 3);
      CHECK(l.lanes().size() == 3);
      CHECK(l.rows().size() == 4);
      CHECK(indexOf(l, *clip(1)) == CellIndex{2, 3});
    });
    check("swap in a lane", [&](M& m) {
      moveClips(m, l, {clip(0), clip(1)}, {0, 1}, false);
      CHECK(l.clips.size() == 3);
      CHECK(indexOf(l, *clip(0)) == CellIndex{0, 1});
    });
    check("copy", [&](M& m) {
      CHECK(moveClips(m, l, {clip(0)}, {1, 1}, true).size() == 1);
      CHECK(l.clips.size() == 4);
    });
    check("duplicate", [&](M& m) {
      const auto n = duplicateClips(m, l, {clip(0), clip(1)});
      REQUIRE(n.size() == 2);
      CHECK(indexOf(l, l.clips.at(n[0])) == CellIndex{0, 2});
      CHECK(indexOf(l, l.clips.at(n[1])) == CellIndex{0, 3});
    });
    check("duplicate those of two lanes", [&](M& m) {
      const auto n = duplicateClips(m, l, {clip(0), clip(2)});
      REQUIRE(n.size() == 2);
      CHECK(
          indexOf(l, l.clips.at(n[0])).row - indexOf(l, *clip(0)).row
          == indexOf(l, l.clips.at(n[1])).row - indexOf(l, *clip(2)).row);
    });
    check("paste", [&](M& m) {
      const auto n = pasteAt(m, l, copied({clip(0), clip(2)}), {1, 1});
      REQUIRE(n.size() == 2);
      CHECK(indexOf(l, l.clips.at(n[0])) == CellIndex{1, 1});
      CHECK(indexOf(l, l.clips.at(n[1])) == CellIndex{2, 1});
      CHECK(score::test::played_by(l.clips.at(n[0]).content()).size() == 1);
    });
    check("empty clip", [&](M& m) { addEmptyClip(m, l, {1, 1}); });
    check("add a lane", lanes([&](EditBuilder& e) { addLane(e, l, 1); }));
    check("remove a lane", lanes([&](EditBuilder& e) { removeLane(e, l, l.lanes()[0].id); }));
    check("move a lane", lanes([&](EditBuilder& e) { moveLane(e, l, l.lanes()[0].id, 1); }));
    check("duplicate a lane", lanes([&](EditBuilder& e) {
      duplicateLane(e, l, l.lanes()[0].id);
      CHECK(e.clips(l).size() == 5);
    }));
    check("add a scene", [&](M& m) { addScene(m, l, 1); });
    check("remove a scene", [&](M& m) {
      removeScene(m, l, l.rows()[0].scene);
      CHECK(l.clips.size() == 1);
      CHECK(l.rows().size() == 1);
    });
    check("duplicate a scene", [&](M& m) {
      duplicateScene(m, l, l.rows()[0].scene);
      CHECK(l.clips.size() == 5);
      CHECK(l.rows().size() == 3);
    });
    check("row to tracks", [&](M& m) {
      const auto tracks = toTracks(
          m, score::test::base_interval(*f.doc), copied({clip(0), clip(1), clip(2)}),
          samples(100));
      REQUIRE(tracks.size() == 2);
      const auto first = tracks[0]->clipsByDate();
      REQUIRE(first.size() == 2);
      CHECK(first[0]->start() == samples(100));
      CHECK(first[1]->start() == samples(48100));
      CHECK(tracks[1]->clips.size() == 1);
    });
    check("clips of two tracks, a lane for each", [&](M& m) {
      auto& itv = score::test::base_interval(*f.doc);
      const auto add = [&](std::initializer_list<int64_t> dates) {
        auto& t = static_cast<Track::Model&>(*m.createProcessInNewSlot(
            itv, Metadata<ConcreteKey_k, Track::Model>::get(), {}));
        EditBuilder e{f.ctx};
        for(auto date : dates)
          e.create(t, samples(date), samples(100));
        m.submit(new Command::AddClips{e.finish()});
        return t.clipsByDate();
      };
      auto clips = add({0, 200});
      const auto below = add({100});
      clips.insert(clips.end(), below.begin(), below.end());
      JSONReader r;
      copyClips(r, clips, samples(0), {0, 0, 1});
      const auto n = pasteAt(m, l, readJson(r.toByteArray()), {2, 1});
      REQUIRE(n.size() == 3);
      CHECK(indexOf(l, l.clips.at(n[0])) == CellIndex{2, 1});
      CHECK(indexOf(l, l.clips.at(n[1])) == CellIndex{2, 2});
      CHECK(indexOf(l, l.clips.at(n[2])) == CellIndex{3, 1});
    });
    check("cell to a track and back", [&](M& m) {
      EditBuilder e{f.ctx};
      auto& t = static_cast<Track::Model&>(*m.createProcessInNewSlot(
          score::test::base_interval(*f.doc),
          Metadata<ConcreteKey_k, Track::Model>::get(), {}));
      const auto id = e.move(*clip(0), t, {.start = samples(5), .settings = {.length = samples(10)}});
      m.submit(new Command::MoveClips{e.finish()});
      CHECK(l.clips.size() == 2);
      REQUIRE(t.clips.size() == 1);
      CHECK(score::test::played_by(t.clips.at(id).content()).size() == 1);
      EditBuilder back{f.ctx};
      back.move(
          t.clips.at(id), l,
          {.lane = l.lanes()[1].id,
           .scene = l.rows()[1].scene,
           .settings = t.clips.at(id).clip().settings()});
      m.submit(new Command::MoveClips{back.finish()});
      CHECK(l.clips.size() == 3);
      CHECK(t.clips.empty());
    });
  });
}

TEST_CASE("Clips find the scenes of the same name elsewhere", "[launcher][copy]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    f.sound(0, 0, 1000).metadata().setName("a");
    f.sound(1, 1, 1000).metadata().setName("b");
    f.sound(1, 2, 1000).metadata().setName("c");
    auto& itv = score::test::base_interval(*f.doc);
    const auto rename = [&](const Scenario::IntervalModel& itv, int i, QString name) {
      CommandDispatcher<>{score::IDocument::documentContext(itv).commandStack}.submit(
          new Scenario::Command::RenameScene{itv, itv.scenes()->scenes[i].id, name});
    };
    rename(itv, 0, "Intro");
    rename(itv, 1, "Verse");
    rename(itv, 2, "Chorus");
    // Renamed scenes keep their clips.
    CHECK(l.rows()[1].name == "Verse");
    CHECK(l.at(l.lanes()[1].id, l.rows()[1].scene));

    const auto copy = copied(byId(l));
    const auto preset = static_cast<Process::ProcessModel&>(l).savePreset();

    // Another document, with some of these names, in another order
    auto other = score::test::new_document(f.app);
    auto& l2 = Fixture::add(*other);
    auto& itv2 = score::test::base_interval(*other);
    auto& stack = other->commandStack();
    for(auto name : {"Chorus", "Outro", "Intro"})
      CommandDispatcher<>{other->context().commandStack}.submit(
          new Scenario::Command::AddScene{itv2, name});
    const auto clipOf = [&](const QString& scene) {
      QStringList res;
      for(const auto& row : l2.rows())
        if(row.name == scene)
          for(auto& c : l2.clips)
            if(c.scene() == row.scene)
              res.push_back(c.metadata().getName());
      return res.join(",");
    };

    SECTION("pasted: the missing one is added, in one step")
    {
      const auto before = score::test::save_as_json(*other);
      {
        Scenario::Command::Macro m{new Command::EditLauncher, other->context()};
        CHECK(Launcher::pasteByName(m, l2, copy).size() == 3);
        m.commit();
      }
      CHECK(l2.lanes().size() == 2);
      CHECK(l2.rows().size() == 4);
      CHECK(clipOf("Intro") == "a");
      CHECK(clipOf("Verse") == "b");
      CHECK(clipOf("Chorus") == "c");
      stack.undo();
      CHECK(same(score::test::save_as_json(*other), before));
    }
    SECTION("as a preset: the missing one is shown, and can be added")
    {
      static_cast<Process::ProcessModel&>(l2).loadPreset(preset);
      const auto rows = l2.rows();
      REQUIRE(rows.size() == 4);
      CHECK(rows[3].name == "Verse");
      CHECK(!rows[3].known);
      CHECK(clipOf("Intro") == "a");
      CHECK(clipOf("Verse") == "b");
      CHECK(clipOf("Chorus") == "c");
      // Nothing is lost by saving
      auto again = Fixture::find(*score::test::reload_via_json(f.app, *other));
      REQUIRE(again);
      CHECK(again->rows() == rows);
      {
        Scenario::Command::Macro m{new Command::EditLauncher, other->context()};
        Launcher::addUnknownScenes(m, l2);
        m.commit();
      }
      REQUIRE(itv2.scenes()->scenes.size() == 4);
      CHECK(l2.rows()[3].known);
      CHECK(clipOf("Verse") == "b");
    }
  });
}

TEST_CASE("A copied interval has its own scenes and launcher", "[launcher][copy]")
{
  inApp([](Fixture& f) {
    CommandDispatcher<> stack{f.ctx.commandStack};
    auto& scenar = score::test::base_scenario(*f.doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
    const auto id = create->createdInterval();
    stack.submit(create);
    auto& itv = scenar.interval(id);
    for(auto name : {"Verse", "Verse", "Chorus"})
      stack.submit(new Scenario::Command::AddScene{itv, name});
    Scenario::Command::AddOnlyProcessToInterval add{
        itv, Metadata<ConcreteKey_k, Launcher::Model>::get(), QString{}, QPointF{}};
    auto& l = static_cast<Launcher::Model&>(add.redo(itv, f.ctx));
    for(int i = 0; i < 3; i++)
      f.macro([&](auto& m) { Launcher::addEmptyClip(m, l, {0, i}); });

    {
      EditBuilder e{f.ctx};
      e.setFirstNote(l, 48);
      f.submit<Command::SetFirstNote>(e);
    }

    auto dup = new Scenario::Command::DuplicateInterval{scenar, itv};
    const auto copyId = dup->createdId();
    stack.submit(dup);
    auto& copy = scenar.interval(copyId);
    auto& l2 = static_cast<Launcher::Model&>(*copy.processes.begin());
    CHECK(l2.scenesInterval() == &copy);
    CHECK(l2.firstNote() == 48);
    REQUIRE(l2.rows().size() == 3);
    for(const auto& row : l2.rows())
    {
      CHECK(row.known);
      CHECK(l2.at(l2.lanes()[0].id, row.scene));
    }
    stack.submit(new Scenario::Command::RenameScene{
        copy, copy.scenes()->scenes[1].id, "Bridge"});
    CHECK(l2.rows()[1].name == "Bridge");
    CHECK(l.rows()[1].name == "Verse.1");
    CHECK(l2.at(l2.lanes()[0].id, l2.rows()[1].scene));
  });
}

TEST_CASE("A launcher saved without its first note is loaded", "[launcher]")
{
  inApp([](Fixture& f) {
    auto json = score::test::save_as_json(*f.doc);
    const QByteArray key = "\"FirstNote\":"
                           + QByteArray::number(f.launcher.firstNote()) + ",";
    REQUIRE(json.count(key) == 1);
    json.replace(key, "");
    const auto& ctx = score::GUIAppContext();
    auto* doc = ctx.docManager.loadDocument(
        ctx, "before", json, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(doc);
    auto* l = qobject_cast<Launcher::Model*>(
        &score::test::base_interval(*doc).processes.at(f.launcher.id()));
    REQUIRE(l);
    CHECK(l->firstNote() == f.launcher.firstNote());
    CHECK(l->lanes().size() == f.launcher.lanes().size());
  });
}

TEST_CASE("Undoing a preset gives back the cables and the scenes", "[launcher][preset]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    f.sound(0, 0, 1000);
    f.sound(0, 1, 1000);
    f.sound(1, 1, 1000);
    {
      EditBuilder e{f.ctx};
      e.setFirstNote(l, 60);
      f.submit<Command::SetFirstNote>(e);
      CHECK(l.firstNote() == 60);
      f.doc->commandStack().undo();
      CHECK(l.firstNote() == 36);
      f.doc->commandStack().redo();
    }
    const auto preset = static_cast<Process::ProcessModel&>(l).savePreset();

    // Another launcher, whose clips go to a process outside of it
    auto other = score::test::new_document(f.app);
    auto& l2 = Fixture::add(*other);
    auto& ctx = other->context();
    auto& outside = *score::test::add_process(
        *other, "fa02fc21-80ab-41e7-a3c9-5d2fa34ecda7", {});
    {
      Scenario::Command::Macro m{new Command::EditLauncher, ctx};
      Launcher::addEmptyClip(m, l2, {1, 0});
      m.commit();
    }
    Scenario::Command::AddOnlyProcessToInterval add{
        l2.clips.begin()->content(), Metadata<ConcreteKey_k, Media::Merger::Model>::get(),
        QString{}, QPointF{}};
    auto& effect = add.redo(l2.clips.begin()->content(), ctx);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*other);
    CommandDispatcher<>{ctx.commandStack}.submit(new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *effect.outlets()[0], *outside.inlets()[0]});
    const auto before = score::test::save_as_json(*other);

    REQUIRE(Process::loadPreset(l2, preset, ctx));
    CHECK(l2.clips.size() == 3);
    CHECK(l2.lanes().size() == 2);
    CHECK(l2.firstNote() == 60);
    CHECK(model.cables.empty());
    const auto after = score::test::save_as_json(*other);

    other->commandStack().undo();
    CHECK(same(score::test::save_as_json(*other), before));
    CHECK(outside.inlets()[0]->cables().size() == 1);
    other->commandStack().redo();
    CHECK(same(score::test::save_as_json(*other), after));
    other->commandStack().undo();
    CHECK(same(score::test::save_as_json(*other), before));
  });
}

TEST_CASE("A removed scene comes back with its clips", "[launcher]")
{
  inApp([](Fixture& f) {
    f.sound(0, 0, 1000);
    auto& itv = score::test::base_interval(*f.doc);
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::RemoveScene{itv, itv.scenes()->scenes[0].id});
    REQUIRE(f.launcher.rows().size() == 1);
    CHECK(!f.launcher.rows()[0].known);
    f.doc->commandStack().undo();
    CHECK(f.launcher.rows()[0].known);
  });
}

TEST_CASE("Clips and scenes are launched in a document", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 3000);
    f.sound(0, 1, 5000);
    f.now();
    auto& l = f.launcher;
    score::test::OfflinePlayback p{*f.doc};
    REQUIRE(p.rate == rate);
    auto out = p.play(2);
    CHECK(std::ranges::all_of(out, [](float v) { return v == 0.f; }));

    Launcher::launch(l, {.clip = a.id()});
    out = p.play(10);
    for(int64_t i = 0; i < std::ssize(out); i += 7)
      if(position(out[i]) != i % 3000)
      {
        CAPTURE(i, position(out[i]));
        CHECK(false);
        break;
      }
    gui(*f.doc);
    CHECK(l.status(l.lanes()[0].id).playing == a.id());
    CHECK(l.status(l.lanes()[0].id).passes == 1);

    // Its gain and the volume of its lane, while it plays: up to 0 dB
    int64_t ticks = 10;
    for(const auto& [gain, volume, heard] : std::initializer_list<std::array<double, 3>>{
            {4., 1., 1.},
            {score::gainFromText("-12 dB").value(), 1., std::pow(10., -12. / 20.)},
            {1., 4., 1.},
            {1., 0.5, 0.5},
            {0.5, 1., 0.5}})
    {
      CAPTURE(gain, volume);
      EditBuilder e{f.ctx};
      auto pl = a.placement();
      pl.settings.gain = gain;
      e.place(a, pl);
      if(auto edit = e.finish(); !edit.empty())
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Command::SetClipsGain{std::move(edit)});
      EditBuilder lane{f.ctx};
      changeLane(lane, l, l.lanes()[0].id, [volume](Lane& to) { to.gain = volume; });
      if(auto edit = lane.finish(); !edit.empty())
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Command::EditLanes{std::move(edit)});
      p.play(1);
      out = p.play(1);
      CHECK(out[0] == Catch::Approx(heard * value((ticks + 1) * 512 % 3000)));
      ticks += 2;
    }

    // The scene, from the interval
    Launcher::launchScene(l, l.rows()[1].scene);
    out = p.play(1);
    CHECK(position(out[0]) == 0);
    CHECK(position(out[511]) == 511);
    gui(*f.doc);
    CHECK(score::test::base_interval(*f.doc).sceneStatus().current == l.rows()[1].scene);

    // The clip which plays is removed, and comes back silent
    const auto playing = *l.status(l.lanes()[0].id).playing;
    CHECK(playing != a.id());
    {
      EditBuilder e{f.ctx};
      e.remove(l.clips.at(playing));
      f.submit<Command::RemoveClips>(e);
    }
    p.play(1);
    out = p.play(1);
    CHECK(out[100] == 0.f);
    f.doc->commandStack().undo();
    p.play(1);
    Launcher::launch(l, {.clip = playing});
    out = p.play(1);
    CHECK(position(out[100]) == 100);

    Launcher::launch(l, {.quantization = 0., .kind = Launcher::Request::StopAll});
    out = p.play(1);
    CHECK(out[100] == 0.f);
    gui(*f.doc);
    CHECK(!l.status(l.lanes()[0].id).playing);
  });
}

TEST_CASE("A clip follows the quantization of its interval while it plays", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    {
      EditBuilder e{f.ctx};
      auto pl = a.placement();
      pl.launch.quantization.reset();
      e.place(a, pl);
      f.submit<Command::EditClips>(e);
    }
    auto& itv = score::test::base_interval(*f.doc);
    itv.setQuantizationRate(1.);
    score::test::OfflinePlayback p{*f.doc};
    p.play(1);
    itv.setQuantizationRate(0.);
    gui(*f.doc);
    Launcher::launch(l, {.clip = a.id()});
    p.play(2);
    gui(*f.doc);
    CHECK(l.status(a.lane()).playing == a.id());
  });
}

TEST_CASE("A gate released before the score starts does not play on", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    const auto mode = GENERATE(LaunchMode::Gate, LaunchMode::Retrigger);
    CAPTURE(int(mode));
    {
      EditBuilder e{f.ctx};
      auto pl = a.placement();
      pl.launch.mode = mode;
      e.place(a, pl);
      f.submit<Command::EditClips>(e);
    }
    l.setPending({.clip = a.id(), .kind = Launcher::Request::Press});
    l.setPending({.clip = a.id(), .kind = Launcher::Request::Release});
    score::test::OfflinePlayback p{*f.doc};
    gui(*f.doc);
    p.play(4);
    gui(*f.doc);
    CHECK(l.status(a.lane()).playing.has_value() == (mode != LaunchMode::Gate));
  });
}

TEST_CASE("The first scene can be added while it plays", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    score::test::OfflinePlayback p{*f.doc};
    p.play(2);
    f.sound(0, 0, 3000);
    f.now();
    QApplication::processEvents();
    p.play(1);
    Launcher::launchScene(f.launcher, f.launcher.rows()[0].scene);
    const auto out = p.play(1);
    CHECK(position(out[0]) == 0);
  });
}

#if defined(OSSIA_ENABLE_RUBBERBAND)
TEST_CASE("A stretched sound in a cell is ready to start again", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    const auto stretch = [](LauncherClip& c) {
      for(auto process : score::test::played_by(c.content()))
      {
        auto& sound = static_cast<Media::Sound::ProcessModel&>(*process);
        sound.setNativeTempo(90.);
        sound.setStretchMode(ossia::audio_stretch_mode::RubberBandStandardHQ);
      }
    };
    const auto spares = [](LauncherClip& c) {
      int n = 0;
      auto itv = score::findComponent<Execution::IntervalComponent>(
          c.content().components());
      REQUIRE(itv);
      for(const auto& [id, process] : itv->processes())
        if(auto node = std::dynamic_pointer_cast<ossia::sound_node>(process->node))
          n += node->m_resampler.spare() ? 1 : 0;
      return n;
    };
    auto& a = f.sound(0, 0, 9000);
    stretch(a);
    score::test::OfflinePlayback p{*f.doc};
    p.play(1);
    Launcher::launch(f.launcher, {.clip = a.id()});
    p.play(2);
    CHECK(spares(a) == 1);

    // Also what comes while it plays
    auto& b = f.sound(1, 0, 9000);
    stretch(b);
    Launcher::launch(f.launcher, {.clip = b.id()});
    p.play(2);
    CHECK(spares(b) == 1);
    f.addSound(a);
    stretch(a);
    p.play(2);
    CHECK(spares(a) == 2);
  });
}
#endif

TEST_CASE("What plays is added as a scene", "[launcher][execution][undo]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 3000);
    f.sound(0, 1, 4000);
    auto& b = f.sound(1, 1, 5000);
    f.sound(2, 0, 6000);
    f.sound(2, 2, 6000);
    f.now();
    {
      EditBuilder e{f.ctx};
      auto pl = b.placement();
      pl.settings.gain = 0.5;
      pl.launch.mode = LaunchMode::Toggle;
      e.place(b, pl);
      f.submit<Command::EditClips>(e);
    }
    const auto ids = [&] {
      std::vector<Id<LauncherClip>> res;
      for(auto& c : l.clips)
        res.push_back(c.id());
      return res;
    };
    const auto capture = [&] {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      const auto id = Launcher::captureScene(m, l);
      m.commit();
      return id;
    };
    CHECK_FALSE(capture());

    score::test::OfflinePlayback p{*f.doc};
    p.play(1);
    Launcher::launch(l, {.clip = a.id()});
    Launcher::launch(l, {.clip = b.id()});
    p.play(2);
    gui(*f.doc);
    const auto before = ids();
    const auto rows = l.rows();
    const auto saved = f.json();
    const int index = f.doc->commandStack().currentIndex();

    const auto scene = capture();
    REQUIRE(scene);
    CHECK(f.doc->commandStack().currentIndex() == index + 1);
    // After the last one of which something plays
    REQUIRE(l.rows().size() == rows.size() + 1);
    CHECK(l.rows()[2].scene == *scene);
    CHECK(l.rows()[3].scene == rows[2].scene);
    const auto now = ids();
    CHECK(now.size() == before.size() + 2);
    CHECK(std::ranges::all_of(
        before, [&](const auto& id) { return ossia::contains(now, id); }));
    const auto check = [&](int lane, const LauncherClip& from) {
      const auto c = l.at(l.lanes()[lane].id, *scene);
      REQUIRE(c);
      auto expected = from.placement();
      expected.scene = *scene;
      CHECK(c->placement() == expected);
      CHECK(score::test::played_by(c->content()).size() == 1);
    };
    check(0, a);
    check(1, b);
    CHECK_FALSE(l.at(l.lanes()[2].id, *scene));

    // What plays goes on, and the new scene plays the same
    p.play(2);
    gui(*f.doc);
    CHECK(l.status(l.lanes()[0].id).playing == a.id());
    CHECK(l.status(l.lanes()[1].id).playing == b.id());
    Launcher::launchScene(l, *scene);
    p.play(2);
    gui(*f.doc);
    CHECK(l.status(l.lanes()[0].id).playing == l.at(l.lanes()[0].id, *scene)->id());
    CHECK(l.status(l.lanes()[1].id).playing == l.at(l.lanes()[1].id, *scene)->id());

    f.doc->commandStack().undo();
    CHECK(same(f.json(), saved));
    f.doc->commandStack().redo();
    CHECK(l.at(l.lanes()[0].id, *scene));
  });
}

TEST_CASE("A clip that holds plays until it is stopped", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 3000);
    f.now();
    {
      EditBuilder e{f.ctx};
      auto pl = a.placement();
      pl.settings.end = EndMode::Hold;
      e.place(a, pl);
      f.submit<Command::SetClipsEnd>(e);
    }
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(l, {.clip = a.id()});
      const auto out = p.play(40);
      bool right = true;
      for(int64_t i = 0; i < 2700; i++)
        right &= position(out[i]) == i;
      CHECK(right);
      CHECK(std::all_of(out.begin() + 3000, out.end(), [](float v) { return v == 0.f; }));
      gui(*f.doc);
      CHECK(l.status(l.lanes()[0].id).playing == a.id());

      Launcher::launch(
          l, {.clip = a.id(), .quantization = 0., .kind = Launcher::Request::Stop});
      p.play(4);
      gui(*f.doc);
      CHECK_FALSE(l.status(l.lanes()[0].id).playing);
    }

    auto copy = score::test::reload_via_json(f.app, *f.doc);
    REQUIRE(copy);
    CHECK(f.find(*copy)->clips.at(a.id()).placement() == a.placement());
  });
}

TEST_CASE("Launching in a document allocates nothing", "[launcher][execution][alloc]")
{
  inApp([](Fixture& f) {
    for(int lane = 0; lane < 8; lane++)
      for(int row = 0; row < 3; row++)
        f.sound(lane, row, 3000 + 100 * lane);
    f.now();
    auto& l = f.launcher;
    score::test::OfflinePlayback p{*f.doc};
    const auto rows = l.rows();
    for(int i = 0; i < 9; i++)
    {
      Launcher::launchScene(l, rows[i % 3].scene);
      p.play(8);
    }
    int allocations = 0;
    for(int i = 0; i < 12; i++)
    {
      // What the interface asks goes through a queue of closures: not counted.
      Launcher::launchScene(l, rows[i % 3].scene);
      p.asAudio([&] { p.plugin().runAllCommands(); });
      p.asAudio([&] {
        alloc_counter::scope count;
        for(int k = 0; k < 5; k++)
          p.tick();
        allocations += count.allocations();
      });
    }
    CHECK(allocations == 0);
  });
}

TEST_CASE("A performance becomes tracks which play the same", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 3000);
    auto& b = f.sound(0, 1, 5000);
    auto& c = f.sound(1, 0, 4000);
    {
      // A loop of a part of the content
      EditBuilder e{f.ctx};
      auto p = c.placement();
      p.settings.contentStart = samples(1000);
      p.settings.length = samples(2000);
      p.settings.gain = 0.5;
      e.place(c, p);
      f.submit<Command::TrimClips>(e);
    }
    // The first play sets the address of the main output.
    { score::test::OfflinePlayback p{*f.doc}; }

    enum Way { Propagated, Cabled, Addressed };
    const int route = GENERATE(Propagated, Cabled, Addressed);
    CAPTURE(route);
    REQUIRE(l.outlets().size() == 2);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
    if(route == Cabled)
    {
      auto merger = score::test::add_process(
          *f.doc,
          score::uuids::toByteArray(
              Metadata<ConcreteKey_k, Media::Merger::Model>::get().impl()),
          {});
      REQUIRE(merger);
      for(const auto& lane : l.lanes())
      {
        auto& out = f.audioOut(lane.id);
        CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
            model, getStrongId(model.cables), Process::CableType::ImmediateStrict, out,
            *merger->inlets()[0]});
        out.cables()[0].find(f.ctx).setOrder(-2);
        CHECK(!out.propagate());
        out.setGain(0.5);
      }
    }
    else if(route == Addressed)
    {
      const auto main = score::test::base_interval(*f.doc).outlet->address();
      REQUIRE(main.address.isSet());
      for(const auto& lane : l.lanes())
      {
        auto& out = f.audioOut(lane.id);
        out.setAddress(main);
        out.setPropagate(false);
        out.setGain(0.25);
      }
    }
    const auto before = f.json();

    std::vector<float> played;
    TimeVal origin;
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(3);
      l.setRecording(true);
      const auto keep = [&](std::vector<float> v) {
        played.insert(played.end(), v.begin(), v.end());
      };
      Launcher::launch(l, {.clip = a.id()});
      keep(p.play(7));
      Launcher::launch(l, {.clip = c.id()});
      keep(p.play(6));
      gui(*f.doc);
      Launcher::launch(l, {.clip = b.id()});
      keep(p.play(9));
      Launcher::launch(
          l, {.lane = l.lanes()[1].id, .quantization = 0., .kind = Launcher::Request::StopLane});
      keep(p.play(4));
      l.setRecording(false);
      p.play(1);
      gui(*f.doc);
      QApplication::processEvents();
    }

    const auto tracks = f.tracks();
    REQUIRE(tracks.size() == 2);
    const auto first = tracks[0]->clipsByDate();
    REQUIRE(first.size() == 2);
    CHECK(first[0]->start() == samples(3 * 512));
    CHECK(first[0]->clip().settings().length == samples(13 * 512));
    CHECK(first[1]->start() == samples(16 * 512));
    CHECK(first[1]->clip().settings().length == samples(13 * 512));

    const auto& out = f.audioOut(l.lanes()[0].id);
    for(auto t : tracks)
    {
      CHECK(audioOut(*t).address() == out.address());
      CHECK(audioOut(*t).propagate() == out.propagate());
      CHECK(audioOut(*t).gain() == out.gain());
      REQUIRE(audioOut(*t).cables().size() == (route == Cabled ? 1 : 0));
      if(route == Cabled)
      {
        auto& cable = audioOut(*t).cables()[0].find(f.ctx);
        CHECK(cable.type() == Process::CableType::ImmediateStrict);
        CHECK(cable.order() == -2);
      }
    }
    CHECK(ossia::any_of(played, [](float v) { return v > 1e-4f; }));

    const auto after = f.json();
    score::test::OfflinePlayback p{*f.doc};
    p.play(3);
    const auto again = p.play(26);
    REQUIRE(again.size() == played.size());
    int wrong = 0;
    for(std::size_t i = 0; i < again.size(); i++)
      if(std::abs(again[i] - played[i]) > 1e-7 && wrong++ < 5)
        UNSCOPED_INFO(i << ": " << again[i] << " / " << played[i]);
    CHECK(wrong == 0);

    // One step
    f.doc->commandStack().undo();
    CHECK(same(f.json(), before));
    f.doc->commandStack().redo();
    CHECK(same(f.json(), after));
  });
}

TEST_CASE("A performance is kept when the transport stops", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 3000);
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      f.launcher.setRecording(true);
      Launcher::launch(f.launcher, {.clip = a.id()});
      p.play(4);
      // The clip goes away meanwhile
      EditBuilder e{f.ctx};
      e.remove(a);
      f.submit<Command::RemoveClips>(e);
      p.play(1);
    }
    QApplication::processEvents();
    CHECK(!f.launcher.recording());
    REQUIRE(f.tracks().size() == 1);
    const auto clips = f.tracks()[0]->clipsByDate();
    REQUIRE(clips.size() == 1);
    CHECK(clips[0]->start() == samples(512));
    CHECK(clips[0]->clip().settings().length == samples(4 * 512));
    CHECK(score::test::played_by(clips[0]->content()).size() == 1);
  });
}

TEST_CASE("A record of a clip stopped in its fade in plays the same", "[launcher][record][fades]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 9000);
    {
      EditBuilder e{f.ctx};
      auto p = a.placement();
      p.settings.fadeIn = samples(5000);
      p.settings.fadeInBefore = samples(2000);
      p.settings.fadeOut = samples(1000);
      e.place(a, p);
      f.submit<Command::TrimClips>(e);
    }
    std::vector<float> played;
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(2);
      f.launcher.setRecording(true);
      const auto keep = [&](std::vector<float> v) {
        played.insert(played.end(), v.begin(), v.end());
      };
      Launcher::launch(f.launcher, {.clip = a.id()});
      keep(p.play(4));
      Launcher::launch(
          f.launcher, {.lane = f.launcher.lanes()[0].id, .quantization = 0.,
                       .kind = Launcher::Request::StopLane});
      keep(p.play(6));
      f.launcher.setRecording(false);
      p.play(1);
      gui(*f.doc);
      QApplication::processEvents();
    }
    REQUIRE(f.tracks().size() == 1);
    CHECK(ossia::any_of(played, [](float v) { return v > 0.f; }));
    score::test::OfflinePlayback p{*f.doc};
    p.play(2);
    const auto again = p.play(10);
    REQUIRE(again.size() == played.size());
    int wrong = 0;
    for(std::size_t i = 0; i < again.size(); i++)
      if(std::abs(again[i] - played[i]) > 1e-7 && wrong++ < 5)
        UNSCOPED_INFO(i << ": " << again[i] << " / " << played[i]);
    CHECK(wrong == 0);
  });
}

TEST_CASE("A launcher with more than 0 dB in its file is read as 0 dB", "[launcher]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 3000);
    EditBuilder e{f.ctx};
    auto p = a.placement();
    p.settings.gain = 0.25;
    e.place(a, p);
    Launcher::changeLane(
        e, f.launcher, f.launcher.lanes()[0].id, [](Lane& l) { l.gain = 0.25; });
    f.submit<Command::EditClips>(e);
    auto json = score::test::save_as_json(*f.doc);
    REQUIRE(json.count("\"Gain\":0.25") == 2);
    json.replace("\"Gain\":0.25", "\"Gain\":4.0");
    auto other = score::test::load_json(f.app, json);
    REQUIRE(other);
    auto l = f.find(*other);
    REQUIRE(l);
    CHECK(l->lanes()[0].gain == 1.);
    CHECK(l->clips.at(a.id()).placement().settings.gain == 1.);
  });
}

TEST_CASE("A record has the volume its lane had at each launch", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    auto& b = f.sound(0, 1, 9000);
    auto& c = f.sound(1, 0, 9000);
    const auto setGain = [&](int lane, double gain) {
      EditBuilder e{f.ctx};
      changeLane(e, l, l.lanes()[lane].id, [=](Lane& to) { to.gain = gain; });
      f.submit<Command::EditLanes>(e);
    };
    setGain(1, 0.25);
    {
      score::test::OfflinePlayback p{*f.doc};
      Launcher::launch(l, {.clip = c.id()});
      p.play(2);
      l.setRecording(true);
      setGain(0, 0.5);
      Launcher::launch(l, {.clip = a.id()});
      p.play(4);
      setGain(0, 0.75);
      Launcher::launch(l, {.clip = b.id()});
      p.play(4);
      setGain(0, 0.);
      setGain(1, 0.);
      p.play(4);
      l.setRecording(false);
      p.play(1);
      gui(*f.doc);
      QApplication::processEvents();
    }
    const auto tracks = f.tracks();
    REQUIRE(tracks.size() == 2);
    const auto first = tracks[0]->clipsByDate();
    REQUIRE(first.size() == 2);
    CHECK(first[0]->clip().settings().gain == 0.5);
    CHECK(first[1]->clip().settings().gain == 0.75);
    // It played already when the record began
    const auto second = tracks[1]->clipsByDate();
    REQUIRE(second.size() == 1);
    CHECK(second[0]->clip().settings().gain == 0.25);
  });
}

TEST_CASE("A record has the window its clip had at each launch", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    const auto setStart = [&](int64_t start) {
      EditBuilder e{f.ctx};
      auto pl = a.placement();
      pl.settings.contentStart = samples(start);
      e.place(a, pl);
      f.submit<Command::EditClips>(e);
    };
    const bool removed = GENERATE(false, true);
    CAPTURE(removed);
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      l.setRecording(true);
      Launcher::launch(l, {.clip = a.id()});
      p.play(4);
      gui(*f.doc);
      setStart(1000);
      gui(*f.doc);
      Launcher::launch(l, {.clip = a.id()});
      p.play(4);
      gui(*f.doc);
      if(removed)
      {
        EditBuilder e{f.ctx};
        e.remove(a);
        f.submit<Command::RemoveClips>(e);
      }
      p.play(1);
      l.setRecording(false);
      p.play(1);
      gui(*f.doc);
      QApplication::processEvents();
    }
    REQUIRE(f.tracks().size() == 1);
    const auto clips = f.tracks()[0]->clipsByDate();
    REQUIRE(clips.size() == 2);
    CHECK(clips[0]->clip().settings().contentStart == TimeVal::zero());
    CHECK(clips[1]->clip().settings().contentStart == samples(1000));
  });
}

TEST_CASE("A record right after another one", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 9000);
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      f.launcher.setRecording(true);
      Launcher::launch(f.launcher, {.clip = a.id()});
      p.play(3);
      f.launcher.setRecording(false);
      f.launcher.setRecording(true);
      p.play(4);
      f.launcher.setRecording(false);
      p.play(1);
      gui(*f.doc);
    }
    QApplication::processEvents();
    const auto tracks = f.tracks();
    REQUIRE(tracks.size() == 1);
    const auto clips = tracks[0]->clipsByDate();
    REQUIRE(clips.size() == 2);
    CHECK(clips[0]->start() == samples(512));
    CHECK(clips[0]->clip().settings().length == samples(3 * 512));
    CHECK(clips[1]->start() == samples(4 * 512));
    CHECK(clips[1]->clip().settings().length == samples(4 * 512));
  });
}

TEST_CASE("The tracks of a performance are shown under the launcher", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    f.sound(0, 0, 3000);
    f.sound(1, 0, 3000);
    auto& itv = score::test::base_interval(*f.doc);
    {
      Scenario::Command::Macro m{new Command::WritePerformance, f.ctx};
      m.addLayerInNewSlot(itv, l);
      m.createProcessInNewSlot<Track::Model>(itv, {});
      m.commit();
    }
    const auto shown = [&] {
      std::vector<std::pair<Id<Process::ProcessModel>, double>> res;
      for(const auto& s : itv.smallView())
        if(!s.nodal)
          res.emplace_back(s.processes.front(), s.height);
      return res;
    };
    const auto before = shown();
    const auto at = ossia::find_if(before, [&](auto& s) { return s.first == l.id(); });
    REQUIRE(at != before.end());
    REQUIRE(before.back().first != l.id());
    const auto json = f.json();

    Launcher::Performance p;
    p.lanes = l.lanes();
    int k = 0;
    for(const auto& clip : l.clips)
    {
      p.clips.push_back({clip.id(), clip.placement(), {}});
      p.played.push_back({.clip = k++, .lane = clip.lane(), .length = samples(1000)});
    }
    const auto res = Launcher::writePerformance(l, p);
    REQUIRE(res.size() == 2);

    auto expected = before;
    const auto h = before.back().second;
    expected.insert(
        expected.begin() + (at - before.begin()) + 1,
        {{res[0]->id(), h}, {res[1]->id(), h}});
    CHECK(shown() == expected);
    f.doc->commandStack().undo();
    CHECK(same(f.json(), json));
    f.doc->commandStack().redo();
    CHECK(shown() == expected);
  });
}

TEST_CASE("The tracks of a performance are one under the other in the nodes", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& itv = score::test::base_interval(*f.doc);
    Launcher::Performance p;
    for(int lane = 0; lane < 3; lane++)
    {
      auto& clip = f.sound(lane, 0, 3000);
      p.clips.push_back({clip.id(), clip.placement(), {}});
      p.played.push_back({.clip = lane, .lane = clip.lane(), .length = samples(1000)});
    }
    p.lanes = l.lanes();
    const auto res = Launcher::writePerformance(l, p);
    REQUIRE(res.size() == 3);
    const auto rect = [](const Process::ProcessModel& p) {
      return QRectF{p.position(), Scenario::nodeFootprint(p)};
    };
    for(std::size_t i = 0; i < res.size(); i++)
    {
      const auto node = rect(*res[i]);
      if(i > 0)
      {
        const auto before = rect(*res[i - 1]);
        CHECK(node.left() == before.left());
        CHECK(node.top() > before.bottom());
        CHECK(node.top() < before.bottom() + 100.);
      }
      for(const auto& p : itv.processes)
        if(&p != res[i])
          CHECK_FALSE(node.intersects(rect(p)));
    }
  });
}

TEST_CASE("Records go in the track of their lane when it has room", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    const auto record = [&](Launcher::Model& to, int64_t at) {
      Launcher::Performance p;
      p.lanes = to.lanes();
      p.origin = samples(at);
      const auto& clip = *to.clips.begin();
      p.clips.push_back({clip.id(), clip.placement(), {}});
      p.played.push_back({.clip = 0, .lane = clip.lane(), .length = samples(1000)});
      const auto res = Launcher::writePerformance(to, p);
      REQUIRE(res.size() == 1);
      return res[0];
    };
    CHECK(!f.json().contains("\"Track\""));
    const auto empty = f.json();
    const auto first = record(l, 0)->id();
    f.doc->commandStack().undo();
    CHECK(same(f.json(), empty));
    f.doc->commandStack().redo();
    REQUIRE(f.tracks().size() == 1);
    const auto id = f.tracks()[0]->id();
    CHECK(first == id);

    const auto one = f.json();
    CHECK(record(l, 1000)->id() == id);
    CHECK(f.tracks()[0]->clips.size() == 2);
    const auto two = f.json();
    f.doc->commandStack().undo();
    CHECK(same(f.json(), one));
    f.doc->commandStack().redo();
    CHECK(same(f.json(), two));

    SECTION("over what is there: a new one, which is then the one of the lane")
    {
      f.audioOut(l.lanes()[0].id).setGain(0.5);
      const auto other = record(l, 1500);
      CHECK(audioOut(*other).gain() == 0.5);
      // What the user did with the first one is left
      CHECK(audioOut(*f.tracks()[0]).gain() == 1.);
      CHECK(other->id() != id);
      CHECK(record(l, 5000) == other);
      CHECK(f.tracks().size() == 2);
    }
    SECTION("whatever its name")
    {
      f.tracks()[0]->metadata().setName("Take");
      CHECK(record(l, 5000)->id() == id);
    }
    SECTION("saved")
    {
      for(auto doc : {score::test::reload_via_json(f.app, *f.doc),
                      score::test::reload_via_bytes(f.app, *f.doc)})
        CHECK(record(*Fixture::find(*doc), 5000)->id() == id);
    }
    SECTION("deleted, and its number given again")
    {
      auto& itv = score::test::base_interval(*f.doc);
      CommandDispatcher<> stack{f.ctx.commandStack};
      stack.submit(new Scenario::Command::RemoveProcessFromInterval{itv, id});
      auto other = score::test::add_process(
          *f.doc, score::uuids::toByteArray(Metadata<ConcreteKey_k, Track::Model>::get().impl()), {});
      REQUIRE(other);
      CHECK(other->id() == id);
      CHECK(record(l, 5000) != other);
    }
    SECTION("copied to tracks")
    {
      f.macro([&](auto& m) {
        const auto res = Launcher::toTracks(
            m, score::test::base_interval(*f.doc), copied({&a}), samples(5000), &l);
        REQUIRE(res.size() == 1);
        CHECK(res[0]->id() == id);
      });
    }
    SECTION("copied to tracks, with the cables between lanes")
    {
      auto& b = f.sound(1, 0, 9000);
      const auto in = [&](const auto& clip) -> Process::ProcessModel& {
        Process::ProcessModel* p{};
        f.macro([&](auto& m) {
          p = m.createProcessInNewSlot(
              clip.content(), Metadata<ConcreteKey_k, Media::Merger::Model>::get(), {});
        });
        REQUIRE(p);
        return *p;
      };
      auto& source = in(a);
      auto& sink = in(b);
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *source.outlets()[0], *sink.inlets()[0]});
      const auto before = f.json();
      f.macro([&](auto& m) {
        const auto res = Launcher::toTracks(
            m, score::test::base_interval(*f.doc), copied({&a, &b}), samples(50000),
            nullptr);
        REQUIRE(res.size() == 2);
        const auto merger = [](const Track::Model& t) -> const Process::ProcessModel* {
          for(auto& p : t.clips.begin()->content().processes)
            if(p.concreteKey() == Metadata<ConcreteKey_k, Media::Merger::Model>::get())
              return &p;
          return nullptr;
        };
        const auto from = merger(*res[0]), to = merger(*res[1]);
        REQUIRE(from);
        REQUIRE(to);
        const auto cabled = [&](const Process::Outlet& o, const Process::Port& sink) {
          return ossia::any_of(o.cables(), [&](const auto& c) {
            return &c.find(f.ctx).sink().find(f.ctx) == &sink;
          });
        };
        CHECK(from->outlets()[0]->cables().size() == source.outlets()[0]->cables().size());
        CHECK(to->outlets()[0]->cables().size() == sink.outlets()[0]->cables().size());
        CHECK(cabled(*from->outlets()[0], *to->inlets()[0]));
      });
      f.doc->commandStack().undo();
      CHECK(f.json() == before);
    }
    SECTION("a copy of the lane has its own")
    {
      f.macro([&](auto& m) {
        EditBuilder e{f.ctx};
        Launcher::duplicateLane(e, l, l.lanes()[0].id);
        Launcher::removeLane(e, l, l.lanes()[0].id);
        m.submit(new Command::EditLanes{e.finish()});
      });
      CHECK(record(l, 5000)->id() != id);
    }
  });
}

TEST_CASE("Launchers and what they record have the outlets of the clips", "[launcher][record]")
{
  inApp([](Fixture& f) {
    using Process::PortType;
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    const auto before = f.json();
    f.macro([&](auto& m) {
      REQUIRE(m.createProcessInNewSlot(
          a.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      forwardOutlets(m, a.content());
    });
    REQUIRE(l.outlets().size() == 2);
    CHECK(l.outlets()[1]->type() == PortType::Midi);
    CHECK(l.outlets()[1]->name() == l.outlets()[0]->name() + " MIDI");
    CHECK(l.outlets()[1]->propagate());
    f.doc->commandStack().undo();
    CHECK(same(f.json(), before));
    f.doc->commandStack().redo();

    l.outlets()[1]->setAddress(
        *State::parseAddressAccessor(QStringLiteral("midi:/out")));
    const auto written = f.json();
    Launcher::Performance p;
    p.lanes = l.lanes();
    const auto& clip = *l.clips.begin();
    p.clips.push_back({clip.id(), clip.placement(), {}});
    p.played.push_back({.clip = 0, .lane = clip.lane(), .length = samples(1000)});
    const auto res = Launcher::writePerformance(l, p);
    REQUIRE(res.size() == 1);
    REQUIRE(res[0]->outlets().size() == 2);
    CHECK(res[0]->outlets()[1]->type() == PortType::Midi);
    CHECK(res[0]->outlets()[1]->address() == l.outlets()[1]->address());
    f.doc->commandStack().undo();
    CHECK(same(f.json(), written));
  });
}

TEST_CASE("A short loop is recorded as one clip, which plays the same", "[launcher][record][loop]")
{
  inApp([](Fixture& f) {
    const int loop = GENERATE(1, 10, 100, 300);
    CAPTURE(loop);
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    auto placed = a.placement();
    placed.settings.contentStart = samples(1000);
    placed.settings.length = samples(loop);
    {
      EditBuilder e{f.ctx};
      e.place(a, placed);
      f.submit<Command::EditClips>(e);
    }
    const auto before = f.json();
    Launcher::Performance p;
    p.lanes = l.lanes();
    p.clips.push_back({a.id(), a.placement(), {}});
    p.played.push_back(
        {.clip = 0, .lane = a.lane(), .start = samples(500), .length = samples(20000)});
    REQUIRE(Launcher::writePerformance(l, p).size() == 1);
    f.doc->commandStack().undo();
    CHECK(same(f.json(), before));
    f.doc->commandStack().redo();
    REQUIRE(f.tracks().size() == 1);
    // Above 5 ms, one for each pass
    CHECK(f.tracks()[0]->clips.size() == (loop < 240 ? 1 : 20000 / loop + 1));
    CHECK(a.clip().contentDuration() == samples(9000));

    score::test::OfflinePlayback play{*f.doc};
    const auto out = play.play(50);
    int64_t wrong = -1;
    for(int i = 0; i < 20000 && wrong < 0; i++)
      if(position(out[500 + i]) != 1000 + i % loop)
        wrong = i;
    CHECK(wrong == -1);
    CHECK(position(out[20500]) == -1);
  });
}

TEST_CASE("The speed of a clip counts in what its window repeats", "[launcher][record][loop]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 4000);
    a.content().duration.setSpeed(0.5);
    Launcher::Performance p;
    p.lanes = l.lanes();
    p.clips.push_back({a.id(), a.placement(), {}});
    p.played.push_back(
        {.clip = 0, .lane = a.lane(), .start = samples(500), .length = samples(10000)});
    REQUIRE(a.clip().settings().length == samples(4000));
    REQUIRE(Launcher::writePerformance(l, p).size() == 1);
    const auto clips = f.tracks()[0]->clipsByDate();
    REQUIRE(clips.size() == 3);
    for(int i = 0; i < 3; i++)
    {
      CHECK(clips[i]->start() == samples(500 + 4000 * i));
      CHECK(clips[i]->clip().settings().contentStart == TimeVal::zero());
    }
    f.doc->commandStack().undo();

    // All of the content in half of its time
    a.content().duration.setSpeed(2.);
    p.clips[0].placement.settings.length = samples(2000);
    REQUIRE(Launcher::writePerformance(l, p).size() == 1);
    CHECK(f.tracks()[0]->clips.size() == 1);
  });
}

TEST_CASE("A clip with its own loop is recorded as one clip", "[launcher][record][loop]")
{
  inApp([](Fixture& f) {
    const int begun = GENERATE(0, 700, 1600);
    CAPTURE(begun);
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    auto placed = a.placement();
    placed.settings.contentStart = samples(200);
    placed.settings.end = EndMode::Loop;
    a.clip().setLoop(placed.settings, {samples(1000), samples(1500)});
    // Until it plays again
    CHECK(placed.settings.length == samples(1300));
    {
      EditBuilder e{f.ctx};
      e.place(a, placed);
      f.submit<Command::SetClipsLoop>(e);
    }
    Launcher::Performance p;
    p.lanes = l.lanes();
    p.clips.push_back({a.id(), a.placement(), {}});
    p.played.push_back(
        {.clip = 0,
         .lane = a.lane(),
         .start = samples(500),
         .length = samples(20000),
         .position = samples(begun)});
    REQUIRE(Launcher::writePerformance(l, p).size() == 1);
    REQUIRE(f.tracks().size() == 1);
    REQUIRE(f.tracks()[0]->clips.size() == 1);
    CHECK(f.tracks()[0]->clips.begin()->clip().loop() == a.clip().loop());

    score::test::OfflinePlayback play{*f.doc};
    const auto out = play.play(50);
    int64_t wrong = -1;
    for(int i = 0; i < 20000 && wrong < 0; i++)
    {
      const int in = 200 + begun + i;
      if(position(out[500 + i]) != (in < 1500 ? in : 1000 + (in - 1500) % 500))
        wrong = i;
    }
    CHECK(wrong == -1);
  });
}

TEST_CASE("Launching loops of a few samples allocates nothing", "[launcher][execution][alloc][loop]")
{
  inApp([](Fixture& f) {
    const int loop = GENERATE(1, 10, 100);
    CAPTURE(loop);
    auto& a = f.sound(0, 0, 9000);
    auto placed = a.placement();
    placed.settings.length = samples(loop);
    EditBuilder e{f.ctx};
    e.place(a, placed);
    f.submit<Command::EditClips>(e);
    // Not only sounds: the content is run again for each pass
    Scenario::Command::AddOnlyProcessToInterval add{
        a.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
    add.redo(a.content(), f.ctx);

    f.now();
    score::test::OfflinePlayback p{*f.doc};
    Launcher::launchScene(f.launcher, a.scene());
    p.play(20);
    int allocations = 0;
    p.asAudio([&] {
      alloc_counter::scope count;
      for(int i = 0; i < 20; i++)
        p.tick();
      allocations = count.allocations();
    });
    CHECK(allocations == 0);
    const auto out = p.play(4);
    int wrong = 0;
    for(std::size_t i = 1; i < out.size(); i++)
      wrong += position(out[i]) != (position(out[i - 1]) + 1) % loop;
    CHECK(wrong == 0);
  });
}

TEST_CASE("A record in a copied interval goes in the track of the copy", "[launcher][record]")
{
  inApp([](Fixture& f) {
    CommandDispatcher<> stack{f.ctx.commandStack};
    auto& scenar = score::test::base_scenario(*f.doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(9000), 0.3, false};
    const auto id = create->createdInterval();
    stack.submit(create);
    auto& itv = scenar.interval(id);
    stack.submit(new Scenario::Command::AddScene{itv, "Verse"});
    Scenario::Command::AddOnlyProcessToInterval add{
        itv, Metadata<ConcreteKey_k, Launcher::Model>::get(), QString{}, QPointF{}};
    auto& l = static_cast<Launcher::Model&>(add.redo(itv, f.ctx));
    f.macro([&](auto& m) { Launcher::addEmptyClip(m, l, {0, 0}); });
    const auto record = [&](const Launcher::Model& to, int64_t at) {
      const auto& clip = *to.clips.begin();
      const auto res = Launcher::writePerformance(
          to, {.clips = {{clip.id(), clip.placement(), {}}},
               .played = {{.clip = 0, .lane = clip.lane(), .length = samples(1000)}},
               .lanes = to.lanes(),
               .origin = samples(at)});
      REQUIRE(res.size() == 1);
      return res[0];
    };
    const auto track = record(l, 0);
    auto dup = new Scenario::Command::DuplicateInterval{scenar, itv};
    const auto copyId = dup->createdId();
    stack.submit(dup);
    auto& copy = scenar.interval(copyId);
    for(auto& p : copy.processes)
      if(auto l2 = qobject_cast<Launcher::Model*>(&p))
      {
        CHECK(record(*l2, 5000)->parent() == &copy);
        break;
      }
    CHECK(copy.processes.size() == 2);
    CHECK(track->clips.size() == 1);
    CHECK(record(l, 5000) == track);
  });
}

TEST_CASE("What a lane played is written although it was removed", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 9000);
    auto& b = f.sound(1, 0, 9000);
    f.sound(2, 0, 9000);
    const auto name = l.lanes()[1].name;
    {
      score::test::OfflinePlayback p{*f.doc};
      l.setRecording(true);
      Launcher::launch(l, {.clip = a.id()});
      Launcher::launch(l, {.clip = b.id()});
      p.play(4);
      f.macro([&](auto& m) {
        EditBuilder e{f.ctx};
        Launcher::removeLane(e, l, l.lanes()[1].id);
        m.submit(new Command::EditLanes{e.finish()});
      });
      p.play(2);
      l.setRecording(false);
      p.play(1);
      gui(*f.doc);
    }
    QApplication::processEvents();
    const auto tracks = f.tracks();
    REQUIRE(tracks.size() == 2);
    CHECK(tracks[0]->clipsByDate()[0]->clip().settings().length == samples(6 * 512));
    CHECK(tracks[1]->clipsByDate()[0]->clip().settings().length == samples(4 * 512));
    CHECK(tracks[1]->metadata().getName() == name);
  });
}

TEST_CASE("Copies follow each other, not what they come from", "[launcher][copy]")
{
  inApp([](Fixture& f) {
    using namespace Launcher;
    auto& l = f.launcher;
    f.sound(0, 0, 1000);
    f.sound(0, 1, 1000);
    f.sound(0, 2, 1000);
    std::vector<Id<LauncherClip>> ids;
    for(auto c : byId(l))
      ids.push_back(c->id());
    const auto clip = [&](int i) { return &l.clips.at(ids[i]); };
    const auto link = [&](int from, int to) {
      EditBuilder e{f.ctx};
      auto p = clip(from)->placement();
      p.launch.follow.kind = FollowKind::Clip;
      p.launch.follow.clip = ids[to];
      e.place(*clip(from), p);
      f.submit<Command::TrimClips>(e);
    };
    link(0, 1);
    link(1, 0);
    link(2, 0);
    const auto follow = [&](const Id<LauncherClip>& id) {
      return l.clips.at(id).launch().follow;
    };
    const auto json = f.json();

    SECTION("a lane")
    {
      f.macro([&](auto& m) {
        EditBuilder e{f.ctx};
        duplicateLane(e, l, l.lanes()[0].id);
        m.submit(new Command::EditLanes{e.finish()});
      });
      REQUIRE(l.clips.size() == 6);
      const auto lane = l.lanes()[1].id;
      const auto a = l.at(lane, l.rows()[0].scene), b = l.at(lane, l.rows()[1].scene),
                 c = l.at(lane, l.rows()[2].scene);
      CHECK(a->launch().follow.clip == b->id());
      CHECK(b->launch().follow.clip == a->id());
      CHECK(c->launch().follow.clip == a->id());
      CHECK(follow(ids[0]).clip == ids[1]);
    }
    SECTION("pasted")
    {
      CellIds n;
      f.macro([&](auto& m) { n = pasteAt(m, l, copied({clip(0), clip(1)}), {1, 0}); });
      REQUIRE(n.size() == 2);
      CHECK(follow(n[0]).clip == n[1]);
      CHECK(follow(n[1]).clip == n[0]);
    }
    SECTION("pasted without the one it follows")
    {
      CellIds n;
      f.macro([&](auto& m) { n = pasteAt(m, l, copied({clip(2)}), {1, 0}); });
      REQUIRE(n.size() == 1);
      CHECK(!follow(n[0]).clip);
      CHECK((follow(n[0]).kind == FollowKind::None));
    }
    SECTION("removed, then another with the same number")
    {
      f.macro([&](auto& m) {
        EditBuilder e{f.ctx};
        e.remove(*clip(0));
        m.submit(new Command::RemoveClips{e.finish()});
      });
      CHECK(!follow(ids[1]).clip);
      CHECK((follow(ids[1]).kind == FollowKind::None));
      CHECK(!follow(ids[2]).clip);
    }
    f.doc->commandStack().undo();
    CHECK(same(f.json(), json));
  });
}

TEST_CASE("What plays when the transport stops is written up to there", "[launcher][record]")
{
  inApp([](Fixture& f) {
    auto& a = f.sound(0, 0, 9000);
    auto& b = f.sound(1, 0, 9000);
    b.metadata().setColor(score::ColorRef{&score::Skin::Warn2});
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      f.launcher.setRecording(true);
      Launcher::launch(f.launcher, {.clip = a.id()});
      p.play(4);
      Launcher::launch(f.launcher, {.clip = b.id()});
      p.play(2);
    }
    QApplication::processEvents();
    const auto tracks = f.tracks();
    REQUIRE(tracks.size() == 2);
    const auto first = tracks[0]->clipsByDate(), second = tracks[1]->clipsByDate();
    REQUIRE(first.size() == 1);
    REQUIRE(second.size() == 1);
    CHECK(first[0]->clip().settings().length == samples(6 * 512));
    CHECK(second[0]->start() == samples(5 * 512));
    CHECK(second[0]->clip().settings().length == samples(2 * 512));

    // As in the grid
    const auto& lanes = f.launcher.lanes();
    for(int i = 0; i < 2; i++)
    {
      CHECK(tracks[i]->metadata().getName() == lanes[i].name);
      CHECK(tracks[i]->metadata().getColor() == lanes[i].color);
    }
    CHECK(first[0]->metadata().getColor() == lanes[0].color);
    CHECK(second[0]->metadata().getColor() == score::ColorRef{&score::Skin::Warn2});
  });
}

TEST_CASE("Launching starts the score, and it is closed while it plays", "[launcher][execution]")
{
  inApp([](Fixture& f) {
    for(int lane = 0; lane < 4; lane++)
      for(int row = 0; row < 2; row++)
        f.sound(lane, row, 9000);
    f.now();
    auto& l = f.launcher;
    auto& plug = f.ctx.plugin<Execution::DocumentPlugin>();
    const auto status = [&](int lane) { return l.status(l.lanes()[lane].id); };
    REQUIRE(!plug.isPlaying());

    // What is asked before it plays is not lost.
    Launcher::launchScene(l, l.rows()[1].scene);
    CHECK(score::test::spin_until([&] { return plug.isPlaying(); }));
    CHECK(score::test::spin_until([&] { return status(3).playing.has_value(); }));
    CHECK(l.clips.at(*status(3).playing).scene() == l.rows()[1].scene);
    l.setRecording(true);
    Launcher::launchScene(l, l.rows()[0].scene);
    score::test::spin(100);

    auto& ctx = score::GUIAppContext();
    ctx.docManager.forceCloseDocument(ctx, *f.doc);
    score::test::spin(200);
  });
}

namespace
{
void addMidi(Fixture& f, LauncherClip& c)
{
  f.macro([&](auto& m) {
    REQUIRE(m.createProcessInNewSlot(
        c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
    forwardOutlets(m, c.content());
  });
}

std::vector<std::string> outletNames(const Launcher::Model& l)
{
  std::vector<std::string> res;
  for(auto o : l.outlets())
    res.push_back(o->name().toStdString());
  return res;
}

using Names = std::vector<std::string>;

void renameLane(Fixture& f, int lane, const char* name)
{
  EditBuilder e{f.ctx};
  Launcher::changeLane(
      e, f.launcher, f.launcher.lanes()[lane].id, [&](Lane& l) { l.name = name; });
  f.submit<Command::EditLanes>(e);
}

Process::Cable& cableTo(
    score::Document& doc, const Process::Outlet& from, const Process::Inlet& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  const auto id = getStrongId(model.cables);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, id, Process::CableType::ImmediateGlutton, from, to});
  return model.cables.at(id);
}

Process::ProcessModel& merger(score::Document& doc)
{
  auto res = score::test::add_process(
      doc,
      score::uuids::toByteArray(
          Metadata<ConcreteKey_k, Media::Merger::Model>::get().impl()),
      {});
  REQUIRE(res);
  return *res;
}

//! Undone and redone: the same document, to the byte.
void undoRedo(Fixture& f, const QByteArray& before)
{
  const auto after = f.json();
  f.doc->commandStack().undo();
  CHECK(same(f.json(), before));
  f.doc->commandStack().redo();
  CHECK(same(f.json(), after));
}
}

TEST_CASE("A lane has an outlet for each type of what it plays", "[launcher][outlets]")
{
  inApp([](Fixture& f) {
    using Process::PortType;
    auto& l = f.launcher;
    CHECK(l.outlets().empty());
    f.macro([&](auto& m) { Launcher::addEmptyClip(m, l, {1, 0}); });
    CHECK(l.outlets().empty());

    auto before = f.json();
    const auto a = f.sound(1, 1, 1000).id();
    undoRedo(f, before);
    REQUIRE(l.outlets().size() == 1);
    CHECK(l.outlets()[0]->type() == PortType::Audio);
    CHECK(l.outlets()[0]->propagate());
    CHECK(l.lanePorts().laneOf(*l.outlets()[0]) == l.lanes()[1].id);

    renameLane(f, 0, "Bass");
    renameLane(f, 1, "Drums");
    f.sound(1, 2, 1000);
    CHECK(outletNames(l) == Names{"Drums"});

    // Listed by lane, then audio first
    f.sound(0, 1, 1000);
    CHECK(outletNames(l) == Names{"Bass", "Drums"});
    before = f.json();
    addMidi(f, l.clips.at(a));
    undoRedo(f, before);
    CHECK(outletNames(l) == Names{"Bass", "Drums", "Drums MIDI"});

    SECTION("renamed with the lane, but for those which have their own name")
    {
      l.outlets()[2]->setName("Notes");
      l.outlets()[0]->setName("Sub");
      before = f.json();
      renameLane(f, 1, "Perc");
      undoRedo(f, before);
      renameLane(f, 0, "Low");
      CHECK(outletNames(l) == Names{"Sub", "Perc", "Notes"});
    }
    SECTION("they stay without clips")
    {
      EditBuilder e{f.ctx};
      for(auto& c : l.clips)
        e.remove(c);
      f.submit<Command::RemoveClips>(e);
      CHECK(l.clips.empty());
      CHECK(l.outlets().size() == 3);
    }
    SECTION("a clip moved to another lane")
    {
      before = f.json();
      f.macro([&](auto& m) {
        Launcher::moveClips(m, l, {&l.clips.at(a)}, {1, 0}, false);
      });
      undoRedo(f, before);
      REQUIRE(l.lanes().size() == 3);
      REQUIRE(l.outlets().size() == 5);
      const auto lane = l.lanes()[2].id;
      CHECK(l.outlets()[3] == l.lanePorts().find(lane, PortType::Audio));
      CHECK(l.outlets()[4] == l.lanePorts().find(lane, PortType::Midi));
    }
    SECTION("one asked for, and removed")
    {
      before = f.json();
      auto cmd = l.userPorts()->makeAdd(false, PortType::Midi, "Mine");
      REQUIRE(cmd);
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
      undoRedo(f, before);
      CHECK(outletNames(l) == Names{"Bass", "Mine", "Drums", "Drums MIDI"});
      CHECK(!l.userPorts()->canAdd(false, PortType::Midi));
      const auto with = f.json();
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          l.userPorts()->makeRemove(*l.outlets()[1]));
      undoRedo(f, with);
      CHECK(outletNames(l) == Names{"Bass", "Drums", "Drums MIDI"});
    }
    SECTION("saved")
    {
      for(auto doc : {score::test::reload_via_json(f.app, *f.doc),
                      score::test::reload_via_bytes(f.app, *f.doc)})
      {
        REQUIRE(doc);
        auto l2 = Fixture::find(*doc);
        REQUIRE(l2);
        CHECK(outletNames(*l2) == outletNames(l));
        for(std::size_t i = 0; i < l.outlets().size(); i++)
        {
          CHECK(l2->outlets()[i]->id() == l.outlets()[i]->id());
          CHECK(
              l2->lanePorts().laneOf(*l2->outlets()[i])
              == l.lanePorts().laneOf(*l.outlets()[i]));
        }
      }
    }
    SECTION("as a preset")
    {
      auto other = score::test::new_document(f.app);
      auto& l2 = Fixture::add(*other);
      const auto preset = static_cast<Process::ProcessModel&>(l).savePreset();
      REQUIRE(Process::loadPreset(l2, preset, other->context()));
      CHECK(outletNames(l2) == outletNames(l));
      other->commandStack().undo();
      CHECK(l2.outlets().empty());
    }
  });
}

TEST_CASE("The outlets of a lane go where it goes", "[launcher][outlets]")
{
  inApp([](Fixture& f) {
    using Process::PortType;
    auto& l = f.launcher;
    for(int i = 0; i < 3; i++)
      f.sound(i, 0, 1000);
    renameLane(f, 0, "A");
    renameLane(f, 1, "B");
    renameLane(f, 2, "C");
    addMidi(f, *l.at(l.lanes()[1].id, l.rows()[0].scene));
    REQUIRE(outletNames(l) == Names{"A", "B", "B MIDI", "C"});

    auto& outside = merger(*f.doc);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
    const auto lane = l.lanes()[1].id;
    auto& out = f.audioOut(lane);
    cableTo(*f.doc, out, *outside.inlets()[0]);
    out.setGain(0.5);
    out.setPan({0.25, 0.75});
    out.setAddress(*State::parseAddressAccessor(QStringLiteral("audio:/out/main")));
    l.outlets()[2]->setPropagate(false);
    const auto before = f.json();

    SECTION("moved")
    {
      EditBuilder e{f.ctx};
      Launcher::moveLane(e, l, lane, 0);
      f.submit<Command::EditLanes>(e);
      undoRedo(f, before);
      CHECK(outletNames(l) == Names{"B", "B MIDI", "A", "C"});
      CHECK(&f.audioOut(lane) == &out);
      CHECK(out.cables().size() == 1);
    }
    SECTION("removed")
    {
      EditBuilder e{f.ctx};
      Launcher::removeLane(e, l, lane);
      f.submit<Command::EditLanes>(e);
      CHECK(outletNames(l) == Names{"A", "C"});
      CHECK(model.cables.empty());
      CHECK(outside.inlets()[0]->cables().empty());
      undoRedo(f, before);
      f.doc->commandStack().undo();

      auto& back = f.audioOut(lane);
      CHECK(back.gain() == 0.5);
      CHECK(back.pan() == ossia::pan_weight{0.25, 0.75});
      CHECK(back.address().address.isSet());
      CHECK(!back.propagate());
      CHECK(!l.outlets()[2]->propagate());
      REQUIRE(back.cables().size() == 1);
      CHECK(&back.cables()[0].find(f.ctx).source().find(f.ctx) == &back);
      CHECK(outside.inlets()[0]->cables().size() == 1);
    }
    SECTION("duplicated")
    {
      EditBuilder e{f.ctx};
      const auto id = Launcher::duplicateLane(e, l, lane);
      f.submit<Command::EditLanes>(e);
      undoRedo(f, before);
      REQUIRE(l.outlets().size() == 6);
      auto& copy = f.audioOut(id);
      CHECK(copy.gain() == 0.5);
      CHECK(copy.address() == out.address());
      CHECK(!copy.propagate());
      REQUIRE(copy.cables().size() == 1);
      CHECK(&copy.cables()[0].find(f.ctx).source().find(f.ctx) == &copy);
      CHECK(!l.lanePorts().find(id, PortType::Midi)->propagate());
      CHECK(score::test::cables_outside(model, f.ctx) == 2);
      CHECK(outside.inlets()[0]->cables().size() == 2);
    }
    SECTION("the clips pasted elsewhere")
    {
      auto other = score::test::new_document(f.app);
      auto& l2 = Fixture::add(*other);
      const auto empty = score::test::save_as_json(*other);
      JSONReader r;
      copyCells(r, byId(l));
      const auto copy = readJson(r.toByteArray());
      {
        Scenario::Command::Macro m{new Command::EditLauncher, other->context()};
        Launcher::pasteByName(m, l2, copy);
        m.commit();
      }
      CHECK(outletNames(l2) == Names{"A", "B", "B MIDI", "C"});
      other->commandStack().undo();
      CHECK(same(score::test::save_as_json(*other), empty));
    }
  });
}

TEST_CASE("A copied launcher has the outlets of the first one", "[launcher][outlets]")
{
  inApp([](Fixture& f) {
    CommandDispatcher<> stack{f.ctx.commandStack};
    auto& scenar = score::test::base_scenario(*f.doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
    const auto id = create->createdInterval();
    stack.submit(create);
    auto& itv = scenar.interval(id);
    auto add = [&](const UuidKey<Process::ProcessModel>& key) -> Process::ProcessModel& {
      auto cmd = new Scenario::Command::AddOnlyProcessToInterval{itv, key, {}, QPointF{}};
      const auto proc = cmd->processId();
      stack.submit(cmd);
      return itv.processes.at(proc);
    };
    auto& l = static_cast<Launcher::Model&>(
        add(Metadata<ConcreteKey_k, Launcher::Model>::get()));
    for(int i = 0; i < 2; i++)
      f.macro([&](auto& m) {
        Launcher::Grid grid{m, l};
        const auto [lane, scene] = grid.cell({i, 0});
        grid.edit.create(
            l, lane, scene, samples(1000), [&](LauncherClip& c) { f.addSound(c); });
        m.submit(new Command::AddClips{grid.edit.finish()});
      });
    REQUIRE(l.outlets().size() == 2);
    l.outlets()[1]->setPropagate(false);

    const auto before = f.json();
    auto dup = new Scenario::Command::DuplicateInterval{scenar, itv};
    const auto copyId = dup->createdId();
    stack.submit(dup);
    for(auto& p : scenar.interval(copyId).processes)
      if(auto l2 = qobject_cast<Launcher::Model*>(&p))
      {
        CHECK(outletNames(*l2) == outletNames(l));
        REQUIRE(l2->outlets().size() == 2);
        for(std::size_t i = 0; i < 2; i++)
        {
          CHECK(l2->lanePorts().laneOf(*l2->outlets()[i]) == l2->lanes()[i].id);
          CHECK(l2->outlets()[i]->propagate() == l.outlets()[i]->propagate());
        }
      }
    f.doc->commandStack().undo();
    CHECK(same(f.json(), before));
  });
}

TEST_CASE("Each lane is heard on its outlet", "[launcher][outlets][execution]")
{
  inApp([](Fixture& f) {
    using score::test::Played;
    auto& l = f.launcher;
    f.now();
    std::vector<LauncherClip*> clips;
    for(int i = 0; i < 3; i++)
      clips.push_back(&f.sound(i, 0, 3000 + 1000 * i));
    REQUIRE(l.outlets().size() == 3);

    Played play{*f.doc};
    std::vector<std::shared_ptr<score::test::probe_node>> lanes;
    for(auto o : l.outlets())
      lanes.push_back(play.probe(*o));
    auto all = play.probe(play.base_node(), play.base_out(ossia::audio_port::which));
    play.buffers(2);
    for(auto c : clips)
    {
      Launcher::launch(l, {.clip = c->id()});
      play.sync();
      play.buffers(3);
    }
    play.buffers(20);

    // The one of lane i started after 2 + 3 * i buffers, and loops.
    const int64_t frames = 31 * Played::buffer;
    int wrong[3]{}, sum = 0;
    for(int64_t n = 0; n < frames; n++)
    {
      double expected = 0.;
      for(int i = 0; i < 3; i++)
      {
        const int64_t at = n - (2 + 3 * i) * Played::buffer;
        const double v = at < 0 ? 0. : value(at % (3000 + 1000 * i));
        wrong[i] += lanes[i]->samples[n] != v;
        expected += v;
      }
      sum += std::abs(all->samples[n] - expected) > 1e-12;
    }
    CHECK(wrong[0] == 0);
    CHECK(wrong[1] == 0);
    CHECK(wrong[2] == 0);
    CHECK(sum == 0);

    // A lane without clips costs nothing.
    const auto nodes = play.graph().get_nodes().size();
    {
      EditBuilder e{f.ctx};
      Launcher::addLane(e, l);
      f.submit<Command::EditLanes>(e);
    }
    play.sync();
    CHECK(play.graph().get_nodes().size() == nodes);

    // What does not propagate leaves the sum, the rest stays.
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Process::SetPropagate{*l.outlets()[1], false});
    static_cast<Process::AudioOutlet*>(l.outlets()[2])->setGain(0.5);
    play.sync();
    play.buffers(20);
    sum = 0;
    int silent = 0;
    for(int64_t n = frames + 2 * Played::buffer; n < 51 * Played::buffer; n++)
    {
      const auto at = [&](int i) {
        return double(value((n - (2 + 3 * i) * Played::buffer) % (3000 + 1000 * i)));
      };
      sum += std::abs(all->samples[n] - (at(0) + 0.5 * at(2))) > 1e-12;
      silent += lanes[1]->samples[n] != at(1);
    }
    CHECK(sum == 0);
    CHECK(silent == 0);
  });
}

TEST_CASE("Lanes come, move and go while the others play", "[launcher][outlets][execution]")
{
  inApp([](Fixture& f) {
    using score::test::Played;
    auto& l = f.launcher;
    f.now();
    auto& a = f.sound(0, 0, 4000);
    auto& outside = merger(*f.doc);

    Played play{*f.doc};
    auto first = play.probe(*l.outlets()[0]);
    auto all = play.probe(play.base_node(), play.base_out(ossia::audio_port::which));
    Launcher::launch(l, {.clip = a.id()});
    play.sync();
    play.buffers(5);

    // A new lane, cabled at once
    const auto b = f.sound(1, 0, 3000).id();
    const auto lane = l.clips.at(b).lane();
    play.sync();
    auto second = play.probe(f.audioOut(lane));
    auto far = play.probe(*outside.outlets()[0]);
    cableTo(*f.doc, f.audioOut(lane), *outside.inlets()[0]);
    play.sync();
    Launcher::launch(l, {.clip = b});
    play.sync();
    play.buffers(5);
    const auto heard = [&](const score::test::probe_node& p, int from, int to, int start,
                           int length) {
      int wrong = 0;
      for(int64_t n = from * Played::buffer; n < to * Played::buffer; n++)
        wrong += p.samples[n] != value((n - start * Played::buffer) % length);
      return wrong;
    };
    CHECK(heard(*second, 5, 10, 5, 3000) == 0);
    CHECK(heard(*far, 5, 10, 5, 3000) == 0);

    // First in the list
    {
      EditBuilder e{f.ctx};
      Launcher::moveLane(e, l, lane, 0);
      f.submit<Command::EditLanes>(e);
    }
    play.sync();
    play.buffers(5);
    CHECK(heard(*second, 10, 15, 5, 3000) == 0);
    CHECK(heard(*far, 10, 15, 5, 3000) == 0);

    // Removed, and back with its cable
    {
      EditBuilder e{f.ctx};
      Launcher::removeLane(e, l, lane);
      f.submit<Command::EditLanes>(e);
    }
    play.sync();
    play.buffers(5);
    CHECK(std::all_of(
        far->samples.begin() + 16 * Played::buffer, far->samples.end(),
        [](double v) { return v == 0.; }));
    f.doc->commandStack().undo();
    play.sync();
    Launcher::launch(l, {.clip = b});
    play.sync();
    play.buffers(5);
    CHECK(heard(*far, 20, 25, 20, 3000) == 0);

    // To the lane of the other one
    f.macro([&](auto& m) {
      Launcher::moveClips(m, l, {&l.clips.at(b)}, {1, 1}, false);
    });
    play.sync();
    play.buffers(3);
    Launcher::launch(l, {.clip = b});
    play.sync();
    play.buffers(5);
    CHECK(heard(*first, 28, 33, 28, 3000) == 0);
    CHECK(std::all_of(
        far->samples.begin() + 29 * Played::buffer, far->samples.end(),
        [](double v) { return v == 0.; }));

    // Nothing of this was heard in the first one.
    CHECK(heard(*first, 0, 28, 0, 4000) == 0);
    // The merger propagates in place of the lane which is cabled to it.
    int wrong = 0;
    for(std::size_t n = 0; n < all->samples.size(); n++)
    {
      const double apart = n < 5 * Played::buffer ? 0. : far->samples[n];
      wrong += std::abs(all->samples[n] - first->samples[n] - apart) > 1e-12;
    }
    CHECK(wrong == 0);
  });
}

TEST_CASE("The expression of a clip goes with its copies and its addresses", "[launcher][trigger]")
{
  inApp([](Fixture& f) {
    auto& l = f.launcher;
    f.sound(0, 0, 1000);
    auto& a = *l.clips.begin();
    {
      EditBuilder e{f.ctx};
      auto p = a.placement();
      p.launch.trigger = expression("{ %keys:/1/on/36% impulse }");
      p.launch.release = expression("{ %keys:/1/off/36% impulse }");
      e.place(a, p);
      f.submit<Command::SetClipsLaunch>(e);
    }
    const auto trigger = a.launch().trigger;
    const auto release = a.launch().release;
    REQUIRE_FALSE(trigger.empty());

    f.macro([&](auto& m) {
      const auto n = Launcher::pasteAt(m, l, copied({&a}), {1, 1});
      REQUIRE(n.size() == 1);
      CHECK(l.clips.at(n[0]).launch().trigger == trigger);
      CHECK(l.clips.at(n[0]).launch().release == release);
    });
    f.doc->commandStack().undo();

    const auto preset = static_cast<Process::ProcessModel&>(l).savePreset();
    auto other = score::test::new_document(f.app);
    auto& l2 = Fixture::add(*other);
    REQUIRE(Process::loadPreset(l2, preset, other->context()));
    REQUIRE(l2.clips.size() == 1);
    CHECK(l2.clips.begin()->launch().trigger == trigger);
    CHECK(l2.clips.begin()->launch().release == release);

    // Found and replaced, as in a sync
    const auto from = State::parseAddress("keys:/1").value();
    const auto to = State::parseAddress("pads:/2").value();
    const auto before = f.json();
    f.macro([&](Scenario::Command::Macro& m) {
      std::vector<QObject*> all{&a};
      m.findAndReplace(all, from, to);
    });
    CHECK(a.launch().trigger == expression("{ %pads:/2/on/36% impulse }"));
    CHECK(a.launch().release == expression("{ %pads:/2/off/36% impulse }"));
    f.doc->commandStack().undo();
    CHECK(same(f.json(), before));
  });
}

TEST_CASE("Muted clips stay silent between tracks and launchers", "[launcher][copy][mute]")
{
  inApp([](Fixture& f) {
    using score::test::Played;
    f.now();
    f.sound(0, 0, 3000);
    auto& muted = f.sound(1, 0, 4000);
    auto& root = score::test::base_interval(*f.doc);
    f.macro([&](auto& m) {
      Launcher::toTracks(m, root, copied({&muted}), TimeVal::zero(), nullptr);
    });
    REQUIRE(f.tracks().size() == 1);
    auto& track = *f.tracks()[0];
    auto& source = *track.clips.begin();
    {
      EditBuilder e{f.ctx};
      auto p = source.placement();
      p.muted = true;
      e.place(source, p);
      f.submit<Command::MuteClips>(e);
    }

    // On the clip of the second lane, then on another track
    {
      EditBuilder e{f.ctx};
      JSONReader r;
      copyClips(r, {&source}, TimeVal::zero());
      const auto cell
          = std::pair{f.launcher.lanes()[1].id, f.launcher.rows()[0].scene};
      loadCells(
          e, f.launcher, readJson(r.toByteArray()), [&](auto, auto&) { return cell; });
      f.submit<Command::AddClips>(e);
    }
    const auto there = f.launcher.at(f.launcher.lanes()[1].id, f.launcher.rows()[0].scene);
    REQUIRE(there);
    f.macro([&](auto& m) {
      Launcher::toTracks(m, root, copied({there}), samples(48000), nullptr);
    });
    int back = 0;
    for(auto t : f.tracks())
      for(auto& c : t->clips)
        if(&c != &source)
        {
          back++;
          CHECK(c.muted());
        }
    CHECK(back == 1);

    // What is launched there is not heard.
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{root, f.tracks()[0]->id()});
    Played play{*f.doc};
    auto lane = play.probe(*f.launcher.outlets()[1]);
    play.buffers(1);
    Launcher::launchScene(f.launcher, f.launcher.rows()[0].scene);
    play.sync();
    play.buffers(20);
    const auto loud = [](const auto& samples) {
      return std::ranges::count_if(samples, [](double v) { return v != 0.; });
    };
    CHECK(loud(lane->samples) == 0);
    CHECK(f.launcher.clips.size() == 2);
  });
}

TEST_CASE("A clip is muted and heard again while it plays", "[launcher][execution][mute]")
{
  inApp([](Fixture& f) {
    using score::test::Played;
    f.now();
    auto& clip = f.sound(0, 0, 3000);
    const auto mute = [&](bool b) {
      EditBuilder e{f.ctx};
      auto p = clip.placement();
      p.muted = b;
      e.place(clip, p);
      f.submit<Command::MuteClips>(e);
    };
    mute(true);

    // Saved, and not only while it is there
    CHECK(f.json().contains("\"Muted\":true"));
    {
      const auto l = Fixture::find(*score::test::reload_via_json(f.app, *f.doc));
      REQUIRE(l);
      CHECK(l->clips.begin()->muted());
    }
    f.app.docManager.setCurrentDocument(f.app, f.doc);

    Played play{*f.doc};
    auto lane = play.probe(*f.launcher.outlets()[0]);
    Launcher::launch(f.launcher, {.clip = clip.id()});
    play.sync();
    play.buffers(4);
    mute(false);
    play.sync();
    play.buffers(4);
    mute(true);
    play.sync();
    play.buffers(4);

    // At the place where it would have been
    int wrong = 0;
    for(int64_t n = 0; n < 12 * Played::buffer; n++)
    {
      const auto part = n / (4 * Played::buffer);
      wrong += lane->samples[n] != (part == 1 ? double(value(n % 3000)) : 0.);
    }
    CHECK(wrong == 0);
  });
}

TEST_CASE("A launch does nothing when the condition is false", "[launcher][execution][condition]")
{
  inApp([](Fixture& f) {
    f.now();
    auto& a = f.sound(0, 0, 1000);
    const auto heard = [&] {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(f.launcher, {.clip = a.id()});
      return ossia::any_of(p.play(4), [](float s) { return s != 0.f; });
    };
    CHECK(heard());
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Scenario::Command::SetCondition{
        a.clip().startEvent(), State::defaultFalseExpression()});
    CHECK(!heard());
    f.doc->commandStack().undo();
    CHECK(heard());
  });
}

TEST_CASE("Nothing follows a clip whose condition at the end is false", "[launcher][execution][condition]")
{
  inApp([](Fixture& f) {
    f.now();
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 1000);
    auto& b = f.sound(0, 1, 20000);
    EditBuilder e{f.ctx};
    auto place = a.placement();
    place.settings.end = EndMode::Stop;
    place.launch.follow.kind = FollowKind::Next;
    e.place(a, place);
    f.submit<Command::TrimClips>(e);

    const auto follows = [&] {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(l, {.clip = a.id()});
      return score::test::spin_until(
          [&] {
        p.play(1);
        const auto s = l.status(l.lanes()[0].id);
        return s.playing == b.id();
          },
          1000);
    };
    CHECK(follows());
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Scenario::Command::SetCondition{
        a.clip().endEvent(), State::defaultFalseExpression()});
    CHECK(!follows());
  });
}

TEST_CASE("The triggers of a clip of a launcher", "[launcher][execution][trigger]")
{
  inApp([](Fixture& f) {
    f.now();
    auto& l = f.launcher;
    auto& a = f.sound(0, 0, 1000);
    using fac = Scenario::Command::TriggerCommandFactory;
    const auto add = [&](const Scenario::TimeSyncModel& sync) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          f.ctx.app.interfaces<Scenario::Command::TriggerCommandFactoryList>().make(
              &fac::make_addTriggerCommand, sync));
    };
    const auto sounds = [](const std::vector<float>& v) {
      return ossia::any_of(v, [](float s) { return s != 0.f; });
    };
    const auto lane = l.lanes()[0].id;

    auto& start = a.clip().startTimeSync();
    add(start);
    start.setMusicalSync(0.);
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(l, {.clip = a.id()});
      CHECK(!sounds(p.play(4)));
      // Shown as a launch which waits
      CHECK(score::test::spin_until(
          [&] {
        p.play(1);
        return l.status(lane).waiting == a.id() && start.awaitingTrigger();
          },
          1000));
      start.triggeredByGui();
      CHECK(sounds(p.play(3)));
    }
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(l, {.clip = a.id()});
      CHECK(!sounds(p.play(4)));
      // It starts as soon as nothing is waited for anymore
      f.doc->commandStack().undo();
      CHECK(sounds(p.play(3)));
    }

    auto& end = a.clip().endTimeSync();
    add(end);
    end.setMusicalSync(0.);
    {
      score::test::OfflinePlayback p{*f.doc};
      p.play(1);
      Launcher::launch(l, {.clip = a.id()});
      p.play(8);
      const auto playing = [&](std::optional<Id<LauncherClip>> which) {
        return score::test::spin_until(
            [&] {
          p.play(1);
          return l.status(lane).playing == which;
            },
            1000);
      };
      CHECK(playing(a.id()));
      end.triggeredByGui();
      CHECK(playing(std::nullopt));
    }
  });
}

namespace
{
//! Of what starts in the middle of a sound: what is left of the buffer
constexpr int64_t fade_in = 256;

//! A clip of 3000 samples plays, then something else comes in its cell.
struct Replaced
{
  explicit Replaced(Fixture& f, int64_t length = 3000)
      : f{f}
      , first{(f.now(), f.sound(0, 0, length).id())}
      , p{*f.doc}
  {
    Launcher::launch(f.launcher, {.clip = first});
    play(5);
    CHECK(wrong(0, 1., length) == 0);
  }

  void play(int buffers)
  {
    const auto out = p.play(buffers);
    heard.insert(heard.end(), out.begin(), out.end());
    gui(*f.doc);
  }
  //! How many samples from there on are not those of the file, from this one on
  int wrong(int64_t from, double sign, int64_t length, int64_t start = 0) const
  {
    int res = 0;
    for(int64_t i = from + (start > 0 ? fade_in : 0); i < std::ssize(heard); i++)
      res += heard[i] != float(sign) * value((start + i - from) % length);
    return res;
  }
  //! Where the other sound starts, from there on
  int64_t change(int64_t from, bool positive) const
  {
    while(from < std::ssize(heard) && !(positive ? heard[from] > 0.f : heard[from] < 0.f))
      from++;
    // The first sample of a fade in is nothing
    return from - 1;
  }
  //! Neither one nor the other
  int silent(int64_t from) const
  {
    int res = 0;
    for(int64_t i = from; i < std::ssize(heard); i++)
      res += heard[i] == 0.f;
    return res;
  }
  std::optional<Id<LauncherClip>> playing() const
  {
    return f.launcher.status(f.launcher.lanes()[0].id).playing;
  }
  int64_t now() const { return std::ssize(heard); }
  //! What is in the lane is that sound, where it would be if it had been launched
  //! then. Once its fade in is over.
  void checkPlace(int64_t launched, double sign, int64_t length)
  {
    play(4);
    const auto from = now();
    play(6);
    int wrong = 0;
    for(int64_t i = from; i < now(); i++)
      wrong += heard[i] != float(sign) * value((i - launched) % length);
    CHECK(wrong == 0);
  }
  void checkSilent()
  {
    play(4);
    const auto from = now();
    play(6);
    CHECK(silent(from) == now() - from);
    CHECK(!playing());
  }

  Id<LauncherClip> drop(const QString& file)
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    Scenario::Command::Macro m{new Command::DropInLauncher, f.ctx};
    const auto ids = Launcher::drop(m, f.launcher, {0, 0}, mime);
    m.commit();
    REQUIRE(ids.size() == 1);
    return ids[0];
  }

  Fixture& f;
  Id<LauncherClip> first;
  score::test::OfflinePlayback p;
  std::vector<float> heard;
};
}

TEST_CASE("What is dropped on a clip that plays goes on from there", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    constexpr int length = 2 * rate;
    const auto other = writeRamp(f.dir, length, "other.wav", -1.f);
    Replaced r{f};
    auto& stack = f.doc->commandStack();
    // Where the first one was launched
    constexpr int64_t launched = 0;
    Id<LauncherClip> id;
    // Dropped, then it comes back, and the other one again
    for(const int step : {0, 1, 2, 3})
    {
      CAPTURE(step);
      const bool back = step % 2 == 1;
      const auto from = r.now();
      if(step == 0)
        id = r.drop(other);
      else
        back ? stack.undo() : stack.redo();
      REQUIRE(f.launcher.clips.size() == 1);
      r.play(1);
      CHECK(r.playing() == (back ? r.first : id));
      r.play(9);
      CHECK(r.playing() == (back ? r.first : id));

      const auto at = r.change(from, back);
      CHECK(at >= from);
      CHECK(at - from <= r.p.frames);
      const int64_t after = back ? 3000 : length;
      const auto position = (at - launched) % after;
      // One fades out while it is still there, then the other one in
      CHECK(at % r.p.frames == r.p.frames / 2);
      CHECK(std::abs(r.heard[at - 1]) < 0.02f * std::abs(r.heard[at - r.p.frames / 2]));
      CHECK(std::abs(r.heard[at + 1]) < 0.02f * std::abs(r.heard[at + r.p.frames]));
      CHECK(r.silent(from) <= 2);
      CHECK(r.wrong(at, back ? 1. : -1., after, position) == 0);
    }
  });
}

TEST_CASE("A file loops if the clip that it replaces does", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    const bool loops = GENERATE(true, false);
    const bool plays = GENERATE(true, false);
    CAPTURE(loops, plays);
    // Shorter than what was already played of the first one
    constexpr int length = 1000;
    const auto other = writeRamp(f.dir, length, "other.wav", -1.f);
    Replaced r{f};
    constexpr int64_t launched = 0;
    auto& stack = f.doc->commandStack();
    if(!loops)
    {
      EditBuilder e{f.ctx};
      const auto& clip = f.launcher.clips.at(r.first);
      auto p = clip.placement();
      p.settings.end = EndMode::Stop;
      e.place(clip, p);
      f.submit<Command::SetClipsEnd>(e);
    }
    if(!plays)
    {
      Launcher::launch(f.launcher, {.quantization = 0., .kind = Launcher::Request::StopAll});
      r.play(3);
    }
    const auto id = r.drop(other);
    CHECK(
        f.launcher.clips.at(id).clip().settings().end
        == (loops ? EndMode::Loop : EndMode::Stop));
    if(!plays || !loops)
      return r.checkSilent();
    r.checkPlace(launched, -1., length);
    CHECK(r.playing() == id);
    stack.undo();
    r.checkPlace(launched, 1., 3000);
    CHECK(r.playing() == r.first);
  });
}

TEST_CASE("The place of what is dropped in the second turn", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    constexpr int64_t bar = 1000;
    const auto [length, other_length] = GENERATE(
        std::pair{4 * bar, 8 * bar}, std::pair{8 * bar, 4 * bar},
        std::pair{4 * bar, 3 * bar});
    CAPTURE(length, other_length);
    const auto other = writeRamp(f.dir, other_length, "other.wav", -1.f);
    const auto third = writeRamp(f.dir, 5 * bar, "third.wav", 1.f);
    Replaced r{f, length};
    while(r.now() < length + 3 * bar / 2)
      r.play(1);

    // From the same place in its turn
    auto from = r.now();
    const auto id = r.drop(other);
    r.play(3);
    auto at = r.change(from, false);
    const auto launched = at - at % length % other_length;
    CHECK(at < length + 2 * bar);
    r.checkPlace(launched, -1., other_length);
    CHECK(r.playing() == id);

    // The same on that one, which goes on from its own place
    r.drop(third);
    r.play(2);
    auto& stack = f.doc->commandStack();
    stack.undo();
    r.checkPlace(launched, -1., other_length);
    CHECK(r.playing() == id);

    stack.undo();
    r.checkPlace(0, 1., length);
    CHECK(r.playing() == r.first);
    stack.redo();
    r.checkPlace(launched, -1., other_length);
    stack.undo();
    r.checkPlace(0, 1., length);

    // Another one, once it was launched again
    stack.redo();
    r.play(2);
    Launcher::launch(f.launcher, {.quantization = 0., .kind = Launcher::Request::StopAll});
    r.play(3);
    from = r.now();
    Launcher::launch(f.launcher, {.clip = id, .quantization = 0.});
    r.play(4);
    // It starts without a fade
    const auto again = r.change(from, false) + 1;
    CHECK(r.heard[again] == -value(0));
    stack.undo();
    from = r.now();
    r.play(3);
    at = r.change(from, true);
    INFO("launched again");
    r.checkPlace(at - (at - again) % other_length % length, 1., length);
  });
}

TEST_CASE("What is shown of a clip that replaces another one", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    constexpr int64_t length = 3000, other_length = 7000;
    const auto other = writeRamp(f.dir, other_length, "other.wav", -1.f);
    Replaced r{f};
    REQUIRE(r.p.rate == rate);
    REQUIRE(r.p.frames == 512);
    // Several turns
    const auto follows = [&](const Id<LauncherClip>& id, int64_t whole, float sign) {
      REQUIRE(r.playing() == id);
      const auto& duration = f.launcher.clips.at(id).content().duration;
      int turns = 0;
      int64_t previous = 0;
      double last = 0.;
      for(int i = 0; i < 60; i++)
      {
        r.play(1);
        REQUIRE(QMetaObject::invokeMethod(&f.ctx.coarseUpdateTimer, "timeout"));
        const float sample = sign * r.heard.back();
        CAPTURE(i, sign, sample);
        REQUIRE(sample > 0.f);
        REQUIRE(sample <= value(whole - 1));
        const auto heard = position(sample) + 1;
        if(i > 0)
          CHECK((heard - previous + whole) % whole == r.p.frames);
        previous = heard;
        const double shown = duration.playPercentage() * double(whole);
        // Published every few buffers
        const double late = std::fmod(double(heard) - shown + double(whole), double(whole));
        CAPTURE(heard, shown, late);
        if(i > 20)
          CHECK(late <= 2100.);
        turns += shown < last;
        last = shown;
      }
      CHECK(turns >= 3);
    };
    follows(r.first, length, 1.f);
    const auto id = r.drop(other);
    r.play(4);
    follows(id, other_length, -1.f);
    auto& stack = f.doc->commandStack();
    for(int i = 0; i < 2; i++)
    {
      CAPTURE(i);
      stack.undo();
      r.play(4);
      follows(r.first, length, 1.f);
      stack.redo();
      r.play(4);
      follows(id, other_length, -1.f);
    }
  });
}

TEST_CASE("What was replaced by a clip that is over comes back", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    Replaced r{f};
    constexpr int64_t launched = 0;
    auto& other = f.sound(0, 1, 1000);
    {
      EditBuilder e{f.ctx};
      auto p = other.placement();
      p.settings.end = EndMode::Stop;
      e.place(other, p);
      f.submit<Command::SetClipsEnd>(e);
    }
    const auto copy = copied({&other});
    f.macro([&](auto& m) { Launcher::pasteAt(m, f.launcher, copy, {0, 0}); });
    r.checkSilent();
    auto& stack = f.doc->commandStack();
    SECTION("undone")
    {
      stack.undo();
      r.checkPlace(launched, 1., 3000);
      CHECK(r.playing() == r.first);
      stack.redo();
      r.checkSilent();
    }
    SECTION("stopped before")
    {
      Launcher::launch(
          f.launcher, {.quantization = 0., .kind = Launcher::Request::StopAll});
      r.play(2);
      stack.undo();
      r.checkSilent();
    }
  });
}

TEST_CASE("A clip that is moved on one that plays, and back", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    const bool same_lane = GENERATE(true, false);
    CAPTURE(same_lane);
    Replaced r{f};
    constexpr int64_t launched = 0;
    const Launcher::CellIndex from = same_lane ? Launcher::CellIndex{0, 1}
                                               : Launcher::CellIndex{1, 0};
    auto& other = f.sound(from.lane, from.row, 1000);
    r.play(1);
    Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
    Launcher::moveClips(m, f.launcher, {&other}, {-from.lane, -from.row}, false);
    m.commit();
    REQUIRE(f.launcher.clips.size() == 1);
    r.checkPlace(launched, 1., 1000);
    CHECK(r.playing() == other.id());

    auto& stack = f.doc->commandStack();
    for(int i = 0; i < 2; i++)
    {
      CAPTURE(i);
      stack.undo();
      REQUIRE(f.launcher.clips.size() == 2);
      r.checkPlace(launched, 1., 3000);
      CHECK(r.playing() == r.first);
      if(!same_lane)
        CHECK(!f.launcher.status(f.launcher.lanes()[1].id).playing);
      stack.redo();
      r.checkPlace(launched, 1., 1000);
      CHECK(r.playing() == other.id());
    }
    // It can still be launched
    stack.undo();
    r.play(4);
    Launcher::launch(f.launcher, {.clip = other.id(), .quantization = 0.});
    r.play(3);
    CHECK(f.launcher.status(other.lane()).playing == other.id());
  });
}

TEST_CASE("What is put back into a clip whose nodes still play", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    const bool in_state = GENERATE(false, true);
    CAPTURE(in_state);
    Replaced r{f};
    constexpr int64_t launched = 0;
    auto& other = f.sound(0, 1, 1000);
    const auto& state = other.clip().startState();
    const auto key = Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get();
    CommandDispatcher<> disp{f.ctx.commandStack};
    if(in_state)
      disp.submit<Scenario::Command::AddStateProcessToState>(state, key);
    const auto id = in_state ? state.stateProcesses.begin()->id()
                             : other.content().processes.begin()->id();
    r.play(1);
    const auto before = f.json();

    if(in_state)
      disp.submit<Scenario::Command::RemoveStateProcess>(state, id);
    else
      f.macro([&](auto& m) { m.removeProcess(other.content(), id); });
    f.macro([&](auto& m) {
      Launcher::moveClips(m, f.launcher, {&other}, {0, -1}, false);
    });
    r.play(6);
    REQUIRE(r.playing() == other.id());
    const auto after = f.json();

    auto& stack = f.doc->commandStack();
    for(int i = 0; i < 3; i++)
    {
      CAPTURE(i);
      // Nothing plays in between
      stack.undo();
      REQUIRE_NOTHROW(stack.undo());
      CHECK(f.json() == before);
      stack.redo();
      stack.redo();
      CHECK(f.json() == after);
      r.play(i);
    }
    stack.undo();
    stack.undo();
    r.checkPlace(launched, 1., 3000);
    CHECK(r.playing() == r.first);
    CHECK(f.json() == before);
  });
}

TEST_CASE("A clip that plays and is moved goes on playing when it goes back", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    Replaced r{f};
    constexpr int64_t launched = 0;
    f.sound(0, 1, 1000);
    Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
    Launcher::moveClips(
        m, f.launcher, {&f.launcher.clips.at(r.first)}, {0, 1}, false);
    m.commit();
    r.checkPlace(launched, 1., 3000);
    f.doc->commandStack().undo();
    r.checkPlace(launched, 1., 3000);
    CHECK(r.playing() == r.first);
  });
}

TEST_CASE("What is dropped on a clip that is stopped stays so", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    const auto other = writeRamp(f.dir, 3000, "other.wav", -1.f);
    Replaced r{f};
    Launcher::launch(f.launcher, {.quantization = 0., .kind = Launcher::Request::StopAll});
    r.play(3);
    REQUIRE(!r.playing());
    const auto from = r.now();
    r.drop(other);
    r.play(6);
    CHECK(!r.playing());
    CHECK(r.silent(from) == r.now() - from);
    f.doc->commandStack().undo();
    r.play(6);
    CHECK(r.silent(from) == r.now() - from);
  });
}

TEST_CASE("A clip that is pasted on one that plays goes on from there", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    Replaced r{f};
    // Of 1000 samples: at its place in its own loop
    auto& other = f.sound(0, 1, 1000);
    const auto copy = copied({&other});
    r.play(1);
    const auto from = r.now();
    Launcher::CellIds ids;
    f.macro([&](auto& m) { ids = Launcher::pasteAt(m, f.launcher, copy, {0, 0}); });
    REQUIRE(ids.size() == 1);
    r.play(1);
    CHECK(r.playing() == ids[0]);
    r.play(8);
    CHECK(r.silent(from) <= 2);
    // Where the first one was in its loop, then around in its own
    const auto start = from % 3000 % 1000;
    int wrong = 0;
    for(int64_t i = from + r.p.frames + fade_in; i < r.now(); i++)
      wrong += r.heard[i] != value((start + (i - from)) % 1000);
    CHECK(wrong == 0);
  });
}

TEST_CASE("A clip that is removed while it plays stops", "[launcher][execution][replace]")
{
  inApp([](Fixture& f) {
    Replaced r{f};
    EditBuilder e{f.ctx};
    e.remove(f.launcher.clips.at(r.first));
    f.submit<Command::RemoveClips>(e);
    r.play(2);
    const auto from = r.now();
    r.play(4);
    CHECK(r.silent(from) == r.now() - from);
    CHECK(!r.playing());
  });
}
