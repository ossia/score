#include <State/Address.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/InletSources.hpp>
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Execution/FreedOffAudioNode.hpp>
#include <Process/Execution/GraphicsForwarding.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionFunctions.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/ScenePatterns.hpp>

#include <score/document/DocumentInterface.hpp>

#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableReference.hpp>

#include <core/document/Document.hpp>

#include <QPointer>
#include <QDebug>
#include <QTimer>

#include <ossia/dataflow/bypass.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/for_each_port.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/step_pattern_switch.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <bit>

namespace Execution
{

namespace
{
struct ContextEnqueuer
{
  SetupContext& self;
  template <typename F>
  void operator()(F&& f)
  {
    static_assert(std::is_nothrow_move_constructible_v<F>);
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    self.context.executionQueue.enqueue(std::move(f));
  }
};
struct VectorEnqueuer
{
  Transaction& vec;
  template <typename F>
  void operator()(F&& f)
  {
    static_assert(std::is_nothrow_move_constructible_v<F>);
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    vec.push_back(std::move(f));
  }
};

// Changed from lambda to explicit struct to improve debuggability
static auto enqueue_in_context(SetupContext& self) noexcept
{
  return ContextEnqueuer{self};
}

static auto enqueue_in_vector(Transaction& vec) noexcept
{
  return VectorEnqueuer{vec};
}
}
static constinit const ossia::net::node_base* leaving_node{};

LeavingNode::LeavingNode(const ossia::net::node_base& root) noexcept
    : m_previous{std::exchange(leaving_node, &root)}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
}

LeavingNode::~LeavingNode()
{
  leaving_node = m_previous;
}

ossia::net::node_base*
findNode(const ossia::execution_state& st, const State::Address& addr)
{
  auto& devs = st.edit_devices();
  auto dev_p = ossia::find_if(
      devs, [d = addr.device.toStdString()](auto& dev) { return dev->get_name() == d; });
  if(dev_p == devs.end())
    return nullptr;
  auto res = ossia::net::find_node(
      (*dev_p)->get_root_node(), addr.path.join("/").toStdString());
  if(leaving_node)
    for(const auto* n = res; n; n = n->get_parent())
      if(n == leaving_node)
        return nullptr;
  return res;
}

std::optional<ossia::destination> makeDestination(
    const ossia::execution_state& devices, const State::AddressAccessor& addr)
{
  auto n = findNode(devices, addr.address);
  if(!n)
    return {};

  auto p = n->get_parameter();
  if(!p)
    return {};

  auto& qual = addr.qualifiers.get();
  return ossia::destination{*p, qual.accessors, qual.unit};
}

std::optional<ossia::destination> messageDestination(
    const ossia::execution_state& devices, LocalTree::ScriptableTreeBase* tree,
    const State::AddressAccessor& addr, const ossia::value& sample)
{
  if(!sample.valid())
    return {};
  if(auto dest = makeDestination(devices, addr))
    return dest;
  if(tree)
    if(auto* p = tree->reserve(addr.address, sample))
    {
      const auto& qual = addr.qualifiers.get();
      return ossia::destination{*p, qual.accessors, qual.unit};
    }
  return {};
}

template <typename Impl>
void SetupContext::disconnect_cable_impl(const Process::Cable& c, Impl&& impl)
{
  if(!context.created) {
    return;
  }
  auto it = m_cables.find(c.id());
  if(it != m_cables.end())
  {
    impl([cable = it->second, graph = context.execGraph] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      graph->disconnect(cable);
    });
    // The edge is gone from the graph: a later connectCable() for the same
    // id makes a new one, and whoever asks whether the cable is wired up
    // (a node rebuilding its ports) must not find this one.
    m_cables.erase(it);
  }
  if(auto sink = c.sink().try_find(context.doc))
    targetChanged(*sink);
}

//! With the cables that are off, those of the other inlets too as the engine counts
//! them by node, and the address. A new cable is connected before its port knows it.
static std::size_t mergedStreams(
    const Process::Port& sink, const Process::Cable& added,
    const score::DocumentContext& ctx)
{
  std::size_t off = 0;
  if(auto process = qobject_cast<const Process::ProcessModel*>(sink.parent()))
    for(const auto* inlet : process->inlets())
      if(inlet != &sink)
        off += ossia::count_if(inlet->cables(), [&](const Path<Process::Cable>& c) {
          const auto* cable = c.try_find(ctx);
          return cable && !cable->enabled();
        });

  const auto& cables = sink.cables();
  const bool known = ossia::any_of(cables, [&](const Path<Process::Cable>& c) {
    return c.unsafePath().vec().back().id() == added.id().val();
  });
  return cables.size() + !known + sink.address().isSet() + off;
}

template <typename Impl>
void SetupContext::connect_cable_impl(Process::Cable& cable, Impl&& impl)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!context.created) {
    return;
  }
  ossia::node_ptr source_node{}, sink_node{};
  ossia::outlet_ptr source_port{};
  ossia::inlet_ptr sink_port{};
  if(auto port_src = cable.source().try_find(context.doc))
  {
    auto it = outlets.find(port_src);
    if(it != outlets.end())
    {
      source_node = it->second.first;
      source_port = it->second.second;
    }
  }
  if(auto port_snk = cable.sink().try_find(context.doc))
  {
    targetChanged(*port_snk);
    auto it = inlets.find(port_snk);
    if(it != inlets.end())
    {
      sink_node = it->second.first;
      sink_port = it->second.second;
    }
  }

  if(source_node && sink_node && source_port && sink_port)
  {
    ossia::midi_merge_rooms merges;
    if(sink_port->which() == ossia::midi_port::which)
    {
      merges.add_cables(
          sink_port,
          mergedStreams(*cable.sink().try_find(context.doc), cable, context.doc));
      merges.make();
    }

    ossia::edge_ptr edge;
    switch(cable.type())
    {
      case Process::CableType::ImmediateStrict: {
        edge = context.execGraph->allocate_edge(
            ossia::immediate_strict_connection{}, std::move(source_port),
            std::move(sink_port), std::move(source_node), std::move(sink_node));
        break;
      }
      case Process::CableType::ImmediateGlutton: {
        edge = context.execGraph->allocate_edge(
            ossia::immediate_glutton_connection{}, std::move(source_port),
            std::move(sink_port), std::move(source_node), std::move(sink_node));
        break;
      }
      case Process::CableType::DelayedStrict: {
        edge = context.execGraph->allocate_edge(
            ossia::delayed_strict_connection{}, std::move(source_port),
            std::move(sink_port), std::move(source_node), std::move(sink_node));
        break;
      }
      case Process::CableType::DelayedGlutton: {
        edge = context.execGraph->allocate_edge(
            ossia::delayed_glutton_connection{}, std::move(source_port),
            std::move(sink_port), std::move(source_node), std::move(sink_node));
        break;
      }
    }

    edge->order = cable.order();
    edge->rank = m_cableRank++;
    edge->off = !cable.enabled();
    m_cables[cable.id()] = edge;
    connect(
        &cable, &Process::Cable::orderChanged, this, &SetupContext::updateCableOrder,
        Qt::UniqueConnection);
    connect(
        &cable, &Process::Cable::enabledChanged, this,
        &SetupContext::updateCableEnabled, Qt::UniqueConnection);
    impl([edge, graph = context.execGraph, merges = std::move(merges)]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      merges.install();
      graph->connect(std::move(edge));
    });
  }
}

