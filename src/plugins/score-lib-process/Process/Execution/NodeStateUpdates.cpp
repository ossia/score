#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>

#include <ossia/dataflow/bypass.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <optional>

namespace Execution
{
namespace
{
// Enough for third-order ambisonics on two layers: beyond, the fade reads the
// input after the node has run, which is the same for one that only reads it.
constexpr int max_fade_channels = 32;

//! Where the input goes through in the node of a process.
struct PassingPorts
{
  //! Only compared: the execution can have replaced them already.
  const ossia::inlet* in{};
  const ossia::outlet* out{};
  //! For ports which are not registered: those of the process, in its order.
  ossia::bypass_route order{};
  //! Another node takes the input in: it is the first one of this kind here.
  std::optional<std::size_t> taken_in{};

  ossia::bypass_route in_node(const ossia::graph_node& node) const noexcept
  {
    ossia::bypass_route r = order;
    if(taken_in)
    {
      const auto same_type
          = [w = *taken_in](const ossia::inlet* p) { return p->which() == w; };
      if(auto it = ossia::find_if(node.root_inputs(), same_type);
         it != node.root_inputs().end())
        r.inlet = int16_t(std::distance(node.root_inputs().begin(), it));
    }
    if(auto it = ossia::find(node.root_inputs(), in); it != node.root_inputs().end())
      r.inlet = int16_t(std::distance(node.root_inputs().begin(), it));
    if(auto it = ossia::find(node.root_outputs(), out); it != node.root_outputs().end())
      r.outlet = int16_t(std::distance(node.root_outputs().begin(), it));
    return r;
  }
};

PassingPorts passingPorts(
    const Process::ProcessModel& proc, const Process::BypassPorts& ports,
    const Context& ctx) noexcept
{
  const auto in = ossia::find(proc.inlets(), ports.inlet);
  const auto out = ossia::find(proc.outlets(), ports.outlet);
  if(in == proc.inlets().end() || out == proc.outlets().end())
    return {};

  PassingPorts r;
  r.order
      = {int16_t(std::distance(proc.inlets().begin(), in)),
         int16_t(std::distance(proc.outlets().begin(), out))};
  const auto& setup = ctx.setup;
  const auto from = setup.inlets.find(*in);
  const auto to = setup.outlets.find(*out);
  if(from != setup.inlets.end())
    r.in = from->second.second;
  if(to != setup.outlets.end())
    r.out = to->second.second;
  if(from != setup.inlets.end() && to != setup.outlets.end()
     && from->second.first != to->second.first)
  {
    r.order.inlet = 0;
    r.taken_in = portKind(ports.inlet->type());
  }
  return r;
}

PassingPorts
passingPorts(const Process::ProcessModel& proc, const Context& ctx) noexcept
{
  const auto ports = proc.bypassPorts();
  return ports ? passingPorts(proc, *ports, ctx) : PassingPorts{};
}

struct Buffers
{
  std::unique_ptr<ossia::bypass_buffers> buffers;
  std::vector<PassingPorts> more;

  explicit operator bool() const noexcept { return bool(buffers); }

  //! On the execution thread, the first time only: there is room for them.
  void set(ossia::graph_node& node)
  {
    for(const auto& p : more)
      if(const auto route = p.in_node(node); route.valid())
        buffers->more.push_back(route);
    node.set_bypass_buffers(buffers);
  }
};

Buffers bypassBuffers(const Process::ProcessModel& proc, const Context& ctx)
{
  const auto ports = proc.bypassPorts();
  const auto more = ports ? proc.otherBypassPorts() : std::vector<Process::BypassPorts>{};
  const auto is_audio = [](const Process::BypassPorts& p) {
    return p.inlet->type() == Process::PortType::Audio;
  };
  const bool audio = ports && (is_audio(*ports) || ossia::any_of(more, is_audio));
  const auto is_midi
      = [](const Process::Port* p) { return p->type() == Process::PortType::Midi; };
  const auto midi = ossia::count_if(proc.inlets(), is_midi)
                    + ossia::count_if(proc.outlets(), is_midi);
  if(!ports && midi == 0)
    return {};
  Buffers res{std::make_unique<ossia::bypass_buffers>(
      audio ? max_fade_channels : 0,
      std::max(ctx.execState->bufferSize, ctx.execState->maxBufferSize), int(midi))};
  res.buffers->more.reserve(more.size());
  res.more.reserve(more.size());
  for(const auto& p : more)
    res.more.push_back(passingPorts(proc, p, ctx));
  return res;
}
}

std::array<QMetaObject::Connection, 4> setupNodeStateUpdates(
    Process::ProcessModel& model, ProcessComponent& component, const Context& context,
    QObject* receiver)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const std::shared_ptr<ossia::time_process> process = component.OSSIAProcessPtr();
  if(model.bypassed())
  {
    ossia::bypass_route route;
    if(process->node)
    {
      if(auto buffers = bypassBuffers(model, context))
        buffers.set(*process->node);
      route = passingPorts(model, context).in_node(*process->node);
    }
    process->bypass(true, route);
  }
  if(model.muted())
  {
    if(process->node)
      process->node->set_mute(true);
    // After what the process contains, which it queued
    context.executionQueue.enqueue([process] { process->mute(true); });
  }

  const auto mute = [weak = context.weakSelf(), process](bool b) {
    if(auto ctx = weak.lock())
      ctx->executionQueue.enqueue([process, b] { process->mute(b); });
  };
  const auto bypass = [weak = context.weakSelf(), process, &model] {
    const auto ctx = weak.lock();
    if(!ctx)
      return;

    const bool bypassed = model.bypassed();
    ctx->executionQueue.enqueue(
        [process, bypassed, ports = passingPorts(model, *ctx),
         buffers = bypassed ? bypassBuffers(model, *ctx) : Buffers{},
         gcq_ptr = ctx->weakGCQueue()]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      ossia::bypass_route route;
      if(process->node)
      {
        if(buffers)
          buffers.set(*process->node);
        route = ports.in_node(*process->node);
      }
      process->bypass(bypassed, route);
      if(buffers || buffers.more.capacity() > 0)
        if(auto gcq = gcq_ptr.lock())
          gcq->enqueue(gc(std::move(buffers)));
    });
  };
  // The ports the input goes through may change along with the others.
  const auto update_ports = [bypass, &model] {
    if(model.bypassed())
      bypass();
  };

  using Proc = Process::ProcessModel;
  return {
      QObject::connect(&model, &Proc::mutedChanged, receiver, mute),
      QObject::connect(&model, &Proc::bypassedChanged, receiver, bypass),
      QObject::connect(&model, &Proc::inletsChanged, receiver, update_ports),
      QObject::connect(&model, &Proc::outletsChanged, receiver, update_ports)};
}
}
