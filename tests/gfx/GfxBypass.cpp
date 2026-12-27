// A bypassed process of the graphics pipeline: what feeds it goes straight to
// what follows it, cabled or set by address, and it finds what it remembers
// when it comes back.
//
// Drives the document GfxContext the way the execution does: gfx_exec_nodes in
// an ossia graph, the edges they publish at the end of the tick, then
// GfxContext::renderFrames, which applies them before drawing.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Gfx.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/GfxInputDevice.hpp>
#include <Gfx/GfxParameter.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Settings/Model.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/bypass.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_static.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace score::test::gfx;

QString corpus(const char* name)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR "/") + QString::fromUtf8(name);
}

QString api_setting_name(score::gfx::GraphicsApi api)
{
  const Gfx::Settings::GraphicsApis apis{};
  switch(api)
  {
    case score::gfx::Vulkan:
      return apis.Vulkan;
    case score::gfx::Metal:
      return apis.Metal;
    case score::gfx::D3D11:
      return apis.D3D11;
    case score::gfx::D3D12:
      return apis.D3D12;
    default:
      return apis.OpenGL;
  }
}

struct test_node final : Gfx::gfx_exec_node
{
  using gfx_exec_node::gfx_exec_node;
  std::string label() const noexcept override { return "test"; }
};
void bypass(test_node& n)
{
  auto buffers = std::make_unique<ossia::bypass_buffers>(0, 0);
  n.set_bypass_buffers(buffers);
  n.set_bypass(true, {0, 0});
}
using node_ref = std::shared_ptr<test_node>;

//! Everything runs inside the application; what it finds is checked outside.
struct Outcome
{
  std::string skip;
  std::string error;
  std::vector<std::array<int, 4>> pixels;
  std::vector<ReadbackImage> images;
};

struct Scene
{
  Outcome& out;
  Gfx::DocumentPlugin& plug;
  std::unique_ptr<ossia::tc_graph> graph = std::make_unique<ossia::tc_graph>();
  ossia::execution_state state;
  ossia::net::generic_device device{"test"};
  Gfx::gfx_protocol_base protocol{plug.exec};
  std::vector<node_ref> nodes;
  score::gfx::BackgroundNode* sink{};
  std::unique_ptr<Gfx::gfx_node_base> window;
  std::vector<std::unique_ptr<Gfx::simple_texture_input_node>> cameras;
  int64_t date{};

  Scene(Outcome& o, Gfx::DocumentPlugin& p)
      : out{o}
      , plug{p}
  {
    state.sampleRate = 48000;
    state.bufferSize = 64;
    state.modelToSamplesRatio = 1.;
    state.samplesToModelRatio = 1.;

    sink = new score::gfx::BackgroundNode;
    sink->shared_readback = std::make_shared<QRhiReadbackResult>();
    sink->setSize(QSize{64, 64});
    window = std::make_unique<Gfx::gfx_node_base>(device, protocol, sink, "window");
  }

  ~Scene()
  {
    graph->clear();
    plug.exec.endTick({});
    for(auto& n : nodes)
      plug.context.unregister_node(n->id);
    nodes.clear();
    cameras.clear();
    window.reset();
    plug.context.renderFrames(1);
  }

  node_ref add(BuiltIsf built)
  {
    if(!built.node)
    {
      out.error += built.error;
      return {};
    }
    auto n = std::make_shared<test_node>(plug.exec);
    for(auto* in : built.node->input)
    {
      if(in->type == score::gfx::Types::Image)
        n->add_texture();
      else if(in->type == score::gfx::Types::Geometry)
        n->add_geometry();
      else
        n->add_value_port();
    }
    for(auto* o : built.node->output)
    {
      if(o->type == score::gfx::Types::Geometry)
        n->add_geometry_out();
      else
        n->add_texture_out();
    }
    n->id = plug.context.register_node(std::move(built.node));
    n->prepare(state);
    graph->add_node(n);
    nodes.push_back(n);
    return n;
  }
  node_ref isf(const char* file) { return add(make_isf_node(corpus(file))); }

  void cable(const node_ref& a, const node_ref& b, ossia::connection c, int in = 0)
  {
    graph->connect(graph->allocate_edge(
        c, a->root_outputs()[0], b->root_inputs()[in], a, b));
  }
  void cable(const node_ref& a, const node_ref& b)
  {
    cable(a, b, ossia::immediate_glutton_connection{});
  }

  void to_window(const node_ref& n)
  {
    n->root_outputs()[0]->address
        = static_cast<ossia::net::parameter_base*>(window->get_parameter());
  }
  void from_camera(const node_ref& n, const char* file)
  {
    auto built = make_isf_node(corpus(file));
    if(!built.node)
    {
      out.error += built.error;
      return;
    }
    cameras.push_back(std::make_unique<Gfx::simple_texture_input_node>(
        built.node.release(), &plug.exec, device, "camera"));
    n->root_inputs()[0]->address
        = static_cast<ossia::net::parameter_base*>(cameras.back()->get_parameter());
  }

