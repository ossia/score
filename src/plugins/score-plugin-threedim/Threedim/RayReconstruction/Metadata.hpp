#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Gfx::RayReconstruction
{
class Model;
}

PROCESS_METADATA(
    , Gfx::RayReconstruction::Model, "5d1c6c0b-3a0e-4f0e-9a55-2f9f1d2b7c41",
    "RayReconstruction",                  // Internal name
    "Ray Reconstruction (DLSS)",          // Pretty name
    Process::ProcessCategory::Visual,     // Category
    "Visuals/3D",                         // Category
    "Denoises the one-sample picture of a path tracer with NVIDIA DLSS Ray "
    "Reconstruction (NVIDIA RTX GPUs)",   // Description
    "ossia team",                         // Author
    (QStringList{"gfx", "raytracing", "denoise", "3d"}), // Tags
    {},                                   // Inputs
    {},                                   // Outputs
    QUrl{},                               // Doc url
    Process::ProcessFlags::SupportsAll | Process::ProcessFlags::ControlSurface // Flags
)
