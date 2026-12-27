// Textures, meshes and scenes made in nested intervals are drawn at the root of
// a document played by the engine: the images are read back.

#include "GfxPlayedFixture.hpp"

#include <Scenario/Process/ScenarioExecution.hpp>

#include <score/model/ComponentUtils.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

TEST_CASE("Textures leave nested intervals, stacked in order", "[gfx][forward]")
{
  with_document([](Fixture& f) {
    auto b = f.nested({{isf_filter, solid("1., 0., 0.")}, {isf_filter, solid("0., 1., 0.")}});
    auto& main = base_scenario(f.doc);
    auto& out = f.add_port(main, false, PortType::Texture);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    f.start(shown);

    auto& top = of_type(b.processes[0]->outlets(), PortType::Texture);
    auto& bottom = of_type(b.processes[1]->outlets(), PortType::Texture);
    CHECK_FALSE(top.propagate());
    CHECK(f.center() == black);

    f.commands().submit(new Process::SetPropagate{bottom, true});
    CHECK(f.center() == green);

    // The highest interval on the screen is above.
    f.commands().submit(new Process::SetPropagate{top, true});
    CHECK(f.center() == red);

    b.boxes[0]->setHeightPercentage(0.9);
    CHECK(f.center() == green);
    b.boxes[0]->setHeightPercentage(0.1);
    CHECK(f.center() == red);

    f.doc.context().document.commandStack().undo();
    CHECK(f.center() == green);
  });
}

TEST_CASE("Leaving intervals adds nothing to render", "[gfx][forward]")
{
  Fixture::Graph cabled, forwarded;
  with_document([&](Fixture& f) {
    auto b = f.nested({{isf_filter, solid("1., 0., 0.")}, {isf_filter, solid("0., 1., 0.")}});
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(
        of_type(b.processes[0]->outlets(), PortType::Texture),
        of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    CHECK(f.center() == red);
    cabled = f.graph();
    // The sink, the shader shown, and the one with a cable to it
    CHECK(cabled.nodes.size() == 3);
    CHECK(cabled.passes == 2);
    CHECK(f.play->forwarding_nodes() == 0);
  });
  if(cabled.nodes.empty())
    SKIP("nothing rendered");

  with_document([&](Fixture& f) {
    auto b = f.nested({{isf_filter, solid("1., 0., 0.")}, {isf_filter, solid("0., 1., 0.")}});
    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Texture);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    f.commands().submit(new Process::SetPropagate{
        of_type(b.processes[0]->outlets(), PortType::Texture), true});
    f.start(shown);
    CHECK(f.center() == red);
    forwarded = f.graph();
  });
  CHECK(forwarded.nodes.size() == cabled.nodes.size());
  CHECK(forwarded.passes == cabled.passes);
  CHECK(forwarded.renderers == cabled.renderers);
}

TEST_CASE("The fades of an interval are dissolves", "[gfx][forward][fades]")
{
  with_document([](Fixture& f) {
    auto b = f.nested({{isf_filter, solid("0., 1., 0.")}, {isf_filter, solid("1., 0., 0.")}});
    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Texture);
    for(auto p : b.processes)
      f.commands().submit(
          new Process::SetPropagate{of_type(p->outlets(), PortType::Texture), true});
    f.add_window();
    f.to_window(out);
    f.start();
    CHECK(f.center() == green);
    const auto plain = f.graph();

    auto exec = score::findComponent<Execution::ScenarioComponentBase>(
        b.inner->components());
    REQUIRE(exec);
    const auto now = [&] { return double(f.play->frames) / f.play->rate(); };
    const auto fades = [&](bool in) {
      const double from = now();
      int during = 0;
      while(now() < from + 0.38)
      {
        const auto shown = f.center();
        const double t = std::clamp((now() - from) / 0.4, 0., 1.);
        const double opacity = in ? t : 1. - t;
        CAPTURE(in, t, shown);
        CHECK(std::abs(shown[1] - 255. * opacity) < 2.);
        CHECK(std::abs(shown[0] - 255. * (1. - opacity)) < 2.);
        during += opacity > 0.1 && opacity < 0.9;
        f.ticks(3);
      }
      CHECK(during > 5);
      f.ticks(int(0.1 * f.play->rate() / Played::buffer));
    };

    exec->stopInterval(
        *b.boxes[0], {.quantization = 0., .fade = TimeVal::fromMsecs(400)});
    fades(false);
    CHECK(f.center() == red);

    exec->launchInterval(
        *b.boxes[0], {.quantization = 0., .fade = TimeVal::fromMsecs(400)});
    fades(true);
    CHECK(f.center() == green);

    // It costs nothing once it is over, nor to an interval that has none
    CHECK(f.graph().nodes == plain.nodes);
    CHECK(f.graph().passes == plain.passes);
    CHECK(f.graph().renderers == plain.renderers);

    exec->stopInterval(*b.boxes[0], {.quantization = 0.});
    CHECK(f.center() == red);
    exec->launchInterval(*b.boxes[0], {.quantization = 0.});
    CHECK(f.center() == green);
  });
}

