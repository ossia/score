#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Gfx::SceneEditor
{
class Model;
}

PROCESS_METADATA(
    , Gfx::SceneEditor::Model, "5c1b2f0e-7a44-4d0b-9e3a-2f6d81c47b9a",
    "sceneeditor",
    "Scene Editor",
    Process::ProcessCategory::Visual,
    "Visuals/3D/Scene",
    "Place primitives, lights and cameras in a 3D view; outputs them as a scene",
    "ossia team",
    (QStringList{"gfx", "scene", "editor", "3d", "light", "camera", "gizmo"}),
    {},
    {std::vector<Process::PortType>{Process::PortType::Geometry}},
    QUrl{},
    Process::ProcessFlags::SupportsAll | Process::ProcessFlags::ExternalUIAvailable
        | Process::ProcessFlags::ExternalUIEmbeddable
)