  void frames(int count = 1)
  {
    for(int i = 0; i < count; i++)
    {
      plug.exec.startTick({});
      for(auto& n : nodes)
      {
        if(n->muted())
          continue;
        ossia::token_request tk;
        tk.prev_date = ossia::time_value{date};
        tk.date = ossia::time_value{date + state.bufferSize};
        tk.parent_duration = ossia::time_value{int64_t(1) << 40};
        tk.start_sample = 0;
        tk.length_sample = state.bufferSize;
        n->request(tk);
      }
      state.begin_tick();
      graph->state(state);
      state.commit();
      date += state.bufferSize;
      plug.exec.endTick({});
      plug.context.renderFrames(1);
    }
  }

  void look()
  {
    const auto& rb = *sink->shared_readback;
    ReadbackImage img;
    img.width = rb.pixelSize.width();
    img.height = rb.pixelSize.height();
    img.bytes = rb.data;
    if(!img.valid())
    {
      out.error += "nothing was drawn;";
      out.pixels.push_back({-1, -1, -1, -1});
      out.images.emplace_back();
      return;
    }
    const auto px = img.at(img.width / 2, img.height / 2);
    out.pixels.push_back({px[0], px[1], px[2], px[3]});
    out.images.push_back(std::move(img));
  }
};

Outcome run(score::gfx::GraphicsApi backend, std::function<void(Scene&)> body)
{
  Outcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    settings.setRate(60.);
    settings.setGraphicsApi(api_setting_name(backend));

    std::string probed;
    if(!probe_api(backend, probed))
    {
      out.skip = std::string(backend_name(backend)) + " unavailable";
      return;
    }
    auto* doc = score::test::new_document(app);
    if(!doc)
    {
      out.error = "no document";
      return;
    }
    Scene scene{out, doc->context().plugin<Gfx::DocumentPlugin>()};
    body(scene);
  });
  return out;
}

constexpr std::array<int, 4> magenta{255, 0, 255, 255};
constexpr std::array<int, 4> green{0, 255, 0, 255};
constexpr std::array<int, 4> nothing{0, 0, 0, 255};
}

#define REQUIRE_RUN(o)      \
  if(!(o).skip.empty())     \
    SKIP((o).skip);         \
  REQUIRE((o).error.empty())

TEST_CASE("a bypassed effect gives the picture that feeds it", "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  const auto o = run(backend, [](Scene& s) {
    auto src = s.isf("isf-solid-green.fs");
    auto fx = s.isf("feedback-step-add.fs"); // Grey: loses the green
    auto fx2 = s.isf("feedback-step-add.fs");
    auto last = s.isf("isf-passthrough-plain.fs");
    if(!src || !fx || !fx2 || !last)
      return;
    s.cable(src, fx);
    s.cable(fx, fx2);
    s.cable(fx2, last);
    s.to_window(last);

    s.frames(3);
    s.look();
    bypass(*fx);
    bypass(*fx2);
    s.frames(2);
    s.look();
    // No pair: nothing
    fx->set_bypass(true, {});
    s.frames(2);
    s.look();
    fx->set_bypass(false);
    fx2->set_bypass(false);
    s.frames(2);
    s.look();
  });
  REQUIRE_RUN(o);
  REQUIRE(o.pixels.size() == 4);
  CHECK(o.pixels[0] != green);
  CHECK(o.pixels[1] == green);
  CHECK(o.pixels[2] == nothing);
  CHECK(o.pixels[3] == o.pixels[0]);
}

TEST_CASE(
    "a camera and a window set by address go through a bypassed effect",
    "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  const bool chain = GENERATE(false, true);
  CAPTURE(backend_name(backend), chain);

  const auto o = run(backend, [chain](Scene& s) {
    auto fx = s.isf("feedback-step-add.fs");
    auto last = chain ? s.isf("feedback-step-add.fs") : fx;
    if(!fx || !last)
      return;
    if(chain)
      s.cable(fx, last);
    s.from_camera(fx, "isf-solid-green.fs");
    s.to_window(last);

    s.frames(3);
    s.look();
    bypass(*fx);
    bypass(*last);
    s.frames(2);
    s.look();
    fx->set_bypass(false);
    last->set_bypass(false);
    s.frames(2);
    s.look();
  });
  REQUIRE_RUN(o);
  REQUIRE(o.pixels.size() == 3);
  CHECK(o.pixels[0] != green);
  CHECK(o.pixels[1] == green);
  CHECK(o.pixels[2] == o.pixels[0]);
}

TEST_CASE("a loop of bypassed effects ends", "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  const auto o = run(backend, [](Scene& s) {
    auto src = s.isf("isf-solid-green.fs");
    auto a = s.isf("feedback-step-add.fs");
    auto b = s.isf("feedback-step-add.fs");
    auto last = s.isf("isf-passthrough-plain.fs");
    if(!src || !a || !b || !last)
      return;
    s.cable(src, a);
    s.cable(a, b);
    s.cable(b, a, ossia::delayed_glutton_connection{});
    s.cable(b, last);
    s.to_window(last);
    bypass(*a);
    bypass(*b);
    s.frames(4);
    s.look();
  });
  REQUIRE_RUN(o);
  REQUIRE(o.pixels.size() == 1);
  CHECK(o.pixels[0] == green);
}