TEST_CASE("The cost of the fades of intervals", "[.bench][forward]")
{
  const bool fades = GENERATE(false, true);
  with_document([&](Fixture& f) {
    auto b = f.nested(std::vector<std::pair<const char*, QString>>(
        8, {isf_filter, solid("0., 1., 0.")}));
    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Texture);
    for(auto p : b.processes)
      f.commands().submit(
          new Process::SetPropagate{of_type(p->outlets(), PortType::Texture), true});
    f.add_window().setSize(QSize{1920, 1080});
    f.to_window(out);
    f.start();
    auto exec = score::findComponent<Execution::ScenarioComponentBase>(
        b.inner->components());
    REQUIRE(exec);
    (void)f.image();
    if(fades)
      for(auto box : b.boxes)
        exec->stopInterval(
            *box, {.quantization = 0., .fade = TimeVal::fromMsecs(30000)});
    const auto passes = f.graph().passes;
    CHECK(passes == (fades ? 16 : 8));
    std::vector<double> tick, frame;
    const auto timed = [](std::vector<double>& us, auto run) {
      const auto t0 = std::chrono::steady_clock::now();
      run();
      us.push_back(std::chrono::duration<double, std::micro>(
                       std::chrono::steady_clock::now() - t0)
                       .count());
    };
    for(int i = 0; i < 1000; i++)
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      f.gfx.exec.startTick({});
      timed(tick, [&] { f.play->one_buffer(); });
      f.gfx.exec.endTick({});
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      f.gfx.context.updateGraph();
      if(i % 5 == 0)
        timed(frame, [&] { f.gfx.context.renderFrames(1); });
    }
    std::ranges::sort(tick);
    std::ranges::sort(frame);
    WARN(
        (fades ? "fading" : "plain")
        << ": " << passes << " passes; tick median " << tick[500] << " us, p99 "
        << tick[990] << ", max " << tick.back() << "; frame median " << frame[100]
        << " us, p99 " << frame[198] << ", max " << frame.back());
  }, qgetenv("SCORE_TEST_API") == "vulkan" ? score::gfx::Vulkan : score::gfx::OpenGL);
}

TEST_CASE("The cables of a texture inlet are stacked in the order asked", "[gfx][forward]")
{
  with_document([](Fixture& f) {
    auto& a = f.add(isf_filter, solid("1., 0., 0."));
    auto& b = f.add(isf_filter, solid("0., 1., 0."));
    auto& c = f.add(isf_filter, solid("0., 0., 1."));
    auto& shown = f.add(isf_filter, passthrough);
    auto& in = safe_cast<Process::Inlet&>(of_type(shown.inlets(), PortType::Texture));
    auto& ca = f.cable(of_type(a.outlets(), PortType::Texture), in);
    auto& cb = f.cable(of_type(b.outlets(), PortType::Texture), in);
    auto& cc = f.cable(of_type(c.outlets(), PortType::Texture), in);
    f.commands().submit(new Process::ReorderCables{in, {&cb, &cc, &ca}, f.doc.context()});
    f.start(shown);
    CHECK(f.center() == red);

    f.commands().submit(new Process::ReorderCables{in, {&ca, &cc, &cb}, f.doc.context()});
    CHECK(f.center() == green);
    f.commands().submit(new Process::ReorderCables{in, {&ca, &cb, &cc}, f.doc.context()});
    CHECK(f.center() == blue);
    f.doc.context().document.commandStack().undo();
    CHECK(f.center() == green);
  });
}

TEST_CASE("A mesh and a scene leave nested intervals", "[gfx][forward]")
{
  with_document([](Fixture& f) {
    auto b = f.nested({{cube, {}}, {pbr_mesh, {}}});
    auto& mesh = safe_cast<Process::Outlet&>(
        of_type(b.processes[0]->outlets(), PortType::Geometry));
    auto& scene = safe_cast<Process::Outlet&>(
        of_type(b.processes[1]->outlets(), PortType::Geometry));
    f.cable(mesh, of_type(b.processes[1]->inlets(), PortType::Geometry));

    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Geometry);
    auto& shown = f.add(viewer);
    auto& in = of_type(shown.inlets(), PortType::Geometry);
    f.start(shown);

    auto undo = [&] { f.doc.context().document.commandStack().undo(); };
    using image = score::test::gfx::ReadbackImage;
    auto differing = [&](const image& a, const image& b) {
      REQUIRE(a.valid());
      REQUIRE(a.bytes.size() == b.bytes.size());
      int n = 0;
      for(int y = 0; y < a.height; y++)
        for(int x = 0; x < a.width; x++)
          if(const auto p = a.at(x, y), q = b.at(x, y);
             std::abs(p[0] - q[0]) + std::abs(p[1] - q[1]) + std::abs(p[2] - q[2]) > 30)
            n++;
      return n;
    };

    for(auto* port : {&scene, &mesh})
    {
      // What a cable straight to it shows
      f.cable(*port, in);
      const auto direct = f.image();
      undo();
      const auto without = f.image();
      CHECK(differing(direct, without) > 50);

      f.cable(out, in);
      CHECK(differing(f.image(), without) == 0);
      f.commands().submit(new Process::SetPropagate{*port, true});
      CHECK(f.image().bytes == direct.bytes);

      undo();
      CHECK(differing(f.image(), without) == 0);
      undo();
    }
  });
}

