// =============================================================================
// The index stream of the mesh arena is replaced by a larger one when the
// meshes of a scene need more than its 8 388 608 indices (Intel's Sponza has
// 11 million), instead of leaving out those that do not fit.
//
// What can go wrong is silent, so it is looked at in the picture: the frame is
// cut in columns, one mesh each. The indices of a mesh are zeros, which draw
// nothing, but for the last six: a column is lit only if the content of the
// slab followed the buffer, and only from the right offset.
//
//  * the meshes uploaded in the update that replaced the buffer, before and
//    after it did, and those of earlier frames, are all drawn;
//  * another Scene Preprocessor of the output, whose own scene does not change,
//    publishes the new buffer;
//  * a scene that fits keeps the buffer it had;
//  * where the device allows no larger one, the buffer stays and the mesh is
//    refused;
//  * where a larger one cannot be allocated, a smaller one is, and what failed
//    is tried again later.
// =============================================================================

#include "GfxSceneSource.hpp"

#include <score_test/Gfx.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace score::test::gfx;
using scene::StaticSceneNode;
using Reg = score::gfx::GpuResourceRegistry;
using Stream = Reg::MeshStream;

namespace
{
constexpr int kSize = 64;
constexpr int kColumns = 8;
constexpr uint32_t kBigIndices = 3'000'000;
constexpr uint32_t kFirstCapacity = Reg::kMeshCapBytes[(int)Stream::Indices];

constexpr const char* kVert = R"(void main()
{
  isf_vertShaderInit();
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec3", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": []
}*/
void main()
{
  isf_FragColor = vec4(1.0);
}
)";

constexpr const char* kTopBottom = R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "imgA", "TYPE": "image" }, { "NAME": "imgB", "TYPE": "image" } ]
}*/
void main()
{
  vec2 uv = isf_FragNormCoord;
  gl_FragColor = uv.y > 0.5 ? IMG_NORM_PIXEL(imgA, uv) : IMG_NORM_PIXEL(imgB, uv);
}
)";

QString writeText(const QTemporaryDir& dir, const char* name, const char* text)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return {};
  f.write(text);
  return path;
}

// The column `column` of the frame, over its full height.
ossia::scene_node_ptr columnMesh(int column, uint32_t indices, uint64_t id)
{
  const float x0 = -1.f + 2.f * float(column) / kColumns;
  const float x1 = x0 + 2.f / kColumns;

  ossia::mesh_primitive prim;
  prim.vertex_buffers.push_back(scene::cpu_buffer(
      {x0, -1, 0, x1, -1, 0, x1, 1, 0, x0, 1, 0},
      ossia::buffer_data::usage::vertex_buffer));
  ossia::vertex_attribute p;
  p.semantic = ossia::attribute_semantic::position;
  p.format = ossia::vertex_format::float3;
  p.buffer_index = 0;
  p.byte_stride = 12;
  prim.attributes.push_back(p);
  prim.vertex_count = 4;

  auto data = std::make_shared<std::vector<uint32_t>>(indices);
  const uint32_t quad[6]{0, 1, 2, 0, 2, 3};
  std::copy(std::begin(quad), std::end(quad), data->end() - 6);
  auto ibo = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bytes;
  bytes.data = std::shared_ptr<const void>(data, data->data());
  bytes.byte_size = int64_t(data->size() * sizeof(uint32_t));
  bytes.usage_hint = ossia::buffer_data::usage::index_buffer;
  ibo->resource = bytes;
  ibo->dirty_index = 1;
  prim.index_buffer = std::move(ibo);
  prim.index_type = ossia::index_format::uint32;
  prim.index_count = indices;

  prim.topology = ossia::primitive_topology::triangles;
  prim.stable_id = id;
  prim.bounds = {{x0, -1.f, 0.f}, {x1, 1.f, 0.f}};

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->bounds = prim.bounds;
  mesh->primitives.push_back(std::move(prim));
  mesh->dirty_index = 1;

  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::mesh_component_ptr(std::move(mesh)));
  auto n = std::make_shared<ossia::scene_node>();
  n->id.value = id;
  n->children = std::move(children);
  return n;
}

std::shared_ptr<ossia::scene_state>
stateWith(std::span<const ossia::scene_node_ptr> roots, int64_t version)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      roots.begin(), roots.end());
  st->version = version;
  st->dirty_index = version;
  return st;
}

