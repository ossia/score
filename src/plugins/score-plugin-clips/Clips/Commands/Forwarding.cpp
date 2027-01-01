#include "Forwarding.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>
#include <NoteRack/PadEvents.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <array>
#include <limits>
#include <vector>

namespace Clips
{
namespace
{
void forward(Scenario::Command::Macro& macro, const Process::Outlet& outlet)
{
  switch(outlet.type())
  {
    case Process::PortType::Midi:
    case Process::PortType::Texture:
    case Process::PortType::Geometry:
      break;
    default:
      return;
  }
  // What it is cabled to has it already
  if(!outlet.propagate() && outlet.cables().empty())
    macro.submit(new Process::SetPropagate{outlet, true});
}

//! What has the clip
const Process::ProcessModel* ownerOf(const Scenario::IntervalModel& content)
{
  const QObject* parent = content.parent();
  while(parent && !qobject_cast<const Process::ProcessModel*>(parent))
    parent = parent->parent();
  return static_cast<const Process::ProcessModel*>(parent);
}

//! Whether it is for sounds or images by itself, and not for what it contains.
bool isEffect(const Process::ProcessModel& proc)
{
  return !proc.madeByParent() && !dynamic_cast<const Scenario::ScenarioInterface*>(&proc)
         && !qobject_cast<const Track::Model*>(&proc)
         && !qobject_cast<const Launcher::Model*>(&proc);
}

//! What the effects of a clip need comes from its track, or from its lane: from
//! the first inlet of the type, which is made if there is none.
//! \p isNew: the clip was just made. What it hears then has its fades too.
void cableInputs(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content,
    std::span<const Process::ProcessModel* const> processes, bool isNew)
{
  const auto owner = ownerOf(content);
  const auto ports
      = owner ? dynamic_cast<const Dataflow::UserPortList*>(owner->userPorts()) : nullptr;
  if(!ports)
    return;
  const auto& ctx = score::IDocument::documentContext(content);
  isNew |= !Nodal::portsNode(content.processes, true);
  const auto first = [&](Process::PortType type) -> const Process::Outlet* {
    const auto node = Nodal::portsNode(content.processes, true);
    if(!node)
      return nullptr;
    for(const Process::Inlet* in : ports->inletsFor(content))
      if(in->type() == type)
        if(const auto port = node->find(in->id()))
          return qobject_cast<const Process::Outlet*>(port);
    return nullptr;
  };
  // Those that come together are cabled alike
  std::array<bool, EffectSequencer::signalCount> free;
  for(std::size_t k = 0; k < free.size(); k++)
    free[k] = Scenario::isPortFree(first(NoteRack::outputTypes[k]), nullptr, ctx);
  bool cabled = false;
  for(const auto proc : processes)
  {
    if(!isEffect(*proc))
      continue;
    const auto lane = EffectSequencer::lanePorts(*proc);
    for(std::size_t k = 0; k < EffectSequencer::signalCount; k++)
    {
      const auto inlet = lane.in[k];
      if(!free[k] || !inlet || !inlet->cables().empty() || inlet->address().isSet())
        continue;
      const auto type = NoteRack::outputTypes[k];
      auto from = first(type);
      if(!from)
      {
        const auto cmd = ports->makeInletFor(content, type, {});
        if(!cmd)
          continue;
        macro.submit(cmd);
        from = first(type);
      }
      if(!from)
        continue;
      macro.createCable(
          ctx.model<Scenario::ScenarioDocumentModel>(), *from, *inlet,
          Process::CableType::ImmediateGlutton);
      cabled = true;
    }
  }
  if(const auto clip = clipAround(content); cabled && isNew && clip)
    if(const auto cmd = makeSetFadePort(*clip, true))
      macro.submit(cmd);
}

//! The values of what gives nothing else, and sends them nowhere, leave by the
//! first outlet of its track, or of its lane, which is made if there is none. Not
//! those of an automation: it is for the address that it is about to be given.
void cableOutputs(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content,
    std::span<const Process::ProcessModel* const> processes)
{
  constexpr auto type = Process::PortType::Message;
  const auto owner = ownerOf(content);
  const auto ports
      = owner ? dynamic_cast<const Dataflow::UserPortList*>(owner->userPorts()) : nullptr;
  if(!ports)
    return;
  const auto& ctx = score::IDocument::documentContext(content);
  const auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();
  const auto first = [&]() -> const Process::Inlet* {
    const auto node = Nodal::portsNode(content.processes, false);
    if(!node)
      return nullptr;
    const auto it = ossia::find_if(
        node->inlets(), [](const Process::Inlet* i) { return i->type() == type; });
    return it != node->inlets().end() ? *it : nullptr;
  };
  if(!Scenario::isPortFree(first(), nullptr, ctx))
    return;
  for(const auto proc : processes)
  {
    const auto& outlets = proc->outlets();
    const auto factory = factories.get(proc->concreteKey());
    if(!isEffect(*proc) || outlets.empty()
       || (factory
           && factory->descriptor(*proc).category == Process::ProcessCategory::Automation)
       || ossia::any_of(outlets, [](const Process::Outlet* o) {
            return o->type() != type || o->address().isSet() || !o->cables().empty();
          }))
      continue;
    if(!first())
      if(const auto cmd = ports->makeOutletFor(content, type, {}))
        macro.submit(cmd);
    if(const auto to = first())
      macro.createCable(
          ctx.model<Scenario::ScenarioDocumentModel>(), *outlets.front(), *to,
          Process::CableType::ImmediateGlutton);
  }
}

//! What other processes of the clip give already, of what does not propagate by
//! itself
ossia::small_vector<Process::PortType, 4> takenOutputs(
    const ClipModel& clip, std::span<const Process::ProcessModel* const> added)
{
  const auto isAdded = [&](const QObject* o) {
    for(; o && o != &clip; o = o->parent())
      if(ossia::contains(added, o))
        return true;
    return false;
  };
  ossia::small_vector<Process::PortType, 4> res;
  for(const auto type :
      {Process::PortType::Midi, Process::PortType::Texture, Process::PortType::Geometry})
    if(ossia::any_of(
           Dataflow::outletsLeaving(clip.content(), type),
           [&](const Process::Outlet* o) { return !isAdded(o); }))
      res.push_back(type);
  return res;
}

//! Once the clip has its outputs
void cableForwarded(
    Scenario::Command::Macro& macro,
    std::span<const Process::ProcessModel* const> processes)
{
  for(const auto proc : processes)
  {
    const auto outlets = proc->outlets();
    for(const Process::Outlet* outlet : outlets)
      if(Process::isPropagated(*outlet))
        Dataflow::cableToOutputs(macro, *outlet);
  }
}

void addOutlets(Scenario::Command::Macro& macro, const Scenario::IntervalModel& content)
{
  const auto parent = ownerOf(content);
  if(const auto launcher = qobject_cast<const Launcher::Model*>(parent))
  {
    const auto clip = ossia::find_if(
        launcher->clips, [&](const LauncherClip& c) { return &c.content() == &content; });
    if(clip == launcher->clips.end())
      return;
    EditBuilder edit{launcher->context()};
    edit.forward(*clip);
    if(auto e = edit.finish(); !e.empty())
      macro.submit(new Command::EditClips{std::move(e)});
    return;
  }

  const auto owner = parent;
  const auto ports = owner ? owner->userPorts() : nullptr;
  if(!ports)
    return;
  for(auto type : Launcher::LanePorts::types)
  {
    if(!ports->canAdd(false, type) || !leaves(content, type))
      continue;
    const auto before = owner->outlets().size();
    macro.submit(ports->makeAdd(false, type, {}));
    // It still goes where it went without this outlet
    if(owner->outlets().size() > before)
      macro.submit(new Process::SetPropagate{*owner->outlets().back(), true});
  }
}

//! The outputs were put in the clip before it had anything else.
void moveOutputs(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content,
    std::span<const Process::ProcessModel* const> processes)
{
  const auto node = Nodal::portsNode(content.processes, false);
  if(!node || processes.empty())
    return;
  const auto& ctx = score::IDocument::documentContext(content);
  double right = std::numeric_limits<double>::lowest();
  for(const auto proc : processes)
    right = std::max(
        right, proc->position().x() + Scenario::nodeRect(*proc, ctx).right());
  if(const double x = right + 50.; node->position().x() < x)
    macro.setProperty<Process::ProcessModel::p_position>(
        *node, QPointF{x, node->position().y()});
}
}

void forwardOutlets(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content)
{
  std::vector<const Process::ProcessModel*> processes;
  for(auto& proc : content.processes)
    if(!proc.madeByParent())
      processes.push_back(&proc);
  for(const auto proc : processes)
    for(const Process::Outlet* outlet : proc->outlets())
      forward(macro, *outlet);
  addOutlets(macro, content);
  cableForwarded(macro, processes);
  cableInputs(macro, content, processes, true);
  cableOutputs(macro, content, processes);
  moveOutputs(macro, content, processes);
}

void ForwardAdded::added(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    std::span<const Process::ProcessModel* const> processes) const
{
  const auto clip = qobject_cast<const ClipModel*>(interval.parent());
  if(!clip)
    return;
  const auto taken = takenOutputs(*clip, processes);
  for(const auto proc : processes)
    for(const Process::Outlet* outlet : proc->outlets())
      if(!ossia::contains(taken, outlet->type()))
        forward(macro, *outlet);
  addOutlets(macro, interval);
  cableForwarded(macro, processes);

  // What is there already may be what it is for.
  std::vector<const Process::ProcessModel*> alone;
  for(const auto proc : processes)
  {
    const auto makes = [&](const Process::ProcessModel& other) {
      return &other != proc && !other.madeByParent()
             && ossia::any_of(other.outlets(), [&](const Process::Outlet* o) {
                  return ossia::any_of(
                      EffectSequencer::lanePorts(*proc).in, [&](const auto* in) {
                    return in && in->type() == o->type();
                  });
                });
    };
    if(ossia::none_of(interval.processes, makes))
      alone.push_back(proc);
  }
  cableInputs(macro, interval, alone, false);
  cableOutputs(macro, interval, processes);
  Scenario::clearPortNodes(
      macro, interval.processes, processes, score::IDocument::documentContext(interval));
}

bool leaves(const Scenario::IntervalModel& content, Process::PortType type)
{
  if(type == Process::PortType::Audio && !content.outlet->propagate())
    return false;
  return !Dataflow::outletsLeaving(content, type).empty();
}
}
