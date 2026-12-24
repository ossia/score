// =============================================================================
// The streams of the mesh arena are replaced by larger ones when the meshes of a
// scene need more than its 8 388 608 indices (Intel's Sponza has 11 million) or
// 8 388 608 vertices (San Miguel has 10 million), instead of leaving out those
// that do not fit, and by smaller ones once much less is in use. The arenas of
// this file start with 8192 of each.
//
// What can go wrong is silent, so it is looked at in the picture: the frame is
// cut in columns, one mesh each. The vertices or indices of a mesh are zeros,
// which draw nothing, but for the last ones: a column is lit only if the content
// of the slab followed the buffers, all of them, and only from the right offset.
//
//  * the meshes uploaded in the update that replaced the buffers, before and
//    after it did, and those of earlier frames, are all drawn;
//  * another Scene Preprocessor of the output, whose own scene does not change,
//    publishes the new buffers, and so when the meshes move to smaller ones;
//  * a scene that fits keeps the buffers it had;
//  * a mesh for which there can be no larger ones is refused, and they stay;
//  * what cannot be allocated for a whole scene is for a part of it, and is tried
//    again for the next one.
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

#include <algorithm>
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
constexpr uint32_t kBigIndices = 3000;
constexpr uint32_t kBigVertices = 1500;
constexpr uint32_t kFirstCapacity = 8192;
// What the registry waits for before it gives memory back.
constexpr int kIdleFrames = 300;

struct Env
{
  Env(const char* name, qint64 value)
      : name{name}
  {
    qputenv(name, QByteArray::number(value));
  }
  ~Env() { qunsetenv(name); }
  const char* name;
};
struct SmallArena
{
  Env vertices{"SCORE_GFX_MESH_ARENA_VERTICES", kFirstCapacity};
  Env indices{"SCORE_GFX_MESH_ARENA_INDICES", kFirstCapacity};
};

enum class Growing
{
  Indices,
  Vertices
};

constexpr Stream kVertexStreams[]{Stream::Positions, Stream::Normals, Stream::Texcoords,
                                  Stream::Tangents,  Stream::Colors,  Stream::Texcoords1};

constexpr const char* kVert = R"(void main()
{
  isf_vertShaderInit();
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy, 0.5, 1.0);
  bool ok = normal == vec3(0.0, 0.0, 1.0) && uv0 == vec2(0.25, 0.5)
            && tangent == vec4(0.0, 1.0, 0.0, -1.0)
            && color == vec4(0.5, 0.25, 0.75, 1.0) && uv1 == vec2(0.75, 0.125);
  followed = ok ? 1.0 : 0.0;
  isf_vertShaderFinish();
}
)";

