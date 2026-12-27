#include "ClipPorts.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QMenu>

#include <algorithm>

#include <Clips/ClipModel.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LanePorts.hpp>
#include <Dataflow/UserPorts.hpp>
#include <Nodal/Ports.hpp>

namespace Clips
{
// After those of the steps of effects and of pads
const Id<Process::Port> fadePortId{Dataflow::UserPortList::firstReservedId + 0x200};
static constexpr int32_t firstOutput = Dataflow::UserPortList::firstReservedId + 0x300;

static bool isOutput(const Process::Port& port) noexcept
{
  return port.id().val() >= firstOutput && port.id().val() < firstOutput + 0x100;
}

static Id<Process::Port> outputId(Process::PortType type) noexcept
{
  const auto& types = Launcher::LanePorts::types;
  return Id<Process::Port>{
      firstOutput + int32_t(std::ranges::find(types, type) - std::begin(types))};
}

PortInside::PortInside(const Process::Port& port)
    : m_port{&port}
{
  if(!isInClips(port))
    m_port = Process::makePort(
        false, port.type(), port.name(), outputId(port.type()), &m_parent);
}

PortInside::~PortInside() = default;

Process::Inlet* output(const ClipModel& clip, Process::PortType type) noexcept
{
  const auto node = Nodal::portsNode(clip.content().processes, false);
  return node ? qobject_cast<Process::Inlet*>(node->find(outputId(type))) : nullptr;
}

bool isCabledOut(const ClipModel& clip, Process::PortType type) noexcept
{
  const auto port = output(clip, type);
  return port && !port->cables().empty();
}

const ClipModel* clipAround(const QObject& inside) noexcept
{
  for(auto p = &inside; p; p = p->parent())
    if(const auto clip = qobject_cast<const ClipModel*>(p))
      return clip;
  return nullptr;
}

Process::Outlet* fadePort(const ClipModel& clip) noexcept
{
  const auto node = Nodal::portsNode(clip.content().processes, true);
  return node ? qobject_cast<Process::Outlet*>(node->find(fadePortId)) : nullptr;
}

score::Command* makeSetFadePort(const ClipModel& clip, bool there)
{
  const auto port = fadePort(clip);
  if(bool(port) == there)
    return nullptr;
  if(there)
    return new Command::AddFadePort{clip};
  return new Command::RemoveFadePort{clip, *port};
}

void offerFade(std::vector<Process::UserPorts::NewPort>& ports, const QObject& inside)
{
  if(const auto clip = clipAround(inside); clip && !fadePort(*clip))
    ports.insert(
        ports.begin(),
        {QObject::tr("Fade"), [clip] { return makeSetFadePort(*clip, true); }});
}

void addFadeAction(QMenu& menu, const ClipModel& clip, const score::DocumentContext& ctx)
{
  const auto action = menu.addAction(QObject::tr("Fade port"));
  action->setToolTip(
      QObject::tr("In the clip, a port gives the level of its fades to the effects."));
  action->setCheckable(true);
  action->setChecked(fadePort(clip));
  // Queued: a node of the clip can go away
  QObject::connect(action, &QAction::triggered, &clip, [&clip, &ctx](bool there) {
    if(const auto cmd = makeSetFadePort(clip, there))
      CommandDispatcher<>{ctx.commandStack}.submit(cmd);
  }, Qt::QueuedConnection);
}

Nodal::PortsBlock
portsOf(const ClipModel& clip, bool input, const score::DocumentContext& ctx)
{
  auto& content = clip.content();
  return {content.processes, content, input, ctx};
}

bool isInClips(const Process::Port& port) noexcept
{
  return port.type() == Process::PortType::Message
         || qobject_cast<const Process::Inlet*>(&port);
}

std::vector<Process::Port*>
portsInClips(const Dataflow::UserPortList& ports, bool input)
{
  std::vector<Process::Port*> res;
  const auto take = [&](const auto& all) {
    for(const auto p : all)
      if(isInClips(*p))
        res.push_back(p);
  };
  if(input)
    take(ports.inlets());
  else
    take(ports.outlets());
  return res;
}

Process::Port* findPort(
    const ClipModel& clip, const Process::Port& port, const score::DocumentContext& ctx)
{
  return portsOf(clip, port, ctx).find(PortInside{port});
}

void addPort(
    const ClipModel& clip, const Process::Port& port, const QString& name, int position,
    const score::DocumentContext& ctx)
{
  const PortInside inside{port};
  auto block = portsOf(clip, port, ctx);
  if(const auto there = block.find(inside))
  {
    if(!isInClips(port))
      there->setName(name);
    return;
  }
  // What leaves by itself is first, in the order of the types
  if(const auto node = block.node(); node && !node->inputs())
  {
    const auto& id = static_cast<const Process::Port&>(inside).id();
    const bool byType = !isInClips(port);
    const auto before = ossia::count_if(node->inlets(), [&](const Process::Inlet* in) {
      return isOutput(*in) && (!byType || in->id().val() < id.val());
    });
    position = int(before) + (byType ? 0 : position);
  }
  block.insert(inside, name, position, clip.contentDuration());
}

void removePort(
    const ClipModel& clip, const Process::Port& port, const score::DocumentContext& ctx)
{
  portsOf(clip, port, ctx).remove(PortInside{port});
}
}
