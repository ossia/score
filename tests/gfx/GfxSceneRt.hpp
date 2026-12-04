#pragma once
// What the tests of the scene's acceleration structure share: meshes as the
// loaders publish them (CPU buffers, one buffer per attribute, a stable id, a
// material), scenes made of placed meshes and a camera, and where to look at
// what the Scene Preprocessor published and built.
#include "GfxRaytraceNode.hpp"
#include "GfxSceneSource.hpp"

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>
#include <Gfx/Graph/SceneTlasRequest.hpp>

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRenderList.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#endif

#include <score/gfx/Vulkan.hpp>

#if QT_HAS_VULKAN
#include <QVulkanInstance>
#endif

#include <map>
#include <optional>

namespace score::test::gfx::srt
{
using namespace score::test::gfx::rtn;

// -----------------------------------------------------------------------------
// "No validation message" only says something when the layer listens.

/// Whether the Khronos validation layer is loaded in the process's Vulkan
/// instance (SCORE_GPU_VALIDATION, and the layer installed). The instance
/// outlives the pipelines, so this can be asked after a run.
inline bool validationLayerLoaded()
{
#if QT_HAS_VULKAN
  if(auto* inst = score::gfx::staticVulkanInstance(/*create=*/false))
    return inst->isValid()
           && inst->layers().contains(QByteArrayLiteral("VK_LAYER_KHRONOS_validation"));
#endif
  return false;
}

/// For a case that is only about validation messages: skipped, instead of
/// passing on silence, when nothing could have spoken.
inline void requireValidationLayer()
{
  if(!validationLayerLoaded())
    SKIP("VK_LAYER_KHRONOS_validation is not loaded in this run (SCORE_GPU_VALIDATION=2 "
         "with the Vulkan SDK's layer installed): no message would mean nothing");
}

/// For the validation check at the end of a case about something else: made
/// when the layer is loaded, and said not to have been made otherwise.
inline void checkNoValidationMessage(const std::vector<std::string>& validation)
{
  if(!validationLayerLoaded())
  {
    WARN("validation messages not checked: VK_LAYER_KHRONOS_validation is not loaded");
    return;
  }
  for(const auto& m : validation)
    UNSCOPED_INFO(m);
  CHECK(validation.empty());
}

// -----------------------------------------------------------------------------
// Meshes.

struct MeshData
{
  std::vector<float> positions; // 3 per vertex
  std::vector<float> normals;   // 3 per vertex, or empty
  std::vector<float> uvs;       // 2 per vertex, or empty
  std::vector<uint32_t> joints; // 4 per vertex, or empty
  std::vector<float> weights;   // 4 per vertex, or empty
  std::vector<uint32_t> indices;

  int vertexCount() const noexcept { return int(positions.size() / 3); }
};

/// A rectangle of the plane z = 0 of its own space, facing +z (counter
/// clockwise seen from +z), four vertices and six indices. `uvScale` and
/// `normal` only make the attributes of two meshes differ.
inline MeshData quad(
    float hw, float hh, float uvScale = 1.f, std::array<float, 3> normal = {0, 0, 1})
{
  MeshData m;
  m.positions = {-hw, -hh, 0, hw, -hh, 0, hw, hh, 0, -hw, hh, 0};
  for(int i = 0; i < 4; i++)
    m.normals.insert(m.normals.end(), normal.begin(), normal.end());
  m.uvs = {0, 0, uvScale, 0, uvScale, uvScale, 0, uvScale};
  m.indices = {0, 1, 2, 0, 2, 3};
  return m;
}

/// One triangle around the origin of its own space, facing +z.
inline MeshData triangle(float r)
{
  MeshData m;
  m.positions = {-r, -r, 0, r, -r, 0, 0, r, 0};
  m.normals = {0.6f, 0, 0.8f, 0, 0.6f, 0.8f, 0, 0, 1};
  m.uvs = {0.25f, 0.125f, 0.75f, 0.125f, 0.5f, 0.875f};
  m.indices = {0, 1, 2};
  return m;
}

inline ossia::mesh_component_ptr makeMesh(
    const MeshData& d, uint64_t stableId, ossia::material_component_ptr material,
    ossia::skeleton_component_ptr skin = {})
{
  const auto resource = [](const void* data, int64_t bytes, ossia::buffer_data::usage usage) {
    std::shared_ptr<void> copy(new char[bytes], std::default_delete<char[]>());
    std::memcpy(copy.get(), data, std::size_t(bytes));
    auto res = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = copy;
    bd.byte_size = bytes;
    bd.usage_hint = usage;
    res->resource = bd;
    res->dirty_index = 1;
    return res;
  };

  ossia::mesh_primitive prim;
  const auto attribute = [&](const auto& data, ossia::attribute_semantic sem,
                             ossia::vertex_format format, uint32_t stride) {
    if(data.empty())
      return;
    ossia::vertex_attribute a;
    a.semantic = sem;
    a.format = format;
    a.buffer_index = uint32_t(prim.vertex_buffers.size());
    a.byte_offset = 0;
    a.byte_stride = stride;
    a.rate = ossia::vertex_attribute::input_rate::per_vertex;
    prim.attributes.push_back(a);
    prim.vertex_buffers.push_back(resource(
        data.data(), int64_t(data.size() * 4), ossia::buffer_data::usage::vertex_buffer));
  };
  attribute(
      d.positions, ossia::attribute_semantic::position, ossia::vertex_format::float3, 12);
  attribute(d.normals, ossia::attribute_semantic::normal, ossia::vertex_format::float3, 12);
  attribute(d.uvs, ossia::attribute_semantic::texcoord0, ossia::vertex_format::float2, 8);
  attribute(d.joints, ossia::attribute_semantic::joints0, ossia::vertex_format::uint32x4, 16);
  attribute(d.weights, ossia::attribute_semantic::weights0, ossia::vertex_format::float4, 16);
  if(!d.indices.empty())
  {
    prim.index_buffer = resource(
        d.indices.data(), int64_t(d.indices.size() * sizeof(uint32_t)),
        ossia::buffer_data::usage::index_buffer);
    prim.index_type = ossia::index_format::uint32;
    prim.index_count = uint32_t(d.indices.size());
  }
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = uint32_t(d.vertexCount());
  prim.bounds = ossia::compute_aabb_from_positions(d.positions.data(), d.vertexCount());
  prim.stable_id = stableId;
  prim.material = std::move(material);

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->skin = std::move(skin);
  mesh->dirty_index = 1;
  return mesh;
}

inline std::shared_ptr<ossia::material_component> makeMaterial(uint64_t stableId)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = stableId;
  return m;
}