TEST_CASE("The scenes of several cables are merged in the order asked", "[gfx][forward]")
{
  with_document([](Fixture& f) {
    auto& mesh = f.add(cube);
    auto& a = f.add(pbr_mesh);
    auto& b = f.add(pbr_mesh);
    auto& display = f.add(model_display);
    for(auto p : {&a, &b})
      f.cable(
          of_type(mesh.outlets(), PortType::Geometry),
          of_type(p->inlets(), PortType::Geometry));
    auto& in = safe_cast<Process::Inlet&>(of_type(display.inlets(), PortType::Geometry));
    auto& ca = f.cable(of_type(a.outlets(), PortType::Geometry), in);
    auto& cb = f.cable(of_type(b.outlets(), PortType::Geometry), in);
    f.commands().submit(new Process::ReorderCables{in, {&ca, &cb}, f.doc.context()});
    f.start(display);

    auto objects = [&] {
      (void)f.image();
      std::vector<const void*> roots;
      REQUIRE(!f.sink->input[0]->edges.empty());
      auto node = f.sink->input[0]->edges[0]->source->node;
      REQUIRE(!node->renderedNodes.empty());
      const auto& scene = node->renderedNodes.begin()->second->scene;
      if(scene.state && scene.state->roots)
        for(auto& r : *scene.state->roots)
          roots.push_back(r.get());
      return roots;
    };
    const auto before = objects();
    REQUIRE(before.size() == 2);

    f.commands().submit(new Process::ReorderCables{in, {&cb, &ca}, f.doc.context()});
    CHECK(objects() == std::vector{before[1], before[0]});
    f.doc.context().document.commandStack().undo();
    CHECK(objects() == before);
  });
}

TEST_CASE("Textures and meshes go through a Nodal process", "[gfx][nodal]")
{
  with_document([](Fixture& f) {
    auto& nodal = safe_cast<Nodal::Model&>(f.add("f5678806-c431-45c5-ae3a-fae5183380fb"));
    auto& tex_in = f.add_port(nodal, true, PortType::Texture);
    auto& tex_out = f.add_port(nodal, false, PortType::Texture);
    auto& geo_in = f.add_port(nodal, true, PortType::Geometry);
    auto& geo_out = f.add_port(nodal, false, PortType::Geometry);
    auto cmd = new Scenario::Command::AddChildProcess{
        nodal, key(isf_filter), QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() { gl_FragColor = vec4(IMG_THIS_PIXEL(image).grb, 1.); }
)_"),
        QPointF{}};
    const auto id = cmd->processId();
    f.commands().submit(cmd);
    auto& fx = nodal.nodes.at(id);
    f.cable(
        *nodal.portsNode(true)->find(tex_in.id()),
        of_type(fx.inlets(), PortType::Texture));
    f.cable(
        of_type(fx.outlets(), PortType::Texture),
        *nodal.portsNode(false)->find(tex_out.id()));
    f.cable(
        *nodal.portsNode(true)->find(geo_in.id()),
        *nodal.portsNode(false)->find(geo_out.id()));

    auto& src = f.add(isf_filter, solid("1., 0., 0."));
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(of_type(src.outlets(), PortType::Texture), tex_in);
    f.cable(tex_out, of_type(shown.inlets(), PortType::Texture));
    auto& mesh = f.add(cube);
    auto& display = f.add(model_display);
    f.cable(of_type(mesh.outlets(), PortType::Geometry), geo_in);
    auto& last = f.cable(geo_out, of_type(display.inlets(), PortType::Geometry));
    f.start(shown);
    CHECK(f.center() == green);

    f.show(display);
    const auto through = f.image();
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(f.doc);
    f.commands().submit(new Dataflow::RemoveCable{model, last});
    const auto without = f.image();
    REQUIRE(through.valid());
    CHECK(through.bytes != without.bytes);

    f.cable(of_type(mesh.outlets(), PortType::Geometry),
            of_type(display.inlets(), PortType::Geometry));
    CHECK(f.image().bytes == through.bytes);
  });
}

namespace
{
//! As the address of a camera: links the node that draws it to what reads it.
struct drawn_address final : ossia::gfx::texture_parameter
{
  Gfx::GfxExecutionAction& exec;
  int32_t node;
  drawn_address(ossia::net::node_base& n, Gfx::GfxExecutionAction& e, int32_t drawn)
      : texture_parameter{n}
      , exec{e}
      , node{drawn}
  {
  }
  void pull_texture(ossia::gfx::port_index idx) override
  {
    exec.setEdge(
        Gfx::port_index{node, 0}, idx, Process::CableType::ImmediateGlutton);
  }
};
}

