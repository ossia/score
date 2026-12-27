#include "PadEvents.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>

#include <Dataflow/Commands/UserPorts.hpp>

#include <Nodal/Process.hpp>

#include <ossia/detail/algorithms.hpp>

#include <NoteRack/Process.hpp>

#include <QCoreApplication>

namespace NoteRack
{
const std::array<PadEvent, ossia::rack_event_count>& padEvents()
{
  using enum ossia::rack_event;
  const auto tr = [](const char* text) {
    return QCoreApplication::translate("NoteRack", text);
  };
  static const std::array<PadEvent, ossia::rack_event_count> events{
      PadEvent{on, QStringLiteral("Note on"), tr("An impulse at each hit"), true},
      {off, QStringLiteral("Note off"), tr("An impulse when the pad closes"), true},
      {gate, QStringLiteral("Note gate"), tr("True while the pad is open"), true},
      {velocity, QStringLiteral("Note velocity"), tr("Of each hit, from 0 to 1"), true},
      {pressure, QStringLiteral("Note pressure"),
       tr("Aftertouch of the last note that holds the pad, or of its channel, from 0 to "
          "1. 0 at each hit"),
       false},
      {bend, QStringLiteral("Note bend"),
       tr("Pitch bend of the last note that holds the pad and of its channel, from -1 to "
          "1: the whole range of the controller, whatever it is in semitones"),
       false},
      {slide, QStringLiteral("Note slide"),
       tr("Controller 74 of the last note that holds the pad, or of its channel, from 0 "
          "to 1. 0.5 until there is one"),
       false}};
  return events;
}

// After those of the steps of a lane
static constexpr int32_t firstEventPort
    = Dataflow::UserPortList::firstReservedId + 0x100;

const PadEvent* padEvent(const Process::Port& port)
{
  const auto& events = padEvents();
  const int k = port.id().val() - firstEventPort;
  return port.type() == Process::PortType::Message && ossia::valid_index(k, events)
             ? &events[k]
             : nullptr;
}

EventPorts eventPorts(const Process::ProcessModel& graph)
{
  EventPorts res{};
  if(const auto nodal = qobject_cast<const Nodal::Model*>(&graph))
    for(auto port : nodal->userPortList().inlets())
      if(const auto e = padEvent(*port); e && !res[int(e->kind)])
        res[int(e->kind)] = port;
  return res;
}

bool isPadGraph(const Nodal::Model& graph) noexcept
{
  return qobject_cast<const Model*>(graph.parent());
}

score::Command* makeAddEvent(const Nodal::Model& graph, const PadEvent& event)
{
  if(eventPorts(graph)[int(event.kind)])
    return nullptr;
  return new Dataflow::AddUserPort{
      graph, true, Process::PortType::Message, event.name,
      Id<Process::Port>{firstEventPort + int32_t(event.kind)}};
}

void addDefaultEvents(Scenario::Command::Macro& m, const Nodal::Model& graph)
{
  for(const auto& e : padEvents())
    if(e.isDefault)
      if(auto cmd = makeAddEvent(graph, e))
        m.submit(cmd);
}
}
