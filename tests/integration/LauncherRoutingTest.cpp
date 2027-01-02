// What lanes of a launcher send, of every type and wherever it goes, against
// what the tracks that record them send when they play.

#include "BypassRig.hpp"

#include <ossia/detail/flat_map.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>

#include <Clips/Commands/Forwarding.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <core/command/CommandStack.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/Scriptable.hpp>

#include <algorithm>

using namespace score::test;
using namespace score::test::bypass;
using namespace Clips;

namespace
{
enum class Route
{
  Propagated,
  Cabled,
  Both
};

using Transcript = QStringList;

QString diff(const Transcript& a, const Transcript& b)
{
  QString res;
  for(qsizetype i = 0; i < std::max(a.size(), b.size()); i++)
    res += QStringLiteral("%1 %2\n   %3\n   %4\n")
               .arg(a.value(i) == b.value(i) ? " " : "!")
               .arg(i)
               .arg(a.value(i), b.value(i));
  return res;
}

struct Stage
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  Launcher::Model* launcher{};
  Gfx::GfxExecutionAction* gfx{};

  explicit Stage(const score::GUIApplicationContext& ctx)
      : app{ctx}
  {
    use(*new_document(ctx));
    launcher = &static_cast<Launcher::Model&>(
        *add_process(*doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {}));
    submit(new Scenario::Command::SetSceneSettings{
        base_interval(*doc), 0., std::chrono::milliseconds{0}});
  }
  void use(score::Document& d)
  {
    doc = &d;
    gfx = &d.context().plugin<Gfx::DocumentPlugin>().exec;
    for(auto& p : base_interval(d).processes)
      if(auto l = qobject_cast<Launcher::Model*>(&p))
        launcher = l;
  }

  const score::DocumentContext& ctx() const { return doc->context(); }
  void submit(score::Command* cmd)
  {
    CommandDispatcher<>{ctx().commandStack}.submit(cmd);
    QApplication::processEvents();
  }

