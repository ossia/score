// Bypass and mute for every pair of types of the first inlet and outlet, and
// for some lists of ports, wherever a process can play: what comes out of it is
// what entered, or nothing.

#include "BypassRig.hpp"

#include <Process/Commands/EditPort.hpp>

#include <Gfx/Filter/Process.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>

#include <core/command/CommandStack.hpp>

#include <catch2/generators/catch_generators.hpp>

using namespace score::test;
using namespace score::test::bypass;

namespace
{
std::vector<Layout> layouts()
{
  static const std::array types{"", "audio", "midi", "value", "texture", "geometry"};
  std::vector<Layout> all;
  for(const char* in : types)
    for(const char* out : types)
      all.push_back(
          {QStringLiteral("%1>%2").arg(in, out), *in && in == out ? 0 : -1});

  // The knobs of a process are not its signal
  for(const char* out : types)
    all.push_back({QStringLiteral("control>%1").arg(out), -1});
  for(std::size_t i = 1; i < types.size(); i++)
    all.push_back({QStringLiteral("control,%1>%1").arg(types[i]), 1});

  all.insert(
      all.end(), {{"control,control,midi>midi", 2},
                  {"control,control,control,control,control,control,control,control,value>value", 8},
                  {"audio,audio>audio", 0},
                  {"audio,audio>audio,audio", 0},
                  {"audio,midi>audio,midi", 0},
                  {"midi,audio>audio", -1},
                  {"midi,audio>midi,audio", 0},
                  {"value,value,value>value,value", 0},
                  {"value,texture>texture", -1},
                  {"texture,texture>texture", 0},
                  {"texture,geometry>texture,geometry", 0},
                  {"texture,audio>audio,texture", -1},
                  {"geometry,texture,audio>geometry,value,midi", 0},
                  {"control,audio>audio,texture,value", 1},
                  {"audio>audio,geometry", 0}});
  return all;
}

void play_everywhere(Place place)
{
  const auto from = GENERATE(On, Bypassed, Muted);
  CAPTURE(int(from));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Rig r{*new_document(ctx), place, layouts(), 3};
    for(std::size_t i = 0; i < r.all.size(); i++)
    {
      const auto& p = *r.placed.processes[i];
      const auto route = p.bypassPorts();
      CAPTURE(r.all[i].ports.toStdString());
      REQUIRE(bool(route) == (r.all[i].passes >= 0));
      if(route)
      {
        CHECK(route->inlet == p.inlets()[r.all[i].passes]);
        CHECK(route->outlet == p.outlets()[0]);
      }
    }
    r.set(from);
    REQUIRE(r.start());
    r.buffers(8);
    r.check(from);
    // Every way from one state to another, several times
    for(auto s : {Bypassed, Muted, Bypassed, On, Bypassed, On, Muted, On, Muted, Bypassed})
      r.switch_to(s);
  });
}
}

TEST_CASE("Bypass by type of port: in an interval", "[bypass][ports][interval]")
{
  play_everywhere(Place::Interval);
}
TEST_CASE("Bypass by type of port: in a Nodal", "[bypass][ports][nodal]")
{
  play_everywhere(Place::Nodal);
}
TEST_CASE("Bypass by type of port: in a lane of steps", "[bypass][ports][effects]")
{
  play_everywhere(Place::EffectLane);
}
TEST_CASE("Bypass by type of port: in a clip of a track", "[bypass][ports][clips]")
{
  play_everywhere(Place::TrackClip);
}
TEST_CASE("Bypass by type of port: in a clip of a launcher", "[bypass][ports][clips]")
{
  play_everywhere(Place::LauncherClip);
}
TEST_CASE("Bypass by type of port: in a script that hosts", "[bypass][ports][js]")
{
  play_everywhere(Place::ScriptHost);
}

