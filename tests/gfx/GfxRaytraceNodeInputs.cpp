// RenderedRawRaytracePipelineNode: what the stages read besides the
// acceleration structure.
//
//   - controls: a float and a colour INPUT, in the material block;
//   - an image INPUT, rendered by an upstream node and sampled in the miss
//     stage;
//   - an AUXILIARY storage buffer the geometry publishes by name, read in the
//     closest-hit stage and indexed by the instance;
//   - the blocks a geometry publishes, as a storage and a uniform INPUT and as
//     an AUXILIARY: another range of their buffer, and no longer published;
//   - the `camera` block: from the geometry's `camera` auxiliary, and from a
//     Camera wired to the node's Scene input, which takes its place.
//
// The camera cases use rtn-camera.rt, whose rays go through the block's
// view-projection matrix. A 45 degree camera five units in front of the
// plane z = 0 sees the square of half side 5 tan(22.5 deg) = 2.07 of it: a
// unit square centred on its axis covers the 15 central pixels of 64, and
// nothing else does.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"
#include "GfxSceneSource.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, ReadbackImage> img;
  ossia::flat_map<std::string, Stats> stats;
};

struct Graph
{
  GfxPipeline p;
  GeometrySourceNode* source{};
  int sourceIdx{-1};
  int node{-1};
  int sink{-1};

  // source -> fixture -> sink; the caller wires the rest before start().
  bool build(const char* shader, std::vector<TriMesh> meshes, Out& out)
  {
    auto src = std::make_unique<GeometrySourceNode>(std::move(meshes), false);
    source = src.get();
    sourceIdx = p.addNode(std::move(src));
    node = p.addRaytrace(fixture(shader));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
    sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    return true;
  }

  bool start(score::gfx::GraphicsApi be, Out& out)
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

  score::gfx::ISFNode& isf() { return *p.isf(node); }
  int control(int k) { return nth_control_input(isf(), k); }

  void grab(Out& out, const std::string& name)
  {
    out.img[name] = p.readback(sink);
    out.stats[name] = rtStats(isf());
  }
};

template <typename F>
Out run(F&& scenario)
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app(
      [&](const score::GUIApplicationContext&) { scenario(out); });
  return out;
}

score::gfx::GraphicsApi vulkanOrSkip()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  return score::gfx::Vulkan;
}

void require(const Out& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
}

const ReadbackImage& image(const Out& out, const char* name)
{
  const auto it = out.img.find(name);
  REQUIRE(it != out.img.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  const auto st = out.stats.find(name);
  REQUIRE(st != out.stats.end());
  INFO("refusal: " << st->second.refusal);
  REQUIRE(st->second.refusal.empty());
  return it->second;
}

// The controls of rtn-basic.rt, in port order.
enum Control
{
  Gain = 0,
  Tint = 1,
  Mode = 2
};

// --- Cameras.

// A camera at `eye` looking along -z, 45 degrees, as packCameraUBO packs it
// for a W x H target.
score::gfx::CameraUBOData cameraAt(float x, float y, float z)
{
  ossia::camera_component cam;
  QMatrix4x4 world;
  world.translate(x, y, z);
  score::gfx::CameraUBOData data;
  score::gfx::packCameraUBO(data, cam, world, QSize{W, H}, 0.f);
  return data;
}

// The same camera as a scene: one node carrying a transform and the camera,
// which is the scene's active camera.
std::shared_ptr<ossia::scene_state> cameraScene(float x, float y, float z, int64_t version)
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
  root->id = ossia::scene_node_id{0xCA3E7Aull + uint64_t(version)};
  root->name = "camera";
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(root));
  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = (*roots)[0]->id;
  st->roots = std::move(roots);
  st->version = version;
  st->dirty_index = version;
  return st;
}

// What the camera cases look at, in the plane z = 0: a unit square at the
// origin (instance 0, red), one at x = 10 (instance 1, green), and a small
// one up and to the right of the first (instance 2, blue), there to tell a
// mirrored picture from an upright one.
std::vector<TriMesh> cameraWorld()
{
  return {rect(0.f, 0.f, 0.5f, 0.5f), rect(10.f, 0.f, 0.5f, 0.5f),
          rect(1.2f, 0.8f, 0.25f, 0.25f)};
}

// The picture of the 45 degree camera five units in front of a unit square
// of `colour`: the square covers pixels 24.3 to 39.7 of 64 in both
// directions.
void checkCentredSquare(const ReadbackImage& img, const RGBA& colour)
{
  for(const auto& [x, y] : std::initializer_list<std::pair<int, int>>{
          {32, 32}, {26, 32}, {38, 32}, {32, 26}, {32, 38}, {26, 26}, {38, 38}})
  {
    const RGBA got = pixel(img, x, y);
    INFO("pixel (" << x << ", " << y << "): got " << str(got) << ", expected " << str(colour));
    CHECK(close(got, colour));
  }
  for(const auto& [x, y] : std::initializer_list<std::pair<int, int>>{
          {21, 32}, {43, 32}, {32, 21}, {32, 43}, {4, 4}, {60, 60}, {4, 60}, {10, 32}})
  {
    const RGBA got = pixel(img, x, y);
    INFO("pixel (" << x << ", " << y << "): got " << str(got) << ", expected the miss colour");
    CHECK(close(got, kMiss));
  }
}

