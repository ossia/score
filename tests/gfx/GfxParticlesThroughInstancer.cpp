// Particles written by compute shaders in every frame, instanced.
//
// The wiring of examples/3d/instancing-full.score and of the particle chains
// of the csf-examples package: a compute shader's geometry output goes to the
// Instancer's Points inlet, the prototype comes from a scene, the Instancer's
// scene goes to the Scene Preprocessor and a rasterizer draws the instances.
//
// The Instancer bakes its sources only when their content version moved
// (RenderList::bufferContentVersion), and the avnd bridge marks an unwired
// geometry inlet dirty once. Neither may cost such a chain a frame: the
// instances are where the shader put them in that very frame.
//
// One particle, one instance: a strip two pixels wide whose column is the
// particle's x. Four chains:
//   - control:  a stateless emitter writes x from a control the test sets
//               before each frame;
//   - in-place: the same emitter, then a modifier that moves the particle
//               in the emitter's buffer (a buffer it does not own);
//   - state:    a simulation whose state is its own buffer: x grows by one
//               step in each frame;
//   - feedback: the same simulation with its geometry output wired back to
//               its input: two buffers, the published one alternates.
// Each with the producers' reports on and off (with a Qt whose QRhi tracks
// buffer writes, off leaves that tracking alone; without, off means nothing
// is known and everything is redone in every frame), and with or without a
// ray tracing consumer on the same preprocessor.
//
// What is asserted:
//   - control chains: the strip's column in frame f is the column of the
//     value set for frame f. A chain that lags by a frame shows the value of
//     frame f - 1 and fails; a chain that froze shows one column for ever.
//   - simulations: the column advances by exactly one step in every frame.
//   - the Points inlet unwired, then wired again: the instances follow again.
//
// SCORE_PARTICLES_DUMP=<file> appends one line per frame (chain, mode, frame,
// value set, column seen): run at two commits and diff the files to compare
// them frame for frame.
#include "GfxHalpNodes.hpp"
#include "GfxSceneRt.hpp"

#include <score_test/Document.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Threedim/Instancer.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>

#if __has_include(<Gfx/Graph/BufferWriteSerial.hpp>)
#include <Gfx/Graph/BufferWriteSerial.hpp>
#define SCORE_TEST_HAS_WRITE_TRACKING_API 1
#else
#define SCORE_TEST_HAS_WRITE_TRACKING_API 0
#endif

using namespace score::test;
using namespace score::test::gfx;
using namespace score::test::gfx::srt;

