#include "SceneFromVolume.hpp"

#include <QDebug>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace Threedim::vdb
{
std::shared_ptr<ossia::scene_state>
sceneStateFromVolume(nano_file&& file, std::string_view source_label)
{
  if(file.grids.empty())
    return nullptr;

  // Every grid of the file, in the order of the file, each with its name,
  // its own transform and its own box: which one is a density or a
  // temperature is for the shader that reads them to say.
  auto volume = std::make_shared<ossia::volume_component>();
  float lo[3], hi[3];
  std::fill_n(lo, 3, std::numeric_limits<float>::max());
  std::fill_n(hi, 3, std::numeric_limits<float>::lowest());

  for(nano_grid& g : file.grids)
  {
    ossia::volume_grid out;
    out.name = g.name;
    out.type = g.components == 3 ? ossia::volume_grid::value_type::vector_float
                                 : ossia::volume_grid::value_type::scalar_float;
    out.cls = static_cast<ossia::volume_grid::grid_class>(g.cls);
    std::copy_n(g.bbox_min, 3, out.index_min);
    std::copy_n(g.bbox_max, 3, out.index_max);
    for(int i = 0; i < 16; i++)
      out.index_to_local[i] = float(g.index_to_world[i]);

    auto res = std::make_shared<ossia::buffer_resource>();
    res->resource = ossia::buffer_data{
        .data = g.data,
        .byte_size = (int64_t)g.byte_size,
        .usage_hint = ossia::buffer_data::usage::storage_buffer};
    // One identity per grid ever loaded: the address of a freed grid can be
    // that of the next one.
    static std::atomic<uint64_t> next_identity{1};
    res->content_hash = next_identity.fetch_add(1, std::memory_order_relaxed);
    res->dirty_index = 1;
    out.data = std::move(res);

    // The corners of the box of active voxels, in the space of the file.
    if(g.bbox_max[0] >= g.bbox_min[0])
    {
      const double* M = g.index_to_world;
      for(int corner = 0; corner < 8; corner++)
      {
        const double p[3]{
            (corner & 1) ? double(g.bbox_max[0]) + 1. : double(g.bbox_min[0]),
            (corner & 2) ? double(g.bbox_max[1]) + 1. : double(g.bbox_min[1]),
            (corner & 4) ? double(g.bbox_max[2]) + 1. : double(g.bbox_min[2])};
        for(int r = 0; r < 3; r++)
        {
          const float w = float(M[r] * p[0] + M[4 + r] * p[1] + M[8 + r] * p[2] + M[12 + r]);
          lo[r] = std::min(lo[r], w);
          hi[r] = std::max(hi[r], w);
        }
      }
    }
    volume->grids.push_back(std::move(out));
  }

  for(int i = 0; i < 16; i++)
    volume->index_to_local[i] = float(file.grids[0].index_to_world[i]);
  if(lo[0] <= hi[0])
  {
    std::copy_n(lo, 3, volume->bounds_min);
    std::copy_n(hi, 3, volume->bounds_max);
  }
  volume->dirty_index = 1;

  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::volume_component_ptr{volume});

  auto node = std::make_shared<ossia::scene_node>();
  node->id.value = (uint64_t)(uintptr_t)volume.get();
  node->name = source_label.empty() ? std::string("volume") : std::string(source_label);
  node->children = std::move(children);

  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(node));

  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::move(roots);
  state->version = 1;
  state->dirty_index = 1;
  return state;
}

std::shared_ptr<ossia::scene_state>
loadVolumeScene(
    std::string_view bytes, std::string_view filename, bool nano, const limits& lim,
    std::vector<std::string>* problems)
{
  nano_file file = nano ? load_nvdb(bytes, lim) : load_vdb(bytes, lim);

  const auto report = [&](std::string what) {
    if(problems)
      problems->push_back(std::move(what));
    else
      qWarning().noquote() << "Asset Loader:"
                           << QString::fromUtf8(filename.data(), (qsizetype)filename.size())
                           << ":" << what.c_str();
  };
  if(!file.error.empty())
    report(std::move(file.error));
  for(const std::string& s : file.skipped)
    report("grid not loaded: " + s);

  auto slash = filename.find_last_of("/\\");
  return sceneStateFromVolume(
      std::move(file),
      slash == std::string_view::npos ? filename : filename.substr(slash + 1));
}
}