int countColour(const ReadbackImage& img, const RGBA& colour)
{
  int count = 0;
  for(int y = 0; y < img.height; y++)
    for(int x = 0; x < img.width; x++)
      count += close(pixel(img, x, y), colour) ? 1 : 0;
  return count;
}
}

TEST_CASE("ray tracing node: controls change the picture", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", {rect(0.5f, -0.75f, 1.f, 0.5f)}, out) || !g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "defaults");

    setControl(g.isf(), g.control(Tint), ossia::vec4f{1.f, 0.5f, 0.25f, 1.f});
    g.p.render(2);
    g.grab(out, "tint");

    setControl(g.isf(), g.control(Gain), 0.5f);
    g.p.render(2);
    g.grab(out, "gain");
  });
  require(out);

  // A hit shows tint * gain; a miss does not depend on either.
  check(image(out, "defaults"), 0.5, -0.75, kWhite);
  check(image(out, "defaults"), -1.5, 1., kMiss);
  check(image(out, "tint"), 0.5, -0.75, RGBA{255, 128, 64, 255});
  check(image(out, "tint"), 1.4, -0.3, RGBA{255, 128, 64, 255});
  check(image(out, "tint"), -1.5, 1., kMiss);
  check(image(out, "gain"), 0.5, -0.75, RGBA{128, 64, 32, 255});
  check(image(out, "gain"), -1.5, 1., kMiss);

  // The geometry did not change with them.
  CHECK(out.stats.at("gain").blasBuilds == 1);
  CHECK(out.stats.at("gain").tlasBuilds == 1);
}

TEST_CASE("ray tracing node: an image input sampled in the miss stage", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", {rect(0.5f, -0.75f, 1.f, 0.5f)}, out))
      return;
    // Red = x, green = blue = 0.2, into the node's image input.
    const int gradient = g.p.addIsf(corpus("isf-gradient-x.fs"));
    if(gradient < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.p.wire(g.p.imageOut(gradient, 0), g.p.imageIn(g.node, 0));
    if(!g.start(be, out))
      return;
    // mode 1: a miss shows the image, laid over the view.
    setControl(g.isf(), g.control(Mode), 1);
    g.p.render(4);
    g.grab(out, "frame");

    // Without the image: the port's empty texture.
    g.p.removeEdgeIncremental(g.p.imageOut(gradient, 0), g.p.imageIn(g.node, 0));
    g.p.render(3);
    g.grab(out, "unplugged");
  });
  require(out);

  const auto& img = image(out, "frame");
  // Along a row of misses: red is the gradient at the pixel's centre.
  for(int x = 1; x < W; x += 6)
  {
    const RGBA got = pixel(img, x, 50);
    const int red = int(std::lround((x + 0.5) / W * 255.));
    INFO("pixel (" << x << ", 50): got " << str(got) << ", expected red " << red);
    CHECK(close(got, RGBA{red, 51, 51, 255}, 3));
  }
  // The hits are not the image.
  check(img, 0.5, -0.75, kWhite);
  check(img, -0.4, -1.2, kWhite);

  // Unplugged: no gradient any more, and the hits as before.
  const auto& off = image(out, "unplugged");
  CHECK(pixel(off, 55, 50)[0] < 16);
  CHECK(pixel(off, 7, 50)[0] < 16);
  check(off, 0.5, -0.75, kWhite);
}

TEST_CASE(
    "ray tracing node: an auxiliary buffer of the geometry read in the hit stage",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build(
           "rtn-basic.rt", {rect(-1.f, 0.f, 0.5f, 1.f), rect(1.f, 0.5f, 0.5f, 1.f)}, out))
      return;
    // `palette`: yellow for instance 0, cyan for instance 1.
    g.source->auxName = "palette";
    g.source->aux = {1.f, 1.f, 0.f, 1.f, 0.f, 1.f, 1.f, 1.f};
    if(!g.start(be, out))
      return;
    // mode 2: a hit shows palette.colors[gl_InstanceCustomIndexEXT].
    setControl(g.isf(), g.control(Mode), 2);
    g.p.render(4);
    g.grab(out, "frame");

    // The buffer replaced, with the geometry.
    g.source->aux = {1.f, 0.f, 1.f, 1.f, 0.5f, 0.25f, 0.f, 1.f};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "replaced");
  });
  require(out);

  const auto& img = image(out, "frame");
  check(img, -1., 0., RGBA{255, 255, 0, 255});
  check(img, -1.4, 0.9, RGBA{255, 255, 0, 255});
  check(img, 1., 0.5, RGBA{0, 255, 255, 255});
  check(img, 0.6, 1.4, RGBA{0, 255, 255, 255});
  check(img, 0., 0., kMiss);

  const auto& rep = image(out, "replaced");
  check(rep, -1., 0., RGBA{255, 0, 255, 255});
  check(rep, 1., 0.5, RGBA{128, 64, 0, 255});
  check(rep, 0., 0., kMiss);
}