namespace
{
constexpr int W = 64;
constexpr int H = 64;
// The frames before the first one that is looked at.
constexpr int kWarmUp = 3;
constexpr int kFrames = 10;

#if SCORE_TEST_HAS_WRITE_TRACKING_API
constexpr bool qrhiTracks = score::gfx::qrhiHasBufferWriteSerial<>;
#else
constexpr bool qrhiTracks = false;
#endif

void setReports(bool on)
{
#if SCORE_TEST_HAS_WRITE_TRACKING_API
  score::gfx::RenderList::setExplicitBufferReports(on);
#else
  (void)on;
#endif
}

QString particle(const char* file)
{
  return QStringLiteral(GFX_TEST_PARTICLES_DIR) + QStringLiteral("/")
         + QString::fromUtf8(file);
}

enum class Chain
{
  Control,
  InPlace,
  State,
  Feedback
};

const char* name(Chain c)
{
  switch(c)
  {
    case Chain::Control:
      return "control";
    case Chain::InPlace:
      return "in-place";
    case Chain::State:
      return "state";
    case Chain::Feedback:
      return "feedback";
  }
  return "";
}

bool controlled(Chain c)
{
  return c == Chain::Control || c == Chain::InPlace;
}

// What the test sets for frame f: steps of four pixels, from the left.
float valueFor(int f)
{
  return -0.75f + 0.125f * float(f % 10);
}

// The modifier of the in-place chain moves the particle right by 1/4.
float shownFor(Chain c, float set)
{
  return c == Chain::InPlace ? set + 0.25f : set;
}

// The column where a strip at x starts: x is a multiple of 1/32.
int columnOf(float x)
{
  return int(std::lround((x + 1.f) * W / 2.f));
}

// The prototype: a strip two pixels wide and as high as the picture, from
// x = 0 of its own space.
std::shared_ptr<ossia::scene_state> prototypeScene()
{
  MeshData d;
  const float w = 4.f / W;
  d.positions = {0, -1, 0, w, -1, 0, w, 1, 0, 0, 1, 0};
  d.indices = {0, 1, 2, 0, 2, 3};
  auto material = makeMaterial(0x9A7702u);
  auto mesh = makeMesh(d, 0x9A7701u, material);
  return makeScene({{mesh, {0.f, 0.f, 0.f}}}, {material}, 1);
}

// The first lit column of the middle row, -1 when nothing is lit, and -2 when
// what is lit is not one strip of two columns.
int stripColumn(const ReadbackImage& img)
{
  if(!img.valid())
    return -1;
  int first = -1, count = 0, last = -1;
  for(int x = 0; x < img.width; x++)
    if(img.at(x, img.height / 2)[0] > 128)
    {
      if(first < 0)
        first = x;
      last = x;
      count++;
    }
  if(first < 0)
    return -1;
  if(count != 2 || last != first + 1)
    return -2;
  return first;
}

template <typename Registry>
constexpr bool countsInstanceCopies = requires(Registry& reg) { reg.instanceGpuCopies(); };

// A camera five units in front of the origin, for the ray tracing consumer.
std::shared_ptr<ossia::scene_state> cameraScene()
{
  ossia::scene_transform tr;
  tr.translation[2] = 5.f;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(
      ossia::camera_component_ptr(std::make_shared<ossia::camera_component>()));
  auto root = std::make_shared<ossia::scene_node>();
  root->id = ossia::scene_node_id{0x57A71CCDull};
  root->name = "camera";
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(root);
  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = root->id;
  st->roots = std::move(roots);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

template <typename Registry>
uint64_t instanceCopiesOf(Registry& reg)
{
  if constexpr(requires { reg.instanceGpuCopies(); })
    return reg.instanceGpuCopies();
  else
    return 0;
}

struct Frame
{
  float set{};   // what the test set before the frame (control chains)
  int column{};  // where the strip is in the frame's picture
  uint64_t instanceCopies{};
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  std::vector<Frame> frames;
  // The frames in which the Points inlet was unwired, [from, to).
  int unwiredFrom{-1}, unwiredTo{-1};
  bool countsInstanceCopies{};
};

void dump(Chain c, bool traced, bool reports, const char* api, const Out& out)
{
  const char* path = std::getenv("SCORE_PARTICLES_DUMP");
  if(!path || !*path)
    return;
  if(FILE* f = std::fopen(path, "a"))
  {
    for(std::size_t i = 0; i < out.frames.size(); i++)
      std::fprintf(
          f, "%s api=%s traced=%d reports=%d rewire=%d frame=%zu set=%.4f column=%d\n",
          name(c), api, int(traced), int(reports), int(out.unwiredFrom >= 0), i,
          double(out.frames[i].set), out.frames[i].column);
    std::fclose(f);
  }
}

// compute shader(s) -> Instancer Points; prototype scene -> Instancer Scene In;
// Instancer -> Scene Preprocessor -> rasterizer -> sink (and, with `traced`,
// -> a ray tracing shader -> a second sink).
Out run(Chain c, score::gfx::GraphicsApi api, bool traced, bool reports, bool rewire)
{
  Out out;
  setReports(reports);
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      out.err = "no document";
      return;
    }
    const auto& ctx = doc->context();
    HalpProcesses procs;
    GfxPipeline p;

    int emitter = -1, last = -1;
    if(controlled(c))
    {
      emitter = p.addCsf(particle("pti-emit.cs"));
      last = emitter;
      if(c == Chain::InPlace && emitter >= 0)
      {
        last = p.addCsf(particle("pti-offset.cs"));
        if(last >= 0)
          p.wire(p.geometryOut(emitter, 0), p.geometryIn(last, 0));
      }
    }
    else
    {
      last = p.addCsf(particle("pti-drift.cs"));
      if(c == Chain::Feedback && last >= 0)
        p.wireFeedback(p.geometryOut(last, 0), p.geometryIn(last, 0));
    }
    const int proto = p.addNode(std::make_unique<scene::StaticSceneNode>(prototypeScene()));
    const int inst = p.addNode(procs.make<Threedim::Instancer>(ctx));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus("syn-instance-index-color.vs"), corpus("syn-instance-index-color.fs"));
    if(last < 0 || proto < 0 || inst < 0 || flat < 0 || raster < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    // The Instancer's scene-or-geometry inlets: Scene In, then Points.
    score::gfx::Port* points = p.nodeSceneIn(inst, 1);
    p.wire(p.nodeSceneOut(proto, 0), p.nodeSceneIn(inst, 0));
    p.wire(p.geometryOut(last, 0), points);
    p.wire(p.nodeSceneOut(inst, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));

    int tracer = -1;
    if(traced)
    {
      const int camera
          = p.addNode(std::make_unique<scene::StaticSceneNode>(cameraScene()));
      tracer = p.addRaytrace(fixture("rtn-accumulation.rt"));
      if(camera < 0 || tracer < 0)
      {
        out.err = "node build failed: " + p.error();
        return;
      }
      auto& isf = *p.isf(tracer);
      const int cameraPort = isf.cameraInput();
      if(cameraPort < 0)
      {
        out.err = "the shader has no camera input";
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(tracer, 0));
      p.wire(p.nodeSceneOut(camera, 0), isf.input[cameraPort]);
      const int tracedSink = p.addSink({W, H});
      p.wire(isf.output.back(), p.sinkInput(tracedSink));
    }
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(traced)
      if(const auto why = rtUnavailable(p); !why.empty())
      {
        out.skipped = true;
        out.skipReason = why;
        return;
      }

    auto& consumer = *p.isf(raster);
    out.countsInstanceCopies = countsInstanceCopies<score::gfx::GpuResourceRegistry>;
    int f = 0;
    const auto frame = [&] {
      Frame fr;
      fr.set = valueFor(f);
      if(emitter >= 0)
      {
        auto& csf = *p.isf(emitter);
        setControl(csf, nth_control_input(csf, 0), fr.set);
      }
      p.render(1);
      fr.column = stripColumn(p.readback(sink));
      auto [rl, r] = rendererOf(consumer);
      fr.instanceCopies = rl ? instanceCopiesOf(rl->registry()) : 0;
      out.frames.push_back(fr);
      f++;
    };

    for(int i = 0; i < kWarmUp + kFrames; i++)
      frame();
    if(rewire)
    {
      // Nothing arrives on Points for four frames, then the same cable again.
      p.removeEdgeIncremental(p.geometryOut(last, 0), points);
      out.unwiredFrom = f;
      for(int i = 0; i < 4; i++)
        frame();
      out.unwiredTo = f;
      p.addEdgeIncremental(p.geometryOut(last, 0), points);
      for(int i = 0; i < kWarmUp + kFrames; i++)
        frame();
    }
    if(!p.error().empty())
      out.err = p.error();
  });
  setReports(true);
  return out;
}

