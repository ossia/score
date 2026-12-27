#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <score_plugin_nodal_export.h>

#include <cstdint>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

class QMimeData;
namespace Process
{
class ProcessModel;
}
namespace NoteRack
{
class Model;
class PadSampler;

struct PadPlace
{
  //! What makes the same type of output in it gives way, and its effects stay.
  //! 0: a new pad.
  int32_t pad{};
  //! Of the new pad. Without any: the first free one.
  std::optional<uint8_t> note;
};

//! What several things that are dropped together do of the pads after the first.
enum class DropFill : uint8_t
{
  Replace,
  //! They go over those that have something.
  EmptyPads
};

struct PadDrop
{
  //! As in Scenario::droppedProcesses.
  Process::DropChooser choose{};
  //! Which process gives way in a graph that was made by hand: its index, any
  //! other to keep them all. Nothing: the drop is cancelled.
  std::function<std::optional<int>(const std::vector<const Process::ProcessModel*>&)>
      chooseSource{};
  //! When some of the pads that several things would fill have something: how many
  //! have. Replaces it when it is not there. Nothing: the drop is cancelled.
  std::function<std::optional<DropFill>(int there)> chooseFill{};
  //! Receives the first pad, once made: a process of this document only moves
  //! when the drag is over.
  std::function<void(int32_t)> made{};
  //! Told of the sounds that nothing here can play.
  std::function<void()> noSampler{};
  //! Told that nothing of what was dropped can go on a pad.
  std::function<void()> nothing{};
  //! In place of the one that is found.
  const PadSampler* sampler{};
  //! Each sound goes to the note that its name asks for, see notesInNames.
  bool byName{};
};

[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT bool canDropOnPads(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx);

//! The note that each of these files names: "Piano C3", "36 Kick". Numbers only count
//! when all those without a name of a note have one, as they number many other things.
//! No two files have the same.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT std::vector<std::optional<uint8_t>>
notesInNames(const QStringList& files);

//! What this would put on the pads: one for each thing, those in the folders too, with
//! the note that its name asks for.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT std::vector<std::optional<uint8_t>>
droppedPads(const QMimeData& mime, const score::DocumentContext& ctx);
//! The pad, or the note without any, that each thing dropped there goes to: the note
//! that it asks for if it is not alone, else this one and the next ones. Without any
//! place, only those that are empty. Nothing: there is no room for it.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT std::vector<std::optional<PadPlace>> filledPads(
    const Model& model, PadPlace at, const std::vector<std::optional<uint8_t>>& asked,
    DropFill fill = DropFill::Replace);

//! What the open dialog lists to choose a sound for a pad; empty when nothing here
//! can play one.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString
soundFilter(const score::DocumentContext& ctx);

//! The first thing goes there, the next ones on the notes after it, all in one undo step.
//! A folder is the sounds in it, by name. On a pad whose sound is played by a sampler, a
//! sound only replaces the file of the sampler.
SCORE_PLUGIN_NODAL_EXPORT void dropOnPads(
    const Model& model, PadPlace at, const QMimeData& mime,
    const score::DocumentContext& ctx, const PadDrop& options = {});
}
