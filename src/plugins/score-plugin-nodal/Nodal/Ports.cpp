#include "Ports.hpp"

#include <Process/Dataflow/PortFactory.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/dataflow/bypass.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>

#include <Nodal/PortsUpdate.hpp>
#include <Nodal/Process.hpp>

#include <array>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Nodal::PortsModel)
namespace Nodal
{
PortsModel::PortsModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext&, QObject* parent)
    : PortsModel{duration, id, true, parent}
{
}

PortsModel::PortsModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, bool inputs,
    QObject* parent)
    : Process::ProcessModel{duration, id, "NodalPorts", parent}
    , m_isInputs{inputs}
{
  metadata().setName(inputs ? QStringLiteral("Inputs") : QStringLiteral("Outputs"));
}

PortsModel::~PortsModel() { }

QString PortsModel::prettyName() const noexcept
{
  return m_isInputs ? tr("Inputs") : tr("Outputs");
}

Process::Port* PortsModel::find(const Id<Process::Port>& id) const noexcept
{
  for(auto p : m_inlets)
    if(p->id() == id)
      return p;
  for(auto p : m_outlets)
    if(p->id() == id)
      return p;
  return nullptr;
}

void PortsModel::watch(Process::Port& port)
{
  connect(&port, &Process::Port::cablesChanged, this, &PortsModel::cabled);
}

void PortsModel::cabled()
{
  if(auto nodal = qobject_cast<Model*>(parent()))
    nodal->innerCablesChanged();
}

void PortsModel::insert(Process::Port& port, int position)
{
  auto add = [position](auto* port, auto& ports) {
    const auto pos
        = position < 0 ? ports.size() : std::min(std::size_t(position), ports.size());
    ports.insert(ports.begin() + pos, port);
  };
  watch(port);
  if(auto inlet = qobject_cast<Process::Inlet*>(&port))
  {
    add(inlet, m_inlets);
    inletsChanged();
  }
  else if(auto outlet = qobject_cast<Process::Outlet*>(&port))
  {
    add(outlet, m_outlets);
    outletsChanged();
  }
}

void PortsModel::remove(Process::Port& port)
{
  if(auto inlet = qobject_cast<Process::Inlet*>(&port))
  {
    ossia::remove_erase(m_inlets, inlet);
    inletsChanged();
    delete inlet;
  }
  else if(auto outlet = qobject_cast<Process::Outlet*>(&port))
  {
    ossia::remove_erase(m_outlets, outlet);
    outletsChanged();
    delete outlet;
  }
  cabled();
}

ossia::inlet* makeInlet(Process::PortType t)
{
  switch(t)
  {
    case Process::PortType::Audio:
      return new ossia::audio_inlet;
    case Process::PortType::Midi:
      return new ossia::midi_inlet;
    case Process::PortType::Texture:
      return new ossia::texture_inlet;
    case Process::PortType::Geometry:
      return new ossia::geometry_inlet;
    case Process::PortType::Message:
      break;
  }
  return new ossia::value_inlet;
}

ossia::outlet* makeOutlet(Process::PortType t)
{
  switch(t)
  {
    case Process::PortType::Audio:
      return new ossia::audio_outlet;
    case Process::PortType::Midi:
      return new ossia::midi_outlet;
    case Process::PortType::Texture:
      return new ossia::texture_outlet;
    case Process::PortType::Geometry:
      return new ossia::geometry_outlet;
    case Process::PortType::Message:
      break;
  }
  return new ossia::value_outlet;
}

//! Execution thread
struct PortsExecutor::Cables
{
  std::vector<ossia::edge_ptr> edges;
};

PortsExecutor::PortsExecutor(
    PortsModel& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "NodalPortsExecutorComponent", parent}
    , m_node{std::make_shared<ossia::nodes::port_forward_node>()}
{
  m_node->graphics = ctx.setup.graphicsForward();
  m_pairs = makePairs({});
  for(auto& p : m_pairs)
    m_node->add(p.in, p.out);
  m_node->prepare(*ctx.execState);

  this->node = m_node;
  m_ossia_process = std::make_shared<ossia::ports_process>(m_node);
}

PortsExecutor::~PortsExecutor() { }

void PortsExecutor::setPropagationTarget(const std::shared_ptr<ossia::graph_node>& bus)
{
  m_bus = bus;
  // The interval of the process, or its process, replaced its node.
  Execution::Transaction commands{system()};
  for(auto& p : m_pairs)
    propagate(p, commands);
  commands.run_all();
}

