// A material that is given other values while the graph runs changes the
// picture, although it stays the same material: the same object, or another one
// with the same stable_id.
//
// The probe draws a mesh over the whole frame, in four vertical strips that
// show what a shader reads for the material of the draw:
//   0: base colour                        (scene_materials)
//   1: metallic, roughness, how the base colour texture is referenced:
//      0 no texture, 0.5 a layer of the pool, 1 a live texture
//   2: green and blue of the emissive colour, a tenth of its strength
//   3: clear coat (scene_materials_ext), x offset of the base colour texture
//      (scene_material_uv_xforms), its wrap mode in s (scene_material_wrap)
//
// - Material Override behind a PBR Mesh and behind a glTF file: every factor is
//   edited at its inlet between two frames. A scene at rest writes no material,
//   and an edit writes the materials it changes and no texture.
// - Material Override gives a glTF material its own texture back when the live
//   texture that replaced it is disconnected.
// - A producer that writes other values into the material it published, or
//   publishes a new material under the same stable_id, for a mesh and for the
//   prototype of an instance group.
// - A RUN_ONCE raster shader that reads the materials draws again when one was
//   given other values, and not when it was published again as it was.

#include <score_test/Gfx.hpp>
#include <score_test/Document.hpp>

#include "GfxSceneSource.hpp"

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Gfx/Graph/BufferWriteSerial.hpp>
#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <Threedim/GltfParser.hpp>
#include <Threedim/MaterialOverride.hpp>
#include <Threedim/PBRMesh.hpp>

#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64;

constexpr const char* kVert = R"__(void main()
{
  isf_vertShaderInit();
  v_draw = draw_id;
  v_x = position.x * 4.0;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy * 4.0, 0.5, 1.0);
  isf_vertShaderFinish();
}
)__";

// EXT_ROWS: the vec4 of a scene_materials_ext entry, filled in by probe().
constexpr const char* kFrag = R"__(/*{
  "ISFVSN": "2",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id" }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_draw" }, { "TYPE": "float", "NAME": "v_x" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_draw" }, { "TYPE": "float", "NAME": "v_x" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none", "DEPTH_TEST": false, "BLEND": false },
  "TYPES": [
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor", "TYPE": "vec4" },
        { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength", "TYPE": "vec4" },
        { "NAME": "textureRefs", "TYPE": "uvec4" },
        { "NAME": "meta", "TYPE": "uvec4" } ] },
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "normal", "TYPE": "mat4" },
        { "NAME": "material_index", "TYPE": "uint" }, { "NAME": "tag_hash", "TYPE": "uint" },
        { "NAME": "transform_slot", "TYPE": "uint" }, { "NAME": "skeleton_offset", "TYPE": "uint" } ] },
    { "NAME": "DrawIndexedCmd", "LAYOUT": [
        { "NAME": "indexCount", "TYPE": "uint" }, { "NAME": "instanceCount", "TYPE": "uint" },
        { "NAME": "firstIndex", "TYPE": "uint" }, { "NAME": "baseVertex", "TYPE": "int" },
        { "NAME": "baseInstance", "TYPE": "uint" } ] }
  ],
  "INPUTS": [
    { "NAME": "scene_materials", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] },
    { "NAME": "scene_materials_ext", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "rows", "TYPE": "vec4[]" } ] },
    { "NAME": "scene_material_uv_xforms", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "rows", "TYPE": "vec4[]" } ] },
    { "NAME": "scene_material_wrap", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "rows", "TYPE": "uvec4[]" } ] },
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "indirect_draw_cmds", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "none",
      "BUFFER_USAGE": "indirect_draw_indexed",
      "LAYOUT": [ { "NAME": "cmds", "TYPE": "DrawIndexedCmd[]" } ] }
  ]
}*/
void main()
{
  uint m = per_draws.data[v_draw].material_index;
  if(v_x < -0.5)
    isf_FragColor = vec4(scene_materials.entries[m].baseColor.rgb, 1.0);
  else if(v_x < 0.0)
  {
    uint ref = scene_materials.entries[m].textureRefs.x;
    float kind = ref == 0xFFFFFFFFu ? 0.0 : ((ref >> 30) == 2u ? 1.0 : 0.5);
    isf_FragColor = vec4(
        scene_materials.entries[m].metallicRoughnessOcclusionUnlit.xy, kind, 1.0);
  }
  else if(v_x < 0.5)
  {
    vec4 e = scene_materials.entries[m].emissive_strength;
    isf_FragColor = vec4(e.yz, e.w / 10.0, 1.0);
  }
  else
    isf_FragColor = vec4(
        scene_materials_ext.rows[m * EXT_ROWSu].x,
        scene_material_uv_xforms.rows[m * 7u].x,
        float(scene_material_wrap.rows[m].x & 3u) / 2.0, 1.0);
}
)__";