TEST_CASE("The texture of an address goes through lanes and Nodals", "[gfx][effects][forward]")
{
  with_document([](Fixture& f) {
    using namespace score::test::effects;
    auto& dc = f.doc.context();
    auto& seq = make(f.doc);
    REQUIRE(addLane(seq, -1, laneGraphKey(), {}, dc));
    REQUIRE(addLane(seq, -1, key(isf_filter), passthrough, dc));
    setPattern(seq, dc, pattern(seq, {"1111", "----"}));
    auto& nodal = *seq.graph(seq.lanes()[0]);
    auto& red_source = f.add(isf_filter, solid("1., 0., 0."));
    f.start(red_source);
    CHECK(f.center() == red);

    ossia::net::generic_device dev;
    drawn_address address{dev.get_root_node(), f.gfx.exec, f.source_id};
    auto& inlets = f.play->plug.context().setup.inlets;
    auto it = inlets.find(seq.inlet(PortType::Texture));
    REQUIRE(it != inlets.end());
    auto* inlet = it->second.second;
    inlet->address = &address;

    auto& shown = f.add(isf_filter, passthrough);
    f.cable(
        *seq.outlet(PortType::Texture), of_type(shown.inlets(), PortType::Texture));
    f.show(shown);
    CHECK(f.center() == red);

    auto fx = insertEffect(nodal, key(isf_filter), QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() { gl_FragColor = vec4(IMG_THIS_PIXEL(image).grb, 1.); }
)_"), dc);
    REQUIRE(fx);
    CHECK(f.center() == green);
    f.doc.commandStack().undo();
    CHECK(f.center() == red);

    inlet->address = {};
    CHECK(f.center() == black);
  });
}

namespace
{
//! An effect sequencer with its texture shown, or its geometry in a display.
struct Steps
{
  Fixture& f;
  EffectSequencer::Model& seq{score::test::effects::make(f.doc)};
  const score::DocumentContext& ctx{f.doc.context()};
  void lane(const char* uuid, const QString& data = {})
  {
    REQUIRE(EffectSequencer::addLane(seq, -1, key(uuid), data, ctx));
  }
  void steps(std::vector<std::string_view> rows)
  {
    score::test::effects::setPattern(
        seq, ctx, score::test::effects::pattern(seq, std::move(rows)));
  }
  Process::ProcessModel& shown()
  {
    auto& res = f.add(isf_filter, passthrough);
    f.cable(*seq.outlet(PortType::Texture), of_type(res.inlets(), PortType::Texture));
    return res;
  }
};
}

TEST_CASE("Lanes of steps draw the meshes that come in", "[gfx][effects][types]")
{
  with_document([](Fixture& f) {
    Steps s{f};
    s.lane(model_display);
    CHECK(s.seq.hasInlet(PortType::Geometry));
    CHECK(s.seq.hasOutlet(PortType::Texture));
    s.steps({"1222"});
    auto& mesh = f.add(cube);
    f.cable(of_type(mesh.outlets(), PortType::Geometry), *s.seq.inlet(PortType::Geometry));
    auto& reference = f.add(model_display);
    f.cable(
        of_type(mesh.outlets(), PortType::Geometry),
        of_type(reference.inlets(), PortType::Geometry));
    auto& shown = s.shown();
    f.start(shown);
    const auto drawn = f.image();
    REQUIRE(drawn.valid());
    f.show(reference);
    CHECK(f.image().bytes == drawn.bytes);

    f.show(shown);
    s.steps({"----"});
    CHECK(f.image().bytes != drawn.bytes);
    CHECK(f.center() == black);
    s.steps({"1222"});
    CHECK(f.image().bytes == drawn.bytes);
  });
}

TEST_CASE("Two lanes of steps that make meshes give both", "[gfx][effects][types]")
{
  const auto routing
      = GENERATE(EffectSequencer::Routing::Series, EffectSequencer::Routing::Parallel);
  CAPTURE(int(routing));
  with_document([=](Fixture& f) {
    Steps s{f};
    s.seq.setRouting(routing);
    s.lane(cube);
    s.lane("cf8a328a-1ba6-47f8-929f-2168bdec90b0");
    CHECK(!s.seq.hasInlet(PortType::Geometry));
    REQUIRE(s.seq.hasOutlet(PortType::Geometry));
    auto& display = f.add(model_display);
    f.cable(
        *s.seq.outlet(PortType::Geometry), of_type(display.inlets(), PortType::Geometry));
    f.start(display);
    const auto image = [&](std::vector<std::string_view> rows) {
      s.steps(std::move(rows));
      const auto res = f.image();
      REQUIRE(res.valid());
      return res.bytes;
    };
    const auto none = image({"----", "----"});
    const auto first = image({"1222", "----"});
    const auto second = image({"----", "1222"});
    const auto both = image({"1222", "1222"});
    CHECK(first != none);
    CHECK(second != none);
    CHECK(first != second);
    CHECK(both != none);
    CHECK((both != first || both != second));

    // As when they are cabled without the sequencer
    auto& a = f.add(cube);
    auto& b = f.add("cf8a328a-1ba6-47f8-929f-2168bdec90b0");
    auto& reference = f.add(model_display);
    for(auto p : {&a, &b})
      f.cable(
          of_type(p->outlets(), PortType::Geometry),
          of_type(reference.inlets(), PortType::Geometry));
    f.show(reference);
    CHECK(f.image().bytes == both);
  });
}

