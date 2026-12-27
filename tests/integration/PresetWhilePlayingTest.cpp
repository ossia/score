// A preset recalled on a host while it plays: what is the same in it goes on,
// what is new starts where it would be had it been there from the beginning.
// Buffer by buffer from the test thread.

#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <JS/JSProcessModel.hpp>
#include <Nodal/Process.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/NoteRack.hpp>
#include <score_test/Played.hpp>
#include <score_test/Stepper.hpp>
#include <score_test/Undo.hpp>

#include <cmath>

using namespace score::test;
namespace fx = EffectSequencer;

namespace
{
using Key = UuidKey<Process::ProcessModel>;
const Key value_filter
    = Key::fromString(QString{"ae84e8b6-74ff-4259-aeeb-305d95cdfcab"});

//! How many times it ran since it was made, and up to which date.
const QString counter = QStringLiteral(R"_(import Score
Script {
  ValueOutlet { id: runs; objectName: "runs" }
  ValueOutlet { id: date; objectName: "date" }
  property int n: 0
  tick: function(token, state) { runs.value = ++n; date.value = token.date / 705600000.; }
})_");

enum Host
{
  InNodal,
  InSequencer,
  InRack
};
enum Holder
{
  Track,
  Launcher,
  Scenario_
};

struct Piece
{
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  double rate;
  Host host;
  Holder kind;
  Process::ProcessModel* root{};
  //! Of the track, launcher or scenario
  std::vector<Id<Process::ProcessModel>> path;

  Piece(const score::GUIApplicationContext& app, Host h, Holder k)
      : doc{*new_document(app)}
      , rate{double(app.settings<Audio::Settings::Model>().getRate())}
      , host{h}
      , kind{k}
  {
    const Key key = kind == Track      ? Metadata<ConcreteKey_k, Clips::Track::Model>::get()
                    : kind == Launcher ? Metadata<ConcreteKey_k, Clips::Launcher::Model>::get()
                                       : Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
    switch(host)
    {
      case InNodal:
        root = add_process(
            doc,
            QString::fromUtf8(score::uuids::toByteArray(
                Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
            {});
        path = {add(*root, key)};
        break;
      case InSequencer: {
        auto& m = effects::make(doc);
        root = &m;
        fx::addLane(m, -1, key, {}, ctx);
        effects::setPattern(m, ctx, effects::pattern(m, {"2222"}));
        path = {m.graph(m.lanes()[0])->id(), effects::effect_in(m, m.lanes()[0]).id()};
        break;
      }
      case InRack: {
        auto& m = rack::make_rack(doc);
        root = &m;
        NoteRack::addPad(m, -1, 36, key, {}, ctx);
        auto graph = m.graph(m.pads()[0]);
        REQUIRE(graph);
        for(auto& p : graph->asHost()->childProcesses())
          if(!graph->asHost()->ownsChild(p))
            path = {graph->id(), p.id()};
        break;
      }
    }
    REQUIRE(root);
    REQUIRE(!path.empty());
    part(0);
    part(1);
  }

  Id<Process::ProcessModel> add(const Process::ProcessModel& to, const Key& key)
  {
    auto cmd = new Scenario::Command::AddChildProcess{to, key, {}, QPointF{}};
    const auto id = cmd->processId();
    submit(doc, cmd);
    return id;
  }

  Process::ProcessModel& graph() const
  {
    auto p = root;
    for(std::size_t i = 0; i + 1 < path.size(); i++)
      p = &p->asHost()->childProcesses().at(path[i]);
    return *p;
  }
  template <typename T = Process::ProcessModel>
  T& holder() const
  {
    return static_cast<T&>(graph().asHost()->childProcesses().at(path.back()));
  }

  TimeVal ms(int t) const { return TimeVal::fromMsecs(t); }

  //! Two that play at once from the start: clips on two layers or lanes, boxes
  void part(int n)
  {
    const auto fill = [&](const Scenario::IntervalModel& itv) {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          itv, rack::js_key, counter, QPointF{}};
      cmd.redo(const_cast<Scenario::IntervalModel&>(itv), ctx);
    };
    switch(kind)
    {
      case Track: {
        Clips::EditBuilder edit{ctx};
        edit.create(
            holder<Clips::Track::Model>(), ms(0), ms(60000), [&](Clips::TrackClip& c) {
          fill(c.content());
          auto p = c.placement();
          p.layer = n;
          c.setPlacement(p);
        });
        submit(doc, new Clips::Command::AddClips{edit.finish()});
        break;
      }
      case Launcher: {
        auto& launcher = holder<Clips::Launcher::Model>();
        Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
        Clips::Launcher::Grid g{m, launcher};
        const auto [l, s] = g.cell({n, 0});
        g.edit.create(launcher, l, s, ms(60000), [&](Clips::LauncherClip& c) {
          auto p = c.placement();
          p.launch.quantization = 0.;
          c.setPlacement(p);
          fill(c.content());
        });
        m.submit(new Clips::Command::AddClips{g.edit.finish()});
        m.commit();
        break;
      }
      case Scenario_: {
        auto& scenario = holder<Scenario::ProcessModel>();
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, ctx};
        const double y = 0.2 + 0.4 * n;
        auto& start = m.createState(scenario, scenario.startEvent().id(), y);
        auto& itv = m.createIntervalAfter(scenario, start.id(), {ms(60000), y});
        m.createProcess(itv, rack::js_key, counter, {});
        m.commit();
        break;
      }
    }
    QApplication::processEvents();
  }

