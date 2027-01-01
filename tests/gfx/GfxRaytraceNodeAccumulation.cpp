// RenderedRawRaytracePipelineNode: ACCUMULATION_INDEX, what a progressive
// renderer restarts on.
//
// rtn-accumulation.rt shows the index in red, and in green the sum a
// persistent image holds since the index was last 0 (one a frame): after N
// frames of a picture that does not change they are N - 1 and N.
//
//   - a still picture: the index counts the frames;
//   - a control changed, an event input pulsed (the manual reset), the
//     geometry changed, the camera of the Camera input moved, the output
//     resized: the index is 0 in that frame, and counts again;
//   - the same value set again on a control: no restart;
//   - an image input that takes its source's texture as it is (STATIC, 3D,
//     array), which the render list points at that texture in every frame:
//     the same texture does not restart, another one does, and so does
//     another picture in the same texture, when its node says so;
//   - behind the Scene Preprocessor: a still scene counts; a moved draw, a
//     moved camera and a slot of the registry written with other bytes each
//     restart, a slot written with the same bytes does not.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxSceneRt.hpp"

#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using namespace score::test::gfx::srt;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct Step
{
  ReadbackImage img;
  Stats stats;
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Step> step;
  std::vector<std::string> validation;
};

// The controls of rtn-accumulation.rt, in header order.
enum Control
{
  Gain = 0,
  Restart = 1
};

score::gfx::CameraUBOData cameraAt(float x, float y, float z)
{
  ossia::camera_component cam;
  QMatrix4x4 world;
  world.translate(x, y, z);
  score::gfx::CameraUBOData data;
  score::gfx::packCameraUBO(data, cam, world, QSize{W, H}, 0.f);
  return data;
}

ossia::scene_node_ptr cameraNode(float x, float y, float z)
{
  ossia::scene_transform tr;
  tr.translation[0] = x;
  tr.translation[1] = y;
  tr.translation[2] = z;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(
      ossia::camera_component_ptr(std::make_shared<ossia::camera_component>()));
  auto root = std::make_shared<ossia::scene_node>();
  root->id = ossia::scene_node_id{0xACC0CA3Eull};
  root->name = "camera";
  root->children = std::move(children);
  return root;
}

std::shared_ptr<ossia::scene_state> cameraScene(float x, float y, float z, int64_t version)
{
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(cameraNode(x, y, z));
  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = (*roots)[0]->id;
  st->roots = std::move(roots);
  st->version = version;
  st->dirty_index = version;
  return st;
}

// A scene producer that, like a Light or a PBR Mesh, also owns a slot of the
// registry and writes it in every update(), changed or not.
struct SlotSceneNode final : score::gfx::ProcessNode
{
  std::shared_ptr<ossia::scene_state> state;
  score::gfx::RawLightData light{};
  bool writes{false};

  explicit SlotSceneNode(std::shared_ptr<ossia::scene_state> s)
      : state{std::move(s)}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override
  {
    using Registry = score::gfx::GpuResourceRegistry;
    struct Renderer final : scene::SourceRenderer
    {
      const SlotSceneNode& self;
      Registry::Slot slot;
      explicit Renderer(const SlotSceneNode& n)
          : SourceRenderer{n}
          , self{n}
      {
      }
      void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch&) override
      {
        slot = r.registry().allocate(
            Registry::Arena::RawLight, sizeof(score::gfx::RawLightData));
        m_initialized = true;
      }
      void update(
          score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
          score::gfx::Edge*) override
      {
        m_scene.state = self.state;
        if(self.writes && slot.valid())
          r.registry().updateSlot(res, slot, &self.light, sizeof(self.light));
      }
      void release(score::gfx::RenderList& r) override
      {
        if(slot.valid())
          r.registry().free(slot);
        SourceRenderer::release(r);
      }
    };
    return new Renderer{*this};
  }
};

score::gfx::GraphicsApi vulkanOrSkip()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  return score::gfx::Vulkan;
}

template <typename F>
Out run(F&& scenario)
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    scenario(out);
    out.validation = MessageCapture::validationMessages();
  });
  return out;
}

void require(const Out& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
}

bool started(GfxPipeline& p, score::gfx::GraphicsApi be, Out& out)
{
  if(!p.error().empty())
  {
    out.err = p.error();
    return false;
  }
  if(!p.create(be))
  {
    out.skipped = p.skipped();
    out.skipReason = p.skipReason();
    out.err = out.skipped ? std::string{} : p.error();
    return false;
  }
  if(const auto why = rtUnavailable(p); !why.empty())
  {
    out.skipped = true;
    out.skipReason = why;
    return false;
  }
  return true;
}

