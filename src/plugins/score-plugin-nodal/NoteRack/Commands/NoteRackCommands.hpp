#pragma once
#include <Process/Preset.hpp>
#include <Process/ProcessFactory.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>
#include <EffectSequencer/Commands/CommandFactory.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <NoteRack/Pad.hpp>
#include <NoteRack/Process.hpp>

#include <optional>

namespace Scenario::Command
{
class Macro;
}
namespace EffectSequencer
{
struct NewEffect;
}
namespace NoteRack
{
using EffectSequencer::CommandFactoryName;

//! An outlet that comes or goes with an edit of the pads.
struct OutletEdit
{
  Id<Process::Port> id;
  int32_t pad{};
  Process::PortType type{};
  QString name;
  //! All of it, for one that is taken away or copied.
  QByteArray saved;
  //! Outlets::isNamedAfterPad
  bool named{};
};

//! Everything a rack has besides its graphs, before and after: its pads, and
//! the outlets that some have for themselves.
class SCORE_PLUGIN_NODAL_EXPORT EditPads final : public score::Command
{
  SCORE_COMMAND_DECL(EffectSequencer::CommandFactoryName(), EditPads, "Edit the pads")
public:
  EditPads(const Model& model, std::vector<Pad> pads);

  //! Before the command is pushed. An empty name is that of the pad.
  void addOutlet(const Model& model, int32_t pad, Process::PortType type, QString name);
  //! One that was copied. `named`: see Outlets::isNamedAfterPad
  void addOutlet(const Model& model, int32_t pad, const JsonValue& copy, bool named);
  void removeOutlet(const Model& model, const Process::Outlet& outlet);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void update(const Model&, std::vector<Pad> pads) { m_new = std::move(pads); }

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Model> m_model;
  [[nodiscard]] Id<Process::Port> newOutletId(const Model& model) const;
  void setPads(
      Model& model, const std::vector<Pad>& pads, const score::DocumentContext& ctx) const;

  std::vector<Pad> m_old, m_new;
  std::vector<OutletEdit> m_added, m_removed;
  //! The pads whose sampler has their note as its own: it goes on with them
  std::vector<int32_t> m_roots;
  Dataflow::SerializedCables m_cables;
};

class AddPadMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(EffectSequencer::CommandFactoryName(), AddPadMacro, "Add a pad")
};
class RemovePadMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      EffectSequencer::CommandFactoryName(), RemovePadMacro, "Remove a pad")
};
class InsertInPadMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      EffectSequencer::CommandFactoryName(), InsertInPadMacro, "Add a process to a pad")
};
class DropOnPadsMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      EffectSequencer::CommandFactoryName(), DropOnPadsMacro, "Drop on the pads")
};
class PastePadsMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(EffectSequencer::CommandFactoryName(), PastePadsMacro, "Paste pads")
};

/**
 * One undo step each, or a part of a macro. The index is the place of the pad,
 * or -1 for the end; pads are found by their id. Those that make a pad return
 * its id, 0 when there is no room for it.
 */