  std::vector<Scenario::IntervalModel*> parts() const
  {
    std::vector<Scenario::IntervalModel*> res;
    switch(kind)
    {
      case Track:
        for(auto& c : holder<Clips::Track::Model>().clips)
          res.push_back(&c.content());
        std::ranges::sort(
            res, {}, [](auto* i) { return static_cast<Clips::TrackClip*>(
                                              i->parent()->parent())->id().val(); });
        break;
      case Launcher:
        for(auto& c : holder<Clips::Launcher::Model>().clips)
          res.push_back(&c.content());
        std::ranges::sort(
            res, {}, [](auto* i) { return static_cast<Clips::LauncherClip*>(
                                              i->parent()->parent())->id().val(); });
        break;
      case Scenario_:
        for(auto& i : holder<Scenario::ProcessModel>().intervals)
          res.push_back(&i);
        std::ranges::sort(res, {}, [](auto* i) { return i->id().val(); });
        break;
    }
    return res;
  }
  Process::ProcessModel& in(int part) const
  {
    const auto all = parts();
    REQUIRE(std::size_t(part) < all.size());
    for(auto& proc : all[part]->processes)
      if(proc.concreteKey() != value_filter)
        return proc;
    FAIL("no counter in this part");
    throw;
  }
  void launch()
  {
    if(kind != Launcher)
      return;
    auto& l = holder<Clips::Launcher::Model>();
    REQUIRE(l.executing());
    for(auto& c : l.clips)
      Clips::Launcher::launch(l, {.clip = c.id(), .quantization = 0.});
  }
};

struct LauncherPiece : Piece
{
  LauncherPiece(const score::GUIApplicationContext& app, Host h)
      : Piece{app, h, Launcher}
  {
  }
  Clips::Launcher::Model& launcher() const { return holder<Clips::Launcher::Model>(); }
  Clips::LauncherClip& clip(int n) const
  {
    return static_cast<Clips::LauncherClip&>(*parts()[n]->parent()->parent());
  }
  void setLaunch(int n, auto f)
  {
    auto pl = clip(n).placement();
    f(pl);
    clip(n).setPlacement(pl);
  }
  void change(int n)
  {
    submit(
        doc, new Scenario::Command::AddOnlyProcessToInterval{
                 *parts()[n], value_filter, {}, QPointF{}});
  }
  std::optional<Id<Clips::LauncherClip>> playing(int lane) const
  {
    return launcher().status(launcher().lanes()[lane].id).playing;
  }
};

struct Rig
{
  Piece& piece;
  Played play;
  std::shared_ptr<source_node> keys;

  explicit Rig(Piece& p)
      : piece{p}
      , play{p.doc}
  {
    if(p.host == InRack)
    {
      auto& m = static_cast<NoteRack::Model&>(*p.root);
      keys = play.add<source_node>();
      play.feed(keys, *m.inlet);
      play.buffers(1);
      keys->next_midi.push_back(rack::midi(0x90, 36, 100, 0));
    }
    play.buffers(4);
    gui();
    p.launch();
    gui();
    play.buffers(4);
  }

  void gui()
  {
    play.plug.contextData()->processEditCommands();
    QMetaObject::invokeMethod(&piece.ctx.execTimer, "timeout");
    play.sync();
  }

