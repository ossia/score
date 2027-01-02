#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Curve/CurveConversion.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/editor/curve/curve.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <memory>

namespace Execution
{

inline std::pair<std::optional<ossia::tempo_curve>, Scenario::TempoProcess*>
tempoCurve(const Scenario::IntervalModel& itv, const Execution::Context& ctx)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // TODO
  if(auto proc = itv.tempoCurve())
  {
    auto& curve = proc->curve();
    // TODO recompute whenever tempo changes
    const auto defaultdur = itv.duration.defaultDuration().msec();
    auto scale_x = [&ctx, defaultdur](double val) -> int64_t {
      return ctx.time(TimeVal::fromMsecs(val * defaultdur)).impl;
    };
    auto scale_y = [=](double val) -> double {
      using namespace Scenario;
      return val * (TempoProcess::max - TempoProcess::min) + TempoProcess::min;
    };

    ossia::tempo_curve t;

    const auto& segt_data = curve.sortedSegments();
    if(segt_data.size() != 0)
    {
      t = std::move(*Engine::score_to_ossia::curve<int64_t, double>(
          scale_x, scale_y, segt_data, {}));
    }

    return {std::optional<ossia::tempo_curve>{std::move(t)}, proc};
  }
  else
  {
    return {};
  }
}
inline ossia::time_signature_map
timeSignatureMap(const Scenario::IntervalModel& itv, const Execution::Context& ctx)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  ossia::time_signature_map ret;
  for(const auto& [time, sig] : itv.timeSignatureMap())
  {
    ret[ctx.time(time)] = sig;
  }
  return ret;
}

inline bool outletsHaveOwnNodes(const Process::ProcessModel& proc) noexcept
{
  const auto ports = proc.userPorts();
  return ports && ports->haveOwnNodes();
}

//! Whether the node of the process forwards what is inside, whatever outlets the
//! process has: only its audio has an edge to the parent.
inline bool outletsForward(const Process::ProcessModel& proc) noexcept
{
  const auto ports = proc.userPorts();
  return ports && ports->outletsForward();
}

//! What a process sends to its parent
struct Propagated
{
  ossia::pod_vector<std::size_t> outlets{};
  //! Each only while no other cable of the outlet is on, see
  //! Process::isInMixedGraph
  bool alone{};
};

//! The outputs of the node of the process that go to its parent
inline Propagated propagatedOutlets(const Process::ProcessModel& proc) noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto& outlets = proc.outlets();
  Propagated res;
  res.alone = ossia::any_of(
      outlets, [](const Process::Outlet* o) { return Process::isInMixedGraph(*o); });
  if(outletsHaveOwnNodes(proc))
  {
    res.outlets.push_back(0);
    return res;
  }
  if(outletsForward(proc))
  {
    if(ossia::none_of(outlets, [](const Process::Outlet* o) {
         return o->type() == Process::PortType::Audio && !Process::isSentToParent(*o);
       }))
      res.outlets.push_back(0);
    return res;
  }
  for(std::size_t i = 0; i < outlets.size(); i++)
  {
    if(outlets[i]->type() != Process::PortType::Message
       && Process::isSentToParent(*outlets[i]))
      res.outlets.push_back(i);
  }
  return res;
}

//! Calls \p changed when Process::isSentToParent does.
template <typename F>
void watchSentToParent(const Process::Outlet& outlet, QObject& receiver, F changed)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto check = [&outlet, changed = std::move(changed),
                      sent = std::make_shared<bool>(Process::isSentToParent(outlet))] {
    if(const bool now = Process::isSentToParent(outlet);
       std::exchange(*sent, now) != now)
      changed();
  };
  QObject::connect(&outlet, &Process::Outlet::propagateChanged, &receiver, check);
  QObject::connect(&outlet, &Process::Port::cablesChanged, &receiver, check);
  QObject::connect(&outlet, &Process::Port::cableSwitched, &receiver, check);
}
inline void unwatchSentToParent(const Process::Outlet& outlet, QObject& receiver)
{
  QObject::disconnect(&outlet, &Process::Outlet::propagateChanged, &receiver, nullptr);
  QObject::disconnect(&outlet, &Process::Port::cablesChanged, &receiver, nullptr);
  QObject::disconnect(&outlet, &Process::Port::cableSwitched, &receiver, nullptr);
}