  PortsProcess& ports(const QString& layout)
  {
    auto p = add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, PortsProcess>::get().impl())),
        layout);
    REQUIRE(p);
    return static_cast<PortsProcess&>(*p);
  }

  PortsProcess& fill(LauncherClip& c, const QString& layout)
  {
    Scenario::Command::Macro m{new Command::EditLauncher, ctx()};
    auto p = m.createProcessInNewSlot(
        c.content(), Metadata<ConcreteKey_k, PortsProcess>::get(), layout);
    REQUIRE(p);
    Clips::forwardOutlets(m, c.content());
    m.commit();
    return static_cast<PortsProcess&>(*p);
  }
  LauncherClip& clip(int lane, int row, const QString& layout)
  {
    Scenario::Command::Macro m{new Command::EditLauncher, ctx()};
    const auto ids = Launcher::addEmptyClip(m, *launcher, {lane, row});
    m.commit();
    REQUIRE(ids.size() == 1);
    auto& c = launcher->clips.at(ids[0]);
    if(!layout.isEmpty())
      fill(c, layout);
    return c;
  }

  void cable(const Process::Port& from, const Process::Port& to)
  {
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    submit(new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
  }
  const Process::Outlet& out(const Id<Lane>& lane, PortType t) const
  {
    auto o = launcher->lanePorts().find(lane, t);
    REQUIRE(o);
    return *o;
  }
  void lanes(auto&& f)
  {
    EditBuilder edit{ctx()};
    f(edit);
    submit(new Command::EditLanes{edit.finish()});
  }

  std::vector<Track::Model*> tracks() const
  {
    std::vector<Track::Model*> res;
    for(auto& p : base_interval(*doc).processes)
      if(auto t = qobject_cast<Track::Model*>(&p))
        res.push_back(t);
    return res;
  }

  std::optional<Played> play;
  std::shared_ptr<receiver> main;
  std::shared_ptr<graphics_node> screen;

  void start()
  {
    play.emplace(*doc);
    main = std::make_shared<receiver>();
    screen = std::make_shared<graphics_node>(
        *gfx, port_types{PortType::Texture, PortType::Geometry}, port_types{});
    for(ossia::node_ptr n : {ossia::node_ptr{main}, ossia::node_ptr{screen}})
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      n->prepare(play->state());
      play->graph().add_node(n);
      play->extra.push_back(n);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      for(auto in : n->root_inputs())
        if(in->which() != ossia::value_port::which)
          play->connect(play->base_node(), play->base_out(in->which()), n, *in);
    }
  }
  void stop()
  {
    main.reset();
    screen.reset();
    play.reset();
    QApplication::processEvents();
  }

  //! What is linked to an inlet, from bottom to top
  QString drawn(int32_t node, int inlet) const
  {
    ossia::flat_map<int32_t, int> voices;
    for(auto n : play->graph().get_nodes())
      if(auto g = dynamic_cast<answering_gfx_node*>(n))
        voices[g->id] = g->voice;
    std::vector<std::pair<int32_t, int>> from;
    for(const auto& e : gfx->prev_edges)
      if(e.second.node == node && e.second.port == inlet)
        if(auto it = voices.find(e.first.node); it != voices.end())
          from.push_back({e.order, it->second});
    std::ranges::sort(from);
    QStringList res;
    for(auto& [order, voice] : from)
      res << QString::number(voice);
    return res.join('<');
  }

  static QString described(const arrived& a)
  {
    QStringList s;
    if(a.level > 1e-6)
      s << QString::number(a.level * 256.);
    auto on = a.on, off = a.off;
    std::ranges::sort(on);
    std::ranges::sort(off);
    for(int n : on)
      s << "+" + QString::number(n);
    for(int n : off)
      s << "-" + QString::number(n);
    for(float v : a.values)
      s << "=" + QString::number(v);
    return s.join(' ');
  }

  //! A line for each buffer: what comes in each inlet of the main interval's
  //! processes, then what leaves it
  Transcript buffers(int n)
  {
    Transcript res;
    for(int i = 0; i < n; i++)
    {
      main->forget();
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      gfx->startTick({});
      play->one_buffer();
      gfx->endTick({});
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

      QStringList line;
      for(auto& p : base_interval(*doc).processes)
      {
        auto ports = qobject_cast<PortsProcess*>(&p);
        if(!ports)
          continue;
        for(std::size_t in = 0; in < ports->inlets().size(); in++)
        {
          auto& node = *play->plug.context().setup.inlets.at(ports->inlets()[in]).first;
          auto s = described(dynamic_cast<answering&>(node).in[in]);
          if(Rig::is_drawn(*ports->inlets()[in]))
            s = drawn(dynamic_cast<ports_node&>(node).id, int(in));
          line << QStringLiteral("%1.%2[%3]").arg(ports->voice()).arg(in).arg(s);
        }
      }
      line.sort();
      arrived a;
      a.level = main->highest;
      a.on = main->started;
      line << QStringLiteral("main[%1|%2|%3]")
                  .arg(described(a), drawn(screen->id, 0), drawn(screen->id, 1));
      res << line.join(' ');
    }
    return res;
  }

  void gui()
  {
    play->plug.contextData()->processEditCommands();
    QApplication::processEvents();
    QMetaObject::invokeMethod(&ctx().execTimer, "timeout");
    QApplication::processEvents();
  }

  struct Step
  {
    std::vector<Id<LauncherClip>> launch;
    int buffers{};
  };
  //! Plays `before` buffers, then launches while it records
  Transcript record(int before, const std::vector<Step>& steps)
  {
    start();
    buffers(before);
    launcher->setRecording(true);
    play->sync();
    Transcript res;
    for(auto& s : steps)
    {
      for(auto& id : s.launch)
        Launcher::launch(*launcher, {.clip = id});
      play->sync();
      res += buffers(s.buffers);
      gui();
    }
    launcher->setRecording(false);
    play->sync();
    buffers(1);
    gui();
    stop();
    return res;
  }
  Transcript replay(int before, int n)
  {
    start();
    buffers(before);
    const auto res = buffers(n);
    stop();
    return res;
  }
};

constexpr PortType all_types[]{
    PortType::Audio, PortType::Midi, PortType::Texture, PortType::Geometry};