// Pushed once, when the node is registered; the address machinery never touches
// `type` afterwards.
template <typename T, typename Impl>
static void set_declared_unit_impl(
    const Process::Port& proc_port, const T& port, Impl&& append)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const ossia::unit_t& u = proc_port.unit().get();
  if(!u)
    return;

  append([port, u] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(ossia::value_port* dat = port->template target<ossia::value_port>())
    {
      // A unit the node declared is more precise than the widget's and wins; a
      // plain value type does not.
      if(!dat->type.target<ossia::unit_t>())
        dat->type = u;
    }
  });
}

static bool hasPort(const ossia::graph_node& node, const ossia::inlet* port) noexcept
{
  return ossia::any_of_inlet(node, [port](const ossia::inlet& p) { return &p == port; });
}
static bool hasPort(const ossia::graph_node& node, const ossia::outlet* port) noexcept
{
  return ossia::any_of_outlet(node, [port](const ossia::outlet& p) { return &p == port; });
}

//! An address that is off leaves its place to the published parameter
static bool readsPublished(const Process::Port& port)
{
  auto inlet = qobject_cast<const Process::Inlet*>(&port);
  return inlet && inlet->addressUse() == Process::AddressUse::Off
         && LocalTree::scriptableAddress(port).isSet();
}

// Without an explicit address, a scriptable port uses its published parameter
static State::AddressAccessor effectiveAddress(const Process::Port& port)
{
  if(port.address().isSet() && !readsPublished(port))
    return port.address();
  return State::AddressAccessor{LocalTree::scriptableAddress(port)};
}

uint8_t SetupContext::sourceFlags(const Process::Inlet& inlet) const
{
  using enum Process::AddressUse;
  if(!inlet.address().isSet() || readsPublished(inlet))
    return ossia::inlet::address_default;

  const auto use = inlet.addressUse();
  const bool scenes = followsScenes(inlet);
  if(use == WhenIdle && !scenes)
    return ossia::inlet::address_default;

  uint8_t res = use == Off ? ossia::inlet::address_off : ossia::inlet::address_default;
  if(!inlet.cables().empty() || inlet.savedSceneFollow())
    res |= ossia::inlet::address_listened;
  if(scenes || Process::hasCableOn(inlet))
    res |= ossia::inlet::address_mixed;
  return res;
}

template <typename Impl>
void SetupContext::update_sources_impl(const Process::Inlet& inlet, Impl&& impl)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(context.retired)
    return;
  const auto it = inlets.find(const_cast<Process::Inlet*>(&inlet));
  if(it == inlets.end())
    return;
  const auto flags = sourceFlags(inlet);
  const auto sent = m_sourceFlags.find(&inlet);
  if(flags == (sent != m_sourceFlags.end() ? sent->second : ossia::inlet::address_default))
    return;
  if(flags != ossia::inlet::address_default)
    m_sourceFlags.insert_or_assign(&inlet, flags);
  else
    m_sourceFlags.erase(sent);
  impl([wn = std::weak_ptr{it->second.first}, port = it->second.second,
        ws = std::weak_ptr{context.execState}, flags] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto n = wn.lock();
    auto s = ws.lock();
    if(n && s && hasPort(*n, port))
      s->set_address_use(*port, flags);
  });
}

void SetupContext::updateSources(const Process::Inlet& inlet)
{
  update_sources_impl(inlet, enqueue_in_context(*this));
}

template <typename Port_T, typename OssiaPort_T, typename Impl>
void SetupContext::bind_address(
    Port_T& proc_port, const OssiaPort_T& ossia_port,
    const std::shared_ptr<ossia::graph_node>& node, RegisteredPorts::connections& cons,
    Impl&& impl)
{
  for(auto& con : cons)
    QObject::disconnect(con);
  cons.clear();

  // The ossia port is looked up when this runs: a queued call can arrive after
  // a program change has replaced the one the port was bound with.
  auto rebind = [this, port = QPointer<Process::Port>{&proc_port}] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(port)
      this->rebind(port.data());
  };
  cons.push_back(connect(&proc_port, &Process::Port::addressChanged, this, rebind));
  // Queued: the namespace updates the published address on these signals too
  cons.push_back(connect(
      &proc_port, &Process::Port::scriptableChanged, this, rebind, Qt::QueuedConnection));
  cons.push_back(connect(
      &proc_port, &Process::Port::exposedChanged, this, rebind, Qt::QueuedConnection));
  if(auto proc = Process::parentProcess(&proc_port))
    cons.push_back(connect(
        proc, &Process::ProcessModel::scriptableChanged, this, rebind,
        Qt::QueuedConnection));
  follow_published();
  set_declared_unit_impl(proc_port, ossia_port, impl);

  // Also registers the port with the execution state once the address resolves.
  set_destination_impl(context, effectiveAddress(proc_port), ossia_port, node, impl);
}

template <typename Impl>
void SetupContext::register_inlet_impl(
    Process::Inlet& proc_port, const ossia::inlet_ptr& ossia_port,
    const std::shared_ptr<ossia::graph_node>& node, Impl&& impl)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  SCORE_ASSERT(node);
  SCORE_ASSERT(ossia_port);

  bind_address(
      proc_port, ossia_port, node, runtime_connections[node].inlets[&proc_port], impl);

  // Assigned: an entry left at this address must not win over the port
  inlets.insert_or_assign(&proc_port, std::make_pair(node, ossia_port));
  runtime_connections[node].inlets[&proc_port].push_back(connect(
      &proc_port, &QObject::destroyed, this,
      [this, inlet = &proc_port] { forgetPort(inlets, inlet); }));
  runtime_connections[node].inlets[&proc_port].push_back(connect(
      &proc_port, &Process::Inlet::sceneFollowChanged, this,
      [this, inlet = &proc_port] {
    updateFollower(*inlet);
    updateSources(*inlet);
  }));
  runtime_connections[node].inlets[&proc_port].push_back(connect(
      &proc_port, &Process::Port::cablesChanged, this,
      [this, inlet = &proc_port] {
    if(inlet->savedSceneFollow() && Process::choosesPattern(*inlet))
      updateFollower(*inlet);
    updateSources(*inlet);
  }));
  runtime_connections[node].inlets[&proc_port].push_back(connect(
      &proc_port, &Process::Inlet::addressUseChanged, this,
      [this, inlet = &proc_port] { useChanged(*inlet); }));
  m_sourceFlags.erase(&proc_port);
  update_sources_impl(proc_port, impl);
  updateFollower(proc_port);
  targetChanged(proc_port);
}