//! For a port of a graph that the user did not add: newId() never gives this one.
static bool isOwnAudio(const Process::Port& inner) noexcept
{
  return inner.type() == Process::PortType::Audio && inner.id().val() == 0;
}

auto PortsExecutor::makePairs(const std::vector<Pair>& from) const -> std::vector<Pair>
{
  std::vector<Pair> pairs;
  auto& block = process();
  const auto nodal = qobject_cast<Model*>(block.parent());

  auto add = [&](Process::Port* inner) {
    auto outer = nodal ? nodal->userPortList().find(block.inputs(), inner->id()) : nullptr;
    if(outer && outer->type() != inner->type())
      outer = nullptr;
    if(auto it = ossia::find_if(from, [&](const Pair& p) { return p.inner == inner; });
       it != from.end())
      pairs.push_back({outer, inner, it->in, it->out});
    else
      pairs.push_back(
          {outer, inner, makeInlet(inner->type()), makeOutlet(inner->type())});
  };

  pairs.reserve(block.inlets().size() + block.outlets().size());
  if(block.inputs())
    for(auto p : block.outlets())
      add(p);
  else
    for(auto p : block.inlets())
      add(p);
  return pairs;
}

void PortsExecutor::lazy_init()
{
  Execution::Transaction commands{system()};
  for(auto& p : m_pairs)
    registerOuter(p, commands);
  commands.run_all();

  auto& block = process();
  connect(&block, &Process::ProcessModel::inletsChanged, this, &PortsExecutor::update);
  connect(&block, &Process::ProcessModel::outletsChanged, this, &PortsExecutor::update);
  // The port inside can come back before the one outside
  if(auto nodal = qobject_cast<Model*>(block.parent()))
  {
    if(block.inputs())
      connect(nodal, &Process::ProcessModel::inletsChanged, this, &PortsExecutor::update);
    else
      connect(nodal, &Process::ProcessModel::outletsChanged, this, &PortsExecutor::update);
  }
  else
  {
    for(const auto shared : system().setup.findSharedPorts(block))
      shared->changed.connect<&PortsExecutor::updateShared>(this);
    updateShared();
  }
}

void PortsExecutor::updateShared()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto& ctx = system();
  const auto shared = ctx.setup.findSharedPorts(process());
  if(!m_node || shared.empty())
    return;

  struct Edges
  {
    std::vector<ossia::edge_ptr> removed, added;
  };
  auto edges = std::make_unique<Edges>();
  std::vector<Shared> now;
  now.reserve(m_pairs.size());
  edges->removed.reserve(m_shared.size());
  edges->added.reserve(m_pairs.size());
  for(const auto& p : m_pairs)
  {
    ossia::node_ptr from, to;
    ossia::outlet_ptr out{};
    ossia::inlet_ptr in{};
    if(process().inputs())
    {
      for(const auto s : shared)
        if(std::tie(from, out) = s->source(p.inner->id()); from)
          break;
      to = m_node;
      in = p.in;
    }
    else
    {
      for(const auto s : shared)
        if(std::tie(to, in) = s->sink(p.inner->id()); to)
          break;
      from = m_node;
      out = p.out;
    }
    if(!from || !to || !out || !in || out->which() != in->which())
      continue;
    if(const auto it = ossia::find_if(
           m_shared, [&](const Shared& s) { return s.from == out && s.to == in; });
       it != m_shared.end())
    {
      now.push_back(std::move(*it));
      m_shared.erase(it);
      continue;
    }
    auto edge = ctx.execGraph->allocate_edge(
        ossia::immediate_glutton_connection{}, out, in, from, to);
    now.push_back({out, in, edge});
    edges->added.push_back(std::move(edge));
  }
  for(auto& s : m_shared)
    edges->removed.push_back(std::move(s.edge));
  m_shared = std::move(now);
  if(edges->removed.empty() && edges->added.empty())
    return;

  ctx.executionQueue.enqueue([edges = std::move(edges),
                              wg = std::weak_ptr{ctx.execGraph},
                              gcq = ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(const auto g = wg.lock())
    {
      for(auto& e : edges->removed)
        g->disconnect(e);
      for(auto& e : edges->added)
        g->connect(e);
    }
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(edges)));
  });
}

void PortsExecutor::cleanup()
{
  QObject::disconnect(&process(), nullptr, this, nullptr);
  if(auto nodal = process().parent())
    QObject::disconnect(nodal, nullptr, this, nullptr);
  Execution::Transaction commands{system()};
  for(auto& p : m_pairs)
    unregisterOuter(p, commands);
  commands.run_all();
  for(const auto shared : system().setup.findSharedPorts(process()))
    shared->changed.disconnect<&PortsExecutor::updateShared>(this);
  m_shared.clear();
  m_pairs.clear();
  m_node.reset();
  ProcessComponent::cleanup();
}

