// =============================================================================
// A MATERIAL TEXTURE SWAPPED LIVE CHANGES THE FRAME WITHOUT A GRAPH
// REBUILD: the RENDER half.
//
// (The CPU contract -- a wired texture becomes a source-less DYNAMIC ref on
// the material clone, detected by native-handle swap with no port event,
// stable_id preserved so downstream fingerprints see the same logical
// material -- is already pinned by tests/threedim/MaterialOverrideTest.cpp.
// This file adds the render half: the REAL score::gfx::ScenePreprocessorNode
// fed a scene with one textured material, consumed by a REAL
// RAW_RASTER_PIPELINE draw, on every backend the box offers, with the frame
// read back as pixels. Threedim::MaterialOverride itself is NOT compiled in;
// the harness publishes exactly the scene shape that node emits.)
//
// THE TWO LEGITIMATE PATHS -- the distinction this test exists to assert.
// A live texture change reaches the GPU through one of two engine paths, and
// WHICH one fires per change kind is the whole point:
//
//  1. PLAIN HANDLE SWAP (dynamic ref: native_handle set, source null; same
//     size/format, same material stable_id). rebuildDynamicSlots
//     (ScenePreprocessorNode.cpp:3044) re-resolves the handle into the
//     registry's per-channel dynamic slot map EVERY frame, explicitly
//     "regardless of sameMaterialsContent" (:3093-3095), while
//     rebuildChannel's fast path (:3102-3105) returns false: NO
//     QRhiTextureArray is reallocated, no channelReallocated (:3939), no
//     auxBuffersChanged (:4094). Registry observable: every BaseColor bucket's
//     `array` pointer and layer count are IDENTICAL across the swap, and the
//     new QRhiTexture lands in a dynamic slot
//     (GpuResourceRegistry.cpp:450 resolveDynamicSlot; a swapped-in handle is
//     a globalResourceId miss, so it appends/reuses a slot: old texture at
//     slot 0, new one deterministically at slot 1, :481-499).
//
//  2. ARRAY-REALLOCATING CHANGE (static refs: `source` set; the materials
//     fingerprint changes and the channel's layer count grows).
//     rebuildChannel (:3081) walks the sources, and the per-bucket
//     allocate/reallocate loop (:3241-3260) does
//     `array->deleteLater(); array = rhi.newTextureArray(...)` when
//     `layers != wantLayers` -- anyReallocated -> arrayReallocated
//     (:3377/:3402) -> channelReallocated (:3939) -> auxBuffersChanged
//     (:4094) -> meshesUnchanged is false (:4497-4515) -> rebuildMDI (:4565)
//     republishes a FRESH meshes vector whose auxiliary_textures
//     (appendTextureAuxes :3522) carry the NEW array; downstream,
//     RenderedRawRasterPipelineNode sees geometryChanged
//     (NodeRenderer.cpp:546-549, shared_ptr identity), re-resolves the aux
//     (RenderedRawRasterPipelineNode.cpp:2513) and recreates its passes
//     (mustRecreatePasses, :2638). Registry observable: bucket 0's `array`
//     POINTER CHANGES and its layer count grows 1 -> 2; pixel observable:
//     the frame now samples the NEW array's layer 0.
//
// mustRecreatePasses itself is private consumer state; the assertable proxy
// for "a rebuild happened" is the QRhiTextureArray reallocation
// (pointer + layer-count change in the registry), and the assertable
// proxy for "the rebuild took effect" is the pixel: if the consumer had NOT
// recreated its passes after the realloc, it would still be sampling the
// deleteLater()'d old array -- i.e. never setting mustRecreatePasses makes
// the array-realloc case render the old texture.
//
// A STRUCTURAL CAVEAT on the plain-swap FRAME-change leg (case "the frame
// follows a live handle swap"), which bounds what that case proves:
//   * meshesUnchanged (:4497-4515) has NO dynamic-slot term: a handle swap
//     with an unchanged materials fingerprint keeps m_outputSpec.meshes'
//     shared_ptr, so the dyn aux entries emitted at the last rebuildMDI
//     (:3568-3583, "materialDyn<slot>") still name the OLD QRhiTexture, and
//     downstream never sees geometryChanged (NodeRenderer.cpp:546-549 is
//     shared_ptr identity).
//   * The MaterialGPU arena upload (:3952-3956) is gated on
//     (!sameMaterialsContent || channelReallocated) -- both false for a plain
//     swap -- so the material's tex_ref_dynamic(slot) index change never
//     reaches the GPU either.
// The frame still follows the swap on OpenGL and Vulkan: the
// per-frame dynamic-slot refresh (:3093-3095) carries it. The registry-level
// "which path" case is green either way (the slot IS rerouted and the arrays
// ARE untouched); only the on-screen propagation depends on that refresh. If
// the frame leg ever fails, the fix is product-side: give meshesUnchanged
// (:4497) a dynamic-slot fingerprint term so a slot-map change republishes the
// meshes vector.
//
// NEGATIVE CONTROL (product-side, one line):
//   src/plugins/score-plugin-gfx/Gfx/Graph/ScenePreprocessorNode.cpp:3402 --
//   change `return arrayReallocated;` to `return false;`. The realloc still
//   happens (:3250-3251 deleteLater + newTextureArray) but is never reported:
//   channelReallocated (:3939) stays false, auxBuffersChanged (:4094) stays
//   false, meshesUnchanged (:4497) stays true, the meshes vector is not
//   republished, and the consumer keeps the destroyed 1-layer array bound --
//   the array-realloc case renders the old texture (or garbage / a Vulkan
//   validation abort). The "texture-array grow" case's phase-2 pixel and
//   layer assertions go red.
//
// Intended registration (tests/gfx/CMakeLists.txt), mirroring the
// test_gfx_dynamic_slot block. The OffsetAllocator include dir is REQUIRED
// (GpuResourceRegistry.hpp includes <offsetAllocator.hpp> at :11); the
// source-file inclusion is the same insurance test_gfx_dynamic_slot carries
// (this TU never constructs or destroys a GpuResourceRegistry -- it only
// reads the one owned by the sink OutputNode via RenderList::registry() -- so
// ~Allocator should not be ODR-used, but the extra TU is harmless and keeps
// the block identical to the proven one):
//
//   score_add_gfx_test(material_texture_swap GfxMaterialTextureSwap.cpp)
//   target_sources(test_gfx_material_texture_swap PRIVATE
//     "${SCORE_ROOT_SOURCE_DIR}/3rdparty/OffsetAllocator/offsetAllocator.cpp")
//   target_include_directories(test_gfx_material_texture_swap PRIVATE
//     "${SCORE_ROOT_SOURCE_DIR}/3rdparty/OffsetAllocator")
//
//   DISPLAY=:0 SCORE_TEST_API=opengl ctest -R gfx_material_texture_swap
//   DISPLAY=:0 SCORE_TEST_API=vulkan ctest -R gfx_material_texture_swap
// The verdict is pixels + registry state: unavailable backends SKIP, never
// fall back to Null.
// =============================================================================

#include <score_test/Gfx.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64; // frame is 64 x 64

// -----------------------------------------------------------------------------
// Shaders, written by the test into a QTemporaryDir (the synthesised-fixture
// pattern; make_raster_node reads files from disk). Descriptor JSON lives in
// the fragment file, exactly like tests/gfx/corpus/syn-scene-solid.fs.

// Shared vertex stage: NDC passthrough (same as syn-scene-solid.vs, proven
// against the ScenePreprocessor slab path) + a uv derived from position so no
// texcoord attribute is needed. uv depends only on x/y, so the pixel oracle
// is immune to per-backend clip-space Y flips as long as probes sit on the
// middle row and colours vary only along x.
constexpr const char* kVs = R"__(void main()
{
    v_uv = position.xy * 0.5 + 0.5;
    gl_Position = clipSpaceCorrMatrix * MODEL_MATRIX * position;
}
)__";

