// RenderedRawRaytracePipelineNode: what it produces, and how often.
//
//   - two OUTPUTS of different formats, each reaching its own sink;
//   - MANUAL execution: three traces a frame, each with its own PASSINDEX;
//   - persistent INPUTS, a storage buffer and a storage image, read through
//     their _prev half: the value after N frames is N, also when two edges
//     leave the node inside one render list;
//   - the sink resized;
//   - two sinks on one output, and one of the two edges removed and put
//     back.
//
// All of it over the same geometry: a rectangle x in [-0.5, 1.5],
// y in [-1.25, -0.25] of the view [-2, 2]^2.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"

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
  ossia::flat_map<std::string, int> formats;
};

struct Graph
{
  GfxPipeline p;
  GeometrySourceNode* source{};
  int sourceIdx{-1};
  int node{-1};

  bool build(const char* shader, Out& out)
  {
    auto src = std::make_unique<GeometrySourceNode>(
        std::vector<TriMesh>{rect(0.5f, -0.75f, 1.f, 0.5f)}, false);
    source = src.get();
    sourceIdx = p.addNode(std::move(src));
    node = p.addRaytrace(fixture(shader));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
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

  void grab(Out& out, const std::string& name, int sink)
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

const ReadbackImage& image(const Out& out, const char* name, int w = W, int h = H)
{
  const auto it = out.img.find(name);
  REQUIRE(it != out.img.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == w);
  REQUIRE(it->second.height == h);
  const auto st = out.stats.find(name);
  REQUIRE(st != out.stats.end());
  INFO("refusal: " << st->second.refusal);
  REQUIRE(st->second.refusal.empty());
  return it->second;
}

// Points inside and outside the rectangle.
constexpr std::pair<double, double> kInside[]{
    {0.5, -0.75}, {-0.4, -1.2}, {1.4, -0.3}, {1.4, -1.2}, {-0.4, -0.3}};
constexpr std::pair<double, double> kOutside[]{
    {0.5, 0.75}, {-1.5, -0.75}, {1.8, -0.75}, {0.5, -1.6}, {0.5, 0.1}, {-1.5, 1.5}};

void checkPicture(const ReadbackImage& img, const RGBA& hit, const RGBA& miss)
{
  for(const auto& [x, y] : kInside)
    check(img, x, y, hit);
  for(const auto& [x, y] : kOutside)
    check(img, x, y, miss);
}
}

TEST_CASE("ray tracing node: two outputs of different formats", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-outputs.rt", out))
      return;
    const int color = g.p.addSink({W, H});
    const int data = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(color));
    g.p.wire(g.p.imageOut(g.node, 1), g.p.sinkInput(data));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "color", color);
    g.grab(out, "data", data);

    // The textures behind the two output ports, in every render list.
    for(auto& [rl, r] : g.isf().renderedNodes)
      for(int k = 0; k < 2; k++)
        if(auto* tex = r->textureForOutput(*g.p.imageOut(g.node, k)))
          out.formats[k == 0 ? "color" : "data"] = int(tex->format());
  });
  require(out);

  // `color`, rgba8: red on a hit, dark blue on a miss.
  checkPicture(image(out, "color"), kRed, kMiss);
  // `data`, rgba16f: (0.25, 0.5, hit distance 5, 1) on a hit, which an 8-bit
  // sink shows as (64, 128, 255); (0.5, 0.25, 0, 1) on a miss.
  checkPicture(image(out, "data"), RGBA{64, 128, 255, 255}, RGBA{128, 64, 0, 255});

  REQUIRE(out.formats.count("color") == 1);
  REQUIRE(out.formats.count("data") == 1);
  CHECK(out.formats.at("color") == int(QRhiTexture::RGBA8));
  CHECK(out.formats.at("data") == int(QRhiTexture::RGBA16F));
}