constexpr const char* kFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "normal" },
    { "TYPE": "vec2", "NAME": "uv0", "SEMANTIC": "texcoord0" },
    { "TYPE": "vec4", "NAME": "tangent" },
    { "TYPE": "vec4", "NAME": "color", "SEMANTIC": "color0" },
    { "TYPE": "vec2", "NAME": "uv1", "SEMANTIC": "texcoord1" }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "float", "NAME": "followed" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "float", "NAME": "followed" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": []
}*/
void main()
{
  isf_FragColor = vec4(vec3(followed), 1.0);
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

// `count` vertices of which the last four have `value`.
ossia::buffer_resource_ptr vertexBuffer(uint32_t count, std::vector<float> value)
{
  std::vector<float> data(std::size_t(count - 4) * value.size());
  for(int v = 0; v < 4; v++)
    data.insert(data.end(), value.begin(), value.end());
  return scene::cpu_buffer(std::move(data), ossia::buffer_data::usage::vertex_buffer);
}

// The column `column` of the frame, over its full height. Its size is `size`
// indices or vertices.
ossia::scene_node_ptr
columnMesh(Growing growing, int column, uint32_t size, uint64_t id)
{
  const float x0 = -1.f + 2.f * float(column) / kColumns;
  const float x1 = x0 + 2.f / kColumns;
  const uint32_t vertices = growing == Growing::Vertices ? size : 4u;
  const uint32_t indices = growing == Growing::Indices ? size : 6u;

  ossia::mesh_primitive prim;
  const auto add = [&](ossia::attribute_semantic semantic, ossia::vertex_format format,
                       int floats, ossia::buffer_resource_ptr buffer) {
    ossia::vertex_attribute a;
    a.semantic = semantic;
    a.format = format;
    a.buffer_index = uint32_t(prim.vertex_buffers.size());
    a.byte_stride = uint32_t(floats) * 4u;
    prim.attributes.push_back(a);
    prim.vertex_buffers.push_back(std::move(buffer));
  };
  using sem = ossia::attribute_semantic;
  using fmt = ossia::vertex_format;
  std::vector<float> positions(std::size_t(vertices - 4) * 3);
  positions.insert(positions.end(), {x0, -1, 0, x1, -1, 0, x1, 1, 0, x0, 1, 0});
  add(sem::position, fmt::float3, 3,
      scene::cpu_buffer(std::move(positions), ossia::buffer_data::usage::vertex_buffer));
  add(sem::normal, fmt::float3, 3, vertexBuffer(vertices, {0, 0, 1}));
  add(sem::texcoord0, fmt::float2, 2, vertexBuffer(vertices, {0.25f, 0.5f}));
  add(sem::tangent, fmt::float4, 4, vertexBuffer(vertices, {0, 1, 0, -1}));
  add(sem::color0, fmt::float4, 4, vertexBuffer(vertices, {0.5f, 0.25f, 0.75f, 1}));
  add(sem::texcoord1, fmt::float2, 2, vertexBuffer(vertices, {0.75f, 0.125f}));
  prim.vertex_count = vertices;

  auto data = std::make_shared<std::vector<uint32_t>>(indices);
  const uint32_t first = vertices - 4;
  const uint32_t quad[6]{first, first + 1, first + 2, first, first + 2, first + 3};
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
  // Of the indices, and of each vertex stream
  std::vector<quint64> indexBuffer, vertexBuffers;
  uint32_t indices{}, vertices{};

  const std::vector<quint64>& buffers(Growing g) const
  {
    return g == Growing::Indices ? indexBuffer : vertexBuffers;
  }
  uint32_t capacity(Growing g) const
  {
    return g == Growing::Indices ? indices : vertices;
  }
};

bool noneIn(const std::vector<quint64>& a, const std::vector<quint64>& b)
{
  return std::none_of(a.begin(), a.end(), [&](quint64 id) {
    return std::find(b.begin(), b.end(), id) != b.end();
  });
}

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
    f.indexBuffer = {reg.meshStreamBuffer(Stream::Indices)->globalResourceId()};
    f.indices = reg.meshStreamCapacityBytes(Stream::Indices) / 4u;
    f.vertexBuffers.clear();
    for(const Stream s : kVertexStreams)
    {
      f.vertexBuffers.push_back(reg.meshStreamBuffer(s)->globalResourceId());
      f.vertices = reg.meshStreamCapacityBytes(s) / Reg::kMeshStride[(int)s];
      CHECK(reg.meshStreamBuffer(s)->size() == reg.meshStreamCapacityBytes(s));
    }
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
    "a scene with more vertices or indices than the arena starts with draws every mesh",
    "[gfx][scene][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto growing = GENERATE(Growing::Indices, Growing::Vertices);
  CAPTURE(int(growing));
  // Whether the first meshes were there in earlier frames, or everything comes
  // in one update.
  const bool atOnce = GENERATE(false, true);
  CAPTURE(atOnce);
  const SmallArena arena;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);

  // 18 000 indices, or 9000 vertices. A small mesh between the large
  // ones goes in the room left in the first buffer after it was replaced.
  const uint32_t big = growing == Growing::Indices ? kBigIndices : kBigVertices;
  std::vector<ossia::scene_node_ptr> meshes;
  for(int c = 0; c < kColumns; c++)
    meshes.push_back(
        columnMesh(growing, c, c == 0 || c == 5 ? 60u : big, 0xF2A0010u + c));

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
    CHECK(r.frames[0].capacity(growing) == kFirstCapacity);
    CHECK(noneIn(r.frames[1].buffers(growing), r.frames[0].buffers(growing)));
  }
  CHECK(r.frames[1].lit == "########");
  CHECK(r.frames[2].lit == "########");
  CHECK(r.frames[2].capacity(growing) >= 6 * big + 120);
  // The other one had enough.
  const auto still = growing == Growing::Indices ? Growing::Vertices : Growing::Indices;
  CHECK(r.frames[2].capacity(still) == kFirstCapacity);
  CHECK(r.frames[2].buffers(still) == r.frames[0].buffers(still));
  // Replaced when it has to be, not at each rebuild.
  CHECK(r.frames[2].buffers(growing) == r.frames[1].buffers(growing));
  CHECK(r.staleBindings == 0);
}