// Dynamic-slot consumer: four screen quarters sample the four dynamic
// BaseColor slots (kMaxDynamicSlots == 4, GpuResourceRegistry.hpp:299). The
// slots are AUXILIARY textures resolved by name from the geometry's
// auxiliary_textures ("materialDyn<slot>", ScenePreprocessorNode.cpp:3568);
// an unpublished slot falls back to the renderer's 1x1 placeholder, whose
// content is undefined -- so the oracle only ever asserts on the quarter
// whose slot is expected to be LIVE, never on placeholder quarters.
constexpr const char* kFsDyn = R"__(/*{
  "DESCRIPTION": "dynamic-slot probe: quarter i of the screen samples materialDyn[i], so WHERE a colour appears identifies WHICH dynamic slot the registry routed the live texture to, and the colour identifies WHICH QRhiTexture is bound there.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "materialDyn0", "TYPE": "image" },
    { "NAME": "materialDyn1", "TYPE": "image" },
    { "NAME": "materialDyn2", "TYPE": "image" },
    { "NAME": "materialDyn3", "TYPE": "image" }
  ]
}*/
void main()
{
    vec3 c;
    if(v_uv.x < 0.25)      c = texture(sampler2D(materialDyn_tex[0], materialDyn_smp), v_uv).rgb;
    else if(v_uv.x < 0.5)  c = texture(sampler2D(materialDyn_tex[1], materialDyn_smp), v_uv).rgb;
    else if(v_uv.x < 0.75) c = texture(sampler2D(materialDyn_tex[2], materialDyn_smp), v_uv).rgb;
    else                   c = texture(sampler2D(materialDyn_tex[3], materialDyn_smp), v_uv).rgb;
    isf_FragColor = vec4(c, 1.0);
}
)__";

// Bucket-array consumer: samples layer 0 of BaseColor bucket 0
// ("materialArray0", the suffixed per-bucket aux from
// ScenePreprocessorNode.cpp:3554; ARRAY:true emits sampler2DArray, see
// libisf isf.cpp parse_auxiliary_texture IS_ARRAY/ARRAY keys).
constexpr const char* kFsArr = R"__(/*{
  "DESCRIPTION": "bucket-array probe: samples layer 0 of the BaseColor channel's bucket-0 QRhiTextureArray. If the array is reallocated (layer growth) and the engine propagates it, the on-screen colour follows layer 0 of the NEW array; a consumer left bound to the destroyed old array is the negative-control failure.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "materialArray0", "TYPE": "image", "ARRAY": true }
  ]
}*/
void main()
{
    isf_FragColor = vec4(texture(materialArray0, vec3(v_uv, 0.0)).rgb, 1.0);
}
)__";

// The same probe through the per-channel alias a saved document's shader
// declares as an INPUTS image: baseColorArray0 is bucket 0 of the shared
// pool, materialArray0 (shader board P32).
constexpr const char* kFsAliasArr = R"__(/*{
  "DESCRIPTION": "bucket-array probe through the deprecated per-channel alias baseColorArray0.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [ { "NAME": "baseColorArray0", "TYPE": "image", "IS_ARRAY": true } ]
}*/
void main()
{
    isf_FragColor = vec4(texture(baseColorArray0, vec3(v_uv, 0.0)).rgb, 1.0);
}
)__";

// Same bucket, read from the last mip level only. Level 0 is the only level
// ever uploaded, so this colour exists only if generateMips derived it from
// a level 0 that was already written. An AUXILIARY texture is sampled through
// the sampler its own declaration describes, not the bucket's, and that one
// has no mip filter unless MIPMAP_MODE asks for it.
constexpr const char* kFsArrLastMip = R"__(/*{
  "DESCRIPTION": "bucket-array probe at the smallest mip level of layer 0 of BaseColor bucket 0.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "materialArray0", "TYPE": "image", "ARRAY": true, "MIPMAP_MODE": "linear" }
  ]
}*/
void main()
{
    isf_FragColor = vec4(textureLod(materialArray0, vec3(v_uv, 0.0), 16.0).rgb, 1.0);
}
)__";

// The last-mip probe again, declaring nothing about its sampler. The pool
// publishes its own sampler for the array, and that is the one bound.
constexpr const char* kFsArrLastMipUndeclared = R"__(/*{
  "DESCRIPTION": "bucket-array probe at the smallest mip of layer 0 of bucket 0, with no sampler keys in its declaration.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "materialArray0", "TYPE": "image", "ARRAY": true }
  ]
}*/
void main()
{
    isf_FragColor = vec4(textureLod(materialArray0, vec3(v_uv, 0.0), 16.0).rgb, 1.0);
}
)__";

// Reads the published wrap table: ORs the base-colour field (bits 0..3 of .x)
// of every entry and writes it to red, so one clamp-S / mirror-T material
// reads 1 | 2 << 2 = 9.
constexpr const char* kFsWrapTable = R"__(/*{
  "DESCRIPTION": "scene_material_wrap probe: red = OR of every entry's base-colour wrap field.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "scene_material_wrap", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "uvec4[]" } ] }
  ]
}*/
void main()
{
    uint bits = 0u;
    int n = min(scene_material_wrap.entries.length(), 64);
    for(int i = 0; i < n; ++i)
        bits |= scene_material_wrap.entries[i].x & 0xFu;
    isf_FragColor = vec4(float(bits) / 255.0, 0.0, 0.0, 1.0);
}
)__";

// Reads the placement of the first material that has one, for the extension
// texture slot 15 (volume thickness): red = as the test placed it, green =
// slot 0 is the identity, blue = no material has any.
constexpr const char* kFsPlacementTable = R"__(/*{
  "DESCRIPTION": "scene_material_wrap probe: the placement of extension texture 15.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "scene_material_wrap", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "uvec4[]" } ] }
  ]
}*/
void main()
{
    int n = min(scene_material_wrap.entries.length(), 64);
    uint first = 0u;
    for(int i = 0; i < n && first == 0u; ++i)
        first = scene_material_wrap.entries[i].w;
    vec4 place = uintBitsToFloat(scene_material_wrap.entries[first + 30u]);
    uvec4 rest = scene_material_wrap.entries[first + 31u];
    bool ok = first != 0u
        && place == vec4(0.25, 0.5, 2.0, 4.0)
        && uintBitsToFloat(rest.x) == 0.75 && rest.y == 1u;
    // An extension texture of the same material that is not placed: identity.
    bool same = uintBitsToFloat(scene_material_wrap.entries[first])
                == vec4(0.0, 0.0, 1.0, 1.0);
    isf_FragColor = vec4(ok ? 1.0 : 0.0, same ? 1.0 : 0.0,
                         first == 0u ? 1.0 : 0.0, 1.0);
}
)__";

bool writeTextFile(const QString& path, const char* text)
{
  QFile f{path};
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return false;
  const QByteArray bytes = QByteArray::fromRawData(text, qstrlen(text));
  return f.write(bytes) == bytes.size();
}

// -----------------------------------------------------------------------------
// Scene fixture: one CPU quad (x,y in [-0.8, 0.8], z = 0) -- the same
// CPU-backed mesh_primitive shape the loaders publish, which the
// preprocessor's slab path uploads. Built ONCE per scenario and shared by
// every published scene_state, so the mesh fingerprint
// (ScenePreprocessorNode.cpp:4389-4413: draw stable_id + per-attribute
// upstream-buffer identity, 0 for CPU-sourced) stays EQUAL across phases --
// which is precisely what routes the plain-swap phase onto the
// materials-fast-path under test.
std::shared_ptr<const std::vector<ossia::scene_node_ptr>> makeQuadRoots()
{
  constexpr float e = 0.8f;
  auto positions = std::make_shared<std::vector<float>>(std::vector<float>{
      -e, -e, 0.f, //
      e,  -e, 0.f, //
      e,  e,  0.f, //
      -e, -e, 0.f, //
      e,  e,  0.f, //
      -e, e,  0.f, //
  });
  auto indices = std::make_shared<std::vector<uint32_t>>(
      std::vector<uint32_t>{0, 1, 2, 3, 4, 5});

  auto posRes = std::make_shared<ossia::buffer_resource>();
  {
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(positions, positions->data());
    bd.byte_size = int64_t(positions->size() * sizeof(float));
    bd.usage_hint = ossia::buffer_data::usage::vertex_buffer;
    posRes->resource = bd;
    posRes->dirty_index = 1;
  }
  auto idxRes = std::make_shared<ossia::buffer_resource>();
  {
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(indices, indices->data());
    bd.byte_size = int64_t(indices->size() * sizeof(uint32_t));
    bd.usage_hint = ossia::buffer_data::usage::index_buffer;
    idxRes->resource = bd;
    idxRes->dirty_index = 1;
  }

  ossia::mesh_primitive prim;
  prim.vertex_buffers.push_back(posRes);
  prim.index_buffer = idxRes;
  {
    ossia::vertex_attribute a;
    a.semantic = ossia::attribute_semantic::position;
    a.format = ossia::vertex_format::float3;
    a.buffer_index = 0;
    a.byte_offset = 0;
    a.byte_stride = 12;
    a.rate = ossia::vertex_attribute::input_rate::per_vertex;
    prim.attributes.push_back(a);
  }
  prim.topology = ossia::primitive_topology::triangles;
  prim.index_type = ossia::index_format::uint32;
  prim.vertex_count = 6;
  prim.index_count = 6;
  prim.bounds = ossia::compute_aabb_from_positions(positions->data(), 6);
  prim.stable_id = 0x9120A11Bu; // nonzero: the mesh fingerprint requires it
  // prim.material stays null on purpose: the shaders under test sample the
  // channel aux textures directly, and a null material draws fine (the
  // instancer prototype path does the same). Keeping the prim
  // material-agnostic lets the SAME mesh shared_ptr serve every phase's
  // materials list without a rebuild of the mesh itself.

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;

  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::mesh_component_ptr(std::move(mesh)));
  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(root));
  return roots;
}