namespace
{
// A buffer of 1024 bytes: `a` at its start, `b` at byte 256, `rest` after.
std::vector<float> blockData(const RGBA& a, const RGBA& b)
{
  std::vector<float> ret(256, 1.f);
  for(int i = 0; i < 4; i++)
  {
    ret[i] = float(a[i]) / 255.f;
    ret[64 + i] = float(b[i]) / 255.f;
  }
  return ret;
}

// The thirds of rtn-blocks.rt: `cells`, `knobs` and `palette`.
void checkThirds(
    const ReadbackImage& img, const RGBA& cells, const RGBA& knobs, const RGBA& palette)
{
  int x = W / 6;
  for(const auto& [name, colour] :
      {std::pair{"cells", cells}, {"knobs", knobs}, {"palette", palette}})
  {
    const RGBA got = pixel(img, x, H / 2);
    INFO(name << ": got " << str(got) << ", expected " << str(colour));
    CHECK(close(got, colour));
    x += W / 3;
  }
}
}

TEST_CASE(
    "ray tracing node: the blocks of a geometry follow what it publishes",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  enum Gone
  {
    Names,
    Meshes,
    Cable
  };
  const auto gone = GENERATE(Names, Meshes, Cable);
  CAPTURE(int(gone));
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-blocks.rt", {rect(0.f, 0.f, 0.5f, 0.5f)}, out))
      return;
    g.source->blocks
        = {{"cells", blockData(kRed, kGreen), 0, 16},
           {"knobs", blockData(kGreen, kBlue), 0, 16},
           {"palette", blockData(kBlue, kRed), 0, 16}};
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "first");

    // Another range of each buffer, in the same geometry.
    for(auto& block : g.source->blocks)
      block.offset = 256;
    g.p.render(1);
    g.grab(out, "moved");
    g.p.render(2);
    g.grab(out, "moved+2");

    switch(gone)
    {
      case Names:
        g.source->blocks.clear();
        g.source->changed();
        break;
      case Meshes:
        g.source->meshes.clear();
        g.source->changed();
        break;
      case Cable:
        g.p.removeEdgeIncremental(
            g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
        break;
    }
    g.p.render(2);
    g.grab(out, "gone");
  });
  require(out);

  checkThirds(image(out, "first"), kRed, kGreen, kBlue);
  checkThirds(image(out, "moved"), kGreen, kBlue, kRed);
  CHECK(out.stats.at("moved").accumulationIndex == 0);
  CHECK(out.stats.at("moved+2").accumulationIndex == 2);
  constexpr RGBA zero{0, 0, 0, 255};
  checkThirds(image(out, "gone"), zero, zero, zero);
}

TEST_CASE(
    "ray tracing node: $BYTESIZE_ of a borrowed block is what its producer publishes",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-blocks.rt", {rect(0.f, 0.f, 0.5f, 0.5f)}, out))
      return;
    g.source->blocks
        = {{"cells", blockData(kRed, kGreen), 0, 48},
           {"knobs", blockData(kGreen, kBlue), 0, 32},
           {"palette", blockData(kBlue, kRed), 0, 16}};
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "sized");
    // No size: the rest of the buffer, 1024 bytes of which are behind.
    for(auto& block : g.source->blocks)
    {
      block.data.resize(300, 1.f);
      block.offset = 1024;
      block.size = 0;
    }
    g.source->changed();
    g.p.render(3);
    g.grab(out, "rest");
  });
  require(out);

  // The corner of invocation 1: its launch size, in red and green.
  const RGBA sized = pixel(image(out, "sized"), 1, 1);
  INFO("sized: got " << str(sized));
  CHECK((sized[0] == 48 && sized[1] == 32));
  const RGBA rest = pixel(image(out, "rest"), 1, 1);
  INFO("rest: got " << str(rest));
  CHECK((rest[0] == 176 && rest[1] == 176));
}