//! Where what a process sends to its parent stands among what the others do,
//! from bottom to top: the processes added last are above.
inline int32_t stackingOrder(const Process::ProcessModel& proc) noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto rank = [&proc](const auto& siblings) {
    int32_t i = 0;
    for(auto& p : siblings)
    {
      if(&p == &proc)
        break;
      i++;
    }
    return i;
  };
  if(auto itv = qobject_cast<const Scenario::IntervalModel*>(proc.parent()))
    return rank(itv->processes);
  if(auto host = Process::asHost(static_cast<const QObject*>(proc.parent())))
    return rank(host->childProcesses());
  return 0;
}

//! The intervals higher on the screen are above.
inline int32_t stackingOrder(const Scenario::IntervalModel& itv) noexcept
{
  return -int32_t(itv.heightPercentage() * 1e6);
}

/**
 * The ports that the parents of a process may lack for what it sends them that
 * is not audio, made in the UI thread; what is left of them goes back there.
 */
struct ForwardStock
{
  std::unique_ptr<ossia::nodes::forward_ports> ports;
  std::weak_ptr<GCCommandQueue> gc_queue;
  //! Something was not connected: it needed more ports than there were
  bool missing{};

  ~ForwardStock()
  {
    if(missing)
      ossia::logger().error(
          "Execution: an output could not be sent to its parents, play again");
  }

  //! For each of the nodes above the one of \p object, or above those of its
  //! outlets if they have their own
  static std::unique_ptr<ForwardStock> make(const QObject& object, const Context& ctx)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    const auto own = [](const QObject& o) {
      const auto proc = qobject_cast<const Process::ProcessModel*>(&o);
      return proc && outletsHaveOwnNodes(*proc);
    };
    int count = own(object);
    for(auto p = object.parent(); p; p = p->parent())
      if(qobject_cast<const Scenario::IntervalModel*>(p)
         || qobject_cast<const Process::ProcessModel*>(p))
        count += 1 + own(*p);
    return std::make_unique<ForwardStock>(
        ossia::nodes::forward_ports::make(count), ctx.weakGCQueue());
  }

  //! Null when the process only sends audio
  static std::unique_ptr<ForwardStock>
  makeFor(const Process::ProcessModel& proc, const Context& ctx)
  {
    for(auto outlet : proc.outlets())
      if(outlet->propagate() && ossia::nodes::forward_node::is_lazy(portKind(outlet->type())))
        return make(proc, ctx);
    return {};
  }

  //! Null when nothing in \p host sends something else than audio to it
  static std::unique_ptr<ForwardStock>
  makeForContent(const Process::ProcessModel& host, const Context& ctx)
  {
    for(auto outlet : host.findChildren<Process::Outlet*>())
      if(outlet->propagate() && outlet->parent() != &host
         && !qobject_cast<const Scenario::IntervalModel*>(outlet->parent())
         && ossia::nodes::forward_node::is_lazy(portKind(outlet->type())))
        return make(host, ctx);
    return {};
  }

  static void release(std::unique_ptr<ForwardStock> self)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(!self)
      return;
    if(auto q = self->gc_queue.lock())
      q->enqueue(gc(std::move(self)));
  }
};

//! The propagated outlets of a process go to its parent's node: those of a node
//! that itself gathers what others propagate go there for that, but for its
//! audio.
inline void connectPropagated(
    const ossia::node_ptr& process_node, const ossia::node_ptr& interval_node,
    ossia::graph_interface& g, const Propagated& propagated, int32_t order,
    ForwardStock* stock) noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto parent = std::dynamic_pointer_cast<ossia::nodes::forward_node>(interval_node);
  if(!parent)
    return;

  const auto fw = std::dynamic_pointer_cast<ossia::nodes::forward_node>(process_node);
  std::unique_ptr<ossia::nodes::forward_ports> none;
  auto& ports = stock ? stock->ports : none;
  bool ok = !fw || ossia::nodes::set_forward_parent(g, fw, parent, order, ports);
  const auto& outs = process_node->root_outputs();
  for(std::size_t i : propagated.outlets)
  {
    if(i >= outs.size())
      continue;

    auto& out = *outs[i];
    if(out.which() == ossia::audio_port::which)
      ossia::nodes::connect_forward(
          g, process_node, out, parent, 0, ports, propagated.alone);
    else if(!fw)
      ok &= ossia::nodes::connect_forward(g, process_node, out, parent, order, ports);
  }
  if(stock)
    stock->missing |= !ok;
}