// -----------------------------------------------------------------------------
// Scenes.

inline ossia::scene_node_ptr placed(
    uint64_t id, std::array<float, 3> at, ossia::scene_payload what,
    std::array<float, 3> scale = {1, 1, 1}, std::array<float, 4> rotation = {0, 0, 0, 1})
{
  ossia::scene_transform tr;
  std::copy(at.begin(), at.end(), tr.translation);
  std::copy(scale.begin(), scale.end(), tr.scale);
  std::copy(rotation.begin(), rotation.end(), tr.rotation);
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(std::move(what));
  auto node = std::make_shared<ossia::scene_node>();
  node->id = ossia::scene_node_id{id};
  node->children = std::move(children);
  return node;
}

/// A half turn about the y axis: what faced +z faces -z.
inline constexpr std::array<float, 4> kTurnedAway{0, 1, 0, 0};

struct Placement
{
  ossia::mesh_component_ptr mesh;
  std::array<float, 3> at{};
  std::array<float, 3> scale{1, 1, 1};
  std::array<float, 4> rotation{0, 0, 0, 1}; // quaternion x, y, z, w
  // Set instead of `mesh`: an instance group.
  ossia::instance_component_ptr instances{};
};

/// `count` instances of `prototype`, all at the group's own place: what an
/// Instancer publishes, with its per-instance translations (zero here) in a
/// buffer.
inline ossia::instance_component_ptr
instanceGroup(ossia::mesh_component_ptr prototype, uint32_t count)
{
  auto inst = std::make_shared<ossia::instance_component>();
  inst->prototype = std::move(prototype);
  inst->instance_count = count;
  inst->transform_type = ossia::instance_component::transform_format::translation;
  inst->instance_transforms
      = scene::cpu_buffer(std::vector<float>(3 * count, 0.f), ossia::buffer_data::usage::storage_buffer);
  inst->dirty_index = 1;
  return inst;
}

/// The placed meshes, in order (one draw each), and a 45 degree camera five
/// units in front of the origin looking down -z: it sees x and y in
/// [-2.07, 2.07] of the plane z = 0, so world (x, y) is pixel
/// (W/2 + W/4.14 x, H/2 - H/4.14 y) of a W x H image.
inline std::shared_ptr<ossia::scene_state> makeScene(
    const std::vector<Placement>& placements,
    const std::vector<ossia::material_component_ptr>& materials, int64_t version)
{
  static const auto camera = std::make_shared<ossia::camera_component>();
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  uint64_t id = 0x100;
  for(const auto& pl : placements)
  {
    if(pl.instances)
      roots->push_back(placed(++id, pl.at, pl.instances, pl.scale, pl.rotation));
    else
      roots->push_back(placed(++id, pl.at, pl.mesh, pl.scale, pl.rotation));
  }
  roots->push_back(placed(0x1FF, {0.f, 0.f, 5.f}, camera));
  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = ossia::scene_node_id{0x1FF};
  st->roots = std::move(roots);
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(materials);
  st->version = version;
  st->dirty_index = version;
  return st;
}

