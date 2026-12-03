#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Gfx::RaytracePipeline
{
class Model;
}

PROCESS_METADATA(
    , Gfx::RaytracePipeline::Model, "d331ecb5-2226-4167-92b6-6008fb7f6fa0",
    "RaytracePipeline",                                      // Internal name
    "Ray Tracing Pipeline",                                  // Pretty name
    Process::ProcessCategory::Visual,                        // Category
    "Visuals/Render",                                        // Category
    "Generic shader-based ray tracing pipeline. "
    "Needs the Vulkan graphics API and a GPU with ray tracing.", // Description
    "ossia team",                                            // Author
    (QStringList{"gfx", "3d", "rendering", "ray tracing"}),  // Tags
    {},                                                      // Inputs
    {},                                                      // Outputs
    QUrl{},                                                  // Doc url
    Process::ProcessFlags::SupportsAll | Process::ProcessFlags::ControlSurface
        | Process::ProcessFlags::ScriptEditingSupported // Flags
)