// By how many frames the strip is behind the values set, over [from, to): the
// smallest lag in 0..2 that explains every frame, -1 when none does.
int lagOf(Chain c, const Out& out, int from, int to)
{
  for(int lag = 0; lag <= 2; lag++)
  {
    bool all = true;
    for(int f = from; f < to && all; f++)
      all = out.frames[f].column == columnOf(shownFor(c, out.frames[f - lag].set));
    if(all)
      return lag;
  }
  return -1;
}

std::string columns(const Out& out)
{
  std::string s;
  for(const auto& f : out.frames)
    s += std::to_string(f.column) + " ";
  return s;
}

void require(const Out& out)
{
  if(out.skipped)
    SKIP((out.skipReason.empty() ? std::string{"backend unavailable"} : out.skipReason));
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  REQUIRE(int(out.frames.size()) >= kWarmUp + kFrames);
}

bool vulkan(score::gfx::GraphicsApi api)
{
  return api == score::gfx::Vulkan;
}
}

TEST_CASE(
    "particles through the Instancer: the instances are where the compute shader put "
    "them in that frame",
    "[gfx][scene][instancer][particles]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const Chain c = GENERATE(Chain::Control, Chain::InPlace);
  const bool traced = GENERATE(false, true);
  const bool reports = GENERATE(true, false);
  CAPTURE(backend_name(api), name(c), traced, reports, qrhiTracks);
  if(traced && !vulkan(api))
    SKIP("ray tracing pipelines are Vulkan only");

  const Out out = run(c, api, traced, reports, /*rewire=*/false);
  require(out);
  dump(c, traced, reports, backend_name(api), out);
  INFO("columns: " << columns(out));

  const int from = kWarmUp, to = kWarmUp + kFrames;
  // One strip in every frame, and never where it was in the frame before.
  for(int f = from; f < to; f++)
  {
    INFO("frame " << f);
    CHECK(out.frames[f].column >= 0);
    CHECK(out.frames[f].column != out.frames[f - 1].column);
  }
  // Frame for frame: the value set before frame f is the one frame f shows.
  for(int f = from; f < to; f++)
  {
    INFO("frame " << f << ", set " << out.frames[f].set);
    CHECK(out.frames[f].column == columnOf(shownFor(c, out.frames[f].set)));
  }
  CHECK(lagOf(c, out, from, to) == 0);

  // The baked buffers were copied into the per-instance array in every frame.
  if(out.countsInstanceCopies)
    for(int f = from; f < to; f++)
    {
      INFO("frame " << f);
      CHECK(out.frames[f].instanceCopies > out.frames[f - 1].instanceCopies);
    }
}