std::shared_ptr<ossia::scene_state> makeState(
    std::shared_ptr<const std::vector<ossia::scene_node_ptr>> roots,
    std::vector<ossia::material_component_ptr> mats, int64_t version)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  auto mv = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::move(mats));
  st->materials = std::move(mv);
  st->version = version;
  st->dirty_index = version;
  return st;
}

// A source-less DYNAMIC base-color ref: native handle set, source null --
// the exact clone shape MaterialOverrideTest.cpp pins on the CPU side
// ("source reset -> ScenePreprocessor's channelDynamicHandle() sees
// DYNAMIC"). stable_id is preserved across the swap so the materials
// fingerprint (stable_id-keyed, ScenePreprocessorNode.cpp:3012-3029) stays
// equal -- routing the swap onto the fast path, as the real MaterialOverride
// clone does ("identity metadata inherited so downstream fingerprints see
// the same logical material").
ossia::material_component_ptr makeDynMaterial(QRhiTexture* t, uint64_t id)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  m->tag = "p120-dyn";
  m->base_color_texture.texture.native_handle = t;
  m->base_color_texture.texture.bindless_index = 0;
  m->base_color_texture.source = nullptr;
  return m;
}

// A STATIC base-color ref: an in-memory PNG (embedded_data + mime_type,
// decoded by decodeTextureSource, ScenePreprocessorNode.cpp:2969-2986;
// content_hash 0 -> always decoded, no AssetTable coupling). Sized EXACTLY
// kTextureLayerSize^2 (1024, GpuResourceRegistry.hpp:294) with the default
// sampler config so it lands in the SAME bucket the preprocessor
// pre-allocates at init (:806-846) -- making the phase-2 realloc a pure
// layer-count growth of bucket 0 rather than a new-bucket creation, which
// keeps the consumer's "materialArray0" name stable across both phases.
ossia::material_component_ptr makeStaticMaterial(
    QColor fill, uint64_t id, QColor rightHalf = {},
    int size = score::gfx::GpuResourceRegistry::kTextureLayerSize)
{
  QImage img(size, size, QImage::Format_RGBA8888);
  img.fill(fill);
  if(rightHalf.isValid())
    for(int y = 0; y < img.height(); ++y)
      for(int x = img.width() / 2; x < img.width(); ++x)
        img.setPixelColor(x, y, rightHalf);
  QByteArray png;
  {
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
  }
  auto bytes = std::make_shared<std::vector<uint8_t>>(
      reinterpret_cast<const uint8_t*>(png.constData()),
      reinterpret_cast<const uint8_t*>(png.constData()) + png.size());

  auto src = std::make_shared<ossia::texture_source>();
  src->embedded_data = std::move(bytes);
  src->mime_type = "image/png";
  src->content_hash = 0;

  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  m->tag = "p120-static";
  m->base_color_texture.source = std::move(src);
  return m;
}

ossia::material_component_ptr withWrap(
    const ossia::material_component_ptr& m, ossia::texture_address_mode s,
    ossia::texture_address_mode t)
{
  auto copy = std::make_shared<ossia::material_component>(*m);
  copy->base_color_texture.sampler.wrap_s = s;
  copy->base_color_texture.sampler.wrap_t = t;
  return copy;
}

// -----------------------------------------------------------------------------
// Registry snapshot of the BaseColor channel, taken on the render thread by
// the harness renderer each frame and read from the (same-thread,
// synchronous offscreen fixture) test body between render() calls. Raw
// pointers are captured for IDENTITY comparison only, never dereferenced.
struct ChannelSnap
{
  bool taken = false;
  std::vector<QRhiTexture*> bucketArrays; // per bucket: array pointer
  std::vector<int> bucketLayers;          // per bucket: layer count
  std::vector<QRhiTexture::Flags> bucketFlags; // per bucket: array flags
  std::vector<QRhiTexture*> dyn;          // dynamic slot -> texture
  uint64_t rebuilds = 0;                  // pool rebuilds so far
  uint64_t layerUploads = 0;              // layers uploaded into the pool so far
  int maxLayers = 0;                      // of an array, on this backend
  std::vector<QSize> bucketSizes;         // per bucket: size of its layers
  int mapped = 0;                         // sources that have a layer of an array
};

void takeSnap(score::gfx::RenderList& r, ChannelSnap& out)
{
  auto& reg = r.registry();
  const auto& ch = reg.textureChannel(
      score::gfx::GpuResourceRegistry::TextureChannel::BaseColor);
  ChannelSnap s;
  s.taken = true;
  s.bucketArrays.reserve(ch.buckets.size());
  s.bucketLayers.reserve(ch.buckets.size());
  for(const auto& b : ch.buckets)
  {
    s.bucketArrays.push_back(b.array);
    s.bucketLayers.push_back(b.layers);
    s.bucketFlags.push_back(b.array ? b.array->flags() : QRhiTexture::Flags{});
    s.bucketSizes.push_back(b.pixelSize);
    for(const auto& [src, layer] : b.layerMap)
      s.mapped += b.array && layer >= 0 && layer < b.layers;
  }
  s.maxLayers = r.state.rhi->resourceLimit(QRhi::TextureArraySizeMax);
  s.dyn = ch.dynamicTextures;
  s.rebuilds = ch.rebuilds;
  s.layerUploads = ch.layerUploads;
  out = std::move(s);
}

// -----------------------------------------------------------------------------
// The harness node: a data-only score::gfx scene producer (the
// GfxInstancerShrink pattern), publishing its scene_state to the downstream
// ScenePreprocessor exactly as every real scene producer does --
// NodeRenderer::process(port, scene_spec, edge.source) from
// runInitialPasses, every frame; the preprocessor short-circuits on state
// pointer + version (ScenePreprocessorNode.cpp:3760-3764).

struct MatSwapNode final : score::gfx::ProcessNode
{
  enum class Mode
  {
    DynamicSwap,
    StaticGrow
  };
  Mode mode = Mode::DynamicSwap;

  std::shared_ptr<const std::vector<ossia::scene_node_ptr>> roots
      = makeQuadRoots();

  // DynamicSwap: the test flips requestedPhase between render() calls; the
  // renderer creates the textures (it owns the QRhi) and republishes.
  std::atomic<int> requestedPhase{1};
  std::atomic<int> appliedPhase{0};
  mutable QRhiTexture* texA{};
  mutable QRhiTexture* texB{};
  // Phase 2 frees texA as a producer frees the texture it replaces; `freed`
  // keeps its value to compare against, never dereferenced.
  bool freePrevious{};
  mutable QRhiTexture* freed{};

  // StaticGrow: states are pure CPU data; the test swaps the pending state
  // directly between render() calls (single-threaded offscreen fixture).
  std::shared_ptr<ossia::scene_state> pendingState;

  // Written by the renderer every frame, read by the test between frames.
  mutable ChannelSnap snap;