// The geometry wired into PBR Mesh: a quad, as six vertices.
constexpr const char* kQuadProducer = R"__(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geoOut", "TYPE": "geometry", "VERTEX_COUNT": "6",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" } ] }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [6, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } }
  ]
}*/
void main()
{
  uint i = gl_LocalInvocationID.x;
  uint c = i < 3u ? i : (i == 3u ? 0u : i - 2u);
  geoOut_position_out[i]
      = vec4((c == 1u || c == 2u) ? 1.0 : -1.0, c >= 2u ? 1.0 : -1.0, 0.0, 1.0);
}
)__";

struct Probe
{
  QTemporaryDir dir;
  QString vs, fs;

  QString write(const char* name, const QByteArray& text)
  {
    const QString path = dir.filePath(QString::fromUtf8(name));
    QFile f(path);
    if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(text) != text.size())
      return {};
    return path;
  }

  bool make(bool runOnce = false)
  {
    static_assert(sizeof(score::gfx::MaterialGPU) == 80);
    static_assert(sizeof(score::gfx::MaterialExtensionsGPU) % 16 == 0);
    QByteArray frag{kFrag};
    frag.replace(
        "EXT_ROWS", QByteArray::number(int(sizeof(score::gfx::MaterialExtensionsGPU) / 16)));
    if(runOnce)
      frag.replace(
          "\"PIPELINE_STATE\"", R"("RUN_ONCE": true,
  "OUTPUTS": [ { "NAME": "color", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 64, "HEIGHT": 64 } ],
  "PIPELINE_STATE")");
    vs = write("probe.vert", kVert);
    fs = write("probe.frag", frag);
    return !vs.isEmpty() && !fs.isEmpty();
  }
};

using Pixel = std::array<uint8_t, 4>;

//! What the four strips show.
struct Seen
{
  Pixel color{}, factors{}, emissive{}, tables{};
};

Seen seen(const ReadbackImage& img)
{
  if(!img.valid())
    return {};
  const auto strip = [&](int i) { return img.at(kSize / 8 + i * kSize / 4, kSize / 2); };
  return {strip(0), strip(1), strip(2), strip(3)};
}

bool is(const Pixel& p, float r, float g, float b)
{
  const float want[3]{r, g, b};
  for(int i = 0; i < 3; i++)
    if(std::abs(float(p[i]) - 255.f * want[i]) > 2.f)
      return false;
  return true;
}

std::string text(const Seen& s)
{
  using scene::rgba_string;
  return "colour " + rgba_string(s.color) + " factors " + rgba_string(s.factors)
         + " emissive " + rgba_string(s.emissive) + " tables " + rgba_string(s.tables);
}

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

//! Sets the input at `index` (the field order of the node's ins struct).
void setInput(score::gfx::Node& n, int index, ossia::value v)
{
  score::gfx::Message m;
  m.node_id = n.nodeId;
  m.input.resize(index + 1);
  m.input[index] = std::move(v);
  n.process(std::move(m));
}

// Material Override's ins.
enum OverrideInlet
{
  Mode = 1,
  Index = 2,
  UseColor = 7,
  Color = 8,
  UseMetallic = 9,
  Metallic = 10,
  UseRoughness = 11,
  Roughness = 12,
  UseEmissive = 13,
  Emissive = 14,
  EmissiveStrength = 15
};

QImage solid(QColor c)
{
  QImage img(4, 4, QImage::Format_RGBA8888);
  img.fill(c);
  return img;
}

QByteArray dataUri(const char* mime, const QByteArray& bytes)
{
  return QByteArray{"data:"} + mime + ";base64," + bytes.toBase64();
}