  //! Follows a counter: what it said since it is watched
  struct Watch
  {
    std::shared_ptr<probe_node> runs, date;
    bool heard() const { return !runs->values.empty(); }
    int first() const { return int(runs->values.front().first); }
    int last() const { return int(runs->values.back().first); }
    double seconds() const { return date->values.back().first; }
    std::size_t count() const { return runs->values.size(); }
  };
  Watch watch(int part)
  {
    auto& p = piece.in(part);
    REQUIRE(p.outlets().size() == 2);
    return {play.probe(*p.outlets()[0]), play.probe(*p.outlets()[1])};
  }

  //! One buffer after the other without starting again, from now on.
  bool goesOn(const Watch& w)
  {
    const auto before = w.count();
    if(before == 0)
      return false;
    const auto last = w.last();
    play.buffers(5);
    return w.count() == before + 5 && w.last() == last + 5;
  }
};

const char* name(Host h)
{
  return h == InNodal ? "Nodal" : h == InSequencer ? "Effect sequencer" : "Note rack";
}
const char* name(Holder h)
{
  return h == Track ? "track" : h == Launcher ? "launcher" : "scenario";
}
}

TEST_CASE(
    "What is the same in a preset goes on when it is recalled while playing",
    "[integration][preset][execution]")
{
  run_in_app([](const score::GUIApplicationContext& app) {
    for(const Host host : {InNodal, InSequencer, InRack})
      for(const Holder kind : {Track, Launcher, Scenario_})
      {
        CAPTURE(name(host), name(kind));
        Piece p{app, host, kind};
        const auto preset = p.root->savePreset();
        // Something else in the graph, which the preset does not have
        p.add(p.graph(), value_filter);

        Rig r{p};
        const QPointer<Process::ProcessModel> holder = &p.holder();
        auto a = r.watch(0), b = r.watch(1);
        r.play.buffers(3);
        REQUIRE(a.heard());
        REQUIRE(b.heard());

        check_undo(p.doc, [&] { load_preset(p.doc, *p.root, preset); });
        r.gui();
        CHECK(holder);
        CHECK(r.goesOn(a));
        CHECK(r.goesOn(b));
        p.doc.commandStack().undo();
        r.gui();
        CHECK(r.goesOn(a));
        p.doc.commandStack().redo();
        r.gui();
        CHECK(r.goesOn(a));
        CHECK(r.goesOn(b));
      }
  });
}

TEST_CASE(
    "Only what changed in a track, a launcher or a scenario starts again",
    "[integration][preset][execution]")
{
  run_in_app([](const score::GUIApplicationContext& app) {
    for(const Host host : {InNodal, InSequencer, InRack})
      for(const Holder kind : {Track, Launcher, Scenario_})
      {
        CAPTURE(name(host), name(kind));
        Piece p{app, host, kind};
        const auto preset = p.root->savePreset();
        // One more process in the second part
        submit(
            p.doc, new Scenario::Command::AddOnlyProcessToInterval{
                       *p.parts()[1], value_filter, {}, QPointF{}});

        Rig r{p};
        // Late enough for a new start to show
        r.play.buffers(200);
        auto a = r.watch(0);
        r.play.buffers(3);
        REQUIRE(a.heard());

        check_undo(p.doc, [&] { load_preset(p.doc, *p.root, preset); });
        r.gui();
        REQUIRE(p.parts().size() == 2);
        CHECK(p.parts()[1]->processes.size() == 1);
        CHECK(r.goesOn(a));

        // The new clip of a launcher starts from its beginning, the others are
        // where they would have been.
        const auto placed = [&](const Rig::Watch& b) {
          REQUIRE(b.heard());
          if(kind == Launcher)
            CHECK(b.seconds() < 12. * Played::buffer / p.rate);
          else
            CHECK(std::abs(b.seconds() - a.seconds()) < 1e-3);
        };
        auto b = r.watch(1);
        r.play.buffers(3);
        placed(b);

        const auto again = [&](std::size_t processes) {
          r.gui();
          REQUIRE(p.parts()[1]->processes.size() == processes);
          CHECK(r.goesOn(a));
          auto now = r.watch(1);
          r.play.buffers(3);
          placed(now);
        };
        r.play.buffers(100);
        p.doc.commandStack().undo();
        again(2);
        r.play.buffers(100);
        p.doc.commandStack().redo();
        again(1);
      }
  });
}