//! Four lanes with several types each, that all go to the same places
struct Performance
{
  Stage& stage;
  std::vector<Id<LauncherClip>> clips;

  Performance(Stage& s, Route route)
      : stage{s}
  {
    for(auto& [lane, row, layout] : std::initializer_list<std::tuple<int, int, const char*>>{
            {0, 0, ">audio,midi#0"},
            {0, 1, ">audio#1"},
            {1, 0, ">audio,texture#2"},
            {1, 1, ">texture,geometry#3"},
            {2, 0, ">texture,geometry#4"},
            {3, 0, ">audio,midi,texture,geometry#5"}})
      clips.push_back(s.clip(lane, row, layout).id());
    if(route != Route::Propagated)
      cable(route);
  }

  void cable(Route route)
  {
    auto& shared = stage.ports("audio,midi,texture,geometry>#6");
    auto& apart = stage.ports("audio,midi,texture,geometry>#7");
    const auto lanes = stage.launcher->lanes();
    for(std::size_t i = 0; i < lanes.size(); i++)
      for(int t = 0; t < 4; t++)
        if(auto o = stage.launcher->lanePorts().find(lanes[i].id, all_types[t]))
        {
          stage.cable(*o, *shared.inlets()[t]);
          if(i == 3)
            stage.cable(*o, *apart.inlets()[t]);
          if(o->propagate() != (route == Route::Both))
            stage.submit(new Process::SetPropagate{*o, route == Route::Both});
        }
  }

  std::vector<Stage::Step> steps() const
  {
    return {{{clips[0], clips[2]}, 6}, {{clips[4]}, 3}, {{clips[1], clips[5]}, 7},
            {{clips[3]}, 5}};
  }
};
constexpr int length = 21;

struct Ended
{
  QString at;
  qsizetype buffer;
};
//! Takes the ends of the notes out, sorted by place then date
std::vector<Ended> take_ends(Transcript& t)
{
  std::vector<Ended> res;
  for(qsizetype i = 0; i < t.size(); i++)
  {
    QString left, place;
    for(QString word : t[i].split(' '))
    {
      const auto open = word.indexOf('[');
      if(open >= 0)
        place = word.left(open + 1);
      const auto from = open + 1;
      if(from < word.size() && word[from] == '-')
      {
        const auto close = word.indexOf(']');
        res.push_back({place + word.mid(from, close < 0 ? -1 : close - from), i});
        word = word.left(from) + (close < 0 ? QString{} : QStringLiteral("]"));
      }
      left += word == "]" ? word : ' ' + word;
    }
    t[i] = left.replace(" ]", "]");
  }
  std::ranges::sort(
      res, {}, [](const Ended& e) { return std::pair{e.at, e.buffer}; });
  return res;
}

//! The notes held by a clip that stops end in the buffer after: for a lane it
//! is that of the stop, for a track the end of the clip, which is the end of
//! the buffer before.
void check_same(Transcript live, Transcript again)
{
  INFO(diff(live, again).toStdString());
  const auto ends = take_ends(live), others = take_ends(again);
  CHECK(live == again);
  REQUIRE(ends.size() == others.size());
  for(std::size_t i = 0; i < ends.size(); i++)
  {
    CHECK(ends[i].at == others[i].at);
    CHECK(ends[i].buffer - others[i].buffer >= 0);
    CHECK(ends[i].buffer - others[i].buffer <= 1);
  }
}
}