//! A quad with a textured material, the second one of the file.
QByteArray gltfFile()
{
  const float quad[12]{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
  const uint16_t idx[6]{0, 1, 2, 0, 2, 3};
  QByteArray bin{reinterpret_cast<const char*>(quad), sizeof(quad)};
  bin.append(reinterpret_cast<const char*>(idx), sizeof(idx));
  QByteArray png;
  {
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    solid(QColor(255, 255, 255)).save(&buf, "PNG");
  }
  QByteArray gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [ { "byteLength": 60, "uri": "BIN" } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 48, "byteLength": 12 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3",
      "min": [-1, -1, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5123, "count": 6, "type": "SCALAR" }
  ],
  "images": [ { "uri": "PNG" } ],
  "textures": [ { "source": 0 } ],
  "materials": [
    { "name": "unused", "pbrMetallicRoughness": { "baseColorFactor": [0, 0, 0, 1] } },
    { "name": "paint", "pbrMetallicRoughness": {
        "baseColorFactor": [0.4, 0.4, 0.4, 1], "metallicFactor": 0.4, "roughnessFactor": 0.4,
        "baseColorTexture": { "index": 0 } } }
  ],
  "meshes": [
    { "primitives": [ { "attributes": { "POSITION": 0 }, "indices": 1, "material": 1 } ] }
  ],
  "nodes": [ { "mesh": 0 } ],
  "scenes": [ { "nodes": [0] } ],
  "scene": 0
})";
  gltf.replace("BIN", dataUri("application/octet-stream", bin));
  gltf.replace("PNG", dataUri("image/png", png));
  return gltf;
}

std::shared_ptr<ossia::scene_state> loadGltf(const QString& path)
{
  using gltf_port = Threedim::GltfParser::ins::gltf_t;
  gltf_port::file_type file{};
  const std::string p = path.toStdString();
  file.filename = p;
  auto apply = gltf_port::process(file);
  if(!apply)
    return {};
  Threedim::GltfParser parser;
  apply(parser);
  if(!parser.m_raw_state)
    return {};
  return std::make_shared<ossia::scene_state>(*parser.m_raw_state);
}

score::gfx::GpuResourceRegistry* registryOf(GfxPipeline& p, int raster)
{
  for(auto& [rl, r] : p.isf(raster)->renderedNodes)
    return &rl->registry();
  return nullptr;
}

//! The arrays of the texture pool: another one when textures were laid out again.
std::vector<const void*> poolArrays(score::gfx::GpuResourceRegistry& reg)
{
  std::vector<const void*> arrays;
  for(const auto& b : reg.texturePool().buckets)
    arrays.push_back(b.array);
  return arrays;
}

struct Step
{
  Seen shows;
  uint64_t slotUploads{};
  bool sameTextures{};
};

std::string text(const std::vector<Step>& steps)
{
  std::string s;
  for(std::size_t i = 0; i < steps.size(); i++)
    s += std::to_string(i) + ": " + text(steps[i].shows) + " uploads "
         + std::to_string(steps[i].slotUploads) + "\n";
  return s;
}

struct Outcome
{
  bool skipped{};
  std::string err;
  std::vector<Step> steps;

  //! False when the backend cannot run it.
  bool ran(std::size_t want) const
  {
    if(skipped)
      return false;
    INFO(err);
    REQUIRE(err.empty());
    REQUIRE(steps.size() == want);
    return true;
  }
};

//! Runs `edits` one after the other, a few frames each, and notes the picture,
//! the material uploads and whether the texture arrays stayed.
void record(
    GfxPipeline& p, int raster, int sink, Outcome& out,
    const std::vector<std::function<void()>>& edits)
{
  auto* reg = registryOf(p, raster);
  if(!reg)
  {
    out.err = "no registry";
    return;
  }
  for(const auto& edit : edits)
  {
    const auto before = reg->slotUploads();
    const auto arrays = poolArrays(*reg);
    edit();
    p.render(3);
    out.steps.push_back(
        {seen(p.readback(sink)), reg->slotUploads() - before, poolArrays(*reg) == arrays});
  }
}

enum class Source
{
  PBRMesh,
  Gltf
};
}

