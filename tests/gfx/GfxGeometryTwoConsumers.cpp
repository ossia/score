// One geometry producer built on avendish, two consumers.
//
// Crousti hands a producer's geometry to each consumer separately: the
// renderer's runInitialPasses runs once per outgoing cable, and each run
// brings the published mesh up to date with the object's
// (geometry_outputs_storage::upload, Crousti/GpuUtils.hpp, which calls
// oscr::update_geometry). A buffer the object rewrote where it is is marked
// in the published mesh by that call, for whoever reads the mesh in that
// frame; the call for the next cable finds the object's buffer no longer
// dirty.
//
// The producer here is a real avendish object, driven as score drives it
// (oscr::ProcessModel + oscr::GfxNode): six vertices of a square, moved by a
// control, rewritten in its one buffer. Two raw rasters draw it, and a filter
// shows the first one's picture in red and the second one's in blue.
//
// The second case is the Scene Preprocessor in front of Merge Geometries:
// what the node after Merge is handed, frame after frame.

#include <score_test/Gfx.hpp>
#include <score_test/Document.hpp>

#include <Threedim/Primitive.hpp>
#include <Threedim/Transform3D.hpp>

#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Gfx/Graph/MergeGeometriesNode.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <halp/controls.hpp>
#include <halp/geometry.hpp>
#include <halp/meta.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
// A square of side 1 around (x, 0), as two triangles, in one buffer that is
// allocated once and rewritten where it is when x changes: the buffer is
// marked, the mesh is not said to be another one.
struct InPlaceQuad
{
  halp_meta(name, "In-place quad")
  halp_meta(c_name, "test_in_place_quad")
  halp_meta(category, "Visuals")
  halp_meta(author, "test")
  halp_meta(uuid, "6b5f6f0e-3a0c-4f5e-9c5d-0f1d0a8b7e21")

  struct
  {
    halp::hslider_f32<"X", halp::range{-2., 2., 1.}> x;
  } inputs;

  struct
  {
    struct
    {
      halp_meta(name, "Geometry");
      halp::position_geometry mesh;
      float transform[16]{};
      bool dirty_mesh = false;
      bool dirty_transform = false;
    } geometry;
  } outputs;

  std::vector<float> data;
  float written{1e9f};

  void operator()()
  {
    const float x = inputs.x.value;
    if(x == written)
      return;
    written = x;

    const bool first = data.empty();
    const float l = x - 0.5f, r = x + 0.5f, b = -0.5f, t = 0.5f;
    const float quad[18] = {l, b, 0, r, b, 0, r, t, 0, l, b, 0, r, t, 0, l, t, 0};
    data.assign(std::begin(quad), std::end(quad));

    auto& mesh = outputs.geometry.mesh;
    mesh.buffers.main_buffer.elements = data.data();
    mesh.buffers.main_buffer.element_count = int(data.size());
    mesh.buffers.main_buffer.dirty = true;
    mesh.vertices = 6;
    if(first)
      outputs.geometry.dirty_mesh = true;
  }
};

//! Owns the ProcessModels the GfxNodes hold references to: declared before
//! the pipeline at every call site.
struct HalpProcesses
{
  std::vector<std::unique_ptr<Process::ProcessModel>> models;
  int next = 1;

  template <typename T>
  std::unique_ptr<score::gfx::Node> make(const score::DocumentContext& ctx)
  {
    auto model = std::make_unique<oscr::ProcessModel<T>>(
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{next}, ctx, nullptr);
    auto* raw = model.get();
    models.push_back(std::move(model));
    return std::unique_ptr<score::gfx::Node>{
        new oscr::GfxNode<T>{*raw, {}, Gfx::exec_controls{}, next++, ctx}};
  }
};

void setInputs(score::gfx::Node& n, std::vector<ossia::value> vals)
{
  score::gfx::Message m;
  m.node_id = n.nodeId;
  for(auto& v : vals)
    m.input.push_back(std::move(v));
  n.process(std::move(m));
}

QString fixture(const char* file)
{
  return QString{GFX_TEST_CORPUS_DIR "/../two-consumers/"} + file;
}

struct Shot
{
  bool skipped{};
  std::string skip_reason;
  std::string backend;
  std::string error;
  std::map<std::string, ReadbackImage> images;
};

constexpr int W = 64, H = 64;

// The square around (x, 0) covers a quarter of the width around this column.
int column(float x)
{
  return int((x * 0.5f * 0.5f + 0.5f) * W);
}
}

