#pragma once
#include <Clips/Launcher/LauncherClip.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <score_plugin_clips_export.h>

#include <functional>
#include <utility>
#include <vector>

namespace Clips
{
class EditBuilder;
namespace Launcher
{
class Model;
}

//! In an order which does not depend on how they were added.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<LauncherClip*> byId(const Launcher::Model&);
//! By row, then by lane
SCORE_PLUGIN_CLIPS_EXPORT void
sortByCell(const Launcher::Model&, std::vector<LauncherClip*>& clips);

//! What goes in the clipboard, in drags and in presets: clips, with the cables
//! between them, their lanes and scenes.
SCORE_PLUGIN_CLIPS_EXPORT void copyCells(JSONReader& r, std::vector<LauncherClip*> clips);

//! What is played in a scene, and the lanes that play on through it
void copyCellsOf(
    JSONReader& r, const Launcher::Model& launcher, const Id<Process::Scene>& scene);
//! A lane with its clips and its ports
SCORE_PLUGIN_CLIPS_EXPORT void
copyLane(JSONReader& r, const Launcher::Model& launcher, const Id<Lane>& lane);
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool isLaneCopy(const rapidjson::Value& copy);
inline constexpr auto laneMimeType = "application/x-score-launcher-lane";

using Cell = std::pair<Id<Lane>, Id<Process::Scene>>;
//! Where the clip at this index of the copy goes, given where it was. Without
//! it, to the same lane and scene.
using CellOf = std::function<Cell(std::size_t, const Cell&)>;
//! Adds clips copied from a launcher or a track, in place of those of the same
//! cells.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<Id<LauncherClip>> loadCells(
    EditBuilder& edit, const Launcher::Model& launcher, const rapidjson::Value& copy,
    const CellOf& where = {}, bool keepIds = false);
}