TEST_CASE(
    "Material Override's factors follow their inlets while the graph runs",
    "[gfx][scene][material][override]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto source = GENERATE(Source::PBRMesh, Source::Gltf);
  CAPTURE(source == Source::PBRMesh ? "PBR Mesh" : "glTF");
  Probe probe;
  REQUIRE(probe.make());

  std::shared_ptr<ossia::scene_state> gltf;
  if(source == Source::Gltf)
  {
    gltf = loadGltf(probe.write("quad.gltf", gltfFile()));
    REQUIRE(gltf);
    REQUIRE(gltf->materials);
    REQUIRE(gltf->materials->size() == 2);
  }

  Outcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    if(!doc)
    {
      out.err = "cannot create a document";
      return;
    }
    const auto& ctx = doc->context();
    HalpProcesses procs;
    GfxPipeline p;

    int src = -1;
    if(source == Source::Gltf)
    {
      src = p.addNode(std::make_unique<scene::StaticSceneNode>(gltf));
    }
    else
    {
      const int quad = p.addCsf(probe.write("quad.cs", kQuadProducer));
      src = p.addNode(procs.make<Threedim::PBRMesh>(ctx));
      if(quad < 0 || src < 0)
      {
        out.err = "chain build failed: " + p.error();
        return;
      }
      p.wire(p.geometryOut(quad, 0), p.nodeGeometryIn(src, 0));
      setInput(*p.node(src), 5, ossia::vec4f{0.4f, 0.4f, 0.4f, 1.f});
      setInput(*p.node(src), 6, 0.4f);
      setInput(*p.node(src), 7, 0.4f);
    }
    const int over = p.addNode(procs.make<Threedim::MaterialOverride>(ctx));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(probe.vs, probe.fs);
    if(src < 0 || over < 0 || prep < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(over, 0));
    p.wire(p.nodeSceneOut(over, 0), p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));

    auto& mo = *p.node(over);
    setInput(mo, Mode, int(Threedim::MaterialOverride::ByIndex));
    setInput(mo, Index, source == Source::Gltf ? 1 : 0);
    setInput(mo, UseColor, true);
    setInput(mo, Color, ossia::vec4f{0.f, 0.f, 1.f, 1.f});

    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    record(
        p, raster, sink, out,
        {[] {}, // 0: at rest
         [&] { setInput(mo, Color, ossia::vec4f{1.f, 0.2f, 0.f, 1.f}); },
         [&] {
           setInput(mo, UseMetallic, true);
           setInput(mo, Metallic, 0.8f);
         },
         [&] {
           setInput(mo, UseRoughness, true);
           setInput(mo, Roughness, 0.2f);
         },
         [&] {
           setInput(mo, UseEmissive, true);
           setInput(mo, Emissive, ossia::vec4f{0.f, 0.6f, 0.2f, 1.f});
         },
         [&] { setInput(mo, EmissiveStrength, 5.f); },
         [&] { setInput(mo, UseColor, false); },
         [] {}}); // 7: at rest again
  });
  if(!out.ran(8))
    SKIP("backend unavailable");

  const auto& s = out.steps;
  const float tex = source == Source::Gltf ? 128.f / 255.f : 0.f;
  INFO(text(s));

  CHECK(is(s[0].shows.color, 0.f, 0.f, 1.f));
  CHECK(is(s[0].shows.factors, 0.4f, 0.4f, tex));
  CHECK(s[0].slotUploads == 0);

  CHECK(is(s[1].shows.color, 1.f, 0.2f, 0.f));
  CHECK(is(s[2].shows.factors, 0.8f, 0.4f, tex));
  CHECK(is(s[3].shows.factors, 0.8f, 0.2f, tex));
  CHECK(is(s[4].shows.emissive, 0.6f, 0.2f, 0.1f));
  CHECK(is(s[5].shows.emissive, 0.6f, 0.2f, 0.5f));
  // The colour of the source again.
  CHECK(is(s[6].shows.color, 0.4f, 0.4f, 0.4f));
  CHECK(is(s[7].shows.color, 0.4f, 0.4f, 0.4f));

  // One slot per edited value, but none for the material that is not edited;
  // steps 2 to 4 set two inlets, which reach the node together.
  for(int i = 1; i <= 6; i++)
  {
    CAPTURE(i);
    CHECK(s[i].slotUploads == 1);
    CHECK(s[i].sameTextures);
  }
  CHECK(s[7].slotUploads == 0);
}