std::size_t portKind(Process::PortType t) noexcept
{
  switch(t)
  {
    case Process::PortType::Audio:
      return ossia::audio_port::which;
    case Process::PortType::Midi:
      return ossia::midi_port::which;
    case Process::PortType::Texture:
      return ossia::texture_port::which;
    case Process::PortType::Geometry:
      return ossia::geometry_port::which;
    case Process::PortType::Message:
      break;
  }
  return ossia::value_port::which;
}

ossia::nodes::graphics_forward* SetupContext::graphicsForward() const
{
  for(auto plug : context.doc.pluginModels())
    if(auto g = dynamic_cast<GraphicsForwarding*>(plug))
      return &g->graphicsForward();
  return nullptr;
}

template <typename Impl>
void SetupContext::register_node_impl(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node, Impl&& exec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    std::weak_ptr<ossia::graph_interface> wg = context.execGraph;
    exec([wg, node = node]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto g = wg.lock())
        g->add_node(std::move(node));
    });

    if(auto fw = dynamic_cast<ossia::nodes::forward_node*>(node.get()))
    {
      // Its audio ports. The other ports of the process, if any, belong to
      // other nodes, or are registered by its component.
      const auto is_audio = [](const Process::Port* p) {
        return p->type() == Process::PortType::Audio;
      };
      if(auto it = ossia::find_if(proc_inlets, is_audio); it != proc_inlets.end())
        register_inlet_impl(**it, &fw->audio_in, node, exec);
      if(auto it = ossia::find_if(proc_outlets, is_audio); it != proc_outlets.end())
        register_outlet_impl(**it, &fw->audio_out, node, exec);
      return;
    }

    const std::size_t proc_n_inlets = proc_inlets.size();
    const std::size_t proc_n_outlets = proc_outlets.size();

    const std::size_t ossia_n_inlets = node->root_inputs().size();
    const std::size_t ossia_n_outlets = node->root_outputs().size();

    std::size_t n_inlets = std::min(proc_n_inlets, ossia_n_inlets);
    std::size_t n_outlets = std::min(proc_n_outlets, ossia_n_outlets);

    for(std::size_t i = 0; i < n_inlets; i++)
    {
      register_inlet_impl(*proc_inlets[i], node->root_inputs()[i], node, exec);
    }

    for(std::size_t i = 0; i < n_outlets; i++)
    {
      register_outlet_impl(*proc_outlets[i], node->root_outputs()[i], node, exec);
    }
  }
}

std::shared_ptr<ossia::graph_node>
SetupContext::inputNode(const std::shared_ptr<ossia::graph_node>& node) const noexcept
{
  auto it = input_nodes.find(node.get());
  return it != input_nodes.end() ? it->second : nullptr;
}

//! Those of the node of the process
static const Process::Outlets& nodeOutlets(const Process::ProcessModel& proc) noexcept
{
  static const Process::Outlets none;
  const auto ports = proc.userPorts();
  return ports && (ports->haveOwnNodes() || ports->outletsForward()) ? none
                                                                    : proc.outlets();
}

//! Those that forward are registered beside the process, and go with it.
static const Process::Outlets& leavingOutlets(const Process::ProcessModel& proc) noexcept
{
  static const Process::Outlets none;
  const auto ports = proc.userPorts();
  return ports && ports->haveOwnNodes() ? none : proc.outlets();
}

static const Process::Inlets& nodeInlets(const Process::ProcessModel& proc) noexcept
{
  static const Process::Inlets none;
  const auto ports = proc.userPorts();
  return ports && ports->inletsHaveOwnNode() ? none : proc.inlets();
}

SharedPorts::~SharedPorts() = default;

std::pair<ossia::node_ptr, ossia::inlet_ptr> SharedPorts::sink(const Id<Process::Port>&)
{
  return {};
}

ossia::small_vector<SharedPorts*, 2>
SetupContext::findSharedPorts(const QObject& object) const noexcept
{
  ossia::small_vector<SharedPorts*, 2> res;
  for(auto p = object.parent(); p; p = p->parent())
  {
    if(const auto it = sharedPorts.find(p); it != sharedPorts.end())
      res.push_back(it->second);
    if(qobject_cast<const Process::ProcessModel*>(p))
      break;
  }
  return res;
}

void SetupContext::register_node(
    const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto in = inputNode(node))
  {
    register_node(proc.inlets(), {}, in);
    register_node({}, nodeOutlets(proc), node);
  }
  else
  {
    register_node(nodeInlets(proc), nodeOutlets(proc), node);
  }
  proc_map[node.get()] = &proc;
}

void SetupContext::unregister_node(
    const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto in = inputNode(node))
  {
    unregister_node(proc.inlets(), {}, in);
    unregister_node({}, leavingOutlets(proc), node);
    input_nodes.erase(node.get());
  }
  else
  {
    unregister_node(nodeInlets(proc), leavingOutlets(proc), node);
  }
  proc_map.erase(node.get());
}

void SetupContext::register_node(
    const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node,
    Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto in = inputNode(node))
  {
    register_node(proc.inlets(), {}, in, vec);
    register_node({}, nodeOutlets(proc), node, vec);
  }
  else
  {
    register_node(nodeInlets(proc), nodeOutlets(proc), node, vec);
  }
  proc_map[node.get()] = &proc;
}

void SetupContext::unregister_node(
    const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node,
    Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto in = inputNode(node))
  {
    unregister_node(proc.inlets(), {}, in, vec);
    unregister_node({}, leavingOutlets(proc), node, vec);
    input_nodes.erase(node.get());
  }
  else
  {
    unregister_node(nodeInlets(proc), leavingOutlets(proc), node, vec);
  }
  proc_map.erase(node.get());
}

