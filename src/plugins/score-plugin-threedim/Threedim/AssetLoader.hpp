#pragma once
#include <Threedim/MaterialConventions.hpp>
#include <Threedim/TinyObj.hpp>
#include <Threedim/TransformHelper.hpp>
#include <halp/controls.hpp>
#include <halp/file_port.hpp>
#include <halp/meta.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <score_plugin_threedim_export.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class QRhiResourceUpdateBatch;

namespace score::gfx
{
class RenderList;
struct Edge;
}

namespace Threedim
{

// External scene-file parser registry. An addon shipping a format-specific
// parser registers itself here so AssetLoader can dispatch to it without a
// link-time dependency from score-plugin-threedim.
//
// The callback takes the same halp::text_file_view the built-in glTF and FBX
// parsers receive and returns a populated ossia::scene_state, or a null
// shared_ptr on failure or unhandled input. AssetLoader wraps the state with the
// Position / Rotation / Scale controls exactly as for the built-ins.
//
// Extensions match case-insensitively on the suffix after the final '.'. A
// duplicate registration replaces the prior one. Calls are thread-safe.
class SCORE_PLUGIN_THREEDIM_TEST_EXPORT AssetLoaderRegistry
{
public:
  using ParseFn = std::shared_ptr<const ossia::scene_state> (*)(
      const halp::text_file_view&);

  // Register a parser for an extension (without the dot). Safe at
  // static-init time — the underlying storage is a function-local
  // Meyers singleton.
  static void register_parser(std::string_view extension, ParseFn fn);

  // Lookup by lowercased extension. Returns nullptr if no match.
  static ParseFn lookup(std::string_view extension_lower) noexcept;
};

// The parser dispatch of the Asset Loader, for other objects that open the
// same files (Scene Editor). `dispatched` is set when the extension has a
// parser; the result is null when it has none or when the parser refused the
// file. Safe to call from a worker thread. May throw on a file that declares
// more than memory holds.
std::shared_ptr<const ossia::scene_state>
parseAssetFile(const halp::text_file_view& file, bool& dispatched);

// Numbers the loads of one object, for the threads that perform them: a load
// whose number is no longer the latest one is not wanted, and neither is any
// once the object is gone.
class load_counter
{
public:
  using shared = std::shared_ptr<const std::atomic<uint32_t>>;

  load_counter() = default;
  load_counter(const load_counter&) = delete;
  load_counter& operator=(const load_counter&) = delete;
  ~load_counter() { next(); }

  uint32_t next() noexcept
  {
    return m_latest->fetch_add(1, std::memory_order_relaxed) + 1;
  }
  uint32_t latest() const noexcept
  {
    return m_latest->load(std::memory_order_relaxed);
  }
  shared share() const noexcept { return m_latest; }

private:
  std::shared_ptr<std::atomic<uint32_t>> m_latest
      = std::make_shared<std::atomic<uint32_t>>(0);
};

struct loaded_asset
{
  // Null when the file could not be read, or is not wanted any more.
  std::shared_ptr<const ossia::scene_state> scene;
  // What the scene takes in memory.
  uint64_t bytes{};
  // What went wrong, in whole or in part. Empty for a load that was given up.
  std::vector<std::string> problems;
};

// Reads and parses a file, for a worker thread: this takes seconds for a large
// one. The file can be written to or cut short meanwhile. Two threads that ask
// for the same file get the same scene, parsed once; its large buffers are
// freed on a worker thread, whoever lets go of them last. Load `number` is
// given up when `latest`, if any, moves on to another one.
loaded_asset loadAssetFile(
    std::string_view path, uint32_t number = 0,
    const std::atomic<uint32_t>* latest = nullptr);

// Unified 3D asset loader. Accepts .fbx / .gltf / .glb / .obj / .ply / .stl /
// .off / .vdb / .nvdb natively, plus .usd / .usda / .usdc / .usdz when score-addon-academy is
// loaded and has registered its UsdParser.
//
// Dispatch is by file extension:
//   .fbx                 ufbx           (FbxParser's static parser)
//   .gltf / .glb         fastgltf       (GltfParser's static parser)
//   .obj                 tinyobjloader  + sceneStateFromMeshes
//   .ply                 miniply        + sceneStateFromMeshes
//   .stl / .off          vcglib         + sceneStateFromMeshes
//   .vdb / .nvdb         Vdb/           one volume_component of NanoVDB grids
//   .usd*                OpenUSD        (academy UsdParser, optional)
//   others               AssetLoaderRegistry::lookup(ext)
//
// Position / Rotation / Scale controls wrap the loaded scene at a single root
// TRS through TransformHelper::wrapSceneWithTransform.
//
// The geometry-only formats produce a scene with one scene_node per mesh part,
// each holding a mesh_component over a single shared CPU buffer; FBX and glTF
// retain their scene hierarchy of lights, cameras, materials, skeletons and
// animations.
class AssetLoader
{
public:
  halp_meta(name, "Asset Loader")
  halp_meta(category, "Visuals/3D")
  halp_meta(c_name, "asset_loader")
  halp_meta(description, "Load a 3D asset with its scene hierarchy, geometry and available materials and animations.")
  halp_meta(authors, "ossia team, ufbx / fastgltf / tinyobj / miniply / vcglib")
  halp_meta(
      manual_url,
      "https://ossia.io/score-docs/processes/asset-loader.html")
  halp_meta(uuid, "2f6a8c41-7d93-4e5b-b1c8-4e3f9a7d2c5b")