TEST_CASE("ray tracing node: MANUAL execution runs COUNT traces", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-manual.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame", sink);
  });
  require(out);

  // Invocation i wrote the i-th third of the image in its own channel: 255
  // on a hit, 128 on a miss. Columns 0-21, 22-42, 43-63.
  const auto& img = image(out, "frame");
  const auto band = [](int i, int v) {
    return RGBA{i == 0 ? v : 0, i == 1 ? v : 0, i == 2 ? v : 0, 255};
  };
  const int columns[3][2]{{2, 20}, {23, 41}, {44, 62}};
  for(int i = 0; i < 3; i++)
    for(int x : columns[i])
    {
      // Row 50 is y = 1.16: a miss everywhere.
      const RGBA miss = pixel(img, x, 50);
      INFO("band " << i << ", pixel (" << x << ", 50): got " << str(miss));
      CHECK(close(miss, band(i, 128)));
      // Row 20 is y = -0.72: a hit for x in [-0.5, 1.5], columns 24 to 55.
      const RGBA row = pixel(img, x, 20);
      const bool hit = x >= 25 && x <= 54;
      INFO("band " << i << ", pixel (" << x << ", 20): got " << str(row));
      CHECK(close(row, band(i, hit ? 255 : 128)));
    }

  CHECK(out.stats.at("frame").traces == 12);
  // One geometry, built once, whatever the number of traces.
  CHECK(out.stats.at("frame").blasBuilds == 1);
  CHECK(out.stats.at("frame").tlasBuilds == 1);
}

TEST_CASE(
    "ray tracing node: MANUAL invocations launch at their own size",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-launch-sizes.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame", sink);
  });
  require(out);

  // Invocation 0, at the size of the output, painted everything blue;
  // invocation 1 was launched for 8 x 32 rays and painted those pixels
  // (red, 8 / 64, 32 / 64).
  const auto& img = image(out, "frame");
  const RGBA inset{255, 32, 128, 255};
  const RGBA full{0, 0, 255, 255};
  for(int y : {0, 15, 31, 32, 63})
    for(int x : {0, 7, 8, 40, 63})
    {
      const RGBA got = pixel(img, x, y);
      INFO("pixel (" << x << ", " << y << "): got " << str(got));
      CHECK(close(got, x < 8 && y < 32 ? inset : full));
    }
  CHECK(out.stats.at("frame").traces == 8);
}

TEST_CASE(
    "ray tracing node: an output wider than the device allows is clamped",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-output-oversize.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame", sink);
  });
  require(out);

  // Declared 1048576 x 4. Green: the image has the device's limit for width,
  // and the rays were launched for it. Without an image, nothing is drawn.
  const auto& img = image(out, "frame");
  for(int y : {0, 31, 63})
    for(int x : {0, 31, 63})
    {
      const RGBA got = pixel(img, x, y);
      INFO("pixel (" << x << ", " << y << "): got " << str(got));
      CHECK(close(got, RGBA{0, 255, 0, 255}));
    }
}

TEST_CASE("ray tracing node: persistent inputs accumulate over frames", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  // One edge to a sink, or two edges into one node of the same render list.
  const bool diamond = GENERATE(false, true);
  CAPTURE(diamond);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-accumulate.rt", out))
      return;
    // The node's ports: the two written inputs come first, then the output.
    auto* outputPort = g.isf().output.back();
    const int sink = g.p.addSink({W, H});
    if(diamond)
    {
      const int mix = g.p.addIsf(corpus("isf-mix-two.fs"));
      if(mix < 0)
      {
        out.err = "node build failed: " + g.p.error();
        return;
      }
      g.p.wire(outputPort, g.p.imageIn(mix, 0));
      g.p.wire(outputPort, g.p.imageIn(mix, 1));
      g.p.wire(g.p.imageOut(mix, 0), g.p.sinkInput(sink));
    }
    else
    {
      g.p.wire(outputPort, g.p.sinkInput(sink));
    }
    if(!g.start(be, out))
      return;
    g.p.render(5);
    g.grab(out, "five", sink);
    g.p.render(3);
    g.grab(out, "eight", sink);
    g.p.render(1);
    g.grab(out, "nine", sink);
  });
  require(out);

  // Red: the storage buffer's count. Green: the storage image's sum, one a
  // frame on a miss and two on a hit. Blue: FRAMEINDEX, which starts at 0.
  const std::pair<const char*, int> steps[]{{"five", 5}, {"eight", 8}, {"nine", 9}};
  for(const auto& [name, frames] : steps)
  {
    INFO(name);
    checkPicture(
        image(out, name), RGBA{frames, 2 * frames, frames - 1, 255},
        RGBA{frames, frames, frames - 1, 255});
    CHECK(out.stats.at(name).traces == uint64_t(frames));
  }
}