void PortsExecutor::registerOuter(Pair& p, Execution::Transaction& commands)
{
  if(!p.outer)
    return propagate(p, commands);
  auto& setup = system().setup;
  if(auto inlet = qobject_cast<Process::Inlet*>(p.outer))
  {
    setup.register_inlet(*inlet, p.in, node, commands);
  }
  else if(auto outlet = qobject_cast<Process::Outlet*>(p.outer))
  {
    setup.register_outlet(*outlet, p.out, node, commands);
    propagate(p, commands);
    Execution::watchSentToParent(*outlet, *this, [this, outlet] {
      auto it = ossia::find_if(m_pairs, [&](const Pair& p) { return p.outer == outlet; });
      if(it == m_pairs.end())
        return;
      Execution::Transaction commands{system()};
      propagate(*it, commands);
      commands.run_all();
    });
  }
}

void PortsExecutor::unregisterOuter(const Pair& p, Execution::Transaction& commands)
{
  if(!p.outer)
    return;
  QObject::disconnect(p.outer, nullptr, this, nullptr);
  auto& setup = system().setup;
  if(auto inlet = qobject_cast<Process::Inlet*>(p.outer))
    setup.unregister_inlet(*inlet, node, commands);
  else if(auto outlet = qobject_cast<Process::Outlet*>(p.outer))
    setup.unregister_outlet(*outlet, node, commands);
}

void PortsExecutor::propagate(const Pair& p, Execution::Transaction& commands)
{
  const auto outlet = qobject_cast<Process::Outlet*>(p.outer);
  // What comes to the outputs of a clip, or to the audio that a graph has by itself,
  // leaves as what is propagated in there
  const bool ofClip
      = !p.outer && !process().inputs()
        && (!qobject_cast<const Process::ProcessModel*>(process().parent())
            || isOwnAudio(*p.inner));
  if((!outlet && !ofClip) || p.inner->type() == Process::PortType::Message)
    return;
  auto stock = Execution::ForwardStock::make(process(), system());
  commands.push_back([n = std::weak_ptr{node}, bus = m_bus, out = p.out,
                      wg = std::weak_ptr{system().execGraph},
                      propagate = ofClip || Process::isSentToParent(*outlet),
                      alone = outlet && Process::isInMixedGraph(*outlet),
                      order = Execution::stackingOrder(process()),
                      stock = std::move(stock)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto g = wg.lock();
    auto node = n.lock();
    auto parent = std::dynamic_pointer_cast<ossia::nodes::forward_node>(bus.lock());
    if(!g || !node || !parent || !ossia::contains(node->root_outputs(), out))
      return;
    if(propagate)
      stock->missing = !ossia::nodes::connect_forward(
          *g, node, *out, parent, order, stock->ports, alone);
    else
      ossia::nodes::disconnect_forward(*g, *out, *parent);
    Execution::ForwardStock::release(std::move(stock));
  });
}

ossia::inlet_ptr PortsExecutor::inputOf(const Process::Port& inner) const noexcept
{
  const auto it
      = ossia::find_if(m_pairs, [&](const Pair& p) { return p.inner == &inner; });
  return it != m_pairs.end() ? it->in : ossia::inlet_ptr{};
}

void PortsExecutor::update()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_node)
    return;
  auto pairs = makePairs(m_pairs);
  if(pairs == m_pairs)
    return;
  auto has = [](const std::vector<Pair>& pairs, const Pair& p) {
    return ossia::any_of(pairs, [&](const Pair& o) { return o.in == p.in; });
  };

  auto& setup = system().setup;
  Execution::Transaction commands{system()};

  auto ports = std::make_unique<PortsUpdate>(m_pairs, pairs, m_through);
  for(auto& p : m_pairs)
  {
    if(has(pairs, p))
      continue;
    unregisterOuter(p, commands);
    if(auto inlet = qobject_cast<Process::Inlet*>(p.inner))
      setup.unregister_inlet(*inlet, node, commands);
    else if(auto outlet = qobject_cast<Process::Outlet*>(p.inner))
      setup.unregister_outlet(*outlet, node, commands);
  }

  commands.push_back([n = m_node, ports = std::move(ports),
                      wg = std::weak_ptr{system().execGraph},
                      gcq = system().weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    ports->apply(*n, wg.lock().get());
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(ports)));
  });

  for(auto& p : pairs)
  {
    if(auto it = ossia::find_if(m_pairs, [&](const Pair& o) { return o.in == p.in; });
       it != m_pairs.end())
    {
      if(it->outer != p.outer)
      {
        unregisterOuter(*it, commands);
        registerOuter(p, commands);
      }
      continue;
    }
    if(auto inlet = qobject_cast<Process::Inlet*>(p.inner))
      setup.register_inlet(*inlet, p.in, node, commands);
    else if(auto outlet = qobject_cast<Process::Outlet*>(p.inner))
      setup.register_outlet(*outlet, p.out, node, commands);
    registerOuter(p, commands);
  }
  m_pairs = std::move(pairs);
  portsReplaced(&commands);
  commands.run_all();
  updateShared();
}

