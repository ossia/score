#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/TimeValue.hpp>

#include <Clips/Commands/DropContent.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score_plugin_clips_export.h>

#include <vector>

class QMimeData;

namespace Scenario::Command
{
class Macro;
}

namespace Clips::Track
{
class Model;

//! A preset for the track itself rather than for a new clip.
[[nodiscard]] bool isPresetOfTrack(const QMimeData& mime);

//! Files, processes, presets: a clip each, one after the other from `date`.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<TrackClip*>
drop(
    Scenario::Command::Macro& macro, const Model& track, TimeVal date,
    const QMimeData& mime, const Process::DropChooser& choose = {});
SCORE_PLUGIN_CLIPS_EXPORT std::vector<TrackClip*>
drop(
    Scenario::Command::Macro& macro, const Model& track, TimeVal date,
    const std::vector<Dropped>& dropped, const DropPlace& place = {});
//! The same, as an undo step.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<TrackClip*>
drop(
    const Model& track, TimeVal date, const QMimeData& mime,
    const Process::DropChooser& choose = {});
}