  MatSwapNode()
  {
    output.push_back(
        new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  ~MatSwapNode() override = default;

  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override;
};

struct MatSwapRenderer final : score::gfx::NodeRenderer
{
  MatSwapNode& self;
  ossia::scene_spec m_scene;

  explicit MatSwapRenderer(const MatSwapNode& n)
      : NodeRenderer{n}
      , self{const_cast<MatSwapNode&>(n)}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  static QRhiTexture*
  makeFilledTexture(QRhi& rhi, QRhiResourceUpdateBatch& res, QColor fill,
                    const char* name)
  {
    // Plain RGBA8 (no sRGB flag): the dynamic path binds the producer's own
    // texture verbatim, so what we upload is what the shader samples.
    auto* t = rhi.newTexture(QRhiTexture::RGBA8, QSize{16, 16}, 1);
    t->setName(name);
    t->create();
    QImage img(16, 16, QImage::Format_RGBA8888);
    img.fill(fill);
    QRhiTextureSubresourceUploadDescription sub(img);
    QRhiTextureUploadEntry entry(0, 0, sub);
    res.uploadTexture(t, QRhiTextureUploadDescription({entry}));
    return t;
  }

  void applyDynPhase(
      int phase, score::gfx::RenderList& r, QRhiResourceUpdateBatch& res)
  {
    auto& rhi = *r.state.rhi;
    if(phase == 1)
    {
      // Phase 1: the material carries texA (RED). First arrival: the
      // materials fingerprint changes ([] -> [0xA1]) so the full
      // rebuildChannel path runs once, rebuildMDI publishes the meshes with
      // aux "materialDyn0" -> texA, and quarter 0 turns red.
      self.texA = makeFilledTexture(
          rhi, res, QColor(255, 0, 0, 255), "texA_red");
      m_scene.state = makeState(
          self.roots, {makeDynMaterial(self.texA, 0xA1)}, /*version=*/1);
    }
    else
    {
      // Phase 2: THE PLAIN HANDLE SWAP. A brand-new QRhiTexture (GREEN),
      // same 16x16 RGBA8 size/format, on a material clone with the SAME
      // stable_id -- exactly what MaterialOverride republishes on a wired
      // texture change (no port event; dirty republish only). texA is kept
      // alive: the guard is about routing, and the current engine may keep
      // texA bound downstream (see the header) -- destroying it here would
      // convert a routing bug into a UAF and muddy the verdict.
      self.texB = makeFilledTexture(
          rhi, res, QColor(0, 255, 0, 255), "texB_green");
      if(self.freePrevious && self.texA)
      {
        self.freed = self.texA;
        self.texA->deleteLater();
        self.texA = nullptr;
      }
      m_scene.state = makeState(
          self.roots, {makeDynMaterial(self.texB, 0xA1)}, /*version=*/2);
    }
    self.appliedPhase.store(phase);
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    if(self.mode == MatSwapNode::Mode::DynamicSwap)
    {
      const int want = self.requestedPhase.load();
      if(want != self.appliedPhase.load())
        applyDynPhase(want, r, res);
    }
    else
    {
      if(self.pendingState && m_scene.state != self.pendingState)
        m_scene.state = self.pendingState;
    }

    // Registry snapshot AFTER the phase logic: reflects the preprocessor's
    // state as of the END of the previous frame (this producer updates
    // before the preprocessor in topological order), which is settled by the
    // time the test reads it -- each phase renders several frames.
    takeSnap(r, self.snap);
  }

  // Publish to the downstream sink exactly as MergeGeometriesNode /
  // scene_outputs_storage do -- every frame; consumers short-circuit on
  // state pointer identity + version.
  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&,
      QRhiResourceUpdateBatch*&, score::gfx::Edge& edge) override
  {
    if(!m_scene.state)
      return;
    auto* sink = edge.sink;
    if(!sink || !sink->node)
      return;
    auto rn_it = sink->node->renderedNodes.find(&renderer);
    if(rn_it == sink->node->renderedNodes.end())
      return;
    auto it
        = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;
    const int port_idx = int(it - sink->node->input.begin());
    rn_it->second->process(port_idx, m_scene, edge.source);
  }

  void runRenderPass(
      score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override
  {
  }

  void release(score::gfx::RenderList&) override
  {
    delete self.texA;
    self.texA = nullptr;
    delete self.texB;
    self.texB = nullptr;
    m_scene = {};
    m_initialized = false;
  }
};

score::gfx::NodeRenderer*
MatSwapNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new MatSwapRenderer{*this};
}

// -----------------------------------------------------------------------------
// Pixel probes. Quad covers px [6.4, 57.6] in both axes; probes sit on the
// middle row, inside the quad, at the CENTER of a screen quarter (quarter
// boundaries at px 16/32/48 for kSize 64).
std::array<uint8_t, 4> probe(const ReadbackImage& img, int x)
{
  return img.at(x, img.height / 2);
}
constexpr int kQ0x = 10; // uv.x ~ 0.16 -> materialDyn0
constexpr int kQ1x = 24; // uv.x ~ 0.38 -> materialDyn1
constexpr int kMidx = 32;

constexpr std::array<uint8_t, 4> kRed{255, 0, 0, 255};
constexpr std::array<uint8_t, 4> kGreen{0, 255, 0, 255};
constexpr std::array<uint8_t, 4> kBlue{0, 0, 255, 255};
constexpr std::array<uint8_t, 4> kYellow{255, 255, 0, 255};
constexpr std::array<uint8_t, 4> kWhite{255, 255, 255, 255};
constexpr int kTol = 40;

// -----------------------------------------------------------------------------
// Scenario A: the plain dynamic-handle swap.
struct DynOutcome
{
  bool skipped = false;
  std::string skip_reason;
  std::string error;
  std::string backend;
  int appliedPhase = 0;

  ChannelSnap snap1, snap2;
  QRhiTexture* texA{};
  QRhiTexture* texB{};

  bool valid1 = false, valid2 = false;
  std::array<uint8_t, 4> q0p1{}, q1p1{}, q0p2{}, q1p2{};
  bool framesDiffer = false;
  // The textures the raster node's geometry names after phase 2, by value.
  std::vector<const void*> publishedAfterSwap;
  // Frames of phase 2 whose geometry names texB, and those among them that
  // still name texA, under any name.
  int framesWithB = 0, framesWithBoth = 0;
};

DynOutcome run_dynamic_swap(score::gfx::GraphicsApi api, bool freePrevious = false)
{
  DynOutcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    QTemporaryDir tmp;
    if(!tmp.isValid())
    {
      out.error = "cannot create temporary shader dir";
      return;
    }
    const QString vsPath = tmp.filePath("p120-dyn.vs");
    const QString fsPath = tmp.filePath("p120-dyn.fs");
    if(!writeTextFile(vsPath, kVs) || !writeTextFile(fsPath, kFsDyn))
    {
      out.error = "cannot write shader fixtures";
      return;
    }

    GfxPipeline p;
    auto harness_uptr = std::make_unique<MatSwapNode>();
    harness_uptr->mode = MatSwapNode::Mode::DynamicSwap;
    harness_uptr->freePrevious = freePrevious;
    auto* harness = harness_uptr.get();

    const int hn = p.addNode(std::move(harness_uptr));
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vsPath, fsPath);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      out.error = "chain build failed: " + p.error();
      return;
    }

    auto* sceneOut = p.nodeSceneOut(hn, 0);
    auto* flatIn = p.nodeSceneIn(flat, 0);
    auto* flatOut = p.nodeGeometryOut(flat, 0);
    if(!sceneOut || !flatIn || !flatOut)
    {
      out.error = "scene ports missing on the chain";
      return;
    }
    p.wire(sceneOut, flatIn);
    p.wire(flatOut, p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));

    if(!p.create(api))
    {
      out.backend = p.backend();
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    out.backend = p.backend();

    // ---- Phase 1: dynamic material bound to texA (red). ----
    p.render(5);
    out.snap1 = harness->snap;
    const auto img1 = p.readback(sink);
    out.valid1 = img1.width == kSize && img1.height == kSize
                 && !img1.bytes.isEmpty();
    if(out.valid1)
    {
      out.q0p1 = probe(img1, kQ0x);
      out.q1p1 = probe(img1, kQ1x);
    }

    // ---- Phase 2: swap the handle to texB (green), same size/format,
    //      same material stable_id -- the fast-path change kind. ----
    const auto published = [&] {
      std::vector<const void*> textures;
      if(auto* rl = p.sink(sink)->renderer())
        if(auto it = p.isf(raster)->renderedNodes.find(rl);
           it != p.isf(raster)->renderedNodes.end())
          if(auto& meshes = it->second->geometry.meshes;
             meshes && !meshes->meshes.empty())
            for(const auto& aux : meshes->meshes[0].auxiliary_textures)
              textures.push_back(aux.native_handle);
      return textures;
    };
    harness->requestedPhase.store(2);
    for(int frame = 0; frame < 6; ++frame)
    {
      p.render(1);
      const void* a = freePrevious ? harness->freed : harness->texA;
      const auto textures = published();
      if(harness->texB && std::ranges::count(textures, harness->texB) > 0)
      {
        out.framesWithB++;
        if(a && std::ranges::count(textures, a) > 0)
          out.framesWithBoth++;
      }
    }
    out.appliedPhase = harness->appliedPhase.load();
    out.snap2 = harness->snap;
    out.texA = freePrevious ? harness->freed : harness->texA;
    out.texB = harness->texB;
    const auto img2 = p.readback(sink);
    out.valid2 = img2.width == kSize && img2.height == kSize
                 && !img2.bytes.isEmpty();
    if(out.valid2)
    {
      out.q0p2 = probe(img2, kQ0x);
      out.q1p2 = probe(img2, kQ1x);
    }
    out.framesDiffer = img1.bytes != img2.bytes;

    out.publishedAfterSwap = published();
  });
  return out;
}

