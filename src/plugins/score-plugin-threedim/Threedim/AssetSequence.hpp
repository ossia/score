#pragma once
#include <Threedim/AssetLoader.hpp>
#include <Threedim/AssetSequenceFiles.hpp>
#include <Threedim/AssetSequencePolicy.hpp>
#include <Threedim/TransformHelper.hpp>
#include <halp/controls.hpp>
#include <halp/file_port.hpp>
#include <halp/meta.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Threedim
{
// Plays a sequence of 3D asset files, one file per frame, the way the video
// reader plays an image sequence: the frame shown follows the time of the
// process on the timeline. Any format the Asset Loader opens: OpenVDB and
// NanoVDB volumes, PLY point clouds, meshes and splats, OBJ...
//
// Frames are parsed on the worker pool, a few at a time: the one to show and
// `Read ahead` after it in the direction of playback, kept until playback
// has passed them and within `Cache size`. When the files take longer to
// parse than their time on screen, frames are skipped, and the latest one
// that is ready is shown: see sequence_schedule, which decides.
class AssetSequence
{
public:
  halp_meta(name, "Asset Sequence")
  halp_meta(category, "Visuals/3D")
  halp_meta(c_name, "asset_sequence")
  halp_meta(description, "Play a numbered sequence of 3D asset files (volumes, point clouds, meshes), one file per frame, along the timeline.")
  halp_meta(authors, "ossia team")
  halp_meta(manual_url, "")
  halp_meta(uuid, "bc22a9c6-a166-4bc2-84b8-7bda9bee08f6")

  struct ins
  {
    struct file_t : halp::file_port<"File of the sequence", AssetLoader::asset_file_view>
    {
      halp_meta(
          extensions,
          "3D asset sequences (*.vdb *.nvdb *.ply *.obj *.stl *.off *.splat *.spz "
          "*.gltf *.glb *.fbx)");
      static std::function<void(AssetSequence&)> process(file_type data);
    } file;

    halp::hslider_f32<"Frame rate", halp::range{1., 120., 24.}> rate;
    halp::toggle<"Loop", halp::toggle_setup{.init = true}> loop;
    halp::spinbox_i32<"Start frame", halp::irange{0, 100000, 0}> start;
    halp::spinbox_i32<"Read ahead", halp::irange{0, 32, 4}> ahead;

    PositionControl position;
    RotationControl rotation;
    ScaleControl scale;

    struct format_override_t : halp::lineedit<"Format override (auto if empty)", "">
    {
      void update(AssetSequence& n) { n.show(n.m_shown_state); }
    } format_override;

    // Most memory the parsed frames take, the one on screen and the next
    // one apart.
    halp::spinbox_i32<"Cache size (MB)", halp::irange{16, 262144, 2048}> memory;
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

  // Seconds since the start of the process on the timeline, set by the
  // host before each run.
  double process_time{};

  void operator()();

  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res);
  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge* e);
  void release(score::gfx::RenderList& r);

  // Two jobs: with a frame, parse that file of the sequence; with `list`
  // for a frame, find the files of the sequence `path` belongs to.
  struct worker
  {
    static constexpr int list = -1;
    std::function<void(std::string, int, uint32_t)> request;
    static std::function<void(AssetSequence&)>
    work(std::string_view path, int frame, uint32_t generation);
  } worker;

  // The file the sequence was found from, the sequence, and what is parsed,
  // kept and shown of it. `m_generation` tells the results of another
  // sequence apart.
  std::string m_filename;
  std::vector<std::string> m_files;
  sequence_schedule<std::shared_ptr<const ossia::scene_state>> m_schedule;
  uint32_t m_generation{};
  int m_shown{-1};

  // As in the Asset Loader: parsed, with the format override, with the
  // transform.
  std::shared_ptr<const ossia::scene_state> m_shown_state;
  std::shared_ptr<const ossia::scene_state> m_overridden_state;
  std::shared_ptr<const ossia::scene_state> m_wrapped_state;
  CachedTRS m_cached_xform;
  int64_t m_version_counter{0};

  score::gfx::GpuResourceRegistry::Slot raw_transform_slot;
  ossia::gpu_slot_ref m_xform_ref{};

  void open(std::string filename);
  void post(std::string path, int frame);
  void show(std::shared_ptr<const ossia::scene_state> parsed);
};
}