TEST_CASE(
    "a preprocessor follows the mesh buffers another one of the output replaced",
    "[gfx][scene][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto kind = GENERATE(Growing::Indices, Growing::Vertices);
  CAPTURE(int(kind));
  // Which of the two is updated first in a frame.
  const bool firstGrows = GENERATE(false, true);
  CAPTURE(firstGrows);
  const SmallArena arena;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);
  const QString combine = writeText(dir, "growth_combine.fs", kTopBottom);

  const std::vector<ossia::scene_node_ptr> still{
      columnMesh(kind, 1, 90, 0xF2A0101u), columnMesh(kind, 6, 120, 0xF2A0102u)};
  // Four are more than the arena starts with, of either.
  constexpr uint32_t big = 3000;
  std::vector<ossia::scene_node_ptr> growing;
  for(int c = 0; c < 4; c++)
    growing.push_back(columnMesh(kind, c, big, 0xF2A0110u + c));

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
    // Only the last mesh, which is not where the first buffers were: it moves.
    grower->state = stateWith(all.last(1), 3);
    for(int i = 0; i < kIdleFrames + 10; i++)
    {
      p.render(1);
      lookBoth();
    }
    top.staleBindings = score::gfx::RenderList::staleBindingCount() - stale;
  });
  require(top);
  REQUIRE(top.frames.size() == kIdleFrames + 14);
  REQUIRE(bottom.frames.size() == kIdleFrames + 14);

  // imgA is the upper half in the picture's own orientation: told by content.
  const bool topIsStill = top.frames[0].lit == ".#....#.";
  const auto& stillFrames = topIsStill ? top.frames : bottom.frames;
  const auto& growingFrames = topIsStill ? bottom.frames : top.frames;
  CHECK(growingFrames[0].lit == "#.......");
  for(const auto& f : stillFrames)
    CHECK(f.lit == ".#....#.");
  for(std::size_t k = 1; k < 4; k++)
    CHECK(growingFrames[k].lit == "####....");
  // Never missing, in any frame.
  for(std::size_t k = 4; k < growingFrames.size(); k++)
  {
    CAPTURE(k);
    CHECK(growingFrames[k].lit == "...#....");
  }
  CHECK(growingFrames[3].capacity(kind) > kFirstCapacity);
  CHECK(growingFrames.back().capacity(kind) == kFirstCapacity);
  CHECK(noneIn(growingFrames[1].buffers(kind), growingFrames[0].buffers(kind)));
  CHECK(top.staleBindings == 0);
}

TEST_CASE(
    "a scene that fits in the mesh arena keeps its buffers",
    "[gfx][scene][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const SmallArena arena;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "growth.vert", kVert);
  const QString fs = writeText(dir, "growth.frag", kFrag);

  std::vector<ossia::scene_node_ptr> meshes;
  for(int c = 0; c < 3; c++)
    meshes.push_back(columnMesh(
        c == 1 ? Growing::Indices : Growing::Vertices, c, 300, 0xF2A0200u + c));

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
  for(const auto g : {Growing::Indices, Growing::Vertices})
  {
    CHECK(r.frames[1].buffers(g) == r.frames[0].buffers(g));
    CHECK(r.frames[1].capacity(g) == kFirstCapacity);
  }
}