TEST_CASE(
    "particles through the Instancer: a simulation advances the instances by one step "
    "in every frame",
    "[gfx][scene][instancer][particles]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const Chain c = GENERATE(Chain::State, Chain::Feedback);
  const bool traced = GENERATE(false, true);
  const bool reports = GENERATE(true, false);
  CAPTURE(backend_name(api), name(c), traced, reports, qrhiTracks);
  if(traced && !vulkan(api))
    SKIP("ray tracing pipelines are Vulkan only");

  const Out out = run(c, api, traced, reports, /*rewire=*/false);
  require(out);
  dump(c, traced, reports, backend_name(api), out);
  INFO("columns: " << columns(out));

  // 1/16 per frame: two pixels. A frame that shows the buffer of the frame
  // before repeats a column; a frame that is skipped jumps by four.
  for(int f = kWarmUp; f < kWarmUp + kFrames; f++)
  {
    INFO("frame " << f);
    CHECK(out.frames[f].column >= 0);
    CHECK(out.frames[f].column == out.frames[f - 1].column + 2);
  }
  // The buffer starts at zero and the shader has run f + 1 times when frame
  // f is drawn.
  for(int f = kWarmUp; f < kWarmUp + kFrames; f++)
  {
    INFO("frame " << f);
    CHECK(out.frames[f].column == columnOf(0.0625f * float(f + 1)));
  }
  if(out.countsInstanceCopies)
    for(int f = kWarmUp; f < kWarmUp + kFrames; f++)
    {
      INFO("frame " << f);
      CHECK(out.frames[f].instanceCopies > out.frames[f - 1].instanceCopies);
    }
}

TEST_CASE(
    "particles through the Instancer: the Points inlet unwired and wired again, the "
    "instances follow again",
    "[gfx][scene][instancer][particles]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool reports = GENERATE(true, false);
  CAPTURE(backend_name(api), reports, qrhiTracks);

  const Chain c = Chain::Control;
  const Out out = run(c, api, /*traced=*/false, reports, /*rewire=*/true);
  require(out);
  dump(c, false, reports, backend_name(api), out);
  INFO("columns: " << columns(out));
  REQUIRE(out.unwiredFrom == kWarmUp + kFrames);
  REQUIRE(int(out.frames.size()) == out.unwiredTo + kWarmUp + kFrames);

  // Before: frame for frame.
  CHECK(lagOf(c, out, kWarmUp, out.unwiredFrom) == 0);

  // Without the cable the particle no longer places the instance: the strip
  // holds one place while the control goes on. (One frame alone would not do:
  // the control passes through the column the instance rests at.)
  {
    int away = 0;
    for(int f = out.unwiredFrom + 1; f < out.unwiredTo; f++)
    {
      INFO("unwired frame " << f);
      CHECK(out.frames[f].column == out.frames[out.unwiredTo - 1].column);
      if(out.frames[f].column != columnOf(shownFor(c, out.frames[f].set)))
        away++;
    }
    CHECK(away >= 2);
  }

  // With the cable again, after the frames a new edge takes to settle: frame
  // for frame again, and moving in every frame.
  const int from = out.unwiredTo + kWarmUp;
  const int to = int(out.frames.size());
  for(int f = from; f < to; f++)
  {
    INFO("frame " << f << ", set " << out.frames[f].set);
    CHECK(out.frames[f].column == columnOf(shownFor(c, out.frames[f].set)));
    CHECK(out.frames[f].column != out.frames[f - 1].column);
  }
  CHECK(lagOf(c, out, from, to) == 0);
}