TEST_CASE("Each type a lane sends arrives alike from its record", "[launcher][record][routing]")
{
  const auto layout = GENERATE("audio", "midi", "texture", "geometry", "value");
  const auto route = GENERATE(Route::Propagated, Route::Cabled, Route::Both);
  CAPTURE(layout, int(route));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    auto& c = s.clip(0, 0, QStringLiteral(">%1#1").arg(layout));
    auto& p = *score::test::played_by(c.content()).front();
    auto& to = s.ports(QStringLiteral("%1>#6").arg(layout));
    // Lanes have no outlet for values: those of a clip go by their own cable
    const Process::Outlet& from
        = layout == std::string_view{"value"}
              ? *p.outlets()[0]
              : s.out(s.launcher->lanes()[0].id, p.outlets()[0]->type());
    if(route != Route::Propagated)
      s.cable(from, *to.inlets()[0]);
    if(from.type() != PortType::Message && from.propagate() != (route != Route::Cabled))
      s.submit(new Process::SetPropagate{from, route != Route::Cabled});

    const auto live = s.record(2, {{{c.id()}, 6}});
    REQUIRE(s.tracks().size() == 1);
    CHECK(live.back() == [&]() -> QString {
      const QString d = Rig::is_drawn(from) ? "1" : from.type() == PortType::Audio ? "32"
                        : from.type() == PortType::Midi ? "-98" : "=100";
      const QString there = route != Route::Propagated ? d : "";
      const bool leaves = route != Route::Cabled;
      const QString main = !leaves ? "main[||]"
                           : from.type() == PortType::Audio ? "main[32||]"
                           : from.type() == PortType::Texture ? "main[|1|]"
                           : from.type() == PortType::Geometry ? "main[||1]" : "main[||]";
      return "6.0[" + there + "] " + main;
    }());
    check_same(live, s.replay(2, 6));
  });
}

TEST_CASE("Lanes with several types arrive alike from their records", "[launcher][record][routing]")
{
  const auto route = GENERATE(Route::Propagated, Route::Cabled, Route::Both);
  CAPTURE(int(route));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    Performance p{s, route};
    // The first play sets the address of the main output
    s.replay(0, 1);
    const auto before = save_as_json(*s.doc);

    const auto live = s.record(3, p.steps());
    REQUIRE(s.tracks().size() == 4);
    const auto after = save_as_json(*s.doc);
    const auto again = s.replay(3, length);
    check_same(live, again);
    // Everything went somewhere
    const auto all = live.join('\n');
    for(auto what : {"3<4<5", "+99"})
      CHECK(all.contains(what));

    s.doc->commandStack().undo();
    CHECK(save_as_json(*s.doc) == before);
    s.doc->commandStack().redo();
    CHECK(save_as_json(*s.doc) == after);
    check_same(live, s.replay(3, length));

    for(const bool json : {true, false})
    {
      auto* other
          = json ? reload_via_json(ctx, *s.doc) : reload_via_bytes(ctx, *s.doc);
      REQUIRE(other);
      ctx.docManager.forceCloseDocument(ctx, *s.doc);
      s.use(*other);
      check_same(live, s.replay(3, length));
    }
  });
}

TEST_CASE("A second record goes to the same places", "[launcher][record][routing]")
{
  const auto route = GENERATE(Route::Propagated, Route::Cabled);
  enum Change { None, Renamed, Moved, Duplicated };
  const auto change = GENERATE(None, Renamed, Moved, Duplicated);
  CAPTURE(int(route), int(change));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    Performance p{s, route};
    const auto first = s.record(1, p.steps());
    REQUIRE(s.tracks().size() == 4);

    auto steps = p.steps();
    const auto lane = s.launcher->lanes()[3].id;
    s.lanes([&](EditBuilder& e) {
      switch(change)
      {
        case None:
          return;
        case Renamed:
          return Launcher::changeLane(e, *s.launcher, lane, [](Lane& l) { l.name = "Pad"; });
        case Moved:
          return Launcher::moveLane(e, *s.launcher, lane, 0);
        case Duplicated:
          (void)Launcher::duplicateLane(e, *s.launcher, lane);
      }
    });
    if(change == Duplicated)
    {
      const auto copy = s.launcher->lanes()[4].id;
      for(auto& c : s.launcher->clips)
        if(c.lane() == copy)
          steps[2].launch.push_back(c.id());
      REQUIRE(steps[2].launch.size() == 3);
    }
    const auto second = s.record(40, steps);
    CHECK(s.tracks().size() == (change == Duplicated ? 5 : 4));
    // The tracks stay in their order, which is that of what they propagate
    const auto ordered = [&](Transcript t) {
      if(change == Moved && route == Route::Propagated)
        for(auto& line : t)
          line.replace("5<2<4", "2<4<5").replace("5<3<4", "3<4<5").replace("5<4", "4<5");
      return t;
    };
    check_same(ordered(second), s.replay(40, length));
    check_same(first, s.replay(1, length));
  });
}