TEST_CASE(
    "two consumers of one avendish geometry both get a buffer rewritten in place",
    "[gfx][crousti][geometry]")
{
  const auto api = GENERATE(from_range(platform_backends()));

  Shot shot;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* document = score::test::new_document(app);
    if(!document)
    {
      shot.error = "could not create a document";
      return;
    }
    const score::DocumentContext& ctx = document->context();

    HalpProcesses procs;
    GfxPipeline p;
    const int quad = p.addNode(procs.make<InPlaceQuad>(ctx));
    const int first = p.addRaster(fixture("flat.vs"), fixture("flat.fs"));
    const int second = p.addRaster(fixture("flat.vs"), fixture("flat.fs"));
    const int both = p.addIsf(fixture("both.fs"));
    if(quad < 0 || first < 0 || second < 0 || both < 0)
    {
      shot.error = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(quad, 0), p.geometryIn(first, 0));
    p.wire(p.nodeGeometryOut(quad, 0), p.geometryIn(second, 0));
    p.wire(p.imageOut(first, 0), p.imageIn(both, 0));
    p.wire(p.imageOut(second, 0), p.imageIn(both, 1));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(both, 0), p.sinkInput(sink));

    if(!p.create(api))
    {
      shot.backend = p.backend();
      shot.skipped = p.skipped();
      shot.skip_reason = p.skipReason();
      shot.error = p.error();
      return;
    }
    shot.backend = p.backend();

    const auto move = [&](float x) {
      setInputs(*p.node(quad), {ossia::value{x}});
    };
    move(1.f);
    p.render(4);
    shot.images["home"] = p.readback(sink);

    move(-1.f);
    p.render(1);
    shot.images["moved"] = p.readback(sink);
    p.render(3);
    shot.images["still"] = p.readback(sink);

    move(1.f);
    p.render(1);
    shot.images["back"] = p.readback(sink);
    p.render(3);
    shot.images["end"] = p.readback(sink);
  });

  if(shot.skipped)
    SKIP(shot.backend + ": " + shot.skip_reason);
  INFO("backend=" << shot.backend << " error: " << shot.error);
  REQUIRE(shot.error.empty());

  using RGBA = std::array<uint8_t, 4>;
  const RGBA kBoth{255, 0, 255, 255};
  const RGBA kNone{0, 0, 0, 255};
  // Red: the first rasterizer drew here. Blue: the second.
  const auto at = [&](const char* name, float x) {
    const auto& img = shot.images.at(name);
    REQUIRE(img.valid());
    return img.at(column(x), H / 2);
  };
  const auto check = [&](const char* name, float where, float nowhere) {
    INFO(name);
    CHECK(at(name, where) == kBoth);
    CHECK(at(name, nowhere) == kNone);
  };
  check("home", 1.f, -1.f);
  check("moved", -1.f, 1.f);
  check("still", -1.f, 1.f);
  check("back", 1.f, -1.f);
  check("end", 1.f, -1.f);
}

TEST_CASE(
    "Merge Geometries behind a Scene Preprocessor hands on one list",
    "[gfx][crousti][geometry][merge]")
{
  // The Scene Preprocessor publishes GPU buffers it marks and never takes
  // the marks back. Merge Geometries, with this one input, made a new mesh
  // list of it in every frame: the node after it was handed another geometry
  // in every frame, and looked everything up again.
  const auto api = GENERATE(from_range(platform_backends()));
  // With a transform the input is baked, by a compute pass, into buffers of
  // the node's own.
  const bool transformed = GENERATE(false, true);
  CAPTURE(transformed);

  Shot shot;
  std::vector<const void*> lists;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* document = score::test::new_document(app);
    if(!document)
    {
      shot.error = "could not create a document";
      return;
    }
    const score::DocumentContext& ctx = document->context();

    HalpProcesses procs;
    GfxPipeline p;
    const int cube = p.addNode(procs.make<Threedim::Cube>(ctx));
    const int xf = p.addNode(procs.make<Threedim::Transform3D>(ctx));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int merge = p.addNode(std::make_unique<score::gfx::MergeGeometriesNode>());
    const int raster = p.addRaster(
        QString{GFX_TEST_CORPUS_DIR "/syn-scene-solid.vs"},
        QString{GFX_TEST_CORPUS_DIR "/syn-scene-solid.fs"});
    if(cube < 0 || xf < 0 || flat < 0 || merge < 0 || raster < 0)
    {
      shot.error = "node build failed: " + p.error();
      return;
    }
    auto* cubeOut = p.nodeSceneOut(cube, 0);
    auto* xfIn = p.nodeSceneIn(xf, 0);
    auto* xfOut = p.nodeSceneOut(xf, 0);
    auto* flatIn = p.nodeSceneIn(flat, 0);
    if(!cubeOut || !xfIn || !xfOut || !flatIn)
    {
      shot.error = "scene ports missing on the chain";
      return;
    }
    p.wire(cubeOut, xfIn);
    p.wire(xfOut, flatIn);
    p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(merge, 0));
    p.wire(p.nodeGeometryOut(merge, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({160, 160});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));

    if(!p.create(api))
    {
      shot.backend = p.backend();
      shot.skipped = p.skipped();
      shot.skip_reason = p.skipReason();
      shot.error = p.error();
      return;
    }
    shot.backend = p.backend();

    if(transformed)
    {
      ossia::transform3d t;
      t.matrix[0] = t.matrix[5] = t.matrix[10] = 0.5f;
      for(auto& [rl, r] : p.node(merge)->renderedNodes)
        r->process(0, t);
    }

    p.render(6);
    shot.images["settled"] = p.readback(sink);
    for(int i = 0; i < 6; i++)
    {
      p.render(1);
      for(auto& [rl, r] : p.isf(raster)->renderedNodes)
      {
        const auto* spec = r->findGeometryByPort(0);
        lists.push_back(spec && spec->meshes ? spec->meshes.get() : nullptr);
      }
    }
    shot.images["end"] = p.readback(sink);
  });

  if(shot.skipped)
    SKIP(shot.backend + ": " + shot.skip_reason);
  INFO("backend=" << shot.backend << " error: " << shot.error);
  REQUIRE(shot.error.empty());

  // The cube is drawn, through Merge.
  const auto lit = [](const ReadbackImage& img) {
    int n = 0;
    for(int y = 0; y < img.height; y++)
      for(int x = 0; x < img.width; x++)
      {
        const auto px = img.at(x, y);
        if(int(px[0]) + int(px[1]) + int(px[2]) > 24)
          n++;
      }
    return n;
  };
  REQUIRE(shot.images.at("end").valid());
  CHECK(lit(shot.images.at("end")) > 0);
  CHECK(lit(shot.images.at("end")) == lit(shot.images.at("settled")));

  // One list over the six frames.
  REQUIRE(lists.size() == 6);
  CHECK(lists.front() != nullptr);
  CHECK(std::set<const void*>(lists.begin(), lists.end()).size() == 1);
}