// -----------------------------------------------------------------------------
// Scenario B: the array-reallocating change (static sources, layer growth).
struct ArrOutcome
{
  bool skipped = false;
  std::string skip_reason;
  std::string error;
  std::string backend;

  ChannelSnap snap1, snap2;

  bool valid1 = false, valid2 = false;
  std::array<uint8_t, 4> mid1{}, mid2{};
  bool framesDiffer = false;
};

ArrOutcome run_static_phases(
    score::gfx::GraphicsApi api, const char* fs,
    std::vector<ossia::material_component_ptr> mats1,
    std::vector<ossia::material_component_ptr> mats2)
{
  ArrOutcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    QTemporaryDir tmp;
    if(!tmp.isValid())
    {
      out.error = "cannot create temporary shader dir";
      return;
    }
    const QString vsPath = tmp.filePath("p120-arr.vs");
    const QString fsPath = tmp.filePath("p120-arr.fs");
    if(!writeTextFile(vsPath, kVs) || !writeTextFile(fsPath, fs))
    {
      out.error = "cannot write shader fixtures";
      return;
    }

    GfxPipeline p;
    auto harness_uptr = std::make_unique<MatSwapNode>();
    harness_uptr->mode = MatSwapNode::Mode::StaticGrow;
    auto* harness = harness_uptr.get();
    const auto roots = harness->roots;

    auto st1 = makeState(roots, std::move(mats1), /*version=*/1);
    auto st2 = makeState(roots, std::move(mats2), /*version=*/2);

    const int hn = p.addNode(std::move(harness_uptr));
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vsPath, fsPath);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      out.error = "chain build failed: " + p.error();
      return;
    }

    auto* sceneOut = p.nodeSceneOut(hn, 0);
    auto* flatIn = p.nodeSceneIn(flat, 0);
    auto* flatOut = p.nodeGeometryOut(flat, 0);
    if(!sceneOut || !flatIn || !flatOut)
    {
      out.error = "scene ports missing on the chain";
      return;
    }
    p.wire(sceneOut, flatIn);
    p.wire(flatOut, p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));

    harness->pendingState = st1;

    if(!p.create(api))
    {
      out.backend = p.backend();
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    out.backend = p.backend();

    // ---- Phase 1: one blue source in bucket 0, layer 0. ----
    p.render(5);
    out.snap1 = harness->snap;
    const auto img1 = p.readback(sink);
    out.valid1 = img1.width == kSize && img1.height == kSize
                 && !img1.bytes.isEmpty();
    if(out.valid1)
      out.mid1 = probe(img1, kMidx);

    // ---- Phase 2: layer growth 1 -> 2 forces the array realloc. ----
    harness->pendingState = st2;
    p.render(6);
    out.snap2 = harness->snap;
    const auto img2 = p.readback(sink);
    out.valid2 = img2.width == kSize && img2.height == kSize
                 && !img2.bytes.isEmpty();
    if(out.valid2)
      out.mid2 = probe(img2, kMidx);
    out.framesDiffer = img1.bytes != img2.bytes;
  });
  return out;
}

ArrOutcome run_array_grow(score::gfx::GraphicsApi api)
{
  // Phase 1: ONE static source (BLUE) -> layer 0 of bucket 0 (which the
  // preprocessor pre-allocated at init with 1 white layer,
  // ScenePreprocessorNode); wantLayers stays 1, so the phase-1
  // arrival uploads INTO the existing array without reallocating it.
  //
  // Phase 2: TWO materials with two DISTINCT same-size sources; the
  // materials fingerprint changes and wantLayers becomes 2 != 1 -> the
  // allocation loop deleteLater()s the old array and newTextureArray()s a
  // 2-layer replacement -- the legitimate rebuild path. The DRAWN colour
  // is layer 0 = the FIRST material's source (YELLOW, walk order =
  // materials order); the magenta spare exists only to force the growth.
  //
  // Colour choice: BaseColor arrays carry QRhiTexture::sRGB
  // (GpuResourceRegistry.cpp textureChannelFlags), so only pure-0/1
  // channels are used -- invariant under sRGB decode.
  return run_static_phases(
      api, kFsArr, {makeStaticMaterial(QColor(0, 0, 255, 255), 0xB1)},
      {makeStaticMaterial(QColor(255, 255, 0, 255), 0xB2),
       makeStaticMaterial(QColor(255, 0, 255, 255), 0xB3)});
}

std::string rgba(std::array<uint8_t, 4> c)
{
  return "(" + std::to_string(c[0]) + "," + std::to_string(c[1]) + ","
         + std::to_string(c[2]) + "," + std::to_string(c[3]) + ")";
}

} // namespace

// =============================================================================
// Case 1 (change kind: plain handle swap) -- WHICH PATH: the no-rebuild one.
// The registry reroutes the dynamic slot; NO QRhiTextureArray is touched.
// All-green expected: every assertion here is engine behaviour verified in
// rebuildDynamicSlots / resolveDynamicSlot / the rebuildChannel fast path.
TEST_CASE(
    "a live material texture handle swap reroutes the dynamic slot "
    "and reallocates NO texture array",
    "[gfx][scene][material][dynamic-slot][p1-20]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_dynamic_swap(api);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.appliedPhase == 2);
  REQUIRE(r.snap1.taken);
  REQUIRE(r.snap2.taken);
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);
  REQUIRE(r.texA != nullptr);
  REQUIRE(r.texB != nullptr);

  // Phase 1 renders at all: the initial full rebuild published the dyn-0 aux
  // and quarter 0 shows texA's red. (This also proves the dynamic-material
  // scene path works end-to-end before the swap is judged.)
  INFO("phase1 q0=" << rgba(r.q0p1) << " q1=" << rgba(r.q1p1));
  CHECK(near(r.q0p1, kRed, kTol));

  // Registry, phase 1: exactly one dynamic BaseColor slot, holding texA.
  REQUIRE(r.snap1.dyn.size() == 1);
  CHECK(r.snap1.dyn[0] == r.texA);

  // --- WHICH PATH the swap took, part 1: the registry rerouted the slot.
  // resolveDynamicSlot misses on texB's fresh globalResourceId while slot 0
  // is still stamped live at resolve time, so texB deterministically lands
  // at slot 1 (GpuResourceRegistry.cpp:481-499). Slot 0 is either swept to
  // null (sweepStaleDynamicTextureSlots via sweepMeshSlabs) or still holds
  // texA when no sweep ran since -- both are legal; what may NEVER happen is
  // texB overwriting slot 0 in place or a bucket array being touched.
  REQUIRE(r.snap2.dyn.size() >= 2);
  CHECK(r.snap2.dyn[1] == r.texB);
  CHECK((r.snap2.dyn[0] == nullptr || r.snap2.dyn[0] == r.texA));

  // --- WHICH PATH, part 2: NO rebuild. Every BaseColor bucket's
  // QRhiTextureArray pointer and layer count are identical across the swap
  // (the rebuildChannel fast path at ScenePreprocessorNode.cpp:3102-3105
  // returned false; the :3241-3260 realloc loop never ran).
  REQUIRE(!r.snap1.bucketArrays.empty());
  CHECK(r.snap2.bucketArrays == r.snap1.bucketArrays);
  CHECK(r.snap2.bucketLayers == r.snap1.bucketLayers);
}

// A producer that swaps its texture frees the one it replaces: the registry
// has no way to know, so the scene publishes only the slots its materials
// resolved this very frame, and the raster node never binds the freed one.
TEST_CASE(
    "a dynamic texture its producer freed is not published to the raster node",
    "[gfx][scene][material][dynamic-slot]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_dynamic_swap(api, true);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.appliedPhase == 2);
  REQUIRE(r.valid2);
  REQUIRE(r.texA != nullptr);
  REQUIRE(r.texB != nullptr);
  REQUIRE(!r.publishedAfterSwap.empty());

  CHECK(std::find(r.publishedAfterSwap.begin(), r.publishedAfterSwap.end(), r.texA)
        == r.publishedAfterSwap.end());
  CHECK(std::find(r.publishedAfterSwap.begin(), r.publishedAfterSwap.end(), r.texB)
        != r.publishedAfterSwap.end());
  // Not in the frames before its slot is swept either, nor under the names of
  // the channels.
  CHECK(r.framesWithB > 0);
  CHECK(r.framesWithBoth == 0);
  INFO("phase2 q1=" << rgba(r.q1p2));
  CHECK(near(r.q1p2, kGreen, kTol));
}