namespace
{
int refusals = 0, shaderWarnings = 0;
void countWarnings(QtMsgType, const QMessageLogContext&, const QString& text)
{
  refusals += text.contains("no room for the");
  shaderWarnings += text.contains("read the meshes from a storage");
}
}

TEST_CASE(
    "GpuResourceRegistry: the streams grow once for the meshes to come, and refuse "
    "what no copy can count",
    "[gfx][l3][registry][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto growing = GENERATE(Growing::Indices, Growing::Vertices);
  CAPTURE(int(growing));
  const bool indices = growing == Growing::Indices;
  const Stream stream = indices ? Stream::Indices : Stream::Positions;
  const uint32_t stride = Reg::kMeshStride[(int)stream];
  // As on a device whose shaders read little of a buffer: the streams start with
  // more for the vertices, which stay whole.
  const SmallArena arena;
  const Env limit{"SCORE_GFX_MAX_STORAGE_BUFFER_SIZE", 48 * 1024};

  constexpr uint32_t each = 2000;
  const auto acquire = [&](Reg& reg, uint64_t id, uint32_t size,
                           const Reg::MeshDemand& demand = {}) {
    return reg.acquireMeshSlab(id, indices ? 4 : size, indices ? size : 6, 1, demand);
  };
  const auto offset = [&](const Reg::MeshSlab* slab) {
    return !slab ? 0u : indices ? slab->index_slot.offset : slab->vertex_slot.offset;
  };
  refusals = shaderWarnings = 0;
  bool ran = false, held = true, offsetsKept = true, tooLargeRefused = true;
  bool otherRoomBack = true;
  int asked = 0;
  uint64_t start = 0, once = 0, end = 0;
  uint32_t capacity = 0, demanded = 0, storage = 0;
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
        const auto previous = qInstallMessageHandler(countWarnings);
        reg.init(*st->rhi, *batch);
        start = reg.meshStreamGeneration();
        std::vector<uint32_t> offsets;
        for(uint64_t id = 1; id <= 6; id++)
        {
          const Reg::MeshDemand demand = [&] {
            asked++;
            Reg::MeshRoom room;
            for(uint64_t k = id; k <= 6; k++)
              room.add(indices ? 4 : each, indices ? each : 6);
            return room;
          };
          const auto* slab = acquire(reg, id, each, demand);
          held &= slab != nullptr;
          offsets.push_back(offset(slab));
        }
        once = reg.meshStreamGeneration();
        demanded = reg.meshStreamCapacityBytes(stream) / stride;
        // Without knowing what comes: a quarter more.
        for(uint64_t id = 7; reg.meshStreamGeneration() == once && id < 100; id++)
          held &= acquire(reg, id, each) != nullptr;
        capacity = reg.meshStreamCapacityBytes(stream) / stride;
        end = reg.meshStreamGeneration();
        storage = reg.meshStreamStorageBytes(stream);

        // More than 2 GB of positions or indices.
        const Stream other = indices ? Stream::Positions : Stream::Indices;
        const uint32_t room = reg.meshStreamFreeBytes(other);
        for(uint64_t id = 200; id < 203; id++)
          tooLargeRefused
              &= acquire(reg, id, indices ? 540'000'000 : 140'000'000) == nullptr;
        // Said once, with the claims of the rebuild.
        reg.claimMeshSlabs(&reg, {});
        tooLargeRefused &= reg.meshStreamGeneration() == end;
        otherRoomBack = reg.meshStreamFreeBytes(other) == room;
        for(uint64_t id = 1; id <= 6; id++)
        {
          const auto* slab = acquire(reg, id, each);
          offsetsKept &= slab && !slab->freshly_allocated
                         && offset(slab) == offsets[id - 1]
                         && reg.meshSlabOffsetBytes(*slab, stream)
                                == offsets[id - 1] * stride;
        }
        qInstallMessageHandler(previous);
        ran = true;
        batch->release();
      }
      reg.destroyOwned();
    }
    st->destroy();
  });
  if(!ran)
    SKIP("backend unavailable");
  CHECK(held);
  CHECK(asked == 1);
  CHECK(once == start + 1);
  CHECK(demanded >= 6 * each);
  CHECK(end == once + 1);
  CHECK(demanded < kFirstCapacity + 6 * each);
  CHECK(capacity >= demanded + demanded / 4);
  CHECK(capacity < demanded + demanded / 2);
  CHECK(storage == (indices ? 48u : 128u) * 1024u);
  CHECK(offsetsKept);
  CHECK(tooLargeRefused);
  CHECK(otherRoomBack);
  CHECK(refusals == 1);
  CHECK(shaderWarnings == 1);
}

