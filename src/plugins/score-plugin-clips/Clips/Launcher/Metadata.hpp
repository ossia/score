#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Clips::Launcher
{
class Model;
}

PROCESS_METADATA(
    , Clips::Launcher::Model, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58",
    "Launcher",                          // Internal name
    "Clip launcher",                     // Pretty name
    Process::ProcessCategory::Structure, // Category
    "Structure",                         // Category
    "Clips launched by hand, by scenes, by notes, by any address", // Description
    "ossia score",                                       // Author
    (QStringList{"clip", "scene", "session", "live"}),   // Tags
    (std::vector<Process::PortType>{
        Process::PortType::Message, Process::PortType::Midi}), // Inputs
    {std::vector<Process::PortType>{}}, // Outputs: with its clips
    QUrl(""),                           // Documentation link
    Process::ProcessFlags::SupportsTemporal | Process::ProcessFlags::PutInNewSlot
        | Process::ProcessFlags::ItemRequiresUniqueFocus
        | Process::ProcessFlags::NoTimeAxis)