//! Without a graph yet.
SCORE_PLUGIN_NODAL_EXPORT int32_t
addPad(const Model& model, int index, uint8_t note, const score::DocumentContext& ctx);
//! With a graph that has this process in it.
SCORE_PLUGIN_NODAL_EXPORT int32_t addPad(
    const Model& model, int index, uint8_t note,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT int32_t addPad(
    Scenario::Command::Macro& m, const Model& model, int index, uint8_t note,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx);

//! An empty one
SCORE_PLUGIN_NODAL_EXPORT int32_t addPad(
    Scenario::Command::Macro& m, const Model& model, int index, uint8_t note);

//! One more process in the graph of the pad, made if there is none. It gets the
//! notes of the pad, and the pad has all that it makes. Null if it cannot be
//! made, or if the graph is not one that hosts others.
SCORE_PLUGIN_NODAL_EXPORT Process::ProcessModel* insertInPad(
    const Model& model, int32_t pad, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT Process::ProcessModel* insertInPad(
    const Model& model, int32_t pad, const Process::Preset& preset,
    const score::DocumentContext& ctx);

//! What may make the sound of the pad: the one it says, else those that no other
//! in its graph sends anything to. Several: it was made by hand.
SCORE_PLUGIN_NODAL_EXPORT std::vector<const Process::ProcessModel*>
sourcesOf(const Model& model, const Pad& pad, const score::DocumentContext& ctx);
//! What gives way to a process put in a pad: that one; null, none; not set, the
//! first one that makes something of a same type, if any.
using PadSource = std::optional<const Process::ProcessModel*>;
//! As a part of a macro. The process gets the notes of the one that gives way,
//! and gives what it makes to what came after it. Without one it goes beside
//! what is there, as with insertInPad. One that only takes what the pad makes
//! goes after everything. False if nothing could be made.
SCORE_PLUGIN_NODAL_EXPORT bool placeInPad(
    Scenario::Command::Macro& m, const Model& model, int32_t pad,
    const EffectSequencer::NewEffect& made, const PadSource& where,
    const score::DocumentContext& ctx);
//! As one undo step.
SCORE_PLUGIN_NODAL_EXPORT bool placeInPad(
    const Model& model, int32_t pad, const EffectSequencer::NewEffect& made,
    const score::DocumentContext& ctx);
//! A new pad with this in it.
SCORE_PLUGIN_NODAL_EXPORT int32_t placeInNewPad(
    Scenario::Command::Macro& m, const Model& model, uint8_t note,
    const EffectSequencer::NewEffect& made, const score::DocumentContext& ctx);

//! With its graph and its outlets. The other pads no longer cut it.
SCORE_PLUGIN_NODAL_EXPORT void
removePad(const Model& model, int32_t pad, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT void
removePad(Scenario::Command::Macro& m, const Model& model, int32_t pad);
//! Everything a pad has besides its graph and its id.
SCORE_PLUGIN_NODAL_EXPORT void
setPad(const Model& model, Pad pad, const score::DocumentContext& ctx);
//! They exchange the notes they answer to. The notes of what plays the rack are
//! left as they are: each sound is then played by the other note.
SCORE_PLUGIN_NODAL_EXPORT void
swapNotes(const Model& model, int32_t a, int32_t b, const score::DocumentContext& ctx);

//! What the pad makes of this type leaves the main outlet for its own.
SCORE_PLUGIN_NODAL_EXPORT void addPadOutlet(
    const Model& model, int32_t pad, Process::PortType type,
    const score::DocumentContext& ctx);
//! The cables of its outlet go with it.
SCORE_PLUGIN_NODAL_EXPORT void removePadOutlet(
    const Model& model, int32_t pad, Process::PortType type,
    const score::DocumentContext& ctx);

//! A preset of the rack with this pad only: its settings, its graph and the
//! cables in it, without the pads it cuts.
SCORE_PLUGIN_NODAL_EXPORT Process::Preset
savePad(const Model& model, int32_t pad, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT bool isPadPreset(const Process::Preset& preset);
//! As a part of a macro. In place of a pad, which keeps its note, its outlets
//! and what cuts what; or as a new one, on this note if it is free. Returns its
//! id, 0 if it could not be made.
SCORE_PLUGIN_NODAL_EXPORT int32_t loadPad(
    Scenario::Command::Macro& m, const Model& model, int32_t pad,
    std::optional<uint8_t> note, const Process::Preset& preset);

//! Pads with their graphs and the outlets that they have for themselves, as JSON.
SCORE_PLUGIN_NODAL_EXPORT QByteArray copyPads(
    const Model& model, const std::vector<int32_t>& pads,
    const score::DocumentContext& ctx);
//! On the first free notes from theirs on. Among the pads they cut, those that
//! were copied along are kept, and in the same rack the others too. Returns their
//! ids. @p note: for the first one.
SCORE_PLUGIN_NODAL_EXPORT std::vector<int32_t> pastePads(
    const Model& model, int index, const QByteArray& copy,
    const score::DocumentContext& ctx, std::optional<uint8_t> note = {});
}

PROPERTY_COMMAND_T(NoteRack, SetGate, Model::p_gate, "Hold or toggle the pads")
SCORE_COMMAND_DECL_T(NoteRack::SetGate)