namespace
{
constexpr Stream kAllStreams[]{Stream::Positions, Stream::Normals, Stream::Texcoords,
                               Stream::Tangents,  Stream::Colors,  Stream::Texcoords1,
                               Stream::Indices};

uint64_t arenaBytes(const Reg& reg)
{
  uint64_t bytes = 0;
  for(const Stream s : kAllStreams)
    bytes += reg.meshStreamCapacityBytes(s);
  return bytes;
}

// `f` with a registry inside a frame, one per call of `next`. False without the
// backend.
template <typename F>
bool withRegistry(score::gfx::GraphicsApi api, F f)
{
  bool ran = false;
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
        f(reg);
        ran = true;
        batch->release();
      }
      reg.destroyOwned();
    }
    st->destroy();
  });
  return ran;
}

// What a rebuild of a Scene Preprocessor does. Returns how many meshes have room.
int rebuild(Reg& reg, uint32_t frame, uint64_t firstId, int count, uint32_t vertices)
{
  static const int claimant = 0;
  Reg::MeshSlabClaims claims;
  const Reg::MeshDemand demand = [&] {
    Reg::MeshRoom room;
    for(int i = 0; i < count; i++)
      if(!reg.hasMeshSlab(firstId + i))
        room.add(vertices, 6);
    return room;
  };
  for(int i = 0; i < count; i++)
    if(const auto* slab = reg.acquireMeshSlab(firstId + i, vertices, 6, frame, demand))
    {
      reg.markMeshSlabSeen(firstId + i, frame);
      claims.emplace_back(firstId + i, slab->serial);
    }
  const int held = int(claims.size());
  reg.claimMeshSlabs(&claimant, std::move(claims));
  reg.sweepMeshSlabs(frame);
  return held;
}
}