TEST_CASE(
    "ray tracing node: an auxiliary buffer the geometry carried is no longer read",
    "[gfx][rt][node][vulkan]")
{
  // In a CPU buffer of the mesh: the node has a copy of it.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", {rect(0.f, 0.f, 1.f, 1.f)}, out))
      return;
    g.source->auxName = "palette";
    g.source->aux = {1.f, 1.f, 0.f, 1.f};
    if(!g.start(be, out))
      return;
    setControl(g.isf(), g.control(Mode), 2);
    g.p.render(3);
    g.grab(out, "published");
    g.source->auxName.clear();
    g.source->changed();
    g.p.render(2);
    g.grab(out, "gone");
  });
  require(out);

  check(image(out, "published"), 0., 0., RGBA{255, 255, 0, 255});
  const RGBA got = pixel(image(out, "gone"), W / 2, H / 2);
  INFO("got " << str(got));
  CHECK((got[0] == 0 && got[1] == 0 && got[2] == 0));
}

TEST_CASE("ray tracing node: the camera block drives the rays", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-camera.rt", cameraWorld(), out))
      return;
    // The geometry publishes the camera, as the Scene Preprocessor does.
    g.source->cameras = {cameraAt(0.f, 0.f, 5.f)};
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "at-origin");

    g.source->cameras = {cameraAt(10.f, 0.f, 5.f)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "at-ten");
  });
  require(out);

  // In front of the red square, with the blue one up and to the right:
  // (1.2, 0.8) is at 0.58 of the half width and 0.39 of the half height,
  // pixel (50.5, 19.6), and it covers 7.7 pixels.
  const auto& a = image(out, "at-origin");
  checkCentredSquare(a, kRed);
  for(const auto& [x, y] :
      std::initializer_list<std::pair<int, int>>{{50, 19}, {48, 17}, {52, 22}})
  {
    const RGBA got = pixel(a, x, y);
    INFO("pixel (" << x << ", " << y << "): got " << str(got));
    CHECK(close(got, kBlue));
  }
  // Its mirror images are empty: the picture is upright, not flipped.
  CHECK(close(pixel(a, 50, 44), kMiss));
  CHECK(close(pixel(a, 13, 19), kMiss));
  CHECK(close(pixel(a, 13, 44), kMiss));
  CHECK(countColour(a, kGreen) == 0);

  // In front of the green one: neither of the others is in view.
  const auto& b = image(out, "at-ten");
  checkCentredSquare(b, kGreen);
  CHECK(countColour(b, kRed) == 0);
  CHECK(countColour(b, kBlue) == 0);
}

TEST_CASE("ray tracing node: a Camera wired to the Scene input", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  // The geometry carries a camera of its own, or none.
  const bool geometryCamera = GENERATE(false, true);
  CAPTURE(geometryCamera);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-camera.rt", cameraWorld(), out))
      return;
    if(geometryCamera)
      g.source->cameras = {cameraAt(0.f, 0.f, 5.f)};

    auto scene = std::make_unique<scene::StaticSceneNode>(cameraScene(10.f, 0.f, 5.f, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = g.p.addNode(std::move(scene));
    const int port = g.isf().cameraInput();
    if(sceneIdx < 0 || port < 0)
    {
      out.err = "the shader has no camera input";
      return;
    }
    auto* cameraPort = g.isf().input[port];
    g.p.wire(g.p.nodeSceneOut(sceneIdx, 0), cameraPort);
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "inlet");

    // The camera moves: another scene state.
    sceneNode->state = cameraScene(0.f, 0.f, 5.f, 2);
    g.p.render(2);
    g.grab(out, "inlet-moved");

    // Unplugged: the geometry's camera again, when it has one.
    g.p.removeEdgeIncremental(g.p.nodeSceneOut(sceneIdx, 0), cameraPort);
    g.source->cameras = geometryCamera
                            ? std::vector{cameraAt(10.f, 0.f, 5.f)}
                            : std::vector<score::gfx::CameraUBOData>{};
    g.source->changed();
    g.p.render(3);
    g.grab(out, "unplugged");
  });
  require(out);

  // The wired camera is in front of the green square, whatever the geometry
  // says (its own is in front of the red one).
  checkCentredSquare(image(out, "inlet"), kGreen);
  CHECK(countColour(image(out, "inlet"), kRed) == 0);
  checkCentredSquare(image(out, "inlet-moved"), kRed);
  CHECK(countColour(image(out, "inlet-moved"), kGreen) == 0);

  if(geometryCamera)
  {
    checkCentredSquare(image(out, "unplugged"), kGreen);
    CHECK(countColour(image(out, "unplugged"), kRed) == 0);
  }
  else
  {
    // The block's placeholder: identity matrices. Every ray is along the
    // z axis from the origin and grazes the plane z = 0 nowhere a square is
    // certain to be: only that a frame came back is asserted.
    CHECK(image(out, "unplugged").valid());
  }
}

TEST_CASE("ray tracing node: nothing is left in a retire queue (inputs)", "[gfx][rt][node][vulkan]")
{
  vulkanOrSkip();
  CHECK(leakedObjects().load() == 0);
}