template <typename T, typename Impl>
void set_destination_impl(
    const Context& plug, const State::AddressAccessor& address, const T& port,
    const std::shared_ptr<ossia::graph_node>& owner, Impl&& enqueue)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(plug.retired)
    return;

  // The commands run later on the execution thread and only hold the raw
  // ossia port: by then an edit (undo/redo, a program change) may have
  // removed the node or the port. Skip them when the port's node is gone or no
  // longer has it. The port is captured once, here, and handed to the command:
  // the whole closure has to fit an ExecutionCommand.
  auto append = [&enqueue, &owner, port]<typename F>(F&& f) {
    if(!owner)
    {
      enqueue([f = std::forward<F>(f), port]() mutable { f(port); });
      return;
    }
    enqueue([f = std::forward<F>(f), wn = std::weak_ptr{owner}, port]() mutable {
      auto n = wn.lock();
      if(!n || !hasPort(*n, port))
        return;
      f(port);
    });
  };
  auto& s = plug.execState;
  auto& g = plug.execGraph;
  if(!g)
    return;
  plug.portsPending = true;

  if(address.address.device.isEmpty())
  {
    append([ws = std::weak_ptr{s}, wg = std::weak_ptr{g}](const T& port) {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      auto s = ws.lock();
      if(!s)
        return;
      auto g = wg.lock();
      if(!g)
        return;
      if(port->address)
      {
        s->unregister_port(*port);
        port->address = {};
        if(ossia::value_port* dat = port->template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index = {};
        }
        g->mark_dirty();
      }
    });
    return;
  }

  auto& qual = address.qualifiers.get();
  if(auto n = findNode(*plug.execState, address.address))
  {
    auto p = n->get_parameter();
    if(p)
    {
      append([ws = std::weak_ptr{s}, p, qual = qual, wg = std::weak_ptr{g}](const T& port) {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        auto s = ws.lock();
        if(!s)
          return;
        auto g = wg.lock();
        if(!g)
          return;
        s->unregister_port(*port);
        port->address = p;
        // Its value is read once
        if constexpr(requires { port->mixed_buffer; })
          port->mixed_buffer = -1;
        if(ossia::value_port* dat = port->template target<ossia::value_port>())
        {
          // Unconditionally, like the index: dropping the qualifier has to give
          // the process's declaration back.
          dat->address_unit = qual.unit;
          dat->index = qual.accessors;
        }
        s->register_port(*port);
        g->mark_dirty();
      });
    }
    else
    {
      append([ws = std::weak_ptr{s}, n, wg = std::weak_ptr{g}](const T& port) {
        auto s = ws.lock();
        if(!s)
          return;
        auto g = wg.lock();
        if(!g)
          return;
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        s->unregister_port(*port);
        port->address = n;
        s->register_port(*port);
        g->mark_dirty();
      });
    }
  }
  else if(auto ad = address.address.toString_unsafe().toStdString();
          ossia::traversal::is_pattern(ad))
  {
    // OPTIMIZEME
    auto path = ossia::traversal::make_path(ad);
    if(path)
    {
      append([ws = std::weak_ptr{s}, p = *path, wg = std::weak_ptr{g}](const T& port) mutable {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        auto s = ws.lock();
        if(!s)
          return;
        auto g = wg.lock();
        if(!g)
          return;
        s->unregister_port(*port);
        port->address = std::move(p);
        if(ossia::value_port* dat = port->template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index.clear();
        }
        s->register_port(*port);
        g->mark_dirty();
      });
    }
    else
    {
      append([ws = std::weak_ptr{s}, n, wg = std::weak_ptr{g}](const T& port) {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        auto s = ws.lock();
        if(!s)
          return;
        auto g = wg.lock();
        if(!g)
          return;
        s->unregister_port(*port);
        port->address = {};
        if(ossia::value_port* dat = port->template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index.clear();
        }
        s->register_port(*port);
        g->mark_dirty();
      });
    }
  }
}

void SetupContext::set_destination(
    const State::AddressAccessor& address, const ossia::inlet_ptr& port)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  set_destination_impl(context, address, port, {}, enqueue_in_context(*this));
}

void SetupContext::set_destination(
    const State::AddressAccessor& address, const ossia::outlet_ptr& port)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  set_destination_impl(context, address, port, {}, enqueue_in_context(*this));
}

void SetupContext::register_inlet(
    Process::Inlet& inlet, const ossia::inlet_ptr& exec,
    const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_inlet_impl(inlet, exec, node, enqueue_in_context(*this));
}
void SetupContext::register_outlet(
    Process::Outlet& outlet, const ossia::outlet_ptr& exec,
    const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_outlet_impl(outlet, exec, node, enqueue_in_context(*this));
}

void SetupContext::register_node(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_node_impl(proc_inlets, proc_outlets, node, enqueue_in_context(*this));
}

void SetupContext::register_node(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_node_impl(proc_inlets, proc_outlets, node, enqueue_in_vector(vec));
}

void SetupContext::register_inlet(
    Process::Inlet& inlet, const ossia::inlet_ptr& exec,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_inlet_impl(inlet, exec, node, enqueue_in_vector(vec));
}
void SetupContext::register_outlet(
    Process::Outlet& outlet, const ossia::outlet_ptr& exec,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  register_outlet_impl(outlet, exec, node, enqueue_in_vector(vec));
}

void SetupContext::updateCableOrder(int order)
{
  auto cable = qobject_cast<Process::Cable*>(sender());
  if(!cable || context.retired)
    return;
  if(auto it = m_cables.find(cable->id()); it != m_cables.end())
  {
    context.executionQueue.enqueue([edge = it->second, order] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      edge->set_order(order);
    });
  }
}

void SetupContext::updateCableEnabled(bool on)
{
  auto cable = qobject_cast<Process::Cable*>(sender());
  if(!cable || context.retired)
    return;
  if(auto it = m_cables.find(cable->id()); it != m_cables.end())
  {
    context.executionQueue.enqueue([edge = it->second, on] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      edge->set_enabled(on);
    });
  }
  if(auto sink = cable->sink().try_find(context.doc))
  {
    updateSources(*sink);
    targetChanged(*sink);
  }
}

void SetupContext::useChanged(const Process::Inlet& inlet)
{
  if(inlet.address().isSet() && LocalTree::scriptableAddress(inlet).isSet())
    rebind(const_cast<Process::Inlet*>(&inlet));
  else
    targetChanged(inlet);
  updateSources(inlet);
}

void SetupContext::on_cableCreated(Process::Cable& c)
{
  if(context.retired)
    return;
  connectCable(c);
}

void SetupContext::on_cableRemoved(const Process::Cable& c)
{
  if(context.retired)
    return;
  removeCable(c);
}

void SetupContext::connectCable(Process::Cable& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  connect_cable_impl(c, enqueue_in_context(*this));
}

void SetupContext::connectCable(Process::Cable& c, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  connect_cable_impl(c, enqueue_in_vector(vec));
}

void SetupContext::removeCable(const Process::Cable& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  disconnect_cable_impl(c, enqueue_in_context(*this));
}

void SetupContext::removeCable(const Process::Cable& c, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  disconnect_cable_impl(c, enqueue_in_vector(vec));
}

