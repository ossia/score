#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <Clips/Commands/DropContent.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/hash_map.hpp>

#include <score_plugin_clips_export.h>

#include <cstdint>
#include <memory>
#include <vector>

class QMimeData;

namespace Scenario::Command
{
class AddScene;
class Macro;
}

namespace Clips::Launcher
{
using CellIds = std::vector<Id<LauncherClip>>;
using CellClips = std::vector<const LauncherClip*>;

//! What an edit does in a launcher, before it is a command
//! @{

//! What has the same cell as this one is removed.
SCORE_PLUGIN_CLIPS_EXPORT void
freeCell(EditBuilder& edit, const Model& launcher, const Id<LauncherClip>& id);

//! At `index`, or at the end for -1
SCORE_PLUGIN_CLIPS_EXPORT Id<Lane>
addLane(EditBuilder& edit, const Model& launcher, int index = -1, QString name = {});
//! With its clips
SCORE_PLUGIN_CLIPS_EXPORT void
removeLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane);
SCORE_PLUGIN_CLIPS_EXPORT void
moveLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane, int index);
//! With its clips, next to it
SCORE_PLUGIN_CLIPS_EXPORT Id<Lane>
duplicateLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane);
SCORE_PLUGIN_CLIPS_EXPORT void changeLane(
    EditBuilder& edit, const Model& launcher, const Id<Lane>& lane,
    const std::function<void(Lane&)>& change);
//! Whether the lane plays on when a scene for which it has no clip starts
SCORE_PLUGIN_CLIPS_EXPORT void keepPlaying(
    EditBuilder& edit, const Model& launcher, const Id<Lane>& lane,
    const Id<Process::Scene>& scene, bool keep);
//! @}

//! Indices in lanes() and rows(). What is past them does not exist yet.
struct CellIndex
{
  int lane{-1};
  int row{-1};
  friend bool operator==(const CellIndex&, const CellIndex&) noexcept = default;
};

//! As it is shown: by its place if it has none
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QString
laneName(const std::vector<Lane>& lanes, const Lane& lane);
//! The quantization of a clip which has none, with what it currently is
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QString parentQuantization(const LauncherClip& clip);

[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT CellIndex
indexOf(const Model& launcher, const LauncherClip& clip);

/**
 * @brief Where all the clips of a launcher are, as when it was made.
 *
 * For what looks at many cells or clips: indexOf(), Model::at() and
 * Model::rows() go through all the clips each time.
 */
class SCORE_PLUGIN_CLIPS_EXPORT CellMap
{
public:
  explicit CellMap(const Model& launcher);

  [[nodiscard]] const std::vector<Row>& rows() const noexcept { return m_rows; }
  [[nodiscard]] CellIndex indexOf(const Id<LauncherClip>& clip) const noexcept;
  [[nodiscard]] LauncherClip* at(CellIndex cell) const noexcept;

private:
  static uint64_t key(CellIndex i) noexcept
  {
    return (uint64_t(uint32_t(i.lane)) << 32) | uint32_t(i.row);
  }

  const Model* m_launcher{};
  std::vector<Row> m_rows;
  ossia::hash_map<int32_t, CellIndex> m_cells;
  ossia::hash_map<uint64_t, Id<LauncherClip>> m_clips;
};

/**
 * @brief The lanes and scenes a gesture needs, made in its undo step.
 *
 * The scenes are added at once, to the interval of the launcher; the lanes are
 * in the edit.
 */
class SCORE_PLUGIN_CLIPS_EXPORT Grid
{
public:
  Grid(Scenario::Command::Macro& macro, const Model& launcher);

  EditBuilder edit;

  [[nodiscard]] Id<Lane> lane(int index);
  [[nodiscard]] Id<Process::Scene> scene(int index);
  [[nodiscard]] Cell cell(CellIndex i) { return {lane(i.lane), scene(i.row)}; }

private:
  Scenario::Command::Macro& m_macro;
  const Model& m_launcher;
};

//! What follows is done in the macro
//! @{
SCORE_PLUGIN_CLIPS_EXPORT CellIds
addEmptyClip(Scenario::Command::Macro& macro, const Model& launcher, CellIndex at);
//! Files, processes, presets, clips: one below the other from `at`.
SCORE_PLUGIN_CLIPS_EXPORT CellIds
drop(
    Scenario::Command::Macro& macro, const Model& launcher, CellIndex at,
    const QMimeData& mime, const Process::DropChooser& choose = {});
SCORE_PLUGIN_CLIPS_EXPORT CellIds
drop(
    Scenario::Command::Macro& macro, const Model& launcher, CellIndex at,
    const std::vector<Dropped>& dropped);
//! Moves by a number of cells, over what is there.
SCORE_PLUGIN_CLIPS_EXPORT CellIds moveClips(
    Scenario::Command::Macro& macro, const Model& launcher, const CellClips& clips,
    CellIndex by, bool copy);
//! In the next free cells of their lanes
SCORE_PLUGIN_CLIPS_EXPORT CellIds duplicateClips(
    Scenario::Command::Macro& macro, const Model& launcher, const CellClips& clips);
//! The first clip goes in this cell, the others keep their distance to it.
SCORE_PLUGIN_CLIPS_EXPORT CellIds pasteAt(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy,
    CellIndex at);
//! In the lanes and scenes of the same names. The missing ones are added.
SCORE_PLUGIN_CLIPS_EXPORT CellIds pasteByName(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy);
//! With its clips and ports, in the scenes of the same names. Its cables to what is not
//! in it are not copied. Null if it is not a lane.
SCORE_PLUGIN_CLIPS_EXPORT std::optional<Id<Lane>> pasteLane(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy,
    int index = -1);
//! In the interval of the launcher. -1: at the end
SCORE_PLUGIN_CLIPS_EXPORT std::unique_ptr<Scenario::Command::AddScene>
newScene(const Model& launcher, int index = -1, QString name = {});
SCORE_PLUGIN_CLIPS_EXPORT Id<Process::Scene> addScene(
    Scenario::Command::Macro& macro, const Model& launcher, int index = -1,
    QString name = {});
//! With the clips of this launcher
SCORE_PLUGIN_CLIPS_EXPORT void removeScene(
    Scenario::Command::Macro& macro, const Model& launcher,
    const Id<Process::Scene>& scene);
SCORE_PLUGIN_CLIPS_EXPORT Id<Process::Scene> duplicateScene(
    Scenario::Command::Macro& macro, const Model& launcher,
    const Id<Process::Scene>& scene);
//! A new scene with the clips which play now
SCORE_PLUGIN_CLIPS_EXPORT std::optional<Id<Process::Scene>>
captureScene(Scenario::Command::Macro& macro, const Model& launcher);
//! The scenes that the clips are for and that the interval does not have
SCORE_PLUGIN_CLIPS_EXPORT void
addUnknownScenes(Scenario::Command::Macro& macro, const Model& launcher);
//! @}
}
