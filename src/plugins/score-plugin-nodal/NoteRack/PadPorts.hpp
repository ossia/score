#pragma once
#include <Process/Dataflow/PortType.hpp>
#include <Process/Style/Signals.hpp>

#include <ossia/detail/small_vector.hpp>

#include <score_plugin_nodal_export.h>

#include <array>

namespace Process
{
class ProcessModel;
class Inlet;
class Outlet;
}
namespace NoteRack
{
//! From bottom to top in the lists of outlets.
inline constexpr auto& outputTypes = Process::signalTypes;

//! The place of a type in outputTypes.
constexpr std::size_t outputIndex(Process::PortType t) noexcept
{
  return Process::signalIndex(t);
}

/**
 * What a rack asks of the process that is the graph of a pad, whichever it is:
 * where its notes go in, and any number of outputs of any type. All those of
 * one type are mixed together.
 */
struct PadPorts
{
  //! Null for one that takes no note: it plays, and the pad only lets it through.
  Process::Inlet* notes{};
  std::array<ossia::small_vector<Process::Outlet*, 2>, outputTypes.size()> outputs;

  const auto& of(Process::PortType t) const noexcept { return outputs[outputIndex(t)]; }
};

//! Of a Nodal, the ports that were added to it; otherwise all but the controls.
SCORE_PLUGIN_NODAL_EXPORT PadPorts padPorts(const Process::ProcessModel& graph);
}