template <typename Impl>
void SetupContext::register_outlet_impl(
    Process::Outlet& proc_port, const ossia::outlet_ptr& ossia_port,
    const std::shared_ptr<ossia::graph_node>& node, Impl&& impl)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  SCORE_ASSERT(node);
  SCORE_ASSERT(ossia_port);
  auto& cons = runtime_connections[node].outlets[&proc_port];
  bind_address(proc_port, ossia_port, node, cons, impl);

  outlets.insert_or_assign(&proc_port, std::make_pair(node, ossia_port));
  cons.push_back(connect(
      &proc_port, &QObject::destroyed, this,
      [this, outlet = &proc_port] { forgetPort(outlets, outlet); }));
  if(ossia_port->which() == ossia::texture_port::which)
  {
    m_stacking.insert_or_assign(&proc_port, -1);
    stackingChanged();
  }

  // What every audio output sends, process or interval, goes through its upmix,
  // gain and pan, which follow the model. The commands hold the node weakly and
  // check that it still owns the port when they run, as in set_destination_impl.
  if(auto audio = qobject_cast<Process::AudioOutlet*>(&proc_port);
     audio && ossia_port->which() == ossia::audio_port::which)
  {
    auto command = [](ossia::audio_outlet* exec, const auto& node, auto f) {
      return [exec, wn = std::weak_ptr{node}, f = std::move(f)]() mutable noexcept {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto n = wn.lock(); n && hasPort(*n, exec))
          f(*exec);
      };
    };
    // Swapped: the previous weights are freed with the closure, off the audio
    // thread.
    auto setPan = [](const Process::pan_weight& w) {
      return [pan = ossia::double_vector(w.begin(), w.end())](
                 ossia::audio_outlet& o) mutable { o.swap_pan(pan); };
    };
    auto setUpmix = [](const Process::AudioOutlet& p) {
      return [mode = p.upmixMode(), chans = p.upmixChannels()](ossia::audio_outlet& o) {
        o.upmix = ossia::audio_outlet::upmix_mode(mode);
        o.upmix_channels = chans;
      };
    };
    auto setGain
        = [](double g) { return [g](ossia::audio_outlet& o) { o.gain = g; }; };

    auto exec = static_cast<ossia::audio_outlet*>(ossia_port);
    impl(command(exec, node, setPan(audio->pan())));
    impl(command(exec, node, setUpmix(*audio)));
    impl(command(exec, node, setGain(audio->gain())));

    // The ossia port is looked up when a change comes, as in rebind()
    auto send = [this, audio, command](auto f) {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      if(context.retired)
        return;
      auto it = outlets.find(audio);
      if(it == outlets.end() || !it->second.second
         || it->second.second->which() != ossia::audio_port::which)
        return;
      auto exec = static_cast<ossia::audio_outlet*>(it->second.second);
      context.executionQueue.enqueue(command(exec, it->second.first, std::move(f)));
    };
    auto sendUpmix = [send, setUpmix, audio] { send(setUpmix(*audio)); };
    cons.push_back(connect(
        audio, &Process::AudioOutlet::gainChanged, this,
        [send, setGain](double g) { send(setGain(g)); }));
    cons.push_back(connect(
        audio, &Process::AudioOutlet::panChanged, this,
        [send, setPan](const Process::pan_weight& w) { send(setPan(w)); }));
    cons.push_back(
        connect(audio, &Process::AudioOutlet::upmixChanged, this, sendUpmix));
  }

  proc_port.mapExecution(
      *ossia_port, [&](Process::Inlet& model_inl, ossia::inlet& ossia_inl) {
        register_inlet_impl(model_inl, &ossia_inl, node, impl);
      });

  // Unneeded : the execution_state only needs inlets to be registered,
  // in order to set up data value queues from the network thread

  // std::weak_ptr<ossia::execution_state> ws = context.execState;
  // impl([ws, ossia_port] {
  //   if (auto state = ws.lock())
  //     state->register_outlet(*ossia_port);
  // });
}

void SetupContext::unregister_inlet(
    const Process::Inlet& proc_port, const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    auto& runtime_connection = runtime_connections[node].inlets;
    auto it = runtime_connection.find(&proc_port);
    if(it != runtime_connection.end())
    {
      for(auto& con : it->second)
        QObject::disconnect(con);
      runtime_connection.erase(it);
    }

    auto ossia_port_it = inlets.find(const_cast<Process::Inlet*>(&proc_port));
    if(ossia_port_it != inlets.end())
    {
      context.portsPending = true;
      std::weak_ptr<ossia::execution_state> ws = context.execState;
      context.executionQueue.enqueue([ws, ossia_port = ossia_port_it->second.second] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto state = ws.lock())
          state->unregister_port(*ossia_port);
      });

      inlets.erase(ossia_port_it);
    }
  }
  else
  {
    inlets.erase(const_cast<Process::Inlet*>(&proc_port));
  }
  pruneFollowers();
  targetChanged(proc_port);
}

void SetupContext::unregister_outlet(
    const Process::Outlet& proc_port, const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    auto& runtime_connection = runtime_connections[node].outlets;
    auto it = runtime_connection.find(&proc_port);
    if(it != runtime_connection.end())
    {
      for(auto& con : it->second)
        QObject::disconnect(con);
      runtime_connection.erase(it);
    }
  }

  proc_port.forChildInlets(
      [&](Process::Inlet& model_inl) { unregister_inlet(model_inl, node); });

  outlets.erase(const_cast<Process::Outlet*>(&proc_port));
}

void SetupContext::unregister_inlet(
    const Process::Inlet& proc_port, const std::shared_ptr<ossia::graph_node>& node,
    Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    auto& runtime_connection = runtime_connections[node].inlets;
    auto it = runtime_connection.find(&proc_port);
    if(it != runtime_connection.end())
    {
      for(auto& con : it->second)
        QObject::disconnect(con);
      runtime_connection.erase(it);
    }

    auto ossia_port_it = inlets.find(const_cast<Process::Inlet*>(&proc_port));
    if(ossia_port_it != inlets.end())
    {
      context.portsPending = true;
      std::weak_ptr<ossia::execution_state> ws = context.execState;
      commands.push_back([ws, ossia_port = ossia_port_it->second.second] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto state = ws.lock())
          state->unregister_port(*ossia_port);
      });

      inlets.erase(ossia_port_it);
    }
  }
  else
  {
    inlets.erase(const_cast<Process::Inlet*>(&proc_port));
  }
  pruneFollowers();
  targetChanged(proc_port);
}

void SetupContext::unregister_outlet(
    const Process::Outlet& proc_port, const std::shared_ptr<ossia::graph_node>& node,
    Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    auto& runtime_connection = runtime_connections[node].outlets;
    auto it = runtime_connection.find(&proc_port);
    if(it != runtime_connection.end())
    {
      for(auto& con : it->second)
        QObject::disconnect(con);
      runtime_connection.erase(it);
    }
  }

  proc_port.forChildInlets(
      [&](Process::Inlet& model_inl) { unregister_inlet(model_inl, node); });

  outlets.erase(const_cast<Process::Outlet*>(&proc_port));
}

// The ports of a process that goes away, with the inlets its outlets carry
// (mapExecution() registers the gain and pan of an audio outlet): left in the
// maps they would be taken for the next port allocated at their address, and
// its cables would go to the node that was removed.
template <typename Inlets, typename Outlets>
static void erase_ports(
    Inlets& inlets, Outlets& outlets, const Process::Inlets& proc_inlets,
    const Process::Outlets& proc_outlets)
{
  for(auto ptr : proc_inlets)
    inlets.erase(ptr);
  for(auto ptr : proc_outlets)
  {
    ptr->forChildInlets([&](Process::Inlet& model_inl) { inlets.erase(&model_inl); });
    outlets.erase(ptr);
  }
}

