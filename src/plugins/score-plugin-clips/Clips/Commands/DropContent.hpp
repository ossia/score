#pragma once
#include <Scenario/Application/Drops/DroppedProcesses.hpp>

#include <score_plugin_clips_export.h>

#include <optional>
#include <vector>

class QObject;

namespace Scenario
{
class IntervalModel;
}
namespace Scenario::Command
{
class Macro;
}

namespace Clips
{
//! What one clip is made of.
using Dropped = Scenario::DroppedProcesses;

//! Files, processes, presets, clips
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool
canDrop(const QMimeData& mime, const score::DocumentContext& ctx);
//! With a menu if several processes could be made of it. Nothing if `receiver` is
//! deleted while the menu is open.
[[nodiscard]] std::vector<Dropped> askDropped(
    const QMimeData& mime, const QObject& receiver, const score::DocumentContext& ctx);
//! Puts it in the content of a clip. False if there was nothing to put.
bool fillContent(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content,
    const Dropped& dropped);
//! What the file says of itself, once `content` is made of it. Nothing for what
//! does not say it.
[[nodiscard]] std::optional<bool>
isLoop(const Scenario::IntervalModel& content, const Dropped& dropped);
}