// =============================================================================
// Case 2 (change kind: plain handle swap) -- the FRAME-follows-the-handle
// contract: the frame changes when the handle changes.
// Static analysis (see the file header) suggests the engine might never
// propagate a dynamic-slot-only change to the drawn frame (meshesUnchanged has
// no dynamic-slot term; the MaterialGPU upload is fingerprint-gated). It
// passes deterministically on OpenGL and Vulkan -- the per-frame dynamic
// refresh (ScenePreprocessorNode.cpp:3093-3095) is sufficient in this scenario.
// The case therefore GATES rather than tolerating a failure: a tolerated
// failure that passes would hide a future regression of exactly this contract.
TEST_CASE(
    "the frame follows a live handle swap without a rebuild",
    "[gfx][scene][material][dynamic-slot][p1-20]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_dynamic_swap(api);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.appliedPhase == 2);
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);

  INFO(
      "phase1 q0=" << rgba(r.q0p1) << " q1=" << rgba(r.q1p1) << " | phase2 q0="
                   << rgba(r.q0p2) << " q1=" << rgba(r.q1p2)
                   << " | framesDiffer=" << r.framesDiffer);
  INFO(
      "If q1 of phase 2 is not green: the swap was rerouted in the registry "
      "(case 1 proves it) but never republished -- meshesUnchanged "
      "(ScenePreprocessorNode.cpp:4497) lacks a dynamic-slot term, so the "
      "materialDyn aux entries and the MaterialGPU slot index stay stale.");

  // Sanity: phase 1 drew texA's red in quarter 0.
  CHECK(near(r.q0p1, kRed, kTol));
  // THE CONTRACT: after the swap, the live slot's quarter shows texB's
  // green -- the frame changed with the handle, with no rebuild (case 1
  // asserts the no-rebuild half on the same run shape).
  CHECK(near(r.q1p2, kGreen, kTol));
  CHECK(r.framesDiffer);
}

// =============================================================================
// Case 3 (change kind: layer growth of a static channel) -- WHICH PATH: the
// legitimate rebuild. The QRhiTextureArray IS reallocated (pointer changes,
// layers 1 -> 2) and the drawn frame follows the NEW array -- which is the
// observable proof that the realloc was reported downstream and the consumer
// recreated/rebound its passes. This case is the one the product-side
// negative control (ScenePreprocessorNode.cpp:3402 -> `return false;`) must
// turn red: the realloc would still happen, but the frame would keep
// sampling the destroyed old array.
TEST_CASE(
    "a material texture change that grows the channel array "
    "reallocates it and the frame samples the new array",
    "[gfx][scene][material][texture-array][p1-20]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_array_grow(api);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.snap1.taken);
  REQUIRE(r.snap2.taken);
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);

  INFO("phase1 mid=" << rgba(r.mid1) << " phase2 mid=" << rgba(r.mid2));

  // Phase 1: the single blue source landed in bucket 0 layer 0 and is on
  // screen (the init-fallback white layer was overwritten in place --
  // 1 layer wanted, 1 layer present, no realloc needed for the upload).
  CHECK(near(r.mid1, kBlue, kTol));
  REQUIRE(!r.snap1.bucketArrays.empty());
  REQUIRE(!r.snap2.bucketArrays.empty());
  CHECK(r.snap1.bucketLayers[0] == 1);

  // --- WHICH PATH the change took: the rebuild. Layer growth is the
  // decisive realloc evidence (a 2-layer array can only come from
  // newTextureArray at ScenePreprocessorNode.cpp:3251); the pointer change
  // corroborates it (old and new array coexist within the realloc frame --
  // deleteLater defers destruction -- so the addresses cannot alias).
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(r.snap2.bucketArrays[0] != r.snap1.bucketArrays[0]);
  // Same bucket count: this change kind grows bucket 0 in place, it does not
  // create a second bucket (both sources are kTextureLayerSize/RGBA8/default
  // sampler -- the same (format, size, sampler) tuple).
  CHECK(r.snap2.bucketArrays.size() == r.snap1.bucketArrays.size());

  // --- The rebuild TOOK EFFECT downstream: layer 0 of the NEW array (the
  // first material's yellow) is on screen. A consumer left bound to the
  // deleteLater()'d old array -- the negative-control failure mode -- keeps
  // blue (or garbage / a validation abort) here.
  CHECK(near(r.mid2, kYellow, kTol));
  CHECK(r.framesDiffer);
}

// =============================================================================
// A saved document's shader that names the pool through a per-channel alias
// (baseColorArray<k>) samples the same bucket as materialArray<k>, and
// follows its reallocation.
TEST_CASE(
    "a per-channel texture pool alias samples the shared bucket",
    "[gfx][scene][material][texture-array][P32]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_static_phases(
      api, kFsAliasArr, {makeStaticMaterial(QColor(0, 0, 255, 255), 0xC1)},
      {makeStaticMaterial(QColor(255, 255, 0, 255), 0xC2),
       makeStaticMaterial(QColor(255, 0, 255, 255), 0xC3)});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);
  INFO("phase1 mid=" << rgba(r.mid1) << " phase2 mid=" << rgba(r.mid2));
  CHECK(near(r.mid1, kBlue, kTol));
  CHECK(near(r.mid2, kYellow, kTol));
}

// =============================================================================
// Case 4 -- a layer that survives a growth keeps its content. Phase 2 keeps
// phase 1's material (same source pointer) first and adds a second one, so
// bucket 0 grows 1 -> 2 and is reallocated with the blue source still at
// layer 0. The new array starts empty: the blue has to be uploaded into it
// again. It is, because every rebuild clears the layer maps and registers
// every source afresh, so pendingUploads carries all retained layers.
TEST_CASE(
    "a layer retained across an array growth is re-uploaded into the new array",
    "[gfx][scene][material][texture-array]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto kept = makeStaticMaterial(QColor(0, 0, 255, 255), 0xC1);
  const auto r = run_static_phases(
      api, kFsArr, {kept},
      {kept, makeStaticMaterial(QColor(255, 0, 255, 255), 0xC2)});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);
  REQUIRE(!r.snap1.bucketArrays.empty());
  REQUIRE(!r.snap2.bucketArrays.empty());
  INFO("phase1 mid=" << rgba(r.mid1) << " phase2 mid=" << rgba(r.mid2));

  CHECK(near(r.mid1, kBlue, kTol));
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(r.snap2.bucketArrays[0] != r.snap1.bucketArrays[0]);
  CHECK(near(r.mid2, kBlue, kTol));
}

// =============================================================================
// Case 5 -- every pool array is allocated able to hold and generate a mip
// chain, including bucket 0, which init() seeds before any scene arrives and
// which a one-layer scene then reuses without reallocating.
TEST_CASE(
    "every shared-pool array carries the mip flags, the init seed included",
    "[gfx][scene][material][texture-array][mips]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_static_phases(
      api, kFsArr, {makeStaticMaterial(QColor(0, 0, 255, 255), 0xD1)},
      {makeStaticMaterial(QColor(255, 255, 0, 255), 0xD2),
       makeStaticMaterial(QColor(255, 0, 255, 255), 0xD3)});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(!r.snap1.bucketFlags.empty());
  REQUIRE(!r.snap2.bucketFlags.empty());

  constexpr auto want
      = QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
  // Phase 1 is one layer in bucket 0: the init seed, never reallocated.
  CHECK(r.snap1.bucketLayers[0] == 1);
  CHECK((r.snap1.bucketFlags[0] & want) == want);
  // Phase 2 reallocated it.
  CHECK(r.snap2.bucketLayers[0] == 2);
  for(auto f : r.snap2.bucketFlags)
    CHECK((f & want) == want);
}

