#pragma once
#include <Process/ProcessMetadata.hpp>

#include <score/plugins/UuidKey.hpp>

#include <QString>

namespace Dataset
{
class ProcessModel;
}

PROCESS_METADATA(
    , Dataset::ProcessModel, "78083958-aa7c-4b96-918e-0815e7b3096a", "Dataset",
    "Dataset", Process::ProcessCategory::MediaSource, "Control/Files",
    "Plays the rows of a data file (CSV, JSON, NPY) on the timeline", "ossia score",
    (QStringList{"Data", "CSV", "JSON", "Table", "Time series"}),
    (std::vector<Process::PortType>{
        Process::PortType::Message, Process::PortType::Message,
        Process::PortType::Message}),
    {std::vector<Process::PortType>{Process::PortType::Message}}, QUrl{},
    Process::ProcessFlags::SupportsTemporal | Process::ProcessFlags::DynamicPorts
        | Process::ProcessFlags::ExternalUIAvailable
        | Process::ProcessFlags::ExternalUIEmbeddable)