TEST_CASE(
    "a RUN_ONCE shader that reads the materials follows Material Override",
    "[gfx][scene][material][override][run_once]")
{
  if(!score::gfx::qrhiHasBufferWriteSerial<>)
    SKIP("this Qt does not tell when a buffer is written");
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Probe probe;
  REQUIRE(probe.make(true));
  auto gltf = loadGltf(probe.write("quad.gltf", gltfFile()));
  REQUIRE(gltf);

  Outcome out;
  std::vector<uint64_t> runs;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    if(!doc)
    {
      out.err = "cannot create a document";
      return;
    }
    HalpProcesses procs;
    GfxPipeline p;
    const int src = p.addNode(std::make_unique<scene::StaticSceneNode>(gltf));
    const int over = p.addNode(procs.make<Threedim::MaterialOverride>(doc->context()));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(probe.vs, probe.fs);
    if(src < 0 || over < 0 || prep < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(over, 0));
    p.wire(p.nodeSceneOut(over, 0), p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    auto& mo = *p.node(over);
    setInput(mo, UseColor, true);
    setInput(mo, Color, ossia::vec4f{0.f, 0.f, 1.f, 1.f});
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    p.render(8);
    const auto count = [&] {
      for(auto& [rl, r] : p.isf(raster)->renderedNodes)
        runs.push_back(r->pictureVersion());
    };
    const auto noted = [&](auto edit) {
      return [&, edit] {
        count();
        edit();
      };
    };
    record(
        p, raster, sink, out,
        {noted([] {}),
         // The value it has: the materials are published again as they were.
         noted([&] { setInput(mo, Color, ossia::vec4f{0.f, 0.f, 1.f, 1.f}); }),
         noted([&] { setInput(mo, Color, ossia::vec4f{1.f, 0.2f, 0.f, 1.f}); })});
    count();
  });
  if(!out.ran(3))
    SKIP("backend unavailable");
  INFO(text(out.steps));
  REQUIRE(runs.size() == 4);
  CHECK(runs[0] > 0);
  CHECK(runs[1] == runs[0]);
  CHECK(runs[2] == runs[1]);
  CHECK(runs[3] > runs[2]);
  CHECK(is(out.steps[1].shows.color, 0.f, 0.f, 1.f));
  CHECK(is(out.steps[2].shows.color, 1.f, 0.2f, 0.f));
}

TEST_CASE(
    "a glTF material has its own texture again when the live one is disconnected",
    "[gfx][scene][material][override][texture]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Probe probe;
  REQUIRE(probe.make());
  auto gltf = loadGltf(probe.write("quad.gltf", gltfFile()));
  REQUIRE(gltf);
  const QString image = probe.write("solid.fs", R"(/*{ "ISFVSN": "2.0", "INPUTS": [] }*/
void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }
)");

  Outcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    if(!doc)
    {
      out.err = "cannot create a document";
      return;
    }
    HalpProcesses procs;
    GfxPipeline p;
    const int src = p.addNode(std::make_unique<scene::StaticSceneNode>(gltf));
    const int over = p.addNode(procs.make<Threedim::MaterialOverride>(doc->context()));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int live = p.addIsf(image);
    const int raster = p.addRaster(probe.vs, probe.fs);
    if(src < 0 || over < 0 || prep < 0 || live < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    auto* texIn = nth_image_input(*p.node(over), 0);
    p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(over, 0));
    p.wire(p.imageOut(live, 0), texIn);
    p.wire(p.nodeSceneOut(over, 0), p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    auto& mo = *p.node(over);
    setInput(mo, UseMetallic, true);
    setInput(mo, Metallic, 0.8f);
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    record(
        p, raster, sink, out,
        {[] {}, [&] { p.removeEdgeIncremental(p.imageOut(live, 0), texIn); }});
  });
  if(!out.ran(2))
    SKIP("backend unavailable");
  INFO(text(out.steps));
  CHECK(is(out.steps[0].shows.factors, 0.8f, 0.4f, 1.f));
  CHECK(is(out.steps[1].shows.factors, 0.8f, 0.4f, 128.f / 255.f));
}