TEST_CASE("A type that a lane gets after its first record", "[launcher][record][routing]")
{
  const auto first = GENERATE("midi", "audio", "texture", "geometry");
  const auto then = GENERATE("midi", "audio", "texture", "geometry");
  if(std::string_view{first} == then)
    return;
  CAPTURE(first, then);
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    auto& a = s.clip(0, 0, QStringLiteral(">%1#1").arg(first));
    auto& to = s.ports("audio,midi,texture,geometry>#6");
    const auto lane = s.launcher->lanes()[0].id;
    const auto cable = [&](PortType t) {
      const auto& o = s.out(lane, t);
      for(auto i : to.inlets())
        if(i->type() == t)
          s.cable(o, *i);
      if(o.propagate())
        s.submit(new Process::SetPropagate{o, false});
    };
    cable((*score::test::played_by(a.content()).front()).outlets()[0]->type());
    const auto one = s.record(1, {{{a.id()}, 4}});
    REQUIRE(s.tracks().size() == 1);

    auto& b = s.clip(0, 1, QStringLiteral(">%1#2").arg(then));
    cable((*score::test::played_by(b.content()).front()).outlets()[0]->type());
    const auto two = s.record(20, {{{b.id()}, 4}});
    CHECK(s.tracks().size() == 1);
    check_same(one, s.replay(1, 4));
    check_same(two, s.replay(20, 4));
  });
}

TEST_CASE("Values go to the address of the outlet from a record too", "[launcher][record][routing]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    auto& to = s.ports("control>#6");
    s.submit(new Process::SetProcessScriptable{to, true});
    process_events();
    const auto a = LocalTree::scriptableAddress(*to.inlets()[0]);
    REQUIRE(a.isSet());

    auto& c = s.clip(0, 0, ">value,audio#3");
    s.submit(new Process::ChangePortAddress{
        *(*score::test::played_by(c.content()).front()).outlets()[0], State::AddressAccessor{a}});
    const auto live = s.record(2, {{{c.id()}, 4}});
    REQUIRE(s.tracks().size() == 1);
    CHECK(live.back().contains("=102"));
    check_same(live, s.replay(2, 4));
  });
}

TEST_CASE("The + of a launcher says which lane the outlet is for", "[launcher][routing]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Stage s{ctx};
    s.clip(0, 0, ">value,audio#3");
    s.clip(1, 0, ">value,audio#3");
    const auto& ports = s.launcher->lanePorts();
    REQUIRE(s.launcher->lanes().size() >= 2);
    const auto a = s.launcher->lanes()[0], b = s.launcher->lanes()[1];
    const auto entry = [](const Lane& l, PortType t) {
      return QStringLiteral("%1 \u2192 %2").arg(l.name, Process::portTypeKey(t));
    };
    const auto find = [&](const QString& text) {
      auto all = ports.newPorts(false);
      const auto it = ossia::find_if(all, [&](auto& p) { return p.text == text; });
      return it != all.end() ? it->make() : nullptr;
    };
    CHECK(ports.newPorts(true).size() == 5 * s.launcher->lanes().size());
    REQUIRE(!ports.find(b.id, PortType::Midi));
    REQUIRE(!ports.find(a.id, PortType::Midi));
    auto cmd = find(entry(b, PortType::Midi));
    REQUIRE(cmd);
    s.submit(cmd);
    CHECK(ports.find(b.id, PortType::Midi));
    CHECK(!ports.find(a.id, PortType::Midi));
    CHECK(!find(entry(b, PortType::Midi)));
    s.doc->commandStack().undo();
    CHECK(!ports.find(b.id, PortType::Midi));
    for(const auto& p : ports.newPorts(false))
    {
      INFO(p.text.toStdString());
      CHECK(p.text.contains(QStringLiteral(" \u2192 ")));
    }
  });
}