// Every pixel shows the index in red and the accumulated sum in green.
void checkIndex(const Out& out, const char* name, int index, int w = W, int h = H)
{
  INFO("step: " << name);
  const auto it = out.step.find(name);
  REQUIRE(it != out.step.end());
  const auto& [img, stats] = it->second;
  INFO("refusal: " << stats.refusal);
  REQUIRE(stats.refusal.empty());
  REQUIRE(img.valid());
  REQUIRE(img.width == w);
  REQUIRE(img.height == h);
  CHECK(stats.accumulationIndex == uint32_t(index));
  for(const auto& [x, y] : {std::pair{1, 1}, {w / 2, h / 2}, {w - 2, h - 2}, {w / 3, 2}})
  {
    const RGBA c = pixel(img, x, y);
    INFO("pixel (" << x << ", " << y << "): got " << str(c));
    CHECK(c[0] == index);
    CHECK(c[1] == index + 1);
  }
}

uint64_t resets(const Out& out, const char* name)
{
  const auto it = out.step.find(name);
  REQUIRE(it != out.step.end());
  return it->second.stats.accumulationResets;
}

// --- A plain geometry: source -> rtn-accumulation.rt -> sink.
struct Graph
{
  GfxPipeline p;
  GeometrySourceNode* source{};
  int node{-1};
  int sink{-1};

  bool build(Out& out, const char* file = "rtn-accumulation.rt")
  {
    auto src = std::make_unique<GeometrySourceNode>(
        std::vector<TriMesh>{rect(0.f, 0.f, 0.5f, 0.5f)}, false);
    source = src.get();
    source->cameras = {cameraAt(0.f, 0.f, 5.f)};
    const int sourceIdx = p.addNode(std::move(src));
    node = p.addRaytrace(fixture(file));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
    sink = p.addSink({W, H});
    // The persistent image is a written input: its port comes first.
    p.wire(isf().output.back(), p.sinkInput(sink));
    return true;
  }

  score::gfx::ISFNode& isf() { return *p.isf(node); }
  int control(int k) { return nth_control_input(isf(), k); }
  void grab(Out& out, const std::string& name)
  {
    out.step[name] = Step{p.readback(sink), rtStats(isf())};
  }
};
}