void SetupContext::forgetPorts(const std::shared_ptr<ossia::graph_node>& node)
{
  const auto it = runtime_connections.find(node);
  if(it == runtime_connections.end())
    return;
  const auto forget = [&](auto& ports, const auto& registered) {
    for(const auto& [port, connections] : registered)
      // Only their addresses are used, which another port may have since
      if(const auto known = ports.find(
             static_cast<typename std::decay_t<decltype(ports)>::key_type>(
                 const_cast<Process::Port*>(port)));
         known != ports.end() && known->second.first == node)
        ports.erase(known);
  };
  forget(inlets, it->second.inlets);
  forget(outlets, it->second.outlets);
  it->second.clear();
  runtime_connections.erase(it);
}

template <typename Port, typename Ports>
void SetupContext::forgetPort(Ports& ports, Port* port)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto it = ports.find(port);
  if(it == ports.end())
    return;
  if(!context.retired)
  {
    context.portsPending = true;
    context.executionQueue.enqueue(
        [ws = std::weak_ptr{context.execState}, exec = it->second] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto state = ws.lock(); state && exec.first && hasPort(*exec.first, exec.second))
        state->unregister_port(*exec.second);
    });
  }
  ports.erase(it);
  pruneFollowers();
}

void SetupContext::replace_node(
    const std::shared_ptr<ossia::time_process>& process,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  commands.push_back([p = process, n = node]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    using namespace std;
    swap(p->node, n);
    // The graph reads the state from the node: the new one has the same, and
    // what the old one had to fade with.
    if(p->node)
    {
      if(n && n != p->node)
      {
        std::unique_ptr<ossia::bypass_buffers> buffers;
        n->set_bypass_buffers(buffers);
        p->node->set_bypass_buffers(buffers);
      }
      p->apply_state(*p->node);
    }
  });
}

void SetupContext::unregister_node(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    context.portsPending = true;
    std::weak_ptr<ossia::graph_interface> wg = context.execGraph;
    std::weak_ptr<ossia::execution_state> ws = context.execState;
    const bool clear = clearedOnAudio(*node);
    context.executionQueue.enqueue([wg, ws, node = node, clear] mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto s = ws.lock())
      {
        ossia::for_each_inlet(*node, [&](auto& p) { s->unregister_port(p); });
        ossia::for_each_outlet(*node, [&](auto& p) { s->unregister_port(p); });
      }

      if(auto g = wg.lock())
        g->remove_node(node);

      if(clear)
        node->clear();
    });

    forgetPorts(node);

    proc_map.erase(node.get());
  }

  erase_ports(inlets, outlets, proc_inlets, proc_outlets);
  pruneFollowers();
  for(auto ptr : proc_inlets)
    targetChanged(*ptr);
}

void SetupContext::unregister_node(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    context.portsPending = true;
    std::weak_ptr<ossia::graph_interface> wg = context.execGraph;
    std::weak_ptr<ossia::execution_state> ws = context.execState;
    const bool clear = clearedOnAudio(*node);
    vec.push_back([wg, ws, node, clear] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto s = ws.lock())
      {
        ossia::for_each_inlet(*node, [&](auto& p) { s->unregister_port(p); });
        ossia::for_each_outlet(*node, [&](auto& p) { s->unregister_port(p); });
      }

      if(auto g = wg.lock())
        g->remove_node(node);
      if(clear)
        node->clear();
    });

    forgetPorts(node);

    proc_map.erase(node.get());
  }

  erase_ports(inlets, outlets, proc_inlets, proc_outlets);
  pruneFollowers();
  for(auto ptr : proc_inlets)
    targetChanged(*ptr);
}

void SetupContext::unregister_node_soft(
    const Process::Inlets& proc_inlets, const Process::Outlets& proc_outlets,
    const std::shared_ptr<ossia::graph_node>& node, Transaction& vec)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(node)
  {
    context.portsPending = true;
    std::weak_ptr<ossia::execution_state> ws = context.execState;
    vec.push_back([ws, node] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto s = ws.lock())
      {
        ossia::for_each_inlet(*node, [&](auto& p) { s->unregister_port(p); });
        ossia::for_each_outlet(*node, [&](auto& p) { s->unregister_port(p); });
      }
    });
    forgetPorts(node);

    proc_map.erase(node.get());
  }

  // Only their addresses are used: they may be gone already
  for(auto ptr : proc_inlets)
  {
    inlets.erase(ptr);
    targetChanged(*ptr);
  }
  for(auto ptr : proc_outlets)
    outlets.erase(ptr);
  pruneFollowers();
}

DirectUser::~DirectUser() = default;
DirectTargets::~DirectTargets() = default;

void SetupContext::setDirectTargets(
    const Process::ProcessModel& process, DirectTargets& t)
{
  directTargets.insert_or_assign(&process, &t);
  targetChanged(process);
}

void SetupContext::removeDirectTargets(const Process::ProcessModel& process)
{
  directTargets.erase(&process);
}

void SetupContext::setScenes(const QObject& interval, RunningScenes s)
{
  scenes.insert_or_assign(&interval, std::move(s));
  scheduleFollowers();
  targetChanged(interval);
}

void SetupContext::removeScenes(const QObject& interval)
{
  if(!scenes.erase(&interval))
    return;
  scheduleFollowers();
  targetChanged(interval);
}

const RunningScenes* SetupContext::findScenes(const QObject& object) const noexcept
{
  if(scenes.empty())
    return nullptr;
  const auto inlet = qobject_cast<const Process::Inlet*>(&object);
  if(inlet && Process::isPatternSet(*inlet))
    return nullptr;
  for(const QObject* o = &object; o; o = o->parent())
    if(const auto holder = dynamic_cast<const Process::SceneHolder*>(o);
       holder && holder->endsSceneSearch())
    {
      const auto it = scenes.find(o);
      return it != scenes.end() ? &it->second : nullptr;
    }
  return nullptr;
}

void SetupContext::watch(const QObject& target, DirectUser& user)
{
  auto& users = m_users[&target];
  if(ossia::contains(users, &user))
    return;
  users.push_back(&user);
  user.m_watched.push_back(&target);
}

void SetupContext::unwatch(DirectUser& user)
{
  for(auto target : std::exchange(user.m_watched, {}))
  {
    auto it = m_users.find(target);
    if(it == m_users.end())
      continue;
    ossia::remove_erase(it->second, &user);
    if(it->second.empty())
      m_users.erase(it);
  }
}

void SetupContext::targetChanged(const QObject& target)
{
  if(m_users.empty())
    return;
  if(auto it = m_users.find(&target); it != m_users.end())
  {
    // Copied: a user may watch other targets when told
    const auto users = it->second;
    for(auto user : users)
      user->targetChanged();
  }
}

