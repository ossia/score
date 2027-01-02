#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Clips::Track
{
class Model;
}

PROCESS_METADATA(
    , Clips::Track::Model, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2",
    "Track",                             // Internal name
    "Track",                             // Pretty name
    Process::ProcessCategory::Structure, // Category
    "Structure",                         // Category
    "Clips placed in time, free to overlap", // Description
    "ossia score",                       // Author
    (QStringList{"clip", "sequencer", "arrangement"}), // Tags
    {},                                  // Inputs
    {std::vector<Process::PortType>{}},  // Outputs: with its clips
    QUrl(""),                            // Documentation link
    Process::ProcessFlags::SupportsTemporal | Process::ProcessFlags::PutInNewSlot
        | Process::ProcessFlags::ItemRequiresUniqueFocus
        | Process::ProcessFlags::KeepsColor)