TEST_CASE(
    "ray tracing node: ACCUMULATION_INDEX counts the frames of a still picture",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(out) || !started(g.p, be, out))
      return;
    g.p.render(1);
    g.grab(out, "one");
    g.p.render(5);
    g.grab(out, "six");
    g.p.render(20);
    g.grab(out, "twenty-six");
  });
  require(out);

  checkIndex(out, "one", 0);
  checkIndex(out, "six", 5);
  checkIndex(out, "twenty-six", 25);
  // The first frame, and no other.
  CHECK(resets(out, "twenty-six") == 1);
  CHECK(out.step.at("twenty-six").stats.traces == 26);
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: a buffer the geometry carries, rewritten where it is, restarts ACCUMULATION_INDEX",
    "[gfx][rt][node][vulkan]")
{
  // The geometry's `camera` block lives in a CPU buffer of the mesh. Its
  // producer writes other cameras into the same buffer and marks it dirty:
  // the triangles are the ones they were, nothing is built, and the picture
  // is another one all the same.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(out) || !started(g.p, be, out))
      return;
    g.source->inPlace = true;
    g.p.render(4);
    g.grab(out, "still");

    g.source->cameras = {cameraAt(0.25f, 0.f, 5.f)};
    g.source->changed();
    g.p.render(1);
    g.grab(out, "moved");
    g.p.render(3);
    g.grab(out, "after");

    // The same bytes written again, and the buffers marked dirty again: not
    // another picture.
    g.source->changed();
    g.p.render(1);
    g.grab(out, "same");
  });
  require(out);

  checkIndex(out, "still", 3);
  checkIndex(out, "moved", 0);
  checkIndex(out, "after", 3);
  checkIndex(out, "same", 4);
  CHECK(resets(out, "still") == 1);
  CHECK(resets(out, "moved") == 2);
  CHECK(resets(out, "same") == 2);
  // The triangles never changed: one bottom level build, the first.
  CHECK(out.step.at("same").stats.blasBuilds == 1);
  CHECK(out.step.at("same").stats.cpuUploads == 1);
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: an input that takes its source's texture restarts only with another texture",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    // rtn-accumulation-static.rt: `table` is a STATIC image input.
    if(!g.build(out, "rtn-accumulation-static.rt"))
      return;
    // A compute source: its image is the texture the input takes, and the
    // render list hands it over again in every frame.
    const int table = g.p.addCsf(corpus("alpha-csf-red.cs"));
    if(table < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.p.wire(g.p.imageOut(table, 0), g.p.imageIn(g.node, 0));
    if(!started(g.p, be, out))
      return;
    // The first frames: the node's own first frame, and the frame in which
    // the input is pointed at its source's texture.
    g.p.render(3);
    g.grab(out, "settled");
    // The render list points the input at that same texture in each of these.
    g.p.render(10);
    g.grab(out, "ten-more");
    // Unplugged: the port's empty texture, another one.
    g.p.removeEdgeIncremental(g.p.imageOut(table, 0), g.p.imageIn(g.node, 0));
    g.p.render(1);
    g.grab(out, "unplugged");
    g.p.render(4);
    g.grab(out, "unplugged-four-more");
  });
  require(out);

  const auto settled = out.step.at("settled").stats;
  // Nothing restarted during the ten frames: the index went on counting.
  CHECK(resets(out, "ten-more") == settled.accumulationResets);
  checkIndex(out, "ten-more", int(settled.accumulationIndex) + 10);
  // The frame after the cable was removed is a first frame; then it counts.
  checkIndex(out, "unplugged", 0);
  CHECK(resets(out, "unplugged") == settled.accumulationResets + 1);
  checkIndex(out, "unplugged-four-more", 4);
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: another picture in the texture of an input restarts ACCUMULATION_INDEX",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(out, "rtn-accumulation-static.rt"))
      return;
    // Draws in the same texture, and only when its control changes.
    const int table = g.p.addCsf(corpus("syn-run-once.cs"));
    if(table < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.p.wire(g.p.imageOut(table, 0), g.p.imageIn(g.node, 0));
    if(!started(g.p, be, out))
      return;
    g.p.render(8);
    g.grab(out, "settled");
    g.p.render(5);
    g.grab(out, "five-more");

    setControl(*g.p.isf(table), nth_control_input(*g.p.isf(table), 0), 0.75f);
    g.p.render(1);
    g.grab(out, "redrawn");
    g.p.render(10);
    g.grab(out, "redrawn+10");
    g.p.render(5);
    g.grab(out, "redrawn+15");
  });
  require(out);

  const auto index = [&](const char* name) {
    return int(out.step.at(name).stats.accumulationIndex);
  };
  CHECK(resets(out, "five-more") == resets(out, "settled"));
  checkIndex(out, "five-more", index("settled") + 5);
  checkIndex(out, "redrawn", 0);
  CHECK(resets(out, "redrawn+15") == resets(out, "redrawn+10"));
  checkIndex(out, "redrawn+15", index("redrawn+10") + 5);
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: a control, an event, the geometry restart the accumulation",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(out) || !started(g.p, be, out))
      return;
    g.p.render(6);
    g.grab(out, "still");

    // A control with another value.
    setControl(g.isf(), g.control(Gain), 0.5f);
    g.p.render(1);
    g.grab(out, "gain");
    g.p.render(3);
    g.grab(out, "gain+3");

    // The same value again: nothing changed for the picture.
    setControl(g.isf(), g.control(Gain), 0.5f);
    g.p.render(2);
    g.grab(out, "same-gain");

    // The pulse of an event input: the frame that sees it restarts, and so
    // does the next one, which sees it gone.
    setControl(g.isf(), g.control(Restart), ossia::value{ossia::impulse{}});
    g.p.render(1);
    g.grab(out, "event");
    g.p.render(1);
    g.grab(out, "event+1");
    g.p.render(4);
    g.grab(out, "event+5");

    // The geometry: the rectangle is another one.
    g.source->meshes = {rect(0.5f, 0.25f, 0.5f, 0.5f)};
    g.source->changed();
    g.p.render(1);
    g.grab(out, "geometry");
    g.p.render(2);
    g.grab(out, "geometry+2");
  });
  require(out);

  checkIndex(out, "still", 5);
  checkIndex(out, "gain", 0);
  checkIndex(out, "gain+3", 3);
  checkIndex(out, "same-gain", 5);
  CHECK(resets(out, "same-gain") == 2);
  checkIndex(out, "event", 0);
  checkIndex(out, "event+1", 0);
  checkIndex(out, "event+5", 4);
  CHECK(resets(out, "event+5") == 4);
  checkIndex(out, "geometry", 0);
  checkIndex(out, "geometry+2", 2);
  CHECK(resets(out, "geometry+2") == 5);

  // And the picture is the one of the control: blue is 255 x gain on the
  // rectangle, 128 x gain around it.
  CHECK(close(pixel(out.step.at("still").img, W / 2, H / 2), RGBA{5, 6, 255, 255}));
  CHECK(close(pixel(out.step.at("gain+3").img, W / 2, H / 2), RGBA{3, 4, 128, 255}));
  CHECK(close(pixel(out.step.at("gain+3").img, 2, 2), RGBA{3, 4, 64, 255}));
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: the Camera input and the output size restart the accumulation",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(out))
      return;
    auto scene = std::make_unique<scene::StaticSceneNode>(cameraScene(0.f, 0.f, 5.f, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = g.p.addNode(std::move(scene));
    const int port = g.isf().cameraInput();
    if(sceneIdx < 0 || port < 0)
    {
      out.err = "the shader has no camera input";
      return;
    }
    g.p.wire(g.p.nodeSceneOut(sceneIdx, 0), g.isf().input[port]);
    if(!started(g.p, be, out))
      return;
    g.p.render(5);
    g.grab(out, "still");

    // The camera moves: another scene state on the Camera input.
    sceneNode->state = cameraScene(0.25f, 0.f, 5.f, 2);
    g.p.render(1);
    g.grab(out, "camera");
    g.p.render(3);
    g.grab(out, "camera+3");

    // The same camera in another scene state: the cameras are what counts.
    sceneNode->state = cameraScene(0.25f, 0.f, 5.f, 3);
    g.p.render(2);
    g.grab(out, "same-camera");

    // The output resized: the persistent image is a new one.
    g.p.resizeSink(g.sink, {48, 32});
    g.p.render(1);
    g.grab(out, "resized");
    g.p.render(2);
    g.grab(out, "resized+2");
  });
  require(out);

  checkIndex(out, "still", 4);
  checkIndex(out, "camera", 0);
  checkIndex(out, "camera+3", 3);
  checkIndex(out, "same-camera", 5);
  checkIndex(out, "resized", 0, 48, 32);
  checkIndex(out, "resized+2", 2, 48, 32);
  CHECK(out.validation.empty());
}