TEST_CASE("A lane of steps that draws goes over the others", "[gfx][effects][types]")
{
  const auto routing
      = GENERATE(EffectSequencer::Routing::Series, EffectSequencer::Routing::Parallel);
  CAPTURE(int(routing));
  with_document([=](Fixture& f) {
    Steps s{f};
    s.seq.setRouting(routing);
    s.lane(isf_filter, solid("1., 0., 0."));
    s.lane(isf_filter, solid("0., 1., 0."));
    CHECK(!s.seq.hasInlet(PortType::Texture));
    auto& shown = s.shown();
    s.steps({"1222", "----"});
    f.start(shown);
    CHECK(f.center() == red);
    s.steps({"1222", "1222"});
    CHECK(f.center() == green);
    s.steps({"----", "----"});
    CHECK(f.center() == black);

    // Half of it over the first one
    s.steps({"1222", "1222"});
    auto lanes = s.seq.lanes();
    lanes[1].mix = 0.5f;
    f.commands().submit(new EffectSequencer::EditLanes{s.seq, lanes});
    const auto c = f.center();
    INFO(c[0] << " " << c[1]);
    CHECK(std::abs(c[0] - 128) <= 2);
    CHECK(std::abs(c[1] - 128) <= 2);

    // The last lane that gives an image goes: the outlet follows
    EffectSequencer::removeLane(s.seq, lanes[1].id, s.ctx);
    CHECK(f.center() == red);
    f.commands();
    f.doc.commandStack().undo();
    CHECK(std::abs(f.center()[0] - 128) <= 2);
  });
}

TEST_CASE("In parallel, an effect takes the input away from a lane that draws", "[gfx][effects][types]")
{
  with_document([](Fixture& f) {
    Steps s{f};
    s.seq.setRouting(EffectSequencer::Routing::Parallel);
    s.lane(isf_filter, solid("1., 0., 0."));
    s.lane(isf_filter, passthrough);
    auto lanes = s.seq.lanes();
    lanes[0].mix = 0.5f;
    lanes[1].mix = 0.5f;
    f.commands().submit(new EffectSequencer::EditLanes{s.seq, lanes});
    auto& input = f.add(isf_filter, solid("0., 1., 0."));
    f.cable(
        of_type(input.outlets(), PortType::Texture), *s.seq.inlet(PortType::Texture));
    auto& shown = s.shown();
    const auto near = [&](int r, int g) {
      const auto c = f.center();
      INFO(c[0] << " " << c[1]);
      CHECK(std::abs(c[0] - r) <= 2);
      CHECK(std::abs(c[1] - g) <= 2);
    };
    s.steps({"1222", "----"});
    f.start(shown);
    near(128, 128);
    // The input only comes through the effect
    s.steps({"1222", "1222"});
    near(64, 128);
  });
}

TEST_CASE("A bypassed Nodal process gives the textures and meshes it receives", "[gfx][nodal][bypass]")
{
  with_document([](Fixture& f) {
    using enum Process::NodeState;
    auto& nodal = safe_cast<Nodal::Model&>(f.add("f5678806-c431-45c5-ae3a-fae5183380fb"));
    auto& tex_in = f.add_port(nodal, true, PortType::Texture);
    auto& geo_in = f.add_port(nodal, true, PortType::Geometry);
    auto& geo_out = f.add_port(nodal, false, PortType::Geometry);
    auto& tex_out = f.add_port(nodal, false, PortType::Texture);
    const auto child = [&](const QString& shader) -> Process::ProcessModel& {
      auto cmd = new Scenario::Command::AddChildProcess{
          nodal, key(isf_filter), shader, QPointF{}};
      const auto id = cmd->processId();
      f.commands().submit(cmd);
      return nodal.nodes.at(id);
    };
    auto& fx = child(solid("0., 1., 0."));
    f.cable(
        of_type(fx.outlets(), PortType::Texture),
        *nodal.portsNode(false)->find(tex_out.id()));

    auto& src = f.add(isf_filter, solid("1., 0., 0."));
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(of_type(src.outlets(), PortType::Texture), tex_in);
    f.cable(tex_out, of_type(shown.inlets(), PortType::Texture));
    auto& mesh = f.add(cube);
    auto& display = f.add(model_display);
    auto& in = of_type(display.inlets(), PortType::Geometry);
    f.cable(of_type(mesh.outlets(), PortType::Geometry), geo_in);
    f.cable(geo_out, in);
    f.start(shown);
    CHECK(f.center() == green);
    f.show(display);
    const auto without = f.image();

    f.commands().submit(new Process::SetNodeState{nodal, Bypassed});
    const auto through = f.image();
    CHECK(through.bytes != without.bytes);
    f.show(shown);
    CHECK(f.center() == red);

    f.commands().submit(new Process::SetNodeState{nodal, Muted});
    CHECK(f.center() == black);
    f.commands().submit(new Process::SetNodeState{nodal, On});
    CHECK(f.center() == green);
    f.show(display);
    CHECK(f.image().bytes == without.bytes);

    // As if it was cabled straight
    f.cable(of_type(mesh.outlets(), PortType::Geometry), in);
    CHECK(f.image().bytes == through.bytes);
  });
}

