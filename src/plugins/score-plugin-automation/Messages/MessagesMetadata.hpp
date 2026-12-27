#pragma once
#include <Process/ProcessMetadata.hpp>

#include <score/plugins/UuidKey.hpp>

#include <QString>

#include <score_plugin_automation_export.h>

namespace Messages
{
class ProcessModel;
}

PROCESS_METADATA(
    SCORE_PLUGIN_AUTOMATION_EXPORT, Messages::ProcessModel,
    "6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b", "Messages", "Messages",
    Process::ProcessCategory::Automation, "Automations",
    "Messages to any address, each at its date: the content of states, without the "
    "states.",
    "ossia score", (QStringList{"Message", "State", "Cue", "Automation"}),
    {std::vector<Process::PortType>{}}, {std::vector<Process::PortType>{}},
    QUrl("https://ossia.io/score-docs/processes/messages.html#messages"),
    Process::ProcessFlags::SupportsTemporal | Process::ProcessFlags::PutInNewSlot)