TEST_CASE(
    "ray tracing node: the scene and its camera restart the accumulation",
    "[gfx][rt][node][scene][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    GfxPipeline p;
    const auto material = makeMaterial(0xACC0A);
    const auto mesh = makeMesh(quad(0.5f, 0.5f), 0xACC01, material);
    // Two squares and a camera five units in front of them.
    const auto state = [&](float bx, float camX, int64_t version) {
      auto st = makeScene(
          {{mesh, {-1.f, 0.f, 0.f}}, {mesh, {bx, 0.5f, 0.f}}}, {material}, version);
      auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(*st->roots);
      roots->push_back(cameraNode(camX, 0.f, 5.f));
      st->active_camera_id = roots->back()->id;
      st->roots = std::move(roots);
      return st;
    };
    auto scene = std::make_unique<SlotSceneNode>(state(1.f, 0.f, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rtn-accumulation.rt"));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.isf(node)->output.back(), p.sinkInput(sink));
    if(!started(p, be, out))
      return;
    const auto grab = [&](const std::string& name) {
      out.step[name] = Step{p.readback(sink), rtStats(*p.isf(node))};
    };

    p.render(8);
    grab("still");
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(*p.isf(node)); !tlas)
      out.err = "the node does not trace a published structure";
#endif

    // A draw moves.
    sceneNode->state = state(1.5f, 0.f, 2);
    p.render(1);
    grab("moved");
    p.render(3);
    grab("moved+3");

    // The camera moves, nothing else.
    sceneNode->state = state(1.5f, 0.5f, 3);
    p.render(1);
    grab("camera");
    p.render(4);
    grab("camera+4");

    // A slot of the registry, written every frame as a Light or a PBR Mesh
    // writes theirs. The scene state stays the same object: only the registry
    // knows. The first write is new to it; then the same bytes; then others.
    sceneNode->writes = true;
    p.render(1);
    grab("slot-first");
    p.render(4);
    grab("slot-same");
    sceneNode->light.color[3] = 2.f;
    p.render(1);
    grab("slot-changed");
    p.render(3);
    grab("slot-changed+3");
  });
  require(out);

  checkIndex(out, "still", 7);
  CHECK(resets(out, "still") == 1);
  checkIndex(out, "moved", 0);
  checkIndex(out, "moved+3", 3);
  checkIndex(out, "camera", 0);
  checkIndex(out, "camera+4", 4);
  checkIndex(out, "slot-first", 0);
  checkIndex(out, "slot-same", 4);
  checkIndex(out, "slot-changed", 0);
  checkIndex(out, "slot-changed+3", 3);
  CHECK(out.validation.empty());
}