TEST_CASE("A bypassed scenario draws nothing of its intervals", "[gfx][forward][bypass]")
{
  with_document([](Fixture& f) {
    using enum Process::NodeState;
    auto b = f.nested({{isf_filter, solid("1., 0., 0.")}, {isf_filter, solid("0., 1., 0.")}});
    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Texture);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    for(auto p : b.processes)
      f.commands().submit(
          new Process::SetPropagate{of_type(p->outlets(), PortType::Texture), true});
    f.start(shown);
    CHECK(f.center() == red);

    for(const Process::ProcessModel* p :
        std::initializer_list<const Process::ProcessModel*>{b.inner, &base_scenario(f.doc)})
    {
      f.commands().submit(new Process::SetNodeState{*p, Bypassed});
      CHECK(f.center() == black);
      f.commands().submit(new Process::SetNodeState{*p, On});
      CHECK(f.center() == red);
    }

    // Alone, it has no picture to let through: what is under shows
    f.commands().submit(new Process::SetNodeState{*b.processes[0], Bypassed});
    CHECK(f.center() == green);
  });
}

TEST_CASE("A scene goes through a bypassed process", "[gfx][bypass][scene]")
{
  with_document([](Fixture& f) {
    using enum Process::NodeState;
    auto& mesh = f.add(cube);
    auto& material = f.add(pbr_mesh);
    auto& moved = f.add(transform);
    control_named(moved, "Position").setValue(ossia::make_vec(0.5f, 0.f, 0.f));
    auto& display = f.add(model_display);
    auto& from = of_type(material.outlets(), PortType::Geometry);
    auto& in = of_type(display.inlets(), PortType::Geometry);
    f.cable(of_type(mesh.outlets(), PortType::Geometry), of_type(material.inlets(), PortType::Geometry));
    f.cable(from, of_type(moved.inlets(), PortType::Geometry));
    f.cable(of_type(moved.outlets(), PortType::Geometry), in);
    REQUIRE(moved.bypassPorts());
    f.start(display);

    const auto roots = [&] {
      (void)f.image();
      std::vector<const void*> roots;
      REQUIRE(!f.sink->input[0]->edges.empty());
      auto node = f.sink->input[0]->edges[0]->source->node;
      REQUIRE(!node->renderedNodes.empty());
      const auto& scene = node->renderedNodes.begin()->second->scene;
      if(scene.state && scene.state->roots)
        for(auto& r : *scene.state->roots)
          roots.push_back(r.get());
      return roots;
    };
    const auto changed = roots();
    f.commands().submit(new Process::SetNodeState{moved, Bypassed});
    const auto through = roots();
    REQUIRE(!through.empty());
    CHECK(through != changed);

    f.commands().submit(new Process::SetNodeState{moved, On});
    const auto restored = roots();
    CHECK(restored != through);

    // As if it was cabled straight
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(f.doc);
    for(auto& c : model.cables)
      if(&c.sink().find(f.doc.context()) == &in)
      {
        f.commands().submit(new Dataflow::RemoveCable{model, c});
        break;
      }
    f.cable(from, in);
    const auto straight = roots();
    CHECK(straight == through);
  });
}

#if defined(SCORE_TEST_CLIPS)
TEST_CASE("The images of clips are stacked by layer", "[gfx][forward][clips]")
{
  with_document([](Fixture& f) {
    auto& track = static_cast<Clips::Track::Model&>(
        f.add("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"));
    const auto& ctx = f.doc.context();
    const auto clip = [&](const char* color) -> Clips::TrackClip& {
      Clips::EditBuilder edit{ctx};
      const auto id
          = edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(60000));
      f.commands().submit(new Clips::Command::AddClips{edit.finish()});
      auto& c = track.clips.at(id);
      Scenario::Command::Macro m{new Clips::Command::DropInTrack, ctx};
      REQUIRE(m.createProcessInNewSlot(c.content(), key(isf_filter), solid(color)));
      Clips::forwardOutlets(m, c.content());
      m.commit();
      return c;
    };
    const auto layer = [&](Clips::TrackClip& c, int32_t l) {
      Clips::EditBuilder edit{ctx};
      auto p = c.placement();
      p.layer = l;
      edit.place(c, p);
      f.commands().submit(new Clips::Command::MoveClips{edit.finish()});
    };
    auto& a = clip("1., 0., 0.");
    auto& b = clip("0., 1., 0.");
    layer(a, 1);
    layer(b, 2);

    auto& out = of_type(track.outlets(), PortType::Texture);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    CHECK(f.center() == green);
    layer(a, 3);
    CHECK(f.center() == red);
    f.doc.context().document.commandStack().undo();
    CHECK(f.center() == green);
  });
}