struct Frame
{
  std::string lit; // one character per column: # drawn, . not
  quint64 buffer{};
  uint32_t capacity{};
};

struct Result
{
  std::string err;
  std::vector<Frame> frames;
  int staleBindings{};
  bool skipped{};
};

std::string litColumns(const ReadbackImage& img, int y)
{
  std::string lit;
  for(int c = 0; c < kColumns; c++)
    lit += img.at((2 * c + 1) * kSize / (2 * kColumns), y)[0] > 200 ? '#' : '.';
  return lit;
}

Frame look(GfxPipeline& p, int sink, int raster, int y)
{
  Frame f;
  const auto img = p.readback(sink);
  f.lit = img.valid() ? litColumns(img, y) : "no picture";
  for(const auto& [rl, renderer] : p.isf(raster)->renderedNodes)
  {
    const auto& reg = rl->registry();
    f.buffer = reg.meshStreamBuffer(Stream::Indices)->globalResourceId();
    f.capacity = reg.meshStreamCapacityBytes(Stream::Indices);
  }
  return f;
}

int sceneChain(
    GfxPipeline& p, std::unique_ptr<StaticSceneNode> source, const QString& vs,
    const QString& fs)
{
  const int hn = p.addNode(std::move(source));
  const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
  const int raster = p.addRaster(vs, fs);
  if(hn < 0 || flat < 0 || raster < 0)
    return -1;
  p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
  p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
  return raster;
}

void require(const Result& r)
{
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error: " << r.err);
  REQUIRE(r.err.empty());
}
}

TEST_CASE(
    "a scene with more indices than the arena starts with draws every mesh",
    "[gfx][scene][index-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Whether the first meshes were there in earlier frames, or everything comes
  // in one update.
  const bool atOnce = GENERATE(false, true);
  CAPTURE(atOnce);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);

  // 18 million indices: the buffer is replaced twice. A small mesh between the
  // large ones goes in the room left in the first buffer after it was replaced.
  std::vector<ossia::scene_node_ptr> meshes;
  for(int c = 0; c < kColumns; c++)
    meshes.push_back(
        columnMesh(c, c == 0 || c == 5 ? 600u : kBigIndices, 0xF2A0010u + c));

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto source = std::make_unique<StaticSceneNode>();
    auto* sceneNode = source.get();
    const std::span<const ossia::scene_node_ptr> all{meshes};
    source->state = stateWith(atOnce ? all : all.first(2), 1);
    const int raster = sceneChain(p, std::move(source), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    const int stale = score::gfx::RenderList::staleBindingCount();
    p.render(3);
    r.frames.push_back(look(p, sink, raster, kSize / 2));
    sceneNode->state = stateWith(all, 2);
    p.render(1);
    r.frames.push_back(look(p, sink, raster, kSize / 2));
    // Past the frames the replaced buffers are kept for.
    p.render(10);
    r.frames.push_back(look(p, sink, raster, kSize / 2));
    r.staleBindings = score::gfx::RenderList::staleBindingCount() - stale;
  });
  require(r);
  REQUIRE(r.frames.size() == 3);

  if(!atOnce)
  {
    CHECK(r.frames[0].lit == "##......");
    CHECK(r.frames[0].capacity == kFirstCapacity);
    CHECK(r.frames[1].buffer != r.frames[0].buffer);
  }
  CHECK(r.frames[1].lit == "########");
  CHECK(r.frames[2].lit == "########");
  CHECK(r.frames[2].capacity >= 18'001'200u * 4u);
  // Replaced when it has to be, not at each rebuild.
  CHECK(r.frames[2].buffer == r.frames[1].buffer);
  CHECK(r.staleBindings == 0);
}

