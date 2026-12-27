#pragma once

#include <Process/Dataflow/CableData.hpp>
#include <Process/Dataflow/PortType.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/IsTemplate.hpp>

#include <ossia/detail/json.hpp>

#include <QStringList>

#include <score_plugin_scenario_export.h>

#include <vector>
#include <span>

//! MOVEME process
namespace Process
{
class Cable;
struct CableData;
class ProcessModel;
}
namespace Dataflow
{
using SerializedCables = std::vector<std::pair<Id<Process::Cable>, Process::CableData>>;

//! Get the cables connected to objects, ports or not, and to the ports in them
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<Process::Cable*>
getCablesInChildObjects(QObjectList objs, const score::DocumentContext& ctx);

//! With its place, for restoreCables() to put it back there
SCORE_PLUGIN_SCENARIO_EXPORT
Process::CableData
saveCable(const Process::Cable& cable, const score::DocumentContext& ctx);

//! Saves cables connected to objects in objs, in the order of the document
SCORE_PLUGIN_SCENARIO_EXPORT
SerializedCables saveCables(QObjectList objs, const score::DocumentContext& ctx);

//! Saves the cables on the ports of `process` itself. Those of the processes
//! it contains (the children of a Process::ProcessHost) are left out: a change
//! of the ports of `process` does not concern them.
SCORE_PLUGIN_SCENARIO_EXPORT
SerializedCables
saveOwnCables(const Process::ProcessModel& process, const score::DocumentContext& ctx);

//! Converts a cable array loaded directly from a .score to a SerializedCables array,
//! used for dropping a .score in another
SCORE_PLUGIN_SCENARIO_EXPORT
SerializedCables serializedCablesFromCableJson(
    const ObjectPath& old_path, const ObjectPath& new_path,
    const rapidjson::Document::Array& arr);
SCORE_PLUGIN_SCENARIO_EXPORT
SerializedCables serializedCablesFromCableJson(
    const ObjectPath& old_path, const rapidjson::Document::Array& arr);

//! Whether both ends exist, go from an outlet to an inlet and have the same type.
//! Ports can change under a saved cable (edited script, loaded preset); a cable
//! between mismatched ports breaks execution, so it is dropped instead.
SCORE_PLUGIN_SCENARIO_EXPORT
bool isValidCable(const Process::CableData& cable, const score::DocumentContext& ctx);

//! Removes a cable that is not restored from the ports that still reference it.
SCORE_PLUGIN_SCENARIO_EXPORT
void detachInvalidCable(
    const Id<Process::Cable>& id, const Process::CableData& cable,
    const score::DocumentContext& ctx);

//! Remove cables in that set
SCORE_PLUGIN_SCENARIO_EXPORT
void removeCables(const SerializedCables& cbls, const score::DocumentContext& ctx);

//! Those of the set that are in the document
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT SerializedCables
existingCables(const SerializedCables& cbls, const score::DocumentContext& ctx);

//! Given the same document, restore cables that were removed, at their place in
//! it and in their ports - mostly useful for undo operations.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT ossia::small_vector<Process::Cable*, 4>
restoreCables(const SerializedCables& cbls, const score::DocumentContext& ctx);

//! The cables of the document, in the order in which execution connects them:
//! it decides which one wins when several go to the same control.
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<Id<Process::Cable>> cableOrder(const score::DocumentContext& ctx);

//! restoreCables(), then puts all the cables of the document back in `order`.
SCORE_PLUGIN_SCENARIO_EXPORT
void restoreCablesInOrder(
    const SerializedCables& cbls, std::span<const Id<Process::Cable>> order,
    const score::DocumentContext& ctx);

//! Same thing but does not re-add cables to ports as they have been added just before by
//! another operation
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT ossia::small_vector<Process::Cable*, 4>
restoreCablesQuietly(const SerializedCables& cbls, const score::DocumentContext& ctx);

//! The cables of `cbls` that a port of `process` lists, with their ends on
//! `process` pointed at the port that lists them: a port rebuilt by a script
//! or preset change can have another id than the one the cable was saved
//! with. A cable whose end on `process` lost its port is dropped, and taken
//! off the port of `process` that still lists it.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT SerializedCables retargetCablesToPorts(
    const SerializedCables& cbls, Process::ProcessModel& process,
    const score::DocumentContext& ctx);