TEST_CASE("The images of lanes are stacked in their order", "[gfx][forward][clips]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto nested = f.nested({{"6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {}}});
    auto& launcher = static_cast<Clips::Launcher::Model&>(*nested.processes[0]);
    f.commands().submit(new Scenario::Command::SetSceneSettings{
        *nested.boxes[0], 0., std::chrono::milliseconds{0}});
    std::vector<Id<Clips::LauncherClip>> clips;
    for(auto color : {"1., 0., 0.", "0., 1., 0."})
    {
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
      const auto ids
          = Clips::Launcher::addEmptyClip(m, launcher, {int(clips.size()), 0});
      REQUIRE(ids.size() == 1);
      clips.push_back(ids[0]);
      auto& content = launcher.clips.at(ids[0]).content();
      REQUIRE(m.createProcessInNewSlot(content, key(isf_filter), solid(color)));
      Clips::forwardOutlets(m, content);
      m.commit();
    }
    REQUIRE(launcher.outlets().size() == 2);
    const auto lane = launcher.lanes()[1].id;
    auto& of_lane = *launcher.lanePorts().find(lane, PortType::Texture);

    auto& out = f.add_port(base_scenario(f.doc), false, PortType::Texture);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    auto& apart = f.add(isf_filter, passthrough);
    f.cable(of_lane, of_type(apart.inlets(), PortType::Texture));
    CHECK(of_lane.propagate());

    f.start(shown);
    for(const auto& id : clips)
      Clips::Launcher::launch(launcher, {.clip = id});
    CHECK(f.center() == green);
    f.commands().submit(new Process::SetPropagate{of_lane, false});
    CHECK(f.center() == red);
    f.doc.context().document.commandStack().undo();
    CHECK(f.center() == green);

    Clips::EditBuilder edit{ctx};
    Clips::Launcher::moveLane(edit, launcher, lane, 0);
    f.commands().submit(new Clips::Command::EditLanes{edit.finish()});
    CHECK(f.center() == red);
    f.show(apart);
    CHECK(f.center() == green);
  });
}

namespace
{
//! Clips which are each of one colour, on one layer of some tracks
struct Stacks
{
  Fixture& f;
  double alpha{1.};
  const score::DocumentContext& ctx{f.doc.context()};
  std::vector<Clips::Track::Model*> tracks;
  Process::ProcessModel* shown{};

  static constexpr rgb colors[]{red, green, blue, {255, 255, 0}, {0, 255, 255}};