TEST_CASE(
    "a preprocessor follows the index buffer another one of the output replaced",
    "[gfx][scene][index-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Which of the two is updated first in a frame.
  const bool firstGrows = GENERATE(false, true);
  CAPTURE(firstGrows);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);
  const QString combine = writeText(dir, "growth_combine.fs", kTopBottom);

  const std::vector<ossia::scene_node_ptr> still{
      columnMesh(1, 900, 0xF2A0101u), columnMesh(6, 1200, 0xF2A0102u)};
  std::vector<ossia::scene_node_ptr> growing;
  for(int c = 0; c < 4; c++)
    growing.push_back(columnMesh(c, kBigIndices, 0xF2A0110u + c));

  Result top, bottom;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto sourceA = std::make_unique<StaticSceneNode>();
    auto sourceB = std::make_unique<StaticSceneNode>();
    auto* grower = firstGrows ? sourceA.get() : sourceB.get();
    auto* other = firstGrows ? sourceB.get() : sourceA.get();
    const std::span<const ossia::scene_node_ptr> all{growing};
    grower->state = stateWith(all.first(1), 1);
    other->state = stateWith(still, 1);
    const int a = sceneChain(p, std::move(sourceA), vs, fs);
    const int b = sceneChain(p, std::move(sourceB), vs, fs);
    const int both = p.addIsf(combine);
    if(a < 0 || b < 0 || both < 0)
    {
      top.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.imageOut(a, 0), p.imageIn(both, 0));
    p.wire(p.imageOut(b, 0), p.imageIn(both, 1));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(both, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      top.skipped = p.skipped();
      top.err = top.skipped ? std::string{} : p.error();
      return;
    }
    const int stale = score::gfx::RenderList::staleBindingCount();
    const auto lookBoth = [&] {
      top.frames.push_back(look(p, sink, a, kSize / 4));
      bottom.frames.push_back(look(p, sink, b, 3 * kSize / 4));
    };
    p.render(3);
    lookBoth();
    grower->state = stateWith(all, 2);
    // The frame of the change, the next one, and once the old buffer is gone.
    p.render(1);
    lookBoth();
    p.render(1);
    lookBoth();
    p.render(10);
    lookBoth();
    top.staleBindings = score::gfx::RenderList::staleBindingCount() - stale;
  });
  require(top);
  REQUIRE(top.frames.size() == 4);
  REQUIRE(bottom.frames.size() == 4);

  // imgA is the upper half in the picture's own orientation: told by content.
  const bool topIsStill = top.frames[0].lit == ".#....#.";
  const auto& stillFrames = topIsStill ? top.frames : bottom.frames;
  const auto& growingFrames = topIsStill ? bottom.frames : top.frames;
  CHECK(growingFrames[0].lit == "#.......");
  for(const auto& f : stillFrames)
    CHECK(f.lit == ".#....#.");
  for(std::size_t k = 1; k < growingFrames.size(); k++)
    CHECK(growingFrames[k].lit == "####....");
  CHECK(growingFrames[1].buffer != growingFrames[0].buffer);
  CHECK(top.staleBindings == 0);
}

