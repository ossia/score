#include "SceneFromVolume.hpp"

#include <QDebug>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace Threedim::vdb
{
namespace
{
// The inverse of the 3x3 part of a column-major 4x4 matrix, by rows; false
// when it has none.
bool invert_affine(const double* M, double* inv) noexcept
{
  const double a = M[0], b = M[4], c = M[8];
  const double d = M[1], e = M[5], f = M[9];
  const double g = M[2], h = M[6], i = M[10];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if(det == 0.0 || !std::isfinite(det))
    return false;
  const double s = 1.0 / det;
  inv[0] = (e * i - f * h) * s;
  inv[1] = (c * h - b * i) * s;
  inv[2] = (b * f - c * e) * s;
  inv[3] = (f * g - d * i) * s;
  inv[4] = (a * i - c * g) * s;
  inv[5] = (c * d - a * f) * s;
  inv[6] = (d * h - e * g) * s;
  inv[7] = (b * g - a * h) * s;
  inv[8] = (a * e - b * d) * s;
  return true;
}
}

std::shared_ptr<ossia::scene_state>
sceneStateFromVolume(nano_file&& file, std::string_view source_label)
{
  if(file.grids.empty())
    return nullptr;

  // The grid a renderer marches through comes first, and its transform
  // stands for the volume: the scalar grid named density, or without one the
  // first scalar grid that is not a temperature, as the Scene Preprocessor
  // picks it.
  {
    const auto scalar = [](const nano_grid& g) { return g.components == 1; };
    const auto heat = [](const nano_grid& g) {
      return g.name == "temperature" || g.name == "heat" || g.name == "flame"
             || g.name == "flames" || g.name == "emission";
    };
    auto main = std::find_if(file.grids.begin(), file.grids.end(), [&](const nano_grid& g) {
      return scalar(g) && g.name == "density";
    });
    if(main == file.grids.end())
      main = std::find_if(file.grids.begin(), file.grids.end(), [&](const nano_grid& g) {
        return scalar(g) && !heat(g);
      });
    if(main != file.grids.end())
      std::rotate(file.grids.begin(), main, main + 1);
  }

  // A grid with another transform than the first one (a temperature at half
  // the resolution of the density) has its box given in the index space of
  // the first, which is the one of the volume. Its values are still its own:
  // a renderer finds the grid's transform in the grid.
  const double* const ref = file.grids[0].index_to_world;
  double ref_inverse[9];
  const bool ref_invertible = invert_affine(ref, ref_inverse);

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
    if(g.bbox_max[0] >= g.bbox_min[0] && ref_invertible
       && !std::equal(ref, ref + 16, g.index_to_world))
    {
      double lo_ref[3], hi_ref[3];
      std::fill_n(lo_ref, 3, std::numeric_limits<double>::max());
      std::fill_n(hi_ref, 3, std::numeric_limits<double>::lowest());
      const double* M = g.index_to_world;
      for(int corner = 0; corner < 8; corner++)
      {
        const double p[3]{
            double((corner & 1) ? g.bbox_max[0] + 1 : g.bbox_min[0]),
            double((corner & 2) ? g.bbox_max[1] + 1 : g.bbox_min[1]),
            double((corner & 4) ? g.bbox_max[2] + 1 : g.bbox_min[2])};
        double w[3];
        for(int r = 0; r < 3; r++)
          w[r] = M[r] * p[0] + M[4 + r] * p[1] + M[8 + r] * p[2] + M[12 + r];
        for(int r = 0; r < 3; r++)
        {
          const double i = ref_inverse[r * 3] * (w[0] - ref[12])
                           + ref_inverse[r * 3 + 1] * (w[1] - ref[13])
                           + ref_inverse[r * 3 + 2] * (w[2] - ref[14]);
          lo_ref[r] = std::min(lo_ref[r], i);
          hi_ref[r] = std::max(hi_ref[r], i);
        }
      }
      constexpr double reach = 1.0e9;
      for(int r = 0; r < 3; r++)
      {
        out.index_min[r] = int32_t(std::floor(std::clamp(lo_ref[r], -reach, reach)));
        out.index_max[r] = int32_t(std::ceil(std::clamp(hi_ref[r], -reach, reach))) - 1;
      }
    }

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
            double((corner & 1) ? g.bbox_max[0] + 1 : g.bbox_min[0]),
            double((corner & 2) ? g.bbox_max[1] + 1 : g.bbox_min[1]),
            double((corner & 4) ? g.bbox_max[2] + 1 : g.bbox_min[2])};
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
loadVolumeScene(std::string_view bytes, std::string_view filename, bool nano)
{
  nano_file file = nano ? load_nvdb(bytes) : load_vdb(bytes);

  const QString name = QString::fromUtf8(filename.data(), (qsizetype)filename.size());
  if(!file.error.empty())
    qWarning().noquote() << "Asset Loader:" << name << ":" << file.error.c_str();
  for(const std::string& s : file.skipped)
    qWarning().noquote() << "Asset Loader:" << name << ": grid not loaded:" << s.c_str();

  auto slash = filename.find_last_of("/\\");
  return sceneStateFromVolume(
      std::move(file),
      slash == std::string_view::npos ? filename : filename.substr(slash + 1));
}
}
