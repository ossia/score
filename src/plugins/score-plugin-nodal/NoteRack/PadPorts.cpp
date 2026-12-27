#include "PadPorts.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Nodal/Process.hpp>

namespace NoteRack
{
PadPorts padPorts(const Process::ProcessModel& graph)
{
  PadPorts res;
  const auto nodal = qobject_cast<const Nodal::Model*>(&graph);
  for(auto port : nodal ? nodal->userPortList().inlets() : graph.inlets())
  {
    if(port->type() != Process::PortType::Midi)
      continue;
    res.notes = port;
    break;
  }
  for(auto port : nodal ? nodal->userPortList().outlets() : graph.outlets())
    if(!qobject_cast<const Process::ControlOutlet*>(port))
      res.outputs[outputIndex(port->type())].push_back(port);
  return res;
}
}