TEST_CASE(
    "a published material that is given other values under its stable_id is drawn with them",
    "[gfx][scene][material][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // In place: the producer keeps the material object. Otherwise it publishes
  // a new one with the same stable_id.
  const bool inPlace = GENERATE(true, false);
  CAPTURE(inPlace);
  // The material belongs to the prototype of an instance group, and is not in
  // the material list of the scene.
  const bool prototype = GENERATE(false, true);
  CAPTURE(prototype);
  Probe probe;
  REQUIRE(probe.make());

  auto quad = std::make_shared<ossia::mesh_component>();
  {
    ossia::mesh_primitive prim;
    prim.vertex_buffers = {scene::cpu_buffer(
        {-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, -1, 0, 1, 1, 0, -1, 1, 0},
        ossia::buffer_data::usage::vertex_buffer)};
    ossia::vertex_attribute a;
    a.semantic = ossia::attribute_semantic::position;
    a.format = ossia::vertex_format::float3;
    a.byte_stride = 12;
    prim.attributes.push_back(a);
    prim.topology = ossia::primitive_topology::triangles;
    prim.vertex_count = 6;
    prim.stable_id = 0x4A01;
    prim.bounds = {{-1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
    quad->bounds = prim.bounds;
    quad->primitives.push_back(std::move(prim));
    quad->dirty_index = 1;
  }
  const auto offsets
      = scene::cpu_buffer({0.f, 0.f, 0.f}, ossia::buffer_data::usage::storage_buffer);
  int64_t version = 0;
  const auto publish = [&](std::shared_ptr<ossia::material_component> material) {
    auto mesh = std::make_shared<ossia::mesh_component>(*quad);
    mesh->primitives[0].material = material;
    ossia::scene_payload payload = ossia::mesh_component_ptr{mesh};
    auto materials = std::make_shared<std::vector<ossia::material_component_ptr>>();
    if(prototype)
    {
      auto inst = std::make_shared<ossia::instance_component>();
      inst->prototype = mesh;
      inst->instance_count = 1;
      inst->transform_type
          = ossia::instance_component::transform_format::translation;
      inst->instance_transforms = offsets;
      inst->dirty_index = 1;
      payload = ossia::instance_component_ptr{inst};
    }
    else
    {
      materials->push_back(material);
    }
    auto node = std::make_shared<ossia::scene_node>();
    node->id.value = 0x4A02;
    node->children = std::make_shared<std::vector<ossia::scene_payload>>(1, payload);
    auto st = std::make_shared<ossia::scene_state>();
    st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(1, node);
    st->materials = materials;
    st->version = ++version;
    st->dirty_index = version;
    return st;
  };

  auto material = std::make_shared<ossia::material_component>();
  material->stable_id = 0x4A03;
  material->base_color_factor[0] = 0.f;
  material->base_color_factor[1] = 0.f;
  material->base_color_factor[2] = 1.f;
  material->metallic_factor = 0.4f;
  material->roughness_factor = 0.4f;

  Outcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<scene::StaticSceneNode>(publish(material));
    auto* producer = node.get();
    const int src = p.addNode(std::move(node));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(probe.vs, probe.fs);
    if(src < 0 || prep < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    const auto edit = [&](auto change) {
      return [&, change] {
        if(!inPlace)
          material = std::make_shared<ossia::material_component>(*material);
        change(*material);
        producer->state = publish(material);
      };
    };
    record(
        p, raster, sink, out,
        {[] {},
         edit([](auto&) {}), // 1: published again as it was
         edit([](auto& m) {
           m.base_color_factor[0] = 1.f;
           m.base_color_factor[2] = 0.f;
           m.roughness_factor = 0.8f;
         }),
         edit([](auto& m) { m.clearcoat.factor = 0.6f; }),
         edit([](auto& m) { m.base_color_texture.uv_transform.offset[0] = 0.4f; }),
         edit([](auto& m) {
           m.base_color_texture.sampler.wrap_s = ossia::texture_address_mode::MIRROR;
         }),
         edit([](auto& m) {
           m.base_color_texture.source = scene::png_source(solid(QColor(255, 255, 255)));
         }),
         edit([](auto& m) { m.base_color_texture.source = {}; })});
  });
  if(!out.ran(8))
    SKIP("backend unavailable");
  const auto& s = out.steps;
  INFO(text(s));

  CHECK(is(s[0].shows.color, 0.f, 0.f, 1.f));
  CHECK(is(s[0].shows.factors, 0.4f, 0.4f, 0.f));
  CHECK(s[0].slotUploads == 0);
  if(inPlace)
    CHECK(s[1].slotUploads == 0);
  CHECK(is(s[2].shows.color, 1.f, 0.f, 0.f));
  CHECK(is(s[2].shows.factors, 0.4f, 0.8f, 0.f));
  CHECK(is(s[6].shows.factors, 0.4f, 0.8f, 128.f / 255.f));
  CHECK(is(s[7].shows.factors, 0.4f, 0.8f, 0.f));
  // These tables hold the materials of the scene's list.
  if(!prototype)
  {
    CHECK(s[3].shows.tables[0] == 153);
    CHECK(s[4].shows.tables[1] == 102);
    CHECK(s[5].shows.tables[2] != s[4].shows.tables[2]);
  }
}