  struct asset_file_view
  {
    std::string_view bytes;
    std::string_view filename;

    asset_file_view() = default;
    asset_file_view(const halp::text_file_view& v) noexcept
        : bytes{v.bytes}
        , filename{v.filename}
    {
    }
  };

  struct ins
  {
    struct asset_t : halp::file_port<"Asset file", asset_file_view>
    {
      halp_meta(
          extensions,
          "3D assets (*.fbx *.gltf *.glb *.obj *.ply *.stl *.off "
          "*.splat *.spz *.vdb *.nvdb "
          "*.usd *.usda *.usdc *.usdz)");
      // The worker opens the volumes: their bytes are not read here.
      static bool reads_contents(std::string_view filename);
      static std::function<void(AssetLoader&)> process(file_type data);
    } asset;

    PositionControl position;
    RotationControl rotation;
    ScaleControl    scale;

    // Stamps every primitive_cloud_component emitted by this asset
    // with `format_id = value` when non-empty. Empty falls back to the
    // parser's autodetection (PLY column sniffing, .splat / .spz
    // hardcoded). Used to route unrecognised PLY columns or addon-
    // produced files through a FlattenedSceneFilterNode in mode 12.
    struct format_override_t : halp::lineedit<"Format override (auto if empty)", "">
    {
      void update(AssetLoader& n) { n.rebuild_format_state(); }
    } format_override;

    // The conventions of the images of the asset, that its file does not tell.
    struct : halp::combobox_t<"Specular texture", SpecularTexture>
    {
      struct range
      {
        std::string_view values[3]{
            "Specular color", "Roughness, metalness (GB)",
            "Occlusion, roughness, metalness (RGB)"};
        int init{0};
      };
      void update(AssetLoader& n) { n.rebuild_materials(); }
    } specular_texture;
    struct : halp::combobox_t<"Normal maps", NormalMapConvention>
    {
      struct range
      {
        std::string_view values[2]{"OpenGL (Y up)", "DirectX (Y down)"};
        int init{0};
      };
      void update(AssetLoader& n) { n.rebuild_materials(); }
    } normal_maps;
  } inputs;

  struct outs
  {
    struct
    {
      halp_meta(name, "Scene");
      ossia::scene_spec scene;
      uint8_t dirty{0};
    } scene_out;
  } outputs;

  void operator()();

  // Volumes are parsed on the worker pool: a .vdb takes seconds to decode
  // and convert, and the file port runs on the render thread. The worker
  // opens the file itself. Loads are numbered: the parse of a file that was
  // replaced stops, and the scene on screen stays until the new one arrives.
  // A volume that cannot be read leaves it too.
  struct worker
  {
    enum
    {
      long_running
    };
    std::function<void(std::string, uint32_t, load_counter::shared)> request;
    static std::function<void(AssetLoader&)> work(
        std::string_view path, uint32_t load, const load_counter::shared& latest = {});
  } worker;

  // Render-thread hooks. init() claims a RawTransform slot for the
  // single root wrapping xform this node emits (TransformHelper's
  // scene-wrapping transform). update() uploads the current TRS.
  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res);
  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge* e);
  void release(score::gfx::RenderList& r);

  // Raw scene as parsed from the file — stable as long as the file
  // doesn't change. The pipeline is:
  //   m_parsed_state         (parser output, never mutated)
  //   ↓ applyMaterialConventions(specular_texture, normal_maps)
  //   m_material_state       (materials changed, or = parsed)
  //   ↓ applyFormatOverride(format_override.value)
  //   m_overridden_state     (format_id rewrites applied, or = parsed)
  //   ↓ wrapSceneWithTransform(position/rotation/scale)
  //   m_wrapped_state        (final, published downstream)
  std::shared_ptr<const ossia::scene_state> m_parsed_state;
  std::shared_ptr<const ossia::scene_state> m_material_state;
  std::shared_ptr<const ossia::scene_state> m_overridden_state;
  std::shared_ptr<const ossia::scene_state> m_wrapped_state;
  std::string m_cached_format_override;
  CachedTRS m_cached_xform;
  int64_t m_version_counter{0};

  // The number of the latest load, whatever its format.
  load_counter m_load;

  // Re-runs applyMaterialConventions from the parsed state, and what follows.
  void rebuild_materials();

  // Re-runs applyFormatOverride from the material state. Triggered by the
  // lineedit's update() callback when the user edits the override
  // field; also called once after parsing.
  void rebuild_format_state();

  // Asks the worker for a volume file.
  void load_volume(std::string path);

  score::gfx::GpuResourceRegistry::Slot raw_transform_slot;
  ossia::gpu_slot_ref m_xform_ref{};

private:
  void rebuild_wrapped_state();
  void set_parsed(std::shared_ptr<const ossia::scene_state> state);
};

}