  void track()
  {
    tracks.push_back(&static_cast<Clips::Track::Model&>(
        f.add("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2")));
  }
  Clips::TrackClip& clip(Clips::Track::Model& track, int color)
  {
    Clips::EditBuilder edit{ctx};
    const auto id = edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(60000));
    f.commands().submit(new Clips::Command::AddClips{edit.finish()});
    auto& c = track.clips.at(id);
    const auto [r, g, b] = colors[color];
    Scenario::Command::Macro m{new Clips::Command::DropInTrack, ctx};
    REQUIRE(m.createProcessInNewSlot(
        c.content(), key(isf_filter),
        QStringLiteral(R"_(/*{ "ISFVSN": "2", "INPUTS": [] }*/
void main() { gl_FragColor = vec4(%1., %2., %3., %4); }
)_").arg(r / 255).arg(g / 255).arg(b / 255).arg(alpha, 0, 'f', 2)));
    // The colour goes with the copies
    m.submit(new Scenario::Command::ChangeElementName<Clips::TrackClip>{
        c, QString::number(color)});
    Clips::forwardOutlets(m, c.content());
    m.commit();
    return c;
  }
  void show()
  {
    shown = &f.add(isf_filter, passthrough);
    for(auto t : tracks)
      f.cable(
          of_type(t->outlets(), PortType::Texture),
          of_type(shown->inlets(), PortType::Texture));
    f.start(*shown);
  }

  //! As the clips are drawn in the interface, from bottom to top
  std::vector<int> stack(const Clips::Track::Model& track) const
  {
    std::vector<Clips::Track::RowItem> items;
    for(auto& c : track.clips)
      items.push_back(Clips::Track::rowItem(c.placement(), c.id_val(), &c));
    std::ranges::sort(items, Clips::Track::isBelow);
    std::vector<int> res;
    for(auto& i : items)
      res.push_back(i.clip->metadata().getName().toInt());
    return res;
  }

  //! These colours, one over the other
  void check(const char* when, const std::vector<int>& expected)
  {
    INFO(when);
    std::array<double, 3> c{};
    for(int color : expected)
      for(int i = 0; i < 3; i++)
        c[i] = colors[color][i] * alpha + c[i] * (1. - alpha);
    const auto drawn = f.center();
    CAPTURE(expected, drawn, c);
    for(int i = 0; i < 3; i++)
      CHECK(std::abs(drawn[i] - c[i]) < 4.);
  }
  //! Now, and when it plays from the start
  void check_both(const char* when, const std::vector<int>& expected)
  {
    std::vector<int> model;
    for(auto t : tracks)
      ossia::insert_at_end(model, stack(*t));
    INFO(when);
    CHECK(model == expected);
    check(when, expected);
    f.restart(*shown);
    check("from the start", expected);
  }
};
}

TEST_CASE("The images of clips of one layer: the last one is above", "[gfx][forward][clips][layers]")
{
  const int count = GENERATE(2, 3);
  const double alpha = GENERATE(1., 0.5);
  CAPTURE(count, alpha);
  with_document([&](Fixture& f) {
    Stacks s{f, alpha};
    auto& stack = f.doc.commandStack();
    s.track();
    auto& track = *s.tracks[0];
    std::vector<Id<Clips::TrackClip>> ids;
    std::vector<int> all;
    for(int i = 0; i < count; i++)
    {
      ids.push_back(s.clip(track, i).id());
      all.push_back(i);
    }
    s.show();
    for(auto& c : track.clips)
      REQUIRE(c.layer() == 0);
    s.check_both("made", all);

    // Later, and back
    for(auto& id : ids)
    {
      Clips::EditBuilder edit{s.ctx};
      auto p = track.clips.at(id).placement();
      p.start = TimeVal::fromMsecs(1);
      edit.place(track, id, p);
      f.commands().submit(new Clips::Command::MoveClips{edit.finish()});
      s.check_both("moved", all);
      stack.undo();
      s.check_both("move undone", all);
      stack.redo();
      s.check_both("move redone", all);
    }

    // Away and back
    for(int i = 0; i < count; i++)
    {
      Clips::EditBuilder edit{s.ctx};
      edit.remove(track.clips.at(ids[i]));
      f.commands().submit(new Clips::Command::RemoveClips{edit.finish()});
      auto others = all;
      others.erase(others.begin() + i);
      s.check_both("removed", others);
      stack.undo();
      s.check_both("removal undone", all);
    }

    // A copy of the lowest is the last one
    {
      Clips::EditBuilder edit{s.ctx};
      auto& lowest = track.clips.at(ids[0]);
      edit.copy(lowest, track, lowest.placement());
      f.commands().submit(new Clips::Command::PasteClips{edit.finish()});
      auto more = all;
      more.push_back(0);
      s.check_both("copied", more);
      stack.undo();
      s.check_both("copy undone", all);
      stack.redo();
      s.check_both("copy redone", more);
      all = more;
    }

    // Added while it plays
    s.clip(track, 3);
    all.push_back(3);
    s.check_both("added", all);

    f.stop();
    const auto& app = score::GUIAppContext();
    auto last = &f.doc;
    for(const bool json : {true, false})
    {
      auto doc = json ? reload_via_json(app, *last) : reload_via_bytes(app, *last);
      REQUIRE(doc);
      app.docManager.forceCloseDocument(app, *std::exchange(last, doc));
      // A change of document stops the execution, in several goes
      for(int i = 0; i < 10; i++)
        QApplication::processEvents();
      Fixture g{*doc};
      Stacks r{g, alpha};
      for(auto& p : base_interval(*doc).processes)
        if(auto t = qobject_cast<Clips::Track::Model*>(&p))
          r.tracks.push_back(t);
        else if(p.concreteKey() == key(isf_filter))
          r.shown = &p;
      REQUIRE(r.shown);
      REQUIRE(r.tracks.size() == 1);
      g.start(*r.shown);
      r.check_both("reloaded", all);
    }
  });
}

TEST_CASE("The images of two tracks follow the order of their cables", "[gfx][forward][clips][layers]")
{
  const double alpha = GENERATE(1., 0.5);
  CAPTURE(alpha);
  with_document([&](Fixture& f) {
    Stacks s{f, alpha};
    s.track();
    s.track();
    s.clip(*s.tracks[1], 0);
    s.clip(*s.tracks[0], 1);
    s.clip(*s.tracks[1], 2);
    s.clip(*s.tracks[0], 3);
    s.show();
    auto& in = safe_cast<Process::Inlet&>(of_type(s.shown->inlets(), PortType::Texture));
    std::vector<Process::Cable*> cables;
    for(auto t : s.tracks)
      cables.push_back(
          &of_type(t->outlets(), PortType::Texture).cables()[0].find(s.ctx));

    f.commands().submit(new Process::ReorderCables{in, {cables[0], cables[1]}, s.ctx});
    s.check("first cable below", {1, 3, 0, 2});
    f.commands().submit(new Process::ReorderCables{in, {cables[1], cables[0]}, s.ctx});
    s.check("first cable above", {0, 2, 1, 3});
    f.restart(*s.shown);
    s.check("from the start", {0, 2, 1, 3});

    // The layers of a track count in it only
    Clips::EditBuilder edit{s.ctx};
    for(auto& c : s.tracks[1]->clips)
      if(c.metadata().getName() == "0")
      {
        auto p = c.placement();
        p.layer = 5;
        edit.place(c, p);
      }
    f.commands().submit(new Clips::Command::MoveClips{edit.finish()});
    s.check("raised in its track", {2, 0, 1, 3});
    f.doc.commandStack().undo();
    s.check("undone", {0, 2, 1, 3});
    f.doc.commandStack().undo();
    s.check("order undone", {1, 3, 0, 2});
  });
}
#endif