// =============================================================================
// Case 6 -- a growth reallocation re-uploads the layers it keeps, and derives
// their mip chains after the upload. Phase 2 keeps phase 1's half-red,
// half-blue texture and adds a second one to the same bucket, so the array is
// reallocated 1 -> 2 and starts empty; the kept texture is uploaded into it
// again. Its last mip is the red/blue average only if the chain is generated
// from that upload, not before it.
TEST_CASE(
    "a growth reallocation regenerates the kept layers' mips after uploading them",
    "[gfx][scene][material][texture-array][mips]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto kept = makeStaticMaterial(
      QColor(255, 0, 0, 255), 0xE1, QColor(0, 0, 255, 255));
  const auto r = run_static_phases(
      api, kFsArrLastMip, {kept},
      {kept, makeStaticMaterial(QColor(255, 0, 255, 255), 0xE2)});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);
  REQUIRE(!r.snap2.bucketArrays.empty());
  INFO("phase1 mid=" << rgba(r.mid1) << " phase2 mid=" << rgba(r.mid2));

  const auto purple = [](std::array<uint8_t, 4> c) {
    return c[0] > 80 && c[0] < 220 && c[1] < 40 && c[2] > 80 && c[2] < 220;
  };
  CHECK(purple(r.mid1));
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(r.snap2.bucketArrays[0] != r.snap1.bucketArrays[0]);
  CHECK(purple(r.mid2));
}

// =============================================================================
// Case 7 -- a texture past the bucket cap is resampled into a compatible
// bucket rather than dropped. Nine base-colour textures of nine distinct sizes
// (1 to 256 px) against kMaxBuckets == 8, with bucket 0 already seeded at
// 1024: seven new buckets fit, and the last two sizes (128 and 256) have none
// of their own. The only bucket agreeing on format, colourspace and sampler
// that is at least as large is bucket 0, so both land there, and the first of
// them -- blue -- is its layer 0, which the probe samples.
TEST_CASE(
    "a texture past the bucket cap is resampled into a compatible bucket",
    "[gfx][scene][material][texture-array][bucket-cap]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  std::vector<ossia::material_component_ptr> many;
  const int sizes[] = {1, 2, 4, 8, 16, 32, 64, 128, 256};
  for(int i = 0; i < 9; ++i)
  {
    const QColor c = sizes[i] == 128 ? QColor(0, 0, 255, 255)
                                     : QColor(255, 0, 255, 255);
    many.push_back(makeStaticMaterial(c, 0xF00 + i, {}, sizes[i]));
  }
  const auto r = run_static_phases(
      api, kFsArr, {makeStaticMaterial(QColor(255, 0, 0, 255), 0xF10)}, many);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  INFO("phase2 mid=" << rgba(r.mid2));

  REQUIRE(r.snap2.bucketLayers.size() == 8);
  int total = 0;
  for(int l : r.snap2.bucketLayers)
    total += l;
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(total == 9);
  CHECK(near(r.mid2, kBlue, kTol));
}

// =============================================================================
// Case 7b -- base colours of more sizes than there are buckets leave one to the
// linear textures. They are registered first; when they took every bucket, a
// normal or metal-rough texture had none of its colourspace and was dropped.
TEST_CASE(
    "base colours of many sizes leave a bucket to the linear textures",
    "[gfx][scene][material][texture-array][bucket-cap]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  std::vector<ossia::material_component_ptr> many;
  const int sizes[] = {1, 2, 4, 8, 16, 32, 64, 128, 256};
  for(int i = 0; i < 9; ++i)
    many.push_back(
        makeStaticMaterial(QColor(255, 0, 255, 255), 0xF20 + i, {}, sizes[i]));
  {
    auto m = std::make_shared<ossia::material_component>(*many.back());
    m->metallic_roughness_texture.source
        = makeStaticMaterial(QColor(0, 128, 0, 255), 0xF30, {}, 32)
              ->base_color_texture.source;
    m->normal_texture.source
        = makeStaticMaterial(QColor(128, 128, 255, 255), 0xF31, {}, 64)
              ->base_color_texture.source;
    many.back() = std::move(m);
  }
  const auto r = run_static_phases(
      api, kFsArr, {makeStaticMaterial(QColor(255, 0, 0, 255), 0xF10)}, many);
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(r.snap2.bucketLayers.size() == 8);
  int colour = 0, linear = 0;
  for(std::size_t i = 0; i < r.snap2.bucketLayers.size(); ++i)
    (r.snap2.bucketFlags[i].testFlag(QRhiTexture::sRGB) ? colour : linear)
        += r.snap2.bucketLayers[i];
  CHECK(colour == 9);
  CHECK(linear == 2);
}

// =============================================================================
// Case 8 -- an AUXILIARY pool texture is sampled through the pool's sampler.
// The declaration names no sampler keys, so its own sampler has no mip
// filter; the pool publishes a trilinear one with the array, and that is the
// one bound. A half-red, half-blue layer then reads its average at the last
// mip, where the declaration's own sampler would read level 0's blue half.
TEST_CASE(
    "an AUXILIARY pool texture is sampled through the pool's sampler",
    "[gfx][scene][material][texture-array][sampler]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = run_static_phases(
      api, kFsArrLastMipUndeclared,
      {makeStaticMaterial(QColor(255, 0, 0, 255), 0xA01, QColor(0, 0, 255, 255))},
      {makeStaticMaterial(QColor(255, 0, 0, 255), 0xA01, QColor(0, 0, 255, 255))});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  INFO("phase2 mid=" << rgba(r.mid2));
  CHECK(r.mid2[0] > 80);
  CHECK(r.mid2[0] < 220);
  CHECK(r.mid2[2] > 80);
  CHECK(r.mid2[2] < 220);
}

// =============================================================================
// Case 9 -- the wrap mode is not part of the bucket key. Two same-size
// textures, one repeat and one clamp-to-edge, share bucket 0 as two layers.
TEST_CASE(
    "textures differing only in wrap mode share a bucket",
    "[gfx][scene][material][texture-array][sampler]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto clamp = withWrap(
      makeStaticMaterial(QColor(255, 0, 255, 255), 0xA11),
      ossia::texture_address_mode::CLAMP_TO_EDGE,
      ossia::texture_address_mode::CLAMP_TO_EDGE);
  const auto r = run_static_phases(
      api, kFsArr, {makeStaticMaterial(QColor(0, 0, 255, 255), 0xA10)},
      {makeStaticMaterial(QColor(0, 0, 255, 255), 0xA10), clamp});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(!r.snap2.bucketLayers.empty());
  CHECK(r.snap2.bucketLayers.size() == 1);
  CHECK(r.snap2.bucketLayers[0] == 2);
}

// =============================================================================
// Case 10 -- the texture's wrap mode reaches the shader in
// scene_material_wrap: clamp-to-edge on S and mirror on T is 1 | 2 << 2 = 9 in
// the base-colour field.
TEST_CASE(
    "a texture's wrap mode is published in scene_material_wrap",
    "[gfx][scene][material][sampler]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto m = withWrap(
      makeStaticMaterial(QColor(0, 0, 255, 255), 0xA21),
      ossia::texture_address_mode::CLAMP_TO_EDGE,
      ossia::texture_address_mode::MIRROR);
  const auto r = run_static_phases(api, kFsWrapTable, {m}, {m});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  INFO("phase2 mid=" << rgba(r.mid2));
  CHECK(int(r.mid2[0]) == 9);
}

// =============================================================================
// Case 10b -- where an extension texture is placed (KHR_texture_transform,
// TEXCOORD_1) reaches the shader, after the wrap modes in the same table; a
// material without any placement has none.
TEST_CASE(
    "an extension texture's placement is published after the wrap modes",
    "[gfx][scene][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto plain = makeStaticMaterial(QColor(0, 0, 255, 255), 0xA31);
  auto placed = std::make_shared<ossia::material_component>(
      *makeStaticMaterial(QColor(0, 255, 0, 255), 0xA32));
  placed->volume.thickness_texture = placed->base_color_texture;
  auto& tr = placed->volume.thickness_texture;
  tr.texcoord_set = 1;
  tr.uv_transform.offset[0] = 0.25f;
  tr.uv_transform.offset[1] = 0.5f;
  tr.uv_transform.scale[0] = 2.f;
  tr.uv_transform.scale[1] = 4.f;
  tr.uv_transform.rotation = 0.75f;

  const auto r = run_static_phases(api, kFsPlacementTable, {plain}, {plain, placed});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid1);
  REQUIRE(r.valid2);
  INFO("plain=" << rgba(r.mid1) << " placed=" << rgba(r.mid2));
  CHECK(int(r.mid1[2]) == 255);
  CHECK(int(r.mid2[0]) == 255);
  CHECK(int(r.mid2[1]) == 255);
  CHECK(int(r.mid2[2]) == 0);
}