TEST_CASE(
    "a scene that fits in the index stream keeps its buffer",
    "[gfx][scene][index-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);

  std::vector<ossia::scene_node_ptr> meshes;
  for(int c = 0; c < 3; c++)
    meshes.push_back(columnMesh(c, 300'000, 0xF2A0200u + c));

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto source = std::make_unique<StaticSceneNode>();
    auto* sceneNode = source.get();
    const std::span<const ossia::scene_node_ptr> all{meshes};
    source->state = stateWith(all.first(1), 1);
    const int raster = sceneChain(p, std::move(source), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    r.frames.push_back(look(p, sink, raster, kSize / 2));
    sceneNode->state = stateWith(all, 2);
    p.render(3);
    r.frames.push_back(look(p, sink, raster, kSize / 2));
  });
  require(r);
  REQUIRE(r.frames.size() == 2);
  CHECK(r.frames[1].lit == "###.....");
  CHECK(r.frames[1].buffer == r.frames[0].buffer);
  CHECK(r.frames[1].capacity == kFirstCapacity);
}

TEST_CASE(
    "GpuResourceRegistry: an index stream the device cannot make larger refuses "
    "the mesh and keeps the others",
    "[gfx][l3][registry][index-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Room for 12 582 912 indices, where doubling would ask for 16 777 216.
  constexpr const char* kLimit = "SCORE_GFX_MAX_STORAGE_BUFFER_SIZE";
  qputenv(kLimit, QByteArray::number(48 * 1024 * 1024));
  struct Restore
  {
    ~Restore() { qunsetenv(kLimit); }
  } restore;

  bool ran = false, smallHeld = false, tooLargeRefused = false, clamped = false;
  bool vertexRoomBack = false, bufferKept = false, offsetsKept = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::string probed;
    if(!probe_api(api, probed))
      return;
    auto st = score::gfx::createRenderState(api, QSize{32, 32}, nullptr);
    if(!st)
      return;
    if(st->rhi)
    {
      Reg reg;
      if(auto* batch = st->rhi->nextResourceUpdateBatch())
      {
        reg.init(*st->rhi, *batch);
        const auto* first = reg.acquireMeshSlab(1, 4, 7'000'000, 1);
        const uint32_t offset
            = first ? reg.meshSlabOffsetBytes(*first, Stream::Indices) : 1u;
        // Fits in what is left up to the limit, less than a doubling.
        smallHeld = reg.acquireMeshSlab(2, 4, 3'000'000, 1) != nullptr;
        clamped = reg.meshStreamCapacityBytes(Stream::Indices) == 48u * 1024u * 1024u;
        const auto* buffer = reg.meshStreamBuffer(Stream::Indices);
        const uint32_t room = reg.meshStreamFreeBytes(Stream::Positions);
        tooLargeRefused = reg.acquireMeshSlab(3, 4, 4'000'000, 1) == nullptr;
        vertexRoomBack = reg.meshStreamFreeBytes(Stream::Positions) == room;
        bufferKept = reg.meshStreamBuffer(Stream::Indices) == buffer;
        const auto* again = reg.acquireMeshSlab(1, 4, 7'000'000, 1);
        offsetsKept = again && !again->freshly_allocated
                      && reg.meshSlabOffsetBytes(*again, Stream::Indices) == offset;
        ran = true;
        batch->release();
      }
      // With the replaced buffer still waiting for its copy.
      reg.destroyOwned();
    }
    st->destroy();
  });
  if(!ran)
    SKIP("backend unavailable");
  CHECK(smallHeld);
  CHECK(clamped);
  CHECK(tooLargeRefused);
  CHECK(vertexRoomBack);
  CHECK(bufferKept);
  CHECK(offsetsKept);
}

TEST_CASE(
    "GpuResourceRegistry: a failed allocation does not end the growth of the index "
    "stream",
    "[gfx][l3][registry][index-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  constexpr const char* kMost = "SCORE_GFX_MESH_ARENA_MAX_BYTES";
  constexpr int kMegabyte = 1024 * 1024;
  struct Restore
  {
    ~Restore() { qunsetenv(kMost); }
  } restore;

  bool ran = false, lessTaken = false, refused = false, smallerHeld = false;
  bool notRetriedAtOnce = false, retriedLater = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::string probed;
    if(!probe_api(api, probed))
      return;
    auto st = score::gfx::createRenderState(api, QSize{32, 32}, nullptr);
    if(!st)
      return;
    if(st->rhi)
    {
      Reg reg;
      if(auto* batch = st->rhi->nextResourceUpdateBatch())
      {
        reg.init(*st->rhi, *batch);
        // Of the 8 388 608 indices there are, doubled: 64 MB.
        qputenv(kMost, QByteArray::number(56 * kMegabyte));
        reg.acquireMeshSlab(1, 4, 7'000'000, 1);
        lessTaken = reg.acquireMeshSlab(2, 4, 3'000'000, 1) != nullptr
                    && reg.meshStreamCapacityBytes(Stream::Indices) == 48 * kMegabyte;
        refused = reg.acquireMeshSlab(3, 4, 4'000'000, 1) == nullptr;
        smallerHeld = reg.acquireMeshSlab(4, 4, 1'500'000, 1) != nullptr;

        // Memory is back.
        qputenv(kMost, QByteArray::number(256 * kMegabyte));
        notRetriedAtOnce = reg.acquireMeshSlab(3, 4, 4'000'000, 2) == nullptr;
        retriedLater = reg.acquireMeshSlab(3, 4, 4'000'000, 1000) != nullptr;
        ran = true;
        batch->release();
      }
      reg.destroyOwned();
    }
    st->destroy();
  });
  if(!ran)
    SKIP("backend unavailable");
  CHECK(lessTaken);
  CHECK(refused);
  CHECK(smallerHeld);
  CHECK(notRetriedAtOnce);
  CHECK(retriedLater);
}