inline void updatePropagated(
    const ossia::node_ptr& process_node, const ossia::node_ptr& interval_node,
    ossia::graph_interface& g, std::size_t port_idx, bool is_propagated,
    int32_t order, ForwardStock* stock, bool alone = false) noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  const auto& outs = process_node->root_outputs();

  if(port_idx >= outs.size())
    return;

  auto parent = std::dynamic_pointer_cast<ossia::nodes::forward_node>(interval_node);
  if(!parent)
    return;

  auto& outlet = *outs[port_idx];
  const bool audio = outlet.which() == ossia::audio_port::which;
  if(!audio && dynamic_cast<ossia::nodes::forward_node*>(process_node.get()))
    return;

  // Remove cables if depropagated, add cables if repropagated
  std::unique_ptr<ossia::nodes::forward_ports> none;
  if(!is_propagated)
    ossia::nodes::disconnect_forward(g, outlet, *parent);
  else if(!ossia::nodes::connect_forward(
              g, process_node, outlet, parent, audio ? 0 : order,
              stock ? stock->ports : none, audio && alone)
          && stock)
    stock->missing = true;
}

//! What the process sends to its parent takes its new place.
inline void reorderPropagated(
    const ossia::node_ptr& process_node, const ossia::node_ptr& interval_node,
    ossia::graph_interface& g, int32_t order) noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  if(auto fw = std::dynamic_pointer_cast<ossia::nodes::forward_node>(process_node))
  {
    ossia::nodes::set_forward_parent(
        g, fw, std::dynamic_pointer_cast<ossia::nodes::forward_node>(interval_node),
        order);
    return;
  }
  for(auto out : process_node->root_outputs())
    if(out->which() != ossia::audio_port::which)
      for(auto e : out->targets)
        if(e->in_node == interval_node)
          e->set_order(order);
}

struct AddProcess
{
  // Note : this looks a bit wtf, it is to handle RawPtrExecution
  std::shared_ptr<ossia::time_interval> cst;
  ossia::time_interval* cst_ptr{};
  std::weak_ptr<ossia::time_process> oproc_weak;
  std::weak_ptr<ossia::graph_interface> g_weak;
  Propagated propagated;
  std::unique_ptr<ForwardStock> stock;
  int32_t order{};

  void operator()() noexcept
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto oproc = oproc_weak.lock();
    if(!oproc)
      return;

    auto g = g_weak.lock();
    if(!g)
      return;

    cst_ptr->add_time_process(oproc);
    if(!oproc->node)
      return;

    connectPropagated(
        oproc->node, cst_ptr->node, *g, propagated, order, stock.get());
    ForwardStock::release(std::move(stock));
  }
};

struct RecomputePropagate
{
  const Execution::Context& system;
  Process::ProcessModel& proc;
  std::weak_ptr<ossia::graph_node> cst_node_weak;
  std::weak_ptr<ossia::time_process> oproc_weak;
  std::weak_ptr<ossia::graph_interface> g_weak;
  Process::Outlet* outlet{};

  void operator()() const noexcept
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);

    // TODO find a better way !
    auto port_index
        = std::distance(proc.outlets().begin(), ossia::find(proc.outlets(), outlet));
    const bool propagate = Process::isSentToParent(*outlet);

    std::unique_ptr<ForwardStock> stock;
    if(propagate && ossia::nodes::forward_node::is_lazy(portKind(outlet->type())))
      stock = ForwardStock::make(proc, system);

    system.executionQueue.enqueue(
        [cst_node_weak = this->cst_node_weak, g_weak = this->g_weak,
         oproc_weak = this->oproc_weak, port_index, propagate,
         alone = Process::isInMixedGraph(*outlet), order = stackingOrder(proc),
         stock = std::move(stock)]() mutable {
      const auto g = g_weak.lock();
      if(!g)
        return;

      const auto cst_node = cst_node_weak.lock();
      if(!cst_node)
        return;

      const auto oproc = oproc_weak.lock();
      if(!oproc)
        return;

      const auto& proc_node = oproc->node;
      if(!oproc->node)
        return;

      updatePropagated(
          proc_node, cst_node, *g, port_index, propagate, order, stock.get(), alone);
      ForwardStock::release(std::move(stock));
    });
  }
};

template <typename T>
struct ReconnectOutlets
{
  T& component;
  std::weak_ptr<ossia::graph_node> fw_node;

