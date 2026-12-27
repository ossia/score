#pragma once
#include <ossia/dataflow/nodes/note_rack.hpp>

#include <QString>

#include <score_plugin_nodal_export.h>

#include <array>

namespace Process
{
class Inlet;
class Port;
class ProcessModel;
}
namespace Nodal
{
class Model;
}
namespace Scenario::Command
{
class Macro;
}
namespace score
{
class Command;
}
namespace NoteRack
{
//! What a pad can tell its graph, by a message port made with this name.
struct PadEvent
{
  ossia::rack_event kind{};
  QString name;
  QString description;
  //! Made with the graph. The others are added when they are asked for.
  bool isDefault{};
};

//! In the order of ossia::rack_event.
SCORE_PLUGIN_NODAL_EXPORT const std::array<PadEvent, ossia::rack_event_count>&
padEvents();

//! The event that a port gives, which its id says. Null without one.
SCORE_PLUGIN_NODAL_EXPORT const PadEvent* padEvent(const Process::Port& port);

using EventPorts = std::array<Process::Inlet*, ossia::rack_event_count>;
//! Null for those that the graph has not.
SCORE_PLUGIN_NODAL_EXPORT EventPorts eventPorts(const Process::ProcessModel& graph);

//! Whether it is the graph of a pad.
bool isPadGraph(const Nodal::Model& graph) noexcept;

//! Null if the port is there.
SCORE_PLUGIN_NODAL_EXPORT score::Command*
makeAddEvent(const Nodal::Model& graph, const PadEvent& event);
void addDefaultEvents(Scenario::Command::Macro& m, const Nodal::Model& graph);
}