TEST_CASE("A bypass converts the signal to the declared outlet type", "[bypass][ports]")
{
  const auto type = GENERATE(ossia::val_type::FLOAT, ossia::val_type::INT);
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Rig r{*new_document(ctx), Place::Interval, {{"value>value", 0}}, 2};
    REQUIRE(r.start());
    const auto& setup = r.play->plug.context().setup;
    auto& p = *r.placed.processes.front();
    setup.inlets.at(p.inlets()[0]).second->target<ossia::value_port>()->type = type;
    setup.outlets.at(p.outlets()[0]).second->target<ossia::value_port>()->type
        = ossia::val_type::BOOL;
    r.switch_to(Bypassed);
    const auto& values = r.receivers.front().front().signal->values;
    REQUIRE_FALSE(values.empty());
    CHECK(ossia::all_of(values, [](const ossia::value& v) {
      return v.target<bool>() && *v.target<bool>();
    }));
    r.switch_to(Muted);
  });
}

TEST_CASE("A bypassed process has the channels of what enters", "[bypass][ports][audio]")
{
  const int channels = GENERATE(1, 2, 6, 40);
  CAPTURE(channels);
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    Rig r{*new_document(ctx), Place::Interval, {{"audio>audio", 0}, {"audio>", -1}}, channels};
    REQUIRE(r.start());
    for(auto s : {Bypassed, On, Muted, Bypassed, On})
      r.switch_to(s);
  });
}

namespace
{
JS::QmlSource script(const QString& ports)
{
  const auto sides = ports.split('>');
  QString qml = "import Score\nimport QtQuick\nScript {\n";
  int n = 0;
  for(int side : {0, 1})
    for(QString t : sides[side].split(',', Qt::SkipEmptyParts))
    {
      const QString name = "p" + QString::number(n++);
      if(t == "control")
        t = "FloatSlider";
      else
        t = t.left(1).toUpper() + t.mid(1) + (side ? "Outlet" : "Inlet");
      qml += QStringLiteral("  %1 { id: %2; objectName: \"%2\" }\n").arg(t, name);
    }
  qml += "  tick: function(token, state) { }\n}\n";
  return {qml, {}};
}
}

TEST_CASE("The ports of a script change while it is bypassed", "[bypass][ports][js][dynamic]")
{
  const auto state = GENERATE(Bypassed, Muted);
  CAPTURE(int(state));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto js = qobject_cast<JS::ProcessModel*>(
        add_process(doc, "846a5de5-47f9-46c5-a898-013cb20951d0", {}));
    REQUIRE(js);
    CommandDispatcher<> disp{doc.context().commandStack};
    const std::vector<Layout> edits{
        {"audio>audio", 0},        {"midi>midi", 0},
        {"value>value", 0},        {">audio", -1},
        {"audio,midi>midi", -1},   {"control,midi>midi,audio", 1},
        {"midi,audio>midi", 0},    {"audio,audio>audio,audio", 0},
        {"audio>", -1},            {">", -1},
        {"value,audio>value", 0},
#if defined(SCORE_HAS_GPU_JS)
        {"texture>texture", 0},    {"value,texture>texture", -1},
        {"control,texture>texture", 1}, {"texture>value", -1},
#endif
        {"audio>audio", 0}};
    disp.submit(new JS::EditScript{*js, script(edits[0].ports), doc.context()});

    Rig r{doc, *js, edits[0]};
    r.set(state);
    REQUIRE(r.start());
    r.buffers(8);
    r.check(state);
    const auto ports_are = [&](const Layout& l) {
      INFO(l.ports.toStdString());
      const auto sides = l.ports.split('>');
      REQUIRE(int(js->inlets().size()) == sides[0].split(',', Qt::SkipEmptyParts).size());
      REQUIRE(int(js->outlets().size()) == sides[1].split(',', Qt::SkipEmptyParts).size());
      r.play->sync();
      // For another kind of node: the script waits for the next play
      if(l.ports.contains("texture"))
      {
        r.buffers(8);
        const auto& setup = r.play->plug.context().setup;
        CHECK(!setup.outlets.contains(js->outlets()[0]));
        return;
      }
      r.all = {l};
      r.buffers(1);
      r.connect();
      r.buffers(8);
      r.check(state);
    };
    for(std::size_t i = 1; i < edits.size(); i++)
    {
      disp.submit(new JS::EditScript{*js, script(edits[i].ports), doc.context()});
      ports_are(edits[i]);
    }
    for(std::size_t i = edits.size() - 1; i > 0; i--)
    {
      doc.commandStack().undo();
      ports_are(edits[i - 1]);
    }
    r.switch_to(On);
    r.switch_to(Bypassed);
    r.switch_to(Muted);
  });
}