void SetupContext::devicesChanged()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  targetChanged(context.doc.document);
  applyChanges();
}

ossia::value DirectRoute::convert(const ossia::value& v) const
{
  if(inlet)
    return ossia::convert(v, target.parameter->value());
  if(other)
    return v;
  if(request != ossia::scene_request::launch)
    return ossia::impulse{};
  if(const auto scene = scenes->settings->find(v))
    return scene->id.val();
  return {};
}

DirectRoute
SetupContext::directRoute(const State::AddressAccessor& address, DirectUser& user)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  DirectRoute res;
  QString member;
  auto object = LocalTree::publishedObject(address.address, context.doc, member);
  if(!object)
  {
    watch(context.doc.document, user);
    return res;
  }

  if(member == QStringLiteral("scene/launch"))
    res.request = ossia::scene_request::launch;
  else if(member == QStringLiteral("scene/next"))
    res.request = ossia::scene_request::next;
  else if(member == QStringLiteral("scene/previous"))
    res.request = ossia::scene_request::previous;
  else
  {
    const auto& qualifiers = address.qualifiers.get();
    auto inlet = qobject_cast<Process::ControlInlet*>(object);
    if(!inlet)
    {
      watch(*object, user);
      for(const QObject* o = object; o && !directTargets.empty(); o = o->parent())
        if(auto it = directTargets.find(o); it != directTargets.end())
        {
          res.other = it->second->directTarget(*object, member);
          break;
        }
      return res;
    }

    // One that changes the ports of its process is an edit
    if(!member.isEmpty() || inlet->changesPorts
       || !qualifiers.accessors.empty() || qualifiers.unit)
      return res;

    watch(*inlet, user);
    if(Process::isFed(*inlet))
      return res;
    auto it = inlets.find(inlet);
    if(it == inlets.end())
      return res;
    const auto& [node, port] = it->second;
    // Not looked for in the node, which may only get it with a command that is
    // queued. Those of an outlet are not inlets of the node.
    if(!node || !port || port->which() != ossia::value_port::which
       || qobject_cast<const Process::Outlet*>(inlet->parent()))
      return res;
    auto n = findNode(*context.execState, address.address);
    if(!n || !n->get_parameter())
      return res;
    res.inlet = inlet;
    res.target = {node, static_cast<ossia::value_inlet*>(port), n->get_parameter()};
    return res;
  }

  watch(*object, user);
  if(auto it = scenes.find(object); it != scenes.end() && it->second.settings)
    res.scenes = &it->second;
  return res;
}

void SetupContext::applyChanges()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  ossia::small_vector<DirectUser*, 16> all;
  for(const auto& [target, users] : m_users)
    for(auto user : users)
      if(!ossia::contains(all, user))
        all.push_back(user);
  for(auto user : all)
    user->applyChanges();
  if(m_followersPending)
    updateFollowers();
  if(m_stackingPending)
    updateStacking();
}

void SetupContext::stackingChanged()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_stacking.empty() || std::exchange(m_stackingPending, true))
    return;
  QTimer::singleShot(0, this, [this] {
    if(m_stackingPending)
      updateStacking();
  });
}

void SetupContext::updateStacking()
{
  m_stackingPending = false;
  if(context.retired)
    return;

  struct Placed
  {
    Process::PicturePlace place;
    Process::Outlet* outlet{};
  };
  std::vector<Placed> all;
  all.reserve(m_stacking.size());
  for(auto it = m_stacking.begin(); it != m_stacking.end();)
  {
    // It may be gone
    if(!outlets.contains(it->first))
    {
      it = m_stacking.erase(it);
      continue;
    }
    if(it->first->address().isSet())
      all.push_back({Process::picturePlace(*it->first), it->first});
    ++it;
  }
  std::ranges::sort(all, [](const Placed& a, const Placed& b) {
    return std::ranges::lexicographical_compare(a.place, b.place);
  });

  for(int32_t rank = 0; const auto& placed : all)
  {
    auto& sent = m_stacking[placed.outlet];
    if(std::exchange(sent, rank) != rank)
    {
      const auto& [node, port] = outlets.at(placed.outlet);
      context.executionQueue.enqueue(
          [exec = static_cast<ossia::texture_outlet*>(port), wn = std::weak_ptr{node},
           rank]() noexcept {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto n = wn.lock(); n && hasPort(*n, exec))
          exec->stacking = rank;
      });
    }
    rank++;
  }
}

void showExecuted(
    const Context& ctx, Process::ControlInlet& inlet, const ossia::value& v, bool event)
{
  if(ctx.execState)
    if(const auto a = LocalTree::scriptableAddress(inlet); a.isSet())
      if(auto n = findNode(*ctx.execState, a); n && n->get_parameter())
      {
        LocalTree::executed(inlet, n->get_parameter()->value(), event);
        return;
      }
  LocalTree::executed(inlet, v, event);
}

struct SetupContext::Follower
{
  struct Shown
  {
    QPointer<Process::Inlet> inlet;
    std::shared_ptr<const ossia::scene_values> table;
    std::weak_ptr<ossia::scene_follower> exec;
    bool event{};
  };
  std::shared_ptr<ossia::scene_follower> exec;
  std::shared_ptr<ossia::scene_clock> clock;
  std::shared_ptr<const Shown> shown;
};

//! A sequencer whose patterns are chosen by scenes waits for the first one.
static void setFollowed(
    const Context& ctx, const Process::Inlet& inlet, const ossia::node_ptr& node,
    ossia::step_scene_switch::followed scenes)
{
  const auto holder = dynamic_cast<const Process::PatternHolder*>(inlet.parent());
  if(!holder || &holder->patternInlet() != &inlet
     || !dynamic_cast<ossia::step_scene_switch*>(node.get()))
    return;
  ctx.executionQueue.enqueue([node, scenes = std::move(scenes)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    dynamic_cast<ossia::step_scene_switch&>(*node).follow_scenes(scenes);
  });
}