TEST_CASE(
    "ray tracing node: an owned storage buffer has its declared size, keeps its "
    "content and takes atomics",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-storage-cells.rt", out))
      return;
    // The written storage input's port comes first, then the output.
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.isf().output.back(), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(5);
    g.grab(out, "five", sink);
    g.p.render(3);
    g.grab(out, "eight", sink);
  });
  require(out);

  // Red: 3000 cells. Green: frames counted in cell 7. Blue: no addition lost.
  for(const auto& [name, frames] : {std::pair{"five", 5}, std::pair{"eight", 8}})
  {
    INFO(name);
    const auto& img = image(out, name);
    for(int y : {0, 31, 63})
      for(int x : {0, 31, 63})
      {
        const RGBA got = pixel(img, x, y);
        INFO("pixel (" << x << ", " << y << "): got " << str(got));
        CHECK(close(got, RGBA{255, frames, 255, 255}));
      }
  }
}

TEST_CASE(
    "ray tracing node: a storage image follows the control its size reads",
    "[gfx][rt][node][vulkan]")
{
  // The OUTPUTS have a fixed size: nothing but the control changes.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-storage-size.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    // The image is a written input: its port comes first.
    g.p.wire(g.isf().output.back(), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "16", sink);
    setControl(g.isf(), nth_control_input(g.isf(), 0), 40);
    g.p.render(1);
    g.grab(out, "40", sink);
    g.p.render(3);
    g.grab(out, "40+3", sink);
  });
  require(out);

  const auto check = [&](const char* name, int width, int index) {
    INFO(name);
    const RGBA got = pixel(image(out, name), 32, 32);
    INFO("got " << str(got));
    CHECK(got[0] == width);
    CHECK(got[1] == index);
  };
  check("16", 16, 2);
  check("40", 40, 0);
  check("40+3", 40, 3);
}

TEST_CASE("ray tracing node: the sink resized", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "before", sink);

    g.p.resizeSink(sink, {96, 48});
    g.p.render(3);
    g.grab(out, "wide", sink);

    g.p.resizeSink(sink, {40, 72});
    g.p.render(3);
    g.grab(out, "tall", sink);

    g.p.resizeSink(sink, {W, H});
    g.p.render(3);
    g.grab(out, "after", sink);
  });
  require(out);

  // The view is the same square of the world at every size: the picture is
  // stretched with the image.
  checkPicture(image(out, "before"), kWhite, kMiss);
  checkPicture(image(out, "wide", 96, 48), kWhite, kMiss);
  checkPicture(image(out, "tall", 40, 72), kWhite, kMiss);
  checkPicture(image(out, "after"), kWhite, kMiss);
}

TEST_CASE(
    "ray tracing node: its state made again in a running list keeps the pipeline and the bottom levels",
    "[gfx][rt][node][vulkan]")
{
  // The render target of an image input set to another size: the render
  // list releases the state of the node and makes it again, as it does when
  // the size the node draws at changes. Neither the stages nor the geometry
  // depend on that.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "before", sink);

    const int port = first_image_input(g.isf());
    if(port < 0)
    {
      out.err = "rtn-basic.rt has no image input";
      return;
    }
    ossia::render_target_spec spec;
    spec.size = ossia::texture_size{32, 32};
    setRenderTargetSpec(g.isf(), port, spec);
    g.p.render(3);
    g.grab(out, "after", sink);
  });
  require(out);

  checkPicture(image(out, "before"), kWhite, kMiss);
  checkPicture(image(out, "after"), kWhite, kMiss);
  const Stats& before = out.stats.at("before");
  const Stats& after = out.stats.at("after");
  CHECK(!before.nativeKept);
  CHECK(before.blasBuilds == 1);
  // The statistics start again with the state: three traces, a top level for
  // the first of them, and nothing compiled or built otherwise.
  CHECK(after.nativeKept);
  CHECK(after.traces == 3);
  CHECK(after.blasBuilds == 0);
  CHECK(after.cpuUploads == 0);
  CHECK(after.tlasBuilds == 1);
  CHECK(after.blasCount == 1);
  CHECK(after.precompiledStages == before.precompiledStages);
  CHECK(after.compiledStages == before.compiledStages);
  CHECK(leakedObjects().load() == 0);
}