TEST_CASE("A script edited in a bypassed or muted process stays silent", "[bypass][ports][js][dynamic]")
{
  const auto state = GENERATE(Bypassed, Muted);
  CAPTURE(int(state));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto nodal = add_process(doc, "f5678806-c431-45c5-ae3a-fae5183380fb", {});
    REQUIRE(nodal);
    CommandDispatcher<> disp{doc.context().commandStack};
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal,
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0")),
        {},
        QPointF{}});
    auto js = qobject_cast<JS::ProcessModel*>(&*nodal->asHost()->childProcesses().begin());
    REQUIRE(js);
    disp.submit(new JS::EditScript{*js, script("audio>audio"), doc.context()});
    disp.submit(new Process::SetNodeState{*nodal, state});
    const auto expected = state == Muted ? ossia::node_state::muted
                                         : ossia::node_state::bypassed;
    // Null while the script waits for the next play
    const auto node_in = [&](Played& play) -> const ossia::graph_node* {
      auto& outlets = play.plug.context().setup.outlets;
      const auto it = outlets.find(js->outlets()[0]);
      return it != outlets.end() ? it->second.first.get() : nullptr;
    };
    {
      Played play{doc};
      play.buffers(2);
      REQUIRE(node_in(play));
      CHECK(node_in(play)->state() == expected);
#if defined(SCORE_HAS_GPU_JS)
      // A script that gets or loses texture ports is for another kind of node
      for(const auto& [ports, runs] :
          {std::pair{"texture>texture", false}, {"audio>audio", true},
           {"value>texture", false}})
      {
        CAPTURE(ports);
        disp.submit(new JS::EditScript{*js, script(ports), doc.context()});
        const auto is = [&](ossia::node_state s) {
          play.sync();
          const auto* node = node_in(play);
          CHECK(bool(node) == runs);
          if(node)
            CHECK(node->state() == s);
        };
        is(expected);
        disp.submit(new Process::SetNodeState{*nodal, On});
        is(ossia::node_state::active);
        doc.commandStack().undo();
        is(expected);
      }
#endif
    }
    Played again{doc};
    again.buffers(2);
    REQUIRE(node_in(again));
    CHECK(node_in(again)->state() == expected);
  });
}

TEST_CASE("The shader of a bypassed process changes", "[bypass][ports][dynamic]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto shader = [](const char* inputs, const char* body) {
      return Gfx::ShaderSource{
          {}, QStringLiteral("/*{ \"ISFVSN\": \"2\", \"INPUTS\": [ %1 ] }*/\n"
                             "void main() { gl_FragColor = %2; }\n")
                  .arg(inputs, body)};
    };
    constexpr auto image = R"_({ "NAME": "image", "TYPE": "image" })_";
    constexpr auto knob_image
        = R"_({ "NAME": "knob", "TYPE": "float" }, { "NAME": "image", "TYPE": "image" })_";
    auto filter = qobject_cast<Gfx::Filter::Model*>(
        add_process(doc, "74ca45ff-92c9-44a0-8f1a-754dea05ee1b", {}));
    REQUIRE(filter);
    CommandDispatcher<> disp{doc.context().commandStack};
    const std::vector<std::pair<Layout, Gfx::ShaderSource>> edits{
        {{"image>", 0}, shader(image, "1. - IMG_THIS_PIXEL(image)")},
        {{"none>", -1}, shader("", "vec4(1.)")},
        {{"knob,image>", 1}, shader(knob_image, "knob * IMG_THIS_PIXEL(image)")},
        {{"image>", 0}, shader(image, "IMG_THIS_PIXEL(image)")}};
    disp.submit(new Gfx::ChangeShader{*filter, edits[0].second, doc.context()});
    Rig r{doc, *filter, edits[0].first};
    r.set(Bypassed);
    REQUIRE(r.start());
    r.check(Bypassed);
    for(auto& [layout, source] : edits)
    {
      disp.submit(new Gfx::ChangeShader{*filter, source, doc.context()});
      REQUIRE(filter->outlets().size() == 1);
      r.all = {layout};
      r.play->sync();
      r.buffers(1);
      r.connect();
      r.buffers(2);
      r.check(Bypassed);
    }
    r.switch_to(On);
    r.switch_to(Muted);
    r.switch_to(Bypassed);
  });
}