void PortsExecutor::setThrough(
    const PortsModel* inputs, Execution::Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  static constexpr std::array types{
      Process::PortType::Audio, Process::PortType::Midi, Process::PortType::Message,
      Process::PortType::Texture, Process::PortType::Geometry};
  if(!m_node)
    return;

  struct Update
  {
    ossia::inlets in;
    std::unique_ptr<ossia::bypass_buffers> buffers;
    ossia::bypass_route route{};
    struct cable
    {
      ossia::node_ptr node;
      ossia::outlet_ptr out{};
      ossia::inlet_ptr in{};
    };
    std::vector<cable> cables;
  };
  auto up = std::make_unique<Update>();
  if(!m_cables)
  {
    m_cables = std::make_shared<Cables>();
    m_cables->edges.reserve(types.size());
    m_through.reserve(types.size());
    for(auto t : types)
      m_through.push_back(makeInlet(t));
    up->in.reserve(m_pairs.size() + types.size());
    for(auto& p : m_pairs)
      up->in.push_back(p.in);
    up->in.insert(up->in.end(), m_through.begin(), m_through.end());
  }

  const auto is_midi
      = [](const Pair& p) { return p.inner->type() == Process::PortType::Midi; };
  const auto& st = *system().execState;
  up->buffers = std::make_unique<ossia::bypass_buffers>(
      32, std::max(st.bufferSize, st.maxBufferSize),
      1 + 2 * int(ossia::count_if(m_pairs, is_midi)));
  if(inputs)
  {
    const auto& setup = system().setup;
    for(std::size_t i = 0; i < types.size(); i++)
    {
      const auto from = ossia::find_if(
          inputs->outlets(), [&](const Process::Port* p) { return p->type() == types[i]; });
      const auto to = ossia::find_if(
          m_pairs, [&](const Pair& p) { return p.inner->type() == types[i]; });
      if(from == inputs->outlets().end() || to == m_pairs.end())
        continue;
      const auto it = setup.outlets.find(*from);
      if(it == setup.outlets.end())
        continue;

      up->cables.push_back({it->second.first, it->second.second, m_through[i]});
      const ossia::bypass_route route{
          int16_t(m_pairs.size() + i), int16_t(std::distance(m_pairs.begin(), to))};
      if(!up->route.valid())
        up->route = route;
      else
        up->buffers->more.push_back(route);
    }
  }

  commands.push_back(
      [proc = std::static_pointer_cast<ossia::ports_process>(m_ossia_process),
       up = std::move(up), current = m_cables, wg = std::weak_ptr{system().execGraph},
       gcq = system().weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto& node = *proc->node;
    if(!up->in.empty())
      std::swap(node.root_inputs(), up->in);
    if(auto g = wg.lock())
    {
      for(auto& e : current->edges)
        g->disconnect(e);
      current->edges.clear();
      for(auto& c : up->cables)
      {
        if(!ossia::contains(c.node->root_outputs(), c.out))
          continue;
        auto e = g->allocate_edge(
            ossia::immediate_glutton_connection{}, c.out, c.in, c.node, proc->node);
        current->edges.push_back(e);
        g->connect(std::move(e));
      }
    }
    node.set_bypass_buffers(up->buffers);
    proc->set_through(up->route);
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(up), std::move(current), std::move(proc)));
  });
}
}

template <>
void DataStreamReader::read(const Nodal::PortsModel& proc)
{
  m_stream << proc.m_isInputs;
  Process::readPorts(*this, proc.m_inlets, proc.m_outlets);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Nodal::PortsModel& proc)
{
  m_stream >> proc.m_isInputs;
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  checkDelimiter();
}

template <>
void JSONReader::read(const Nodal::PortsModel& proc)
{
  obj["Input"] = proc.m_isInputs;
  Process::readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(Nodal::PortsModel& proc)
{
  if(auto v = obj.tryGet("Input"))
    proc.m_isInputs = v->toBool();
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
}
