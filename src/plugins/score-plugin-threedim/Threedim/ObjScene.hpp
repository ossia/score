#pragma once
#include <ossia/dataflow/geometry_port.hpp>

#include <memory>
#include <string_view>

namespace Threedim
{
//! The scene of a Wavefront OBJ file: a node for each of its shapes, with a
//! primitive for each material the shape uses. Null when there is none.
//!
//! The .mtl files it names and their images are read when their paths are
//! relative to the folder of `path`. A material that is not found is left out: its
//! triangles are drawn with the renderer's default one.
std::shared_ptr<ossia::scene_state>
sceneFromObj(std::string_view bytes, std::string_view path);
}
