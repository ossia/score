#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <score_plugin_nodal_export.h>

#include <functional>

class QMimeData;
namespace Process
{
struct Preset;
}
namespace Scenario::Command
{
class Macro;
}
namespace EffectSequencer
{
class Model;
struct NewEffect;

struct LanePlace
{
  //! Before this lane; at the end if there is none.
  int index{-1};
  //! In place of this lane: its steps and its settings stay.
  bool replace{};
  bool operator==(const LanePlace&) const noexcept = default;
};

[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT bool canDropEffects(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx);

//! A lane for each file, process or preset, in one undo step. A process of this
//! document moves, once the drag is over. `made` receives the first lane.
//! `choose` as in Scenario::droppedProcesses.
SCORE_PLUGIN_NODAL_EXPORT void dropEffects(
    const Model& model, LanePlace at, const QMimeData& mime,
    const score::DocumentContext& ctx, const Process::DropChooser& choose = {},
    std::function<void(int32_t)> made = {});

//! As a part of another command. They return the id of the lane, 0 without one.
//! @{
int32_t dropEffect(
    Scenario::Command::Macro& m, const Model& model, LanePlace at, const NewEffect& effect,
    const score::DocumentContext& ctx);
//! Beside what is in this lane.
bool addToLane(
    Scenario::Command::Macro& m, const Model& model, int32_t lane,
    const NewEffect& effect, const score::DocumentContext& ctx);
//! The first lane of a preset, with its settings.
int32_t dropLane(
    Scenario::Command::Macro& m, const Model& model, LanePlace at,
    const Process::Preset& preset);
//! @}
}