TEST_CASE(
    "GpuResourceRegistry: a scene too large for the memory has what fits of it, and "
    "the next one is tried",
    "[gfx][l3][registry][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const SmallArena arena;
  // Beside the first buffers, new ones of 20 000 vertices.
  const Env memory{
      "SCORE_GFX_MESH_ARENA_MAX_BYTES", kFirstCapacity * 84 + 20'000 * 80};

  int part = 0, again = 0, small = 0, large = 0;
  int refusedOnce = 0, refusedAgain = 0, refusedSmall = 0, refusedLarge = 0;
  const bool ran = withRegistry(api, [&](Reg& reg) {
    refusals = 0;
    const auto previous = qInstallMessageHandler(countWarnings);
    part = rebuild(reg, 10, 100, 30, 2000);
    refusedOnce = refusals;
    again = rebuild(reg, 12, 100, 30, 2000);
    // Meshes that are others in each rebuild.
    rebuild(reg, 13, 400, 30, 2000);
    rebuild(reg, 14, 500, 30, 2000);
    refusedAgain = refusals;
    // The one before is still there in the first frame.
    rebuild(reg, 20, 200, 4, 2000);
    small = rebuild(reg, 23, 200, 4, 2000);
    refusedSmall = refusals;
    large = rebuild(reg, 40, 300, 30, 2000);
    refusedLarge = refusals;
    qInstallMessageHandler(previous);
  });
  if(!ran)
    SKIP("backend unavailable");
  // 4 are in the first buffers.
  CHECK(part >= 7);
  CHECK(part < 30);
  CHECK(again >= part);
  CHECK(small == 4);
  CHECK(large > 0);
  CHECK(refusedOnce == 1);
  CHECK(refusedAgain == 1);
  CHECK(refusedLarge > refusedSmall);
}

TEST_CASE(
    "GpuResourceRegistry: the memory of the meshes that went comes back",
    "[gfx][l3][registry][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const SmallArena arena;

  bool held = true;
  uint64_t start = 0;
  SECTION("a scene that takes the place of another")
  {
    uint64_t most = 0;
    std::vector<uint64_t> after;
    bool kept = true, apart = true;
    const bool ran = withRegistry(api, [&](Reg& reg) {
      start = arenaBytes(reg);
      uint32_t frame = 10;
      for(uint64_t scene = 1; scene <= 6; scene++)
      {
        held &= rebuild(reg, frame, scene * 100, 35, 200) == 35;
        most = std::max(most, arenaBytes(reg));
        for(int i = 0; i < kIdleFrames + 10; i++)
          reg.reclaimMeshMemory(++frame);
        after.push_back(arenaBytes(reg));
        std::vector<uint32_t> offsets;
        for(int i = 0; i < 35; i++)
        {
          const auto* slab = reg.acquireMeshSlab(scene * 100 + i, 200, 6, frame);
          kept &= slab && !slab->freshly_allocated;
          offsets.push_back(slab ? slab->vertex_slot.offset : 0u);
        }
        std::sort(offsets.begin(), offsets.end());
        for(int i = 1; i < 35; i++)
          apart &= offsets[i] - offsets[i - 1] >= 200;
        apart &= offsets.back() + 200
                 <= reg.meshStreamCapacityBytes(Stream::Positions) / 16;
      }
    });
    if(!ran)
      SKIP("backend unavailable");
    CHECK(held);
    CHECK(kept);
    CHECK(apart);
    CHECK(most > start);
    CHECK(most < 3 * start);
    CHECK(after == std::vector<uint64_t>(6, start));
  }

  SECTION("not while a scene is switched on and off")
  {
    uint64_t first = 0, last = 0;
    const bool ran = withRegistry(api, [&](Reg& reg) {
      uint32_t frame = 10;
      for(int i = 0; i < 20; i++)
      {
        held &= rebuild(reg, frame, 100, i % 2 ? 5 : 60, 200) == (i % 2 ? 5 : 60);
        if(i == 0)
          first = reg.meshStreamGeneration();
        for(int k = 0; k < 60; k++)
          reg.reclaimMeshMemory(++frame);
      }
      last = reg.meshStreamGeneration();
    });
    if(!ran)
      SKIP("backend unavailable");
    CHECK(held);
    CHECK(last == first);
  }

  SECTION("a mesh that changes size in every frame")
  {
    uint64_t most = 0, end = 0, data = 0;
    const bool ran = withRegistry(api, [&](Reg& reg) {
      start = arenaBytes(reg);
      uint32_t frame = 10;
      for(double vertices = 200; vertices < 24'000; vertices *= 1.02)
      {
        reg.reclaimMeshMemory(++frame);
        held &= rebuild(reg, frame, 7, 1, uint32_t(vertices)) == 1;
        most = std::max(most, arenaBytes(reg));
        data = uint64_t(vertices) * 80;
      }
      for(int i = 0; i < kIdleFrames + 10; i++)
        reg.reclaimMeshMemory(++frame);
      end = arenaBytes(reg);
    });
    if(!ran)
      SKIP("backend unavailable");
    CHECK(held);
    // Less than five seconds: all the room there was is still kept.
    CHECK(most < 10 * data);
    CHECK(end < 3 * data / 2);
  }
}