TEST_CASE("a feedback image survives a long bypass", "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  SECTION("in a persistent pass")
  {
    const auto o = run(backend, [](Scene& s) {
      auto fx = s.isf("isf-persistent-last-pass-accumulate.fs");
      auto other = s.isf("isf-solid-color.fs");
      auto last = s.isf("isf-passthrough-plain.fs");
      if(!fx || !other || !last)
        return;
      s.cable(fx, last);
      s.to_window(last);
      s.frames(4);
      s.look();
      fx->set_bypass(true, {});
      s.frames(40);
      s.look();
      fx->set_bypass(false);
      s.frames(1);
      s.look();
    });
    REQUIRE_RUN(o);
    REQUIRE(o.pixels.size() == 3);
    CHECK(o.pixels[0][0] == 64);
    CHECK(o.pixels[1] == nothing);
    CHECK(o.pixels[2][0] == 80);
  }

  SECTION("in a cable to itself")
  {
    const auto o = run(backend, [](Scene& s) {
      auto fx = s.isf("feedback-step-add.fs");
      auto last = s.isf("isf-passthrough-plain.fs");
      if(!fx || !last)
        return;
      s.cable(fx, fx, ossia::delayed_glutton_connection{});
      s.cable(fx, last);
      s.to_window(last);
      s.frames(6);
      s.look();
      s.frames(1);
      s.look();
      fx->set_bypass(true, {});
      s.frames(40);
      fx->set_bypass(false);
      s.frames(1);
      s.look();
    });
    REQUIRE_RUN(o);
    REQUIRE(o.pixels.size() == 3);
    const int step = o.pixels[1][0] - o.pixels[0][0];
    CHECK(step >= 7);
    CHECK(step <= 9);
    CHECK(o.pixels[2][0] >= o.pixels[1][0] + 7);
    CHECK(o.pixels[2][0] <= o.pixels[1][0] + 9);
  }
}

TEST_CASE("a node removed or resized while bypassed leaves nothing", "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  const bool resize = GENERATE(false, true);
  CAPTURE(backend_name(backend), resize);

  const auto o = run(backend, [resize](Scene& s) {
    auto src = s.isf("isf-solid-green.fs");
    auto fx = s.isf("feedback-step-add.fs");
    if(!src || !fx)
      return;
    s.cable(src, fx);
    s.cable(fx, fx, ossia::delayed_glutton_connection{});
    s.to_window(fx);
    s.frames(3);
    bypass(*fx);
    s.frames(2);
    s.look();
    if(resize)
    {
      s.sink->setSize(QSize{96, 80});
      s.frames(2);
      s.look();
      fx->set_bypass(false);
      s.frames(2);
      s.look();
    }
    else
    {
      s.graph->remove_node(fx);
      std::erase(s.nodes, fx);
      s.plug.context.unregister_node(fx->id);
      s.to_window(src);
      s.frames(3);
      s.look();
    }
  });
  REQUIRE_RUN(o);
  REQUIRE(o.pixels.size() >= 2);
  CHECK(o.pixels[0] == green);
  CHECK(o.pixels[1] == green);
  if(resize)
  {
    CHECK(o.images[2].width == 96);
    CHECK(o.pixels[2] != green);
  }
}

TEST_CASE("a bypassed geometry effect gives the geometry that feeds it", "[gfx][bypass]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  const auto o = run(backend, [backend](Scene& s) {
    if(const char* why = compute_shader_skip_reason(backend))
    {
      s.out.skip = why;
      return;
    }
    auto src = s.add(make_csf_node(corpus("guide-csf-geometry.cs")));
    auto fx = s.add(make_csf_node(corpus("csf-rw-offset.cs")));
    auto raster = s.add(
        make_raster_node(corpus("raw-raster-basic.vs"), corpus("raw-raster-basic.fs")));
    if(!src || !fx || !raster)
      return;
    int in = -1;
    for(int i = 0; i < int(raster->root_inputs().size()); i++)
      if(raster->root_inputs()[i]->which() == ossia::geometry_port::which)
        in = i;
    s.cable(src, fx);
    s.cable(fx, raster, ossia::immediate_glutton_connection{}, in);
    s.to_window(raster);
    s.frames(4);
    s.look();
    bypass(*fx);
    s.frames(3);
    s.look();
    fx->set_bypass(false);
    s.frames(3);
    s.look();

    // The same without the effect
    s.graph->remove_node(fx);
    std::erase(s.nodes, fx);
    s.plug.context.unregister_node(fx->id);
    s.cable(src, raster, ossia::immediate_glutton_connection{}, in);
    s.frames(3);
    s.look();
  });
  REQUIRE_RUN(o);
  REQUIRE(o.images.size() == 4);
  CHECK(o.images[0].bytes != o.images[3].bytes);
  CHECK(o.images[1].bytes == o.images[3].bytes);
  CHECK(o.images[2].bytes == o.images[0].bytes);
}
