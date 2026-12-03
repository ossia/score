#pragma once
#include <Threedim/Vdb/NanoVdb.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Threedim::vdb
{
// A scene with one node holding the grids of a file as one volume_component.
// Returns null when there is no grid.
std::shared_ptr<ossia::scene_state>
sceneStateFromVolume(nano_file&& file, std::string_view source_label);

// Loads a .vdb (`nano` false) or .nvdb file into such a scene. What was
// skipped or went wrong is added to `problems`, or logged without it.
std::shared_ptr<ossia::scene_state> loadVolumeScene(
    std::string_view bytes, std::string_view filename, bool nano, const limits& lim = {},
    std::vector<std::string>* problems = nullptr);
}