TEST_CASE(
    "What a preset changes in a launcher that plays starts at once",
    "[integration][preset][execution]")
{
  run_in_app([](const score::GUIApplicationContext& app) {
    for(const Host host : {InNodal, InSequencer, InRack})
    {
      CAPTURE(name(host));
      LauncherPiece p{app, host};
      for(int n : {0, 1})
        p.setLaunch(n, [&](auto& pl) {
          pl.launch.quantization = 1.;
          pl.launch.legato = n == 0;
        });
      const auto preset = p.root->savePreset();
      p.change(0);
      p.change(1);
      Rig r{p};
      r.play.buffers(200);
      const auto check = [&](double date) {
        r.gui();
        auto a = r.watch(0), b = r.watch(1);
        r.play.buffers(3);
        r.gui();
        REQUIRE(a.heard());
        REQUIRE(b.heard());
        CHECK(p.playing(0) == p.clip(0).id());
        CHECK(p.playing(1) == p.clip(1).id());
        CHECK(b.seconds() < 8. * Played::buffer / p.rate);
        CHECK(std::abs(a.seconds() - date) < 12. * Played::buffer / p.rate);
      };
      check_undo(p.doc, [&] { load_preset(p.doc, *p.root, preset); });
      check(204. * Played::buffer / p.rate);
      r.play.buffers(50);
      p.doc.commandStack().undo();
      check(257. * Played::buffer / p.rate);
      r.play.buffers(50);
      p.doc.commandStack().redo();
      check(310. * Played::buffer / p.rate);
    }
  });
}

TEST_CASE(
    "What does not play in a launcher stays stopped when a preset is recalled",
    "[integration][preset][execution]")
{
  run_in_app([](const score::GUIApplicationContext& app) {
    for(const Host host : {InNodal, InSequencer, InRack})
    {
      CAPTURE(name(host));
      LauncherPiece p{app, host};
      const auto empty = [&] {
        const auto id = p.clip(1).id();
        submit(p.doc, new Clips::Command::RemoveClips{[&] {
          Clips::EditBuilder edit{p.ctx};
          edit.remove(p.launcher().clips.at(id));
          return edit.finish();
        }()});
      };
      const auto full = p.root->savePreset();
      empty();
      const auto without = p.root->savePreset();
      p.doc.commandStack().undo();
      p.change(0);
      p.change(1);
      Rig r{p};
      Clips::Launcher::launch(
          p.launcher(), {.clip = p.clip(0).id(),
                     .quantization = 0.,
                     .kind = Clips::Launcher::Request::Stop});
      r.gui();
      r.play.buffers(4);
      r.gui();
      REQUIRE(!p.playing(0));
      REQUIRE(p.playing(1) == p.clip(1).id());
      load_preset(p.doc, *p.root, without);
      r.gui();
      r.play.buffers(4);
      r.gui();
      CHECK(!p.playing(0));
      CHECK(!p.playing(1));
      load_preset(p.doc, *p.root, full);
      r.gui();
      r.play.buffers(4);
      r.gui();
      CHECK(!p.playing(0));
      CHECK(!p.playing(1));
    }
  });
}

TEST_CASE(
    "A box that a preset brings in a scenario plays from the current date",
    "[integration][preset][execution]")
{
  run_in_app([](const score::GUIApplicationContext& app) {
    Piece p{app, InNodal, Scenario_};
    const auto preset = p.root->savePreset();
    // Neither the box nor its end are there any more
    auto& scenario = p.holder<Scenario::ProcessModel>();
    const auto& itv = *p.parts()[1];
    Selection s;
    s.append(itv);
    s.append(scenario.state(itv.endState()));
    s.append(scenario.state(itv.startState()));
    submit(p.doc, new Scenario::Command::RemoveSelection{scenario, s});
    REQUIRE(p.parts().size() == 1);

    Rig r{p};
    r.play.buffers(200);
    auto a = r.watch(0);
    r.play.buffers(3);
    REQUIRE(a.heard());

    check_undo(p.doc, [&] { load_preset(p.doc, *p.root, preset); });
    r.gui();
    REQUIRE(p.parts().size() == 2);
    CHECK(r.goesOn(a));
    auto b = r.watch(1);
    r.play.buffers(3);
    REQUIRE(b.heard());
    CHECK(std::abs(b.seconds() - a.seconds()) < 1e-3);
  });
}