TEST_CASE("The number of inputs of a bypassed process changes", "[bypass][ports][dynamic]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& doc = *new_document(ctx);
    auto mux = add_process(doc, "deb6c556-afda-47c2-b545-d74c8e3958e4", {});
    if(!mux)
      SKIP("Mux is not built");
    const auto first = [&](int inputs) {
      return Layout{QString::number(inputs), inputs > 0 ? int(mux->inlets().size()) - inputs : -1};
    };
    Rig r{doc, *mux, first(2)};
    r.set(Bypassed);
    REQUIRE(r.start());
    r.check(Bypassed);
    for(int inputs : {5, 1, 0, 3, 2})
    {
      auto count = qobject_cast<Process::ControlInlet*>(mux->inlets()[0]);
      REQUIRE(count);
      count->setValue(inputs);
      QApplication::processEvents();
      REQUIRE(int(mux->inlets().size()) == 2 + inputs);
      r.all = {first(inputs)};
      r.play->sync();
      r.buffers(1);
      r.connect();
      r.buffers(2);
      r.check(Bypassed);
    }
    r.switch_to(On);
    r.switch_to(Bypassed);
  });
}

TEST_CASE("What contains a process is bypassed or muted", "[bypass][ports][containers]")
{
  const auto place = GENERATE(
      Place::Nodal, Place::ScriptHost, Place::TrackClip, Place::LauncherClip);
  CAPTURE(int(place));
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    register_ports_process(ctx);
    auto& doc = *new_document(ctx);
    Rig r{doc, place, {{">audio,midi,value", -1}, {"audio>audio", 0}}, 2};
    CommandDispatcher<> disp{doc.context().commandStack};
    for(auto p : r.placed.processes)
      for(auto o : p->outlets())
        if(!o->propagate())
          disp.submit(new Process::SetPropagate{*o, true});
    Process::ProcessModel* container{};
    for(auto& p : base_interval(doc).processes)
      if(!qobject_cast<Scenario::ProcessModel*>(&p))
        container = &p;
    REQUIRE(container);
    REQUIRE(r.start());

    auto& play = *r.play;
    auto out = std::make_shared<receiver>();
    r.add(out);
    for(auto which : {ossia::audio_port::which, ossia::midi_port::which})
      play.connect(
          play.base_node(), play.base_out(which), out,
          Played::of_kind(out->root_inputs(), which));
    const auto heard = [&] {
      r.buffers(8);
      out->forget();
      r.buffers(4);
    };
    heard();
    CHECK(out->highest > own_level);
    const double level = out->highest;
    const bool notes = !out->started.empty();
    CHECK(notes);
    for(auto s : {Bypassed, On, Muted, Bypassed, Muted, On, Bypassed, On})
    {
      INFO(int(s));
      disp.submit(new Process::SetNodeState{*container, s});
      play.sync();
      heard();
      CHECK(out->highest == (s == On ? level : 0.));
      CHECK(out->started.empty() == (s != On));
      if(s != On)
        CHECK(out->sounding.empty());
    }
  });
}