TEST_CASE("ray tracing node: array, 3D and cube outputs", "[gfx][rt][node][vulkan]")
{
  // rtn-shapes.rt writes a 2D output, an array of 3 layers, a 3D image 4
  // deep and a cube in one trace. What is checked here is that each output
  // is the image its declaration says, at the size of the others, and that
  // the trace that binds the four of them writes the 2D one; what the other
  // three hold is not read back.
  const auto be = vulkanOrSkip();
  struct Shape
  {
    bool present{};
    bool array{}, volume{}, cube{};
    QSize size;
    int layers{}, depth{};
  };
  ossia::flat_map<std::string, std::array<Shape, 4>> shapes;
  std::vector<std::string> validation;
  const Out out = run([&](Out& out) {
    MessageCapture::start();
    {
      Graph g;
      if(g.build("rtn-shapes.rt", out))
      {
        const int sink = g.p.addSink({W, H});
        g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
        if(g.start(be, out))
        {
          const auto look = [&](const std::string& name) {
            auto* renderer = rtRenderer(g.isf());
            auto& outputs = g.isf().output;
            if(!renderer || outputs.size() < 4)
              return;
            for(int i = 0; i < 4; i++)
            {
              QRhiTexture* tex
                  = renderer->textureForOutput(*outputs[outputs.size() - 4 + i]);
              if(!tex)
                continue;
              Shape& s = shapes[name][i];
              s.present = true;
              s.array = bool(tex->flags() & QRhiTexture::TextureArray);
              s.volume = bool(tex->flags() & QRhiTexture::ThreeDimensional);
              s.cube = bool(tex->flags() & QRhiTexture::CubeMap);
              s.size = tex->pixelSize();
              s.layers = tex->arraySize();
              s.depth = tex->depth();
            }
          };
          g.p.render(3);
          g.grab(out, "first", sink);
          look("first");

          g.p.resizeSink(sink, {96, 48});
          g.p.render(3);
          g.grab(out, "wide", sink);
          look("wide");
        }
      }
    }
    MessageCapture::stop();
    validation = MessageCapture::validationMessages();
  });
  require(out);

  checkPicture(image(out, "first"), kRed, kMiss);
  checkPicture(image(out, "wide", 96, 48), kRed, kMiss);
  CHECK(out.stats.at("first").traces == 3);

  for(const auto& [name, size] :
      {std::pair<const char*, QSize>{"first", {W, H}}, {"wide", {96, 48}}})
  {
    INFO("step: " << name);
    REQUIRE(shapes.count(name) == 1);
    const auto& s = shapes.at(name);
    for(int i = 0; i < 4; i++)
    {
      INFO("output " << i);
      REQUIRE(s[i].present);
    }
    // color
    CHECK(!s[0].array);
    CHECK(!s[0].volume);
    CHECK(!s[0].cube);
    CHECK(s[0].size == size);
    // layers
    CHECK(s[1].array);
    CHECK(s[1].layers == 3);
    CHECK(s[1].size == size);
    // volume
    CHECK(s[2].volume);
    CHECK(s[2].depth == 4);
    CHECK(s[2].size == size);
    // faces: squares of the outputs' width
    CHECK(s[3].cube);
    CHECK(s[3].size == QSize{size.width(), size.width()});
  }
  for(const auto& m : validation)
    INFO("validation: " << m);
  CHECK(validation.empty());
}