/// The pixel of a W x H picture of makeScene()'s camera where the point
/// (x, y) of the plane z = 0 is.
inline std::array<int, 2> scenePixel(int w, int h, double x, double y)
{
  constexpr double half = 2.0710678; // 5 tan(22.5 degrees)
  return {int(std::floor(w * 0.5 + w * 0.5 * x / half)),
          int(std::floor(h * 0.5 - h * 0.5 * y / half))};
}

inline RGBA at(const ReadbackImage& img, double x, double y)
{
  const auto px = scenePixel(img.width, img.height, x, y);
  return pixel(img, px[0], px[1]);
}

/// Saves `img` as <SCORE_RTS_DUMP>/<name>.png when that variable names a
/// directory: to look at what a failing comparison compared.
inline void dump(const ReadbackImage& img, const std::string& name)
{
  const QString dir = qEnvironmentVariable("SCORE_RTS_DUMP");
  if(dir.isEmpty() || !img.valid())
    return;
  QImage out(img.width, img.height, QImage::Format_RGBA8888);
  for(int y = 0; y < img.height; y++)
    for(int x = 0; x < img.width; x++)
    {
      const auto p = img.at(x, y);
      out.setPixelColor(x, y, QColor(p[0], p[1], p[2], p[3]));
    }
  out.save(dir + QStringLiteral("/") + QString::fromStdString(name) + QStringLiteral(".png"));
}

// -----------------------------------------------------------------------------
// What was published and built.

/// The renderer of `n` in whichever render list has one, and that list.
inline std::pair<score::gfx::RenderList*, score::gfx::NodeRenderer*>
rendererOf(score::gfx::Node& n)
{
  for(auto& [rl, r] : n.renderedNodes)
    if(rl && r)
      return {rl, r};
  return {nullptr, nullptr};
}

/// The first mesh of the geometry `n`'s renderer last received.
inline const ossia::geometry* receivedGeometry(score::gfx::Node& n)
{
  auto [rl, r] = rendererOf(n);
  if(!r || !r->geometry.meshes || r->geometry.meshes->meshes.empty())
    return nullptr;
  return &r->geometry.meshes->meshes[0];
}

inline score::gfx::GpuResourceRegistry::RtSceneStats sceneStats(score::gfx::Node& n)
{
  auto [rl, r] = rendererOf(n);
  return rl ? rl->registry().rtSceneStats() : score::gfx::GpuResourceRegistry::RtSceneStats{};
}

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
/// The structure called `scene_tlas` the geometry `n` received carries, for
/// any profile.
inline std::shared_ptr<score::gfx::RtPublishedTlas> publishedTlas(score::gfx::Node& n)
{
  const auto* g = receivedGeometry(n);
  if(!g)
    return {};
  const auto* as = g->find_auxiliary_acceleration_structure("scene_tlas");
  if(!as)
    return {};
  return std::static_pointer_cast<score::gfx::RtPublishedTlas>(as->handle);
}
#endif

// -----------------------------------------------------------------------------
// What the Scene Preprocessor says, between start() and stop().

struct PreprocessorMessages
{
  static inline std::mutex mutex;
  static inline std::vector<std::string> messages;
  static inline QtMessageHandler previous{};

  static void handler(QtMsgType t, const QMessageLogContext& c, const QString& m)
  {
    if(m.contains(QLatin1String("Scene Preprocessor")))
    {
      std::lock_guard lock{mutex};
      messages.push_back(m.toStdString());
    }
    if(previous)
      previous(t, c, m);
  }
  static void start()
  {
    {
      std::lock_guard lock{mutex};
      messages.clear();
    }
    previous = qInstallMessageHandler(&PreprocessorMessages::handler);
  }
  static void stop() { qInstallMessageHandler(previous); }
  static std::vector<std::string> all()
  {
    std::lock_guard lock{mutex};
    return messages;
  }
};

/// Captures from here to the end of the scope. Declared inside the
/// application (which installs a message handler of its own when it starts)
/// and before the pipeline, so that it outlives the device.
template <typename Capture>
struct Capturing
{
  Capturing() { Capture::start(); }
  ~Capturing() { Capture::stop(); }
  Capturing(const Capturing&) = delete;
  Capturing& operator=(const Capturing&) = delete;
};

// -----------------------------------------------------------------------------
// Numbers through an 8-bit picture: a shader writes a 32-bit word as two
// pixels, bytes 0 to 2 in the rgb of the first and byte 3 in the red of the
// second, alpha 255.

inline uint32_t word(const ReadbackImage& img, int index, int row)
{
  const RGBA a = pixel(img, 2 * index, row);
  const RGBA b = pixel(img, 2 * index + 1, row);
  return uint32_t(a[0]) | (uint32_t(a[1]) << 8) | (uint32_t(a[2]) << 16)
         | (uint32_t(b[0]) << 24);
}

inline float wordAsFloat(const ReadbackImage& img, int index, int row)
{
  const uint32_t w = word(img, index, row);
  float f;
  std::memcpy(&f, &w, 4);
  return f;
}
}