// =============================================================================
// Case 11 -- the one declaration that keeps its own sampler over the pool's:
// a depth comparison, which is the shader's intent rather than the texture's.
// Anything else -- wrap, filter, none at all -- defers to the publisher.
TEST_CASE(
    "only a comparison sampler declaration overrides the publisher's",
    "[gfx][sampler]")
{
  isf::sampler_config c;
  CHECK_FALSE(score::gfx::declaresCompare(c));
  c.wrap = "clamp";
  c.filter = "nearest";
  c.mipmap_mode = "linear";
  CHECK_FALSE(score::gfx::declaresCompare(c));
  c.compare = "never";
  CHECK_FALSE(score::gfx::declaresCompare(c));
  c.compare = "LESS_EQUAL";
  CHECK(score::gfx::declaresCompare(c));
  c.compare = "greater";
  CHECK(score::gfx::declaresCompare(c));
}

// =============================================================================
// Case 12 -- a materials change that brings no new texture uploads nothing.
// Phase 2 adds an untextured material with a new identity -- what a text or
// procedural producer does -- so the materials fingerprint changes and the
// pool is rebuilt once; both textures are still there, so the rebuild keeps
// their layers, uploads none, and leaves the array alone.
TEST_CASE(
    "a materials change with no new texture re-uploads nothing",
    "[gfx][scene][material][texture-array]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto a = makeStaticMaterial(QColor(0, 0, 255, 255), 0xC01);
  const auto b = makeStaticMaterial(QColor(255, 0, 255, 255), 0xC02);
  auto plain = std::make_shared<ossia::material_component>();
  plain->stable_id = 0xC03;

  const auto r = run_static_phases(api, kFsArr, {a, b}, {a, b, plain});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(!r.snap1.bucketArrays.empty());
  REQUIRE(!r.snap2.bucketArrays.empty());
  CHECK(r.snap2.rebuilds - r.snap1.rebuilds == 1);
  CHECK(r.snap2.layerUploads - r.snap1.layerUploads == 0);
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(r.snap2.bucketArrays[0] == r.snap1.bucketArrays[0]);
  CHECK(near(r.mid2, kBlue, kTol));
}

// =============================================================================
// Case 13 -- a removed texture's layer is reused. Phase 2 drops the
// first texture and adds a new one: the new one takes the freed layer 0,
// uploading one image and reallocating nothing, and is what layer 0 shows.
TEST_CASE(
    "a new texture reuses a removed texture's layer",
    "[gfx][scene][material][texture-array]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto a = makeStaticMaterial(QColor(0, 0, 255, 255), 0xC11);
  const auto b = makeStaticMaterial(QColor(255, 0, 255, 255), 0xC12);
  const auto e = makeStaticMaterial(QColor(255, 255, 0, 255), 0xC13);

  const auto r = run_static_phases(api, kFsArr, {a, b}, {b, e});
  if(r.skipped)
    SKIP(r.backend + ": " + r.skip_reason);

  INFO("backend=" << r.backend << " error=" << r.error << " mid2=" << rgba(r.mid2));
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(!r.snap1.bucketArrays.empty());
  REQUIRE(!r.snap2.bucketArrays.empty());
  CHECK(r.snap2.rebuilds - r.snap1.rebuilds == 1);
  CHECK(r.snap2.layerUploads - r.snap1.layerUploads == 1);
  CHECK(r.snap2.bucketLayers[0] == 2);
  CHECK(r.snap2.bucketArrays[0] == r.snap1.bucketArrays[0]);
  CHECK(near(r.mid2, kYellow, kTol));
}

// =============================================================================
// Cases 14 to 16 -- more textures of one size than the layers that an array can
// have. A bigger array is out of what the device allows: creating it succeeded,
// and using it lost the device of a desktop GPU.

// Layer 2 of an array of the pool.
constexpr const char* kFsArrBeyond = R"__(/*{
  "DESCRIPTION": "bucket-array probe: layer 2 of the bucket BUCKET.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec2", "NAME": "v_uv" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [
    { "NAME": "materialArrayBUCKET", "TYPE": "image", "ARRAY": true }
  ]
}*/
void main()
{
    isf_FragColor = vec4(texture(materialArrayBUCKET, vec3(v_uv, 2.0)).rgb, 1.0);
}
)__";

// n blue textures of 4x4, but the last one yellow.
std::vector<ossia::material_component_ptr> manyMaterials(int n)
{
  std::vector<ossia::material_component_ptr> mats;
  for(int i = 0; i < n; i++)
    mats.push_back(makeStaticMaterial(
        i == n - 1 ? QColor(255, 255, 0) : QColor(0, 0, 255), 0xD000 + i, {}, 4));
  return mats;
}

// One texture of each of 6 more sizes: with the bucket that is there from the
// start and that of the 4x4 ones, it makes 8, all that the pool can have.
std::vector<ossia::material_component_ptr> otherSizes()
{
  std::vector<ossia::material_component_ptr> mats;
  for(int i = 0; i < 6; i++)
    mats.push_back(makeStaticMaterial(QColor(255, 0, 255), 0xC100 + i, {}, 5 + i));
  return mats;
}

// More would only be slow: no known device is above.
constexpr int kTestedLayers = 4096;

int maxLayersOf(score::gfx::GraphicsApi api, std::string& skip)
{
  const auto r = run_static_phases(
      api, kFsArr, manyMaterials(1), manyMaterials(1));
  if(r.skipped)
    skip = r.backend + ": " + r.skip_reason;
  else if(r.snap1.maxLayers > kTestedLayers)
    skip = r.backend + ": arrays of " + std::to_string(r.snap1.maxLayers) + " layers";
  return r.snap1.maxLayers;
}

TEST_CASE(
    "textures beyond the layers of an array go to another one of their size",
    "[gfx][scene][material][texture-array][limits]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  std::string skip;
  const int most = maxLayersOf(api, skip);
  if(!skip.empty())
    SKIP(skip);

  const auto mats = manyMaterials(most + 3);
  auto more = mats;
  more.push_back(makeStaticMaterial(QColor(255, 0, 255), 0xCC, {}, 4));
  const auto fs = QByteArray(kFsArrBeyond).replace("BUCKET", "2");
  const auto r = run_static_phases(api, fs.constData(), mats, more);
  INFO("backend=" << r.backend << " error=" << r.error << " mid2=" << rgba(r.mid2));
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(r.snap1.bucketLayers.size() == 3);
  CHECK(r.snap1.bucketLayers[1] == most);
  CHECK(r.snap1.bucketLayers[2] == 3);
  CHECK(r.snap1.bucketSizes[2] == QSize(4, 4));
  CHECK(r.snap1.mapped == most + 3);
  // One more texture later: the full array is left alone.
  REQUIRE(r.snap2.bucketLayers.size() == 3);
  CHECK(r.snap2.bucketArrays[1] == r.snap1.bucketArrays[1]);
  CHECK(r.snap2.bucketLayers[2] == 4);
  CHECK(r.snap2.mapped == most + 4);
  CHECK(near(r.mid2, kYellow, kTol));
}

TEST_CASE(
    "without another array, they are resampled into the closest one with room",
    "[gfx][scene][material][texture-array][limits]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  std::string skip;
  const int most = maxLayersOf(api, skip);
  if(!skip.empty())
    SKIP(skip);

  auto mats = otherSizes();
  const auto many = manyMaterials(most + 2);
  mats.insert(mats.end(), many.begin(), many.end());
  const auto fs = QByteArray(kFsArrBeyond).replace("BUCKET", "1");
  const auto r = run_static_phases(api, fs.constData(), mats, mats);
  INFO("backend=" << r.backend << " error=" << r.error << " mid2=" << rgba(r.mid2));
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(r.snap1.bucketLayers.size() == 8);
  CHECK(r.snap1.bucketSizes[1] == QSize(5, 5));
  CHECK(r.snap1.bucketLayers[1] == 3);
  CHECK(r.snap1.bucketLayers[7] == most);
  CHECK(r.snap1.mapped == most + 8);
  CHECK(near(r.mid2, kYellow, kTol));
}

TEST_CASE(
    "without any array with room, they are skipped",
    "[gfx][scene][material][texture-array][limits]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  std::string skip;
  const int most = maxLayersOf(api, skip);
  if(!skip.empty())
    SKIP(skip);

  // Normal maps: they cannot go with the base colours, which are sRGB.
  auto mats = otherSizes();
  for(const auto& m : manyMaterials(most + 2))
  {
    auto normal = std::make_shared<ossia::material_component>(*m);
    std::swap(normal->normal_texture, normal->base_color_texture);
    mats.push_back(std::move(normal));
  }
  const auto r = run_static_phases(api, kFsArr, mats, mats);
  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.valid2);
  REQUIRE(r.snap1.bucketLayers.size() == 8);
  CHECK(r.snap1.bucketLayers[7] == most);
  CHECK(r.snap1.mapped == most + 6);
}