TEST_CASE("ray tracing node: two sinks on one output, an edge removed", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", out))
      return;
    const int a = g.p.addSink({W, H});
    const int b = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(a));
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(b));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "a", a);
    g.grab(out, "b", b);

    g.p.removeEdgeIncremental(g.p.imageOut(g.node, 0), g.p.sinkInput(b));
    g.p.render(3);
    g.grab(out, "a-alone", a);
    out.img["b-unplugged"] = g.p.readback(b);

    g.p.addEdgeIncremental(g.p.imageOut(g.node, 0), g.p.sinkInput(b));
    g.p.render(3);
    g.grab(out, "a-again", a);
    g.grab(out, "b-again", b);
  });
  require(out);

  checkPicture(image(out, "a"), kWhite, kMiss);
  checkPicture(image(out, "b"), kWhite, kMiss);
  checkPicture(image(out, "a-alone"), kWhite, kMiss);
  // The unplugged sink shows nothing of the node any more (a sink without
  // an input may not render at all: then there is nothing to look at).
  if(const auto& img = out.img.at("b-unplugged"); img.valid())
  {
    for(const auto& [x, y] : kInside)
    {
      const RGBA got = world(img, x, y);
      INFO("unplugged sink at (" << x << ", " << y << "): got " << str(got));
      CHECK_FALSE(close(got, kWhite));
    }
  }
  checkPicture(image(out, "a-again"), kWhite, kMiss);
  checkPicture(image(out, "b-again"), kWhite, kMiss);
}

TEST_CASE("ray tracing node: two edges in one render list", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-outputs.rt", out))
      return;
    // Both outputs into one node: (color + data) / 2.
    const int mix = g.p.addIsf(corpus("isf-mix-two.fs"));
    const int sink = g.p.addSink({W, H});
    if(mix < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.p.wire(g.p.imageOut(g.node, 0), g.p.imageIn(mix, 0));
    g.p.wire(g.p.imageOut(g.node, 1), g.p.imageIn(mix, 1));
    g.p.wire(g.p.imageOut(mix, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "mixed", sink);

    // One of the two removed: the other still arrives.
    g.p.removeEdgeIncremental(g.p.imageOut(g.node, 1), g.p.imageIn(mix, 1));
    g.p.render(3);
    g.grab(out, "half", sink);
  });
  require(out);

  // Hit: ((255, 0, 0) + (64, 128, 255)) / 2. Miss: ((0, 0, 128) + (128, 64, 0)) / 2.
  checkPicture(image(out, "mixed"), RGBA{160, 64, 128, 255}, RGBA{64, 32, 64, 255});
  // Two edges, one trace a frame.
  CHECK(out.stats.at("mixed").traces == 4);

  // The removed input is empty and transparent: the mix is half of `color`
  // at half alpha, (0.5, 0, 0, 0.5), which the sink composites over black.
  for(const auto& [x, y] : kInside)
  {
    const RGBA got = world(image(out, "half"), x, y);
    INFO("at (" << x << ", " << y << "): got " << str(got));
    CHECK(std::abs(got[0] - 64) <= 2);
    CHECK(got[1] <= 2);
    CHECK(got[2] <= 2);
  }
  CHECK(out.stats.at("half").traces == 7);
}

TEST_CASE("ray tracing node: replaced by another shader while rendering", "[gfx][rt][node][vulkan]")
{
  // What a shader edit does: the process's node is removed from the running
  // graph and a new one, with the new program, takes its cables.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build("rtn-basic.rt", out))
      return;
    const int sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "first", sink);

    for(int round = 0; round < 3; round++)
    {
      const int old = g.node;
      g.p.removeNodeIncremental(old);
      // rtn-outputs.rt's first output is red where rtn-basic.rt is white.
      g.node = g.p.addRaytrace(fixture(round % 2 == 0 ? "rtn-outputs.rt" : "rtn-basic.rt"));
      if(g.node < 0)
      {
        out.err = "node build failed: " + g.p.error();
        return;
      }
      g.p.addEdgeIncremental(
          g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
      g.p.addEdgeIncremental(g.p.imageOut(g.node, 0), g.p.sinkInput(sink));
      g.p.render(3);
      g.grab(out, "round-" + std::to_string(round), sink);
    }
  });
  require(out);

  checkPicture(image(out, "first"), kWhite, kMiss);
  checkPicture(image(out, "round-0"), kRed, kMiss);
  checkPicture(image(out, "round-1"), kWhite, kMiss);
  checkPicture(image(out, "round-2"), kRed, kMiss);
  // Each new renderer started from nothing.
  CHECK(out.stats.at("round-2").traces == 3);
  CHECK(out.stats.at("round-2").blasBuilds == 1);
  CHECK(leakedObjects().load() == 0);
}

TEST_CASE("ray tracing node: nothing is left in a retire queue (outputs)", "[gfx][rt][node][vulkan]")
{
  vulkanOrSkip();
  CHECK(leakedObjects().load() == 0);
}
