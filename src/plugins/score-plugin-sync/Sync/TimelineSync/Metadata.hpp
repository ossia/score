#pragma once
#include <Process/ProcessMetadata.hpp>

namespace Sync::TimelineSync
{
class Model;
}

PROCESS_METADATA(
    , Sync::TimelineSync::Model, "d25e0a9f-6db1-4ae2-9e0b-8f0a2b4c6d91", "TimelineSync",
    "Timeline Sync", Process::ProcessCategory::Other, "Timing",
    "Binds the interval to a sync endpoint: follow its clock, or send the "
    "interval's position and tempo to it",
    "ossia score", (QStringList{"MTC", "LTC", "timecode", "chase", "Link", "clock"}),
    {}, {}, QUrl("https://ossia.io/score-docs/processes/timeline-sync.html"),
    Process::ProcessFlags::SupportsTemporal | Process::ProcessFlags::PutInNewSlot
        | Process::ProcessFlags::ClockFollower)

UNDO_NAME_METADATA(EMPTY_MACRO, Sync::TimelineSync::Model, "Timeline Sync")