void SetupContext::updateFollower(const Process::Inlet& inlet)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(context.retired)
    return;
  const auto follow = inlet.sceneFollow();
  const auto running = follow ? findScenes(inlet) : nullptr;
  const auto it = running && running->settings
                      ? inlets.find(const_cast<Process::Inlet*>(&inlet))
                      : inlets.end();
  if(it == inlets.end() || !it->second.first || !it->second.second
     || it->second.second->which() != ossia::value_port::which
     || !Process::canFollowScenes(inlet))
  {
    removeFollower(inlet);
    return;
  }

  auto control
      = qobject_cast<Process::ControlInlet*>(const_cast<Process::Inlet*>(&inlet));
  const auto converted = [&](const ossia::value& v) {
    return control && control->value().valid() ? ossia::convert(v, control->value()) : v;
  };
  const auto path = score::IDocument::unsafe_path(*running->interval);
  const auto known = Process::matchFollow(*follow, path, *running->settings);
  const auto matched
      = Process::resolveFollow(inlet, known, path, *running->settings);
  if(known.values.size() + known.patterns.size()
     < follow->values.size() + follow->patterns.size())
    qWarning() << inlet.name()
               << "follows scenes that its interval does not have: their values are not "
                  "used";
  auto table = std::make_shared<ossia::scene_values>();
  table->values.reserve(matched.values.size());
  for(const auto& [id, v] : matched.values)
    table->values.insert({id.val(), converted(v)});
  if(matched.otherwise)
    table->otherwise = converted(*matched.otherwise);

  ossia::inlet_target target{
      it->second.first, static_cast<ossia::value_inlet*>(it->second.second), nullptr};
  if(const auto a = LocalTree::scriptableAddress(inlet); a.isSet())
    if(auto n = findNode(*context.execState, a))
      target.parameter = n->get_parameter();

  auto& current = m_followers[&inlet];
  if(current)
  {
    const auto& e = *current->exec;
    // Another edit: the inlet keeps what it has, e.g. moved by hand since
    if(current->clock == running->clock && e.target.node == target.node
       && e.target.inlet == target.inlet && e.target.parameter == target.parameter
       && e.table->values == table->values && e.table->otherwise == table->otherwise)
      return;
  }

  auto next = std::make_unique<Follower>();
  next->clock = running->clock;
  next->exec = std::make_shared<ossia::scene_follower>();
  next->exec->target = target;
  next->exec->table = table;
  next->exec->prepare();
  if(control || target.parameter)
  {
    next->shown = std::make_shared<const Follower::Shown>(
        const_cast<Process::Inlet*>(&inlet), table, next->exec,
        target.inlet->data.is_event);
    next->exec->written
        = [&ctx = context, edit = context.weakEditionQueue(),
           w = std::weak_ptr{next->shown}](int32_t scene, uint32_t count) {
      auto queue = edit.lock();
      return !queue || queue->try_enqueue([&ctx, w, scene, count] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          const auto s = w.lock();
          const auto v = s && s->inlet ? s->table->find(scene) : nullptr;
          if(!v)
            return;
          const auto exec = s->exec.lock();
          // Not done by the audio thread, as it would allocate
          if(ctx.execState && ossia::value_loans::memory(*v)
             && exec && !exec->superseded(count))
            if(const auto a = LocalTree::scriptableAddress(*s->inlet); a.isSet())
              if(auto n = findNode(*ctx.execState, a); n && n->get_parameter())
                n->get_parameter()->set_value_quiet(*v);
          if(exec)
            exec->mirrored(count);
          if(auto control = qobject_cast<Process::ControlInlet*>(s->inlet.data()))
            showExecuted(ctx, *control, *v, s->event);
      });
    };
  }

  ossia::scene_clock::follower_list room;
  if(m_followers.size() > ossia::scene_clock::reserved_followers)
    room.reserve(std::bit_ceil(m_followers.size()));

  // The previous one goes with the command, freed off the audio thread
  auto prev = std::exchange(current, std::move(next));
  context.executionQueue.enqueue(
      [clock = current->clock, exec = current->exec,
       prev_clock = prev ? prev->clock : nullptr,
       prev_exec = prev ? prev->exec : nullptr, room = std::move(room)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(prev_clock)
      prev_clock->remove_follower(prev_exec.get());
    clock->add_follower(exec, room);
  });
  setFollowed(
      context, inlet, target.node, {.clock = current->clock, .table = current->exec->table});
}

bool SetupContext::followsScenes(const Process::Inlet& inlet) const noexcept
{
  if(!inlet.sceneFollow())
    return false;
  const auto running = findScenes(inlet);
  return running && running->settings;
}

void SetupContext::removeFollower(const Process::Inlet& inlet)
{
  auto it = m_followers.find(&inlet);
  if(it == m_followers.end())
    return;
  if(it->second && !context.retired)
    context.executionQueue.enqueue([clock = it->second->clock, exec = it->second->exec] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      clock->remove_follower(exec.get());
    });
  if(it->second && !context.retired)
    setFollowed(context, inlet, it->second->exec->target.node, {});
  m_followers.erase(it);
}

void SetupContext::pruneFollowers()
{
  for(auto it = m_sourceFlags.begin(); it != m_sourceFlags.end();)
  {
    if(inlets.contains(const_cast<Process::Inlet*>(it->first)))
      ++it;
    else
      it = m_sourceFlags.erase(it);
  }
  if(m_followers.empty())
    return;
  ossia::small_vector<const Process::Inlet*, 8> gone;
  for(const auto& [inlet, f] : m_followers)
    if(!inlets.contains(const_cast<Process::Inlet*>(inlet)))
      gone.push_back(inlet);
  for(auto inlet : gone)
    removeFollower(*inlet);
}

void SetupContext::scheduleFollowers()
{
  // Once a command has changed both the scenes and the inlets that follow them
  if(inlets.empty() || std::exchange(m_followersPending, true))
    return;
  QTimer::singleShot(0, this, [this] {
    m_followersPending = false;
    updateFollowers();
  });
}

void SetupContext::updateFollowers()
{
  for(const auto& [inlet, exec] : inlets)
    if(inlet->savedSceneFollow() || m_followers.contains(inlet))
    {
      updateFollower(*inlet);
      updateSources(*inlet);
    }
}

SetupContext::SetupContext(Context& other) noexcept
    : context{other}
{
}

void SetupContext::follow_published()
{
  if(m_followsPublished)
    return;
  m_followsPublished = true;
  // Rebinds ports published after setup, e.g. restored by undo during playback
  if(auto tree = context.doc.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(tree, &LocalTree::ScriptableTreeBase::published, this, [this](QObject* object) {
      QTimer::singleShot(0, this, [this, object = QPointer<QObject>{object}] {
        if(object)
          rebind(object.data());
      });
    });
}

void SetupContext::rebind(QObject* port)
{
  if(context.retired)
    return;
  if(auto in = qobject_cast<Process::Inlet*>(port))
  {
    updateFollower(*in);
    targetChanged(*in);
    if(auto it = inlets.find(in); it != inlets.end())
      set_destination_impl(
          context, effectiveAddress(*in), it->second.second, it->second.first,
          enqueue_in_context(*this));
    updateSources(*in);
  }
  else if(auto out = qobject_cast<Process::Outlet*>(port))
  {
    if(auto it = outlets.find(out); it != outlets.end())
      set_destination_impl(
          context, effectiveAddress(*out), it->second.second, it->second.first,
          enqueue_in_context(*this));
    if(out->type() == Process::PortType::Texture)
      stackingChanged();
  }
}

SetupContext::~SetupContext() { }

ContextProvider::~ContextProvider() = default;

const Context* runningContext(const score::DocumentContext& doc) noexcept
{
  for(auto plug : doc.pluginModels())
    if(auto provider = dynamic_cast<const ContextProvider*>(plug))
      return provider->runningContext();
  return nullptr;
}

}