//! Needed to prevent subtle issues where
//! cableAdded() signal is emitted and received by the audio thread
//! before we reached inletsChanged() / programChanged()
SCORE_PLUGIN_SCENARIO_EXPORT void
notifyAddedCables(std::span<Process::Cable*>, const score::DocumentContext& ctx);

//! Restore cables. The objects must exist but it can be in a different
//! document, at a different place in the hierarchy.
SCORE_PLUGIN_SCENARIO_EXPORT
void loadCables(
    const ObjectPath& old_path, const ObjectPath& new_path,
    Dataflow::SerializedCables& cables, const score::DocumentContext& ctx);

//! Add a prefix to a set of cables.
//! This case is for when the cables's "prefix" path is empty.
//! This is used for instance in LoadCables, ReplaceAllChildProcesses, when dropping
//! presets...
SCORE_PLUGIN_SCENARIO_EXPORT
void unstripCables(const ObjectPath& new_path, Dataflow::SerializedCables& cables);

struct SavedPort
{
  QString name;
  Process::PortType type;
  QByteArray data;
  int32_t id{};
};

[[nodiscard]] std::vector<SavedPort> savePorts(const auto& ports)
{
  std::vector<SavedPort> res;
  res.reserve(ports.size());
  for(const auto* port : ports)
    res.push_back({port->name(), port->type(), port->saveData(), port->id().val()});
  return res;
}

//! For an undo: the ports are those that were saved, although a host may only
//! show some of them once its cables are back.
SCORE_PLUGIN_SCENARIO_EXPORT
void restorePorts(
    const std::vector<SavedPort>& inlets, const std::vector<SavedPort>& outlets,
    Process::ProcessModel& process);

//! Tries to optimistically match the cables & addresses of an old
//! set of port into a new set of port. Used when e.g. live coding
//! and changing ports of a process
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT ossia::small_vector<Process::Cable*, 4>
reloadPortsInNewProcess(
    const std::vector<SavedPort>& m_oldInlets,
    const std::vector<SavedPort>& m_oldOutlets,
    const Dataflow::SerializedCables& m_oldCables, Process::ProcessModel& cmt,
    Process::PortLoadDataFlags, const score::DocumentContext& ctx,
    std::span<const int> oldInletIds, std::span<const int> oldOutletIds);

//! Same but without the cables.
//! \returns the names of the saved ports which found no port of the same
//! name and type in the new process: those are the ones whose data is lost.
//! `inletMatches` and `outletMatches`, when given, receive for each port of
//! the process the index of the saved port it was loaded from, or -1.
SCORE_PLUGIN_SCENARIO_EXPORT
QStringList reloadPortsInNewProcess(
    const std::vector<SavedPort>& m_oldInlets,
    const std::vector<SavedPort>& m_oldOutlets, Process::ProcessModel& cmt,
    std::vector<int>* inletMatches = nullptr, std::vector<int>* outletMatches = nullptr);
}

template <>
struct is_custom_serialized<Dataflow::SavedPort> : std::true_type
{
};

template <>
struct TSerializer<DataStream, Dataflow::SavedPort>
{
  static void readFrom(DataStream::Serializer& s, const Dataflow::SavedPort& tv)
  {
    s.stream() << tv.name << tv.type << tv.data << tv.id;
  }

  static void writeTo(DataStream::Deserializer& s, Dataflow::SavedPort& tv)
  {
    s.stream() >> tv.name >> tv.type >> tv.data >> tv.id;
  }
};