  Process::ProcessModel& proc;
  std::weak_ptr<ossia::time_process> oproc_weak;

  std::weak_ptr<ossia::graph_interface> g_weak;

  void operator()() const noexcept
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(outletsHaveOwnNodes(proc) || outletsForward(proc))
      return;
    for(Process::Outlet* outlet : proc.outlets())
    {
      if(outlet->type() == Process::PortType::Message)
        continue;
      unwatchSentToParent(*outlet, component);
      const RecomputePropagate recompute{
          component.system(), proc, fw_node, oproc_weak, g_weak, outlet};
      watchSentToParent(*outlet, component, recompute);
    }
  }
};

//! ProcessComponent::portsReplaced: the propagation edges follow the model's
//! flags again. The list is taken now, in the UI thread, from the ports the
//! node was just rebuilt for; updatePropagated() only adds what is missing
//! and removes what is not wanted, so the outlets that kept their port keep
//! their edge.
struct HandlePortsReplaced
{
  std::weak_ptr<ossia::graph_node> cst_node_weak;
  std::weak_ptr<ossia::time_process> oproc_weak;
  std::weak_ptr<ossia::graph_interface> g_weak;
  Process::ProcessModel& proc;
  const Execution::Context& system;

  void operator()(Execution::Transaction* commands) const noexcept
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    commands->push_back([cst_node_weak = this->cst_node_weak,
                         oproc_weak = this->oproc_weak, g_weak = this->g_weak,
                         propagated = propagatedOutlets(proc),
                         order = stackingOrder(proc),
                         stock = ForwardStock::makeFor(proc, system)]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      auto cst_node = cst_node_weak.lock();
      if(!cst_node)
        return;
      auto g = g_weak.lock();
      if(!g)
        return;
      auto oproc = oproc_weak.lock();
      if(!oproc || !oproc->node)
        return;

      const std::size_t n = oproc->node->root_outputs().size();
      for(std::size_t i = 0; i < n; i++)
        updatePropagated(
            oproc->node, cst_node, *g, i, ossia::contains(propagated.outlets, i),
            order, stock.get(), propagated.alone);
      ForwardStock::release(std::move(stock));
    });
  }
};

struct HandleNodeChange
{
  std::weak_ptr<ossia::graph_node> cst_node_weak;
  std::weak_ptr<ossia::time_process> oproc_weak;
  std::weak_ptr<ossia::time_interval> itv_weak;
  std::weak_ptr<ossia::graph_interface> g_weak;
  Process::ProcessModel& proc;
  const Execution::Context& system;

  void operator()(
      const ossia::node_ptr& old_node, const ossia::node_ptr& new_node,
      Execution::Transaction* commands) const noexcept
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);

    // Re-seek the resampler to the current model time so a file swap
    // on a running interval lands in phase.
    commands->push_back([oproc_weak = this->oproc_weak, itv_weak = this->itv_weak] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto itv = itv_weak.lock())
      {
        if(auto oproc = oproc_weak.lock())
        {
          const auto date = itv->get_date();
          if(date.impl != 0)
          {
            oproc->transport(date, itv->current_transport_info());
          }
        }
      }
    });

    // In-place reload: skip the rewire to avoid a momentary audio break.
    if(old_node == new_node)
      return;

    commands->push_back([cst_node_weak = this->cst_node_weak, g_weak = this->g_weak,
                         propagated = propagatedOutlets(proc), old_node,
                         new_node, order = stackingOrder(proc),
                         stock = ForwardStock::makeFor(proc, system)]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      auto cst_node = cst_node_weak.lock();
      if(!cst_node)
        return;
      auto g = g_weak.lock();
      if(!g)
        return;

      // Remove propagate edges from the old node
      if(old_node)
      {
        ossia::graph_node& n = *old_node;
        for(auto& outlet : n.root_outputs())
        {
          if(outlet->fallback && outlet->fallback->in_node == cst_node)
            g->disconnect(outlet->fallback);
          auto targets = outlet->targets;
          for(auto e : targets)
          {
            if(e->in_node.get() == cst_node.get())
            {
              g->disconnect(e);
            }
          }
        }
      }

      // Add edges to the new node
      if(new_node)
      {
        connectPropagated(new_node, cst_node, *g, propagated, order, stock.get());
        ForwardStock::release(std::move(stock));
      }
    });
  }
};

}
