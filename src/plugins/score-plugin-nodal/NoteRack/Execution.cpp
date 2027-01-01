#include "Execution.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Nodal/Ports.hpp>
#include <Nodal/PortsUpdate.hpp>
#include <Nodal/Process.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>

#include <NoteRack/PadEvents.hpp>

#include <QTimer>

namespace NoteRack
{
rack_process::rack_process(
    std::shared_ptr<ossia::note_rack_node> r, ossia::node_ptr output)
    : ossia::hosting_node_process{std::move(output)}
    , rack{std::move(r)}
{
}

void rack_process::follow_hits()
{
  using enum ossia::child_processes::picture_time;
  for(auto& g : m_content.graphs)
  {
    if(!g.timed || !g.pad)
      continue;
    const auto hits = g.pad->hits.load(std::memory_order_relaxed);
    g.timed->set_picture_time(
        g.pad->shown.on() ? own : still, std::exchange(g.hits, hits) != hits);
  }
}

void rack_process::state_impl(const ossia::token_request& req)
{
  if(rack->requested_tokens.empty())
  {
    follow_hits();
    rack->begin_gates();
  }
  rack->request(req);
  for(auto& n : m_content.nodes)
    n->request(req);
  node->request(req);
  children.state(req);
}

void rack_process::start()
{
  if(rack->requested_tokens.empty())
    rack->start();
  else
    rack->request_restart();
  for(auto& n : m_content.nodes)
  {
    if(!n->requested_tokens.empty())
      n->request_restart();
    else if(auto e = dynamic_cast<ossia::effect_node*>(n.get()))
      e->start();
  }
  ossia::hosting_node_process::start();
}

void rack_process::apply(ossia::graph_interface& g, update& up)
{
  for(auto& g : m_content.graphs)
    children.set_gate(*g.process, nullptr);

  auto& before = m_content.edges;
  auto& edges = up.next.edges;
  edges.resize(up.cables.size());
  for(std::size_t i = 0; i < up.cables.size(); i++)
    // One whose port or node went away was cleared along with it
    if(const int k = up.kept[i]; ossia::valid_index(k, before) && before[k]->out_node)
      edges[i] = std::move(before[k]);
  for(auto& e : before)
    if(e)
      g.disconnect(e);

  // A cable is only made from an outlet that its node has
  rack->replace(up.layout);
  up.merges.install();
  for(std::size_t i = 0; i < up.cables.size(); i++)
  {
    const auto& c = up.cables[i];
    if(edges[i])
    {
      edges[i]->set_order(c.order);
      continue;
    }
    edges[i] = g.allocate_edge(
        c.out ? ossia::connection{ossia::immediate_glutton_connection{}}
              : ossia::connection{ossia::dependency_connection{}},
        c.out, c.in, c.out_node, c.in_node);
    edges[i]->order = c.order;
    g.connect(edges[i]);
  }

  std::swap(m_content, up.next);
  for(auto& g : m_content.graphs)
    children.set_gate(*g.process, g.pad ? &g.pad->shown : &m_closed);
  for(auto& before : up.next.graphs)
  {
    const auto it = ossia::find_if(
        m_content.graphs, [&](auto& g) { return g.process == before.process; });
    if(it == m_content.graphs.end())
      continue;
    it->hits = before.hits;
    if(before.timed && !it->timed)
      before.timed->set_picture_time(ossia::child_processes::picture_time::host, false);
  }
}

static ossia::inlet* makeInlet(Process::PortType t)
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

static ossia::outlet* makeOutlet(Process::PortType t)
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

Executor::Executor(Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "NoteRackComponent", parent}
    , m_output{std::make_shared<ossia::nodes::port_forward_node>()}
{
  auto rack = std::make_shared<ossia::note_rack_node>();
  rack->prepare(*ctx.execState);
  m_output->graphics = ctx.setup.graphicsForward();
  m_outputs = makeOutputs();
  for(auto& o : m_outputs)
    m_output->add(o.in, o.out);
  m_output->prepare(*ctx.execState);

  m_proc = std::make_shared<rack_process>(rack, m_output);
  this->node = m_output;
  m_ossia_process = m_proc;
  ctx.setup.input_nodes[m_output.get()] = rack;

  // What a pad makes only goes out through its mixes
  m_children = std::make_unique<Execution::HostedProcesses>(
      *this, element, std::shared_ptr<ossia::child_processes>{m_proc, &m_proc->children},
      ossia::node_ptr{});
}

Executor::~Executor() = default;

void Executor::lazy_init()
{
  auto& element = process();
  m_children->init();
  // After the children's own, so that they have their nodes by then
  element.nodes.mutable_added.connect<&Executor::childChanged>(this);
  element.nodes.removed.connect<&Executor::childRemoved>(this);
  for(auto& child : element.nodes)
    childChanged(child);

  con(element, &Model::padsChanged, this, [this] { rebuildLater(); });
  con(element, &Model::propagationChanged, this, [this] { rebuildLater(); });
  con(element, &Model::gateChanged, this, [this] { rebuildLater(); });
  con(element, &Process::ProcessModel::outletsChanged, this,
      [this] { updateOutputs(); });

  con(element, &Model::playAsked, this, [this](int32_t pad, uint8_t velocity) {
    in_exec([rack = m_proc->rack, pad, velocity] { rack->ask(pad, velocity); });
  });
  con(system().doc.execTimer, &QTimer::timeout, this, [this] { showLights(); });

  m_ready = true;
  rebuild();
  showLights();
}

void Executor::childChanged(Process::ProcessModel& child)
{
  con(child, &Process::ProcessModel::inletsChanged, this, [this] { rebuildLater(); });
  con(child, &Process::ProcessModel::outletsChanged, this, [this] { rebuildLater(); });
  if(auto comp = m_children->component(child.id()))
  {
    con(*comp, &Execution::ProcessComponent::nodeChanged, this,
        [this] { rebuildLater(); });
    con(*comp, &Execution::ProcessComponent::portsReplaced, this,
        [this] { rebuildLater(); });
  }
  rebuildLater();
}

void Executor::childRemoved(const Process::ProcessModel&)
{
  rebuildLater();
}

void Executor::showLights()
{
  if(!m_ready)
    return;
  constexpr auto relaxed = std::memory_order_relaxed;
  const auto fade = [](uint8_t light, bool on) {
    return on ? uint8_t(255) : uint8_t(light * 3 / 4);
  };
  Model::Lights lights;
  lights.pads.reserve(m_pads.size());
  for(auto& p : m_pads)
  {
    const auto hits = p.pad->hits.load(relaxed);
    const bool hit = std::exchange(p.hits, hits) != hits;
    p.light = fade(p.light, hit || p.pad->held.load(relaxed));
    lights.pads.push_back({p.light, p.pad->open.load(relaxed)});
  }

  auto& unanswered = m_proc->rack->unanswered;
  for(std::size_t i = 0; i < unanswered.size(); i++)
  {
    const auto notes = unanswered[i].exchange(0, relaxed);
    for(std::size_t n = 0; n < 32; n++)
      m_missed[i * 32 + n] = fade(m_missed[i * 32 + n], notes >> n & 1);
  }
  lights.unanswered = m_missed;
  process().setLights(true, std::move(lights));
}

void Executor::rebuildLater()
{
  if(std::exchange(m_rebuilding, true))
    return;
  QMetaObject::invokeMethod(this, [this] {
    if(m_rebuilding)
      rebuild();
  }, Qt::QueuedConnection);
}

auto Executor::makeOutputs() const -> std::vector<Output>
{
  std::vector<Output> res;
  res.reserve(process().outlets().size());
  for(auto o : process().outlets())
  {
    const auto it = ossia::find_if(m_outputs, [&](auto& x) { return x.outlet == o; });
    if(it != m_outputs.end())
      res.push_back(*it);
    else
      res.push_back({o, makeInlet(o->type()), makeOutlet(o->type())});
  }
  return res;
}

void Executor::updateOutputs()
{
  if(!m_ready)
    return;
  auto outputs = makeOutputs();
  if(outputs == m_outputs)
    return;

  auto ports = std::make_unique<Nodal::PortsUpdate>();
  ports->in.reserve(outputs.size());
  ports->out.reserve(outputs.size());
  for(auto& o : outputs)
  {
    ports->in.push_back(o.in);
    ports->out.push_back(o.out);
    if(!ossia::contains(m_outputs, o))
    {
      ports->newIn.push_back(o.in);
      ports->newOut.push_back(o.out);
    }
  }

  auto& setup = system().setup;
  Execution::Transaction commands{system()};
  for(auto& o : m_outputs)
  {
    if(ossia::contains(outputs, o))
      continue;
    setup.unregister_outlet(*o.outlet, node, commands);
    ports->oldIn.push_back(o.in);
    ports->oldOut.push_back(o.out);
  }

  commands.push_back([n = m_output, ports = std::move(ports),
                      wg = std::weak_ptr{system().execGraph},
                      gcq = system().weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    ports->apply(*n, wg.lock().get());
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(ports)));
  });

  for(auto& o : outputs)
    if(!ossia::contains(m_outputs, o))
      setup.register_outlet(*o.outlet, o.out, node, commands);
  m_outputs = std::move(outputs);
  portsReplaced(&commands);
  commands.run_all();
  rebuildLater();
}

void Executor::updateMixes(
    PadExecution& p, const Pad& pad, std::vector<ossia::node_ptr>& leaving,
    Execution::Transaction& commands)
{
  auto& ctx = system();
  const auto& factories = score::AppComponents().interfaces<Execution::OutputMixFactoryList>();
  for(std::size_t i = 0; i < outputTypes.size(); i++)
  {
    auto& mix = p.mixes[i];
    const bool used = process().makes(pad, outputTypes[i]);
    if(used && !mix)
    {
      mix = factories.makePad(outputTypes[i], p.pad, ctx);
      if(!mix)
        continue;
      mix.node->prepare(*ctx.execState);
      mix.node->reserve_requests(m_requestsRoom);
      ctx.setup.register_node({}, {}, mix.node, commands);
    }
    else if(!used && mix)
    {
      leaving.push_back(std::exchange(mix, {}).node);
    }
  }
}

void Executor::updateEvents(PadExecution& p, const Pad& pad)
{
  const auto graph = qobject_cast<const Nodal::Model*>(process().graph(pad));
  const auto ports = graph ? eventPorts(*graph) : EventPorts{};
  const auto content = process().graph(pad);
  const auto notes = content ? padPorts(*content).notes : nullptr;
  p.takesNotes = notes && !graph;
  if(const auto inner = notes && graph ? graph->innerPort(*notes) : nullptr)
  {
    connect(
        inner, &Process::Port::cablesChanged, this, &Executor::rebuildLater,
        Qt::UniqueConnection);
    connect(
        inner, &Process::Port::cableSwitched, this, &Executor::rebuildLater,
        Qt::UniqueConnection);
    p.takesNotes = isUsed(*inner);
  }
  for(std::size_t k = 0; k < ports.size(); k++)
  {
    const auto inner = ports[k] ? graph->innerPort(*ports[k]) : nullptr;
    if(inner)
    {
      connect(
          inner, &Process::Port::cablesChanged, this, &Executor::rebuildLater,
          Qt::UniqueConnection);
      connect(
          inner, &Process::Port::cableSwitched, this, &Executor::rebuildLater,
          Qt::UniqueConnection);
      connect(
          inner, &Process::Port::addressChanged, this, &Executor::rebuildLater,
          Qt::UniqueConnection);
    }
    if(!inner || (inner->cables().empty() && !inner->address().isSet()))
      p.events[k].reset();
    else if(!p.events[k])
      p.events[k] = ossia::make_rack_event_outlet();
    const auto kind = ossia::rack_event(k);
    if(p.events[k] && (kind == ossia::rack_event::off || kind == ossia::rack_event::gate))
      p.takesNotes |= isUsed(*inner);
  }
}

bool Executor::isUsed(const Process::Port& port)
{
  const auto& ctx = system().doc;
  std::vector<const Process::ProcessModel*> seen;
  const auto leads = [&](auto& self, const Process::Port& from) -> bool {
    if(from.address().isSet())
      return true;
    bool res = false;
    for(const auto& path : from.cables())
    {
      const auto cable = path.try_find(ctx);
      const auto to = cable && cable->enabled() ? cable->sink().try_find(ctx) : nullptr;
      const auto process = to ? Process::parentProcess(to) : nullptr;
      if(!process || ossia::contains(seen, process))
        continue;
      if(qobject_cast<const Nodal::PortsModel*>(process))
        return true;
      seen.push_back(process);
      for(const auto out : process->outlets())
      {
        connect(
            out, &Process::Port::cablesChanged, this, &Executor::rebuildLater,
            Qt::UniqueConnection);
        connect(
            out, &Process::Port::cableSwitched, this, &Executor::rebuildLater,
            Qt::UniqueConnection);
        connect(
            out, &Process::Port::addressChanged, this, &Executor::rebuildLater,
            Qt::UniqueConnection);
        const auto audio = qobject_cast<const Process::AudioOutlet*>(out);
        res |= (audio && audio->propagate()) || self(self, *out);
      }
    }
    return res;
  };
  return leads(leads, port);
}

std::vector<rack_process::cable> Executor::makeCables() const
{
  auto& element = process();
  auto& setup = system().setup;
  std::vector<rack_process::cable> res;
  const auto output = [&](const Process::Outlet* o) {
    const auto it = ossia::find_if(m_outputs, [&](auto& x) { return x.outlet == o; });
    return it != m_outputs.end() ? it->in : ossia::inlet_ptr{};
  };

  for(std::size_t i = 0; i < outputTypes.size(); i++)
    if(const auto& main = m_mains[i])
      if(auto to = output(element.outletList().main(outputTypes[i])))
        res.push_back({main.node, main.out, m_output, to});

  int32_t order = 0;
  for(const auto& p : m_pads)
  {
    order++;
    const auto pad = element.pad(p.id);
    const auto graph = pad ? element.graph(*pad) : nullptr;
    const auto ports = graph ? padPorts(*graph) : PadPorts{};
    if(auto it = setup.inlets.find(ports.notes); ports.notes && it != setup.inlets.end())
      res.push_back({m_proc->rack, &p.pad->out, it->second.first, it->second.second});
    const auto events = graph ? eventPorts(*graph) : EventPorts{};
    for(std::size_t k = 0; k < events.size(); k++)
      if(p.events[k])
        if(auto it = setup.inlets.find(events[k]); it != setup.inlets.end())
          res.push_back(
              {m_proc->rack, p.events[k].get(), it->second.first, it->second.second});

    for(std::size_t i = 0; i < outputTypes.size(); i++)
    {
      const auto& mix = p.mixes[i];
      if(!mix)
        continue;
      // A graph that takes no note runs in any order: its mix has to wait
      res.push_back({m_proc->rack, {}, mix.node, {}});
      for(auto o : ports.outputs[i])
        if(auto it = setup.outlets.find(o); it != setup.outlets.end())
          res.push_back({it->second.first, it->second.second, mix.node, mix.in});
      if(outputTypes[i] == Process::PortType::Audio && p.graph)
        if(auto node = Execution::propagationNode(*p.graph))
          res.push_back({node, node->root_outputs().front(), mix.node, mix.in});
      if(m_mains[i] && !element.outletList().own(p.id, outputTypes[i]))
        res.push_back({mix.node, mix.out, m_mains[i].node, m_mains[i].in, order});
      else if(auto to = output(element.outletList().of(p.id, outputTypes[i])))
        res.push_back({mix.node, mix.out, m_output, to, order});
    }
  }
  return res;
}

ossia::note_rack_node::layout Executor::makeLayout() const
{
  auto& pads = process().pads();
  ossia::note_rack_node::layout res;
  res.pads.reserve(m_pads.size());
  for(std::size_t i = 0; i < m_pads.size(); i++)
  {
    const auto& p = pads[i];
    ossia::note_rack_node::layout::entry e{
        .pad = m_pads[i].pad,
        .settings
        = {.back_to = p.backTo,
           .pan = p.pan,
           .volume = p.volume,
           .sends = p.sentNote(),
           .toggled = process().gateOf(p) == Gate::Toggle,
           .cuts_itself = p.cutsItself,
           .takes_notes = m_pads[i].takesNotes},
        .graph = m_pads[i].graph ? m_pads[i].generation : 0,
        .note = p.note,
        .last_note = p.lastNote(),
        .enabled = isEnabled(pads, p)};
    for(int32_t c : p.cuts)
      if(auto it = ossia::find_if(pads, [c](auto& o) { return o.id == c; });
         it != pads.end() && c != p.id)
        e.cuts.set(int(it - pads.begin()));
    e.events = m_pads[i].events;
    res.pads.push_back(std::move(e));
  }
  res.finish();
  return res;
}

void Executor::rebuild()
{
  m_rebuilding = false;
  if(!m_ready || !m_ossia_process)
    return;
  auto& element = process();
  auto& ctx = system();
  ctx.setup.stackingChanged();
  Execution::Transaction commands{ctx};

  const auto& factories = score::AppComponents().interfaces<Execution::OutputMixFactoryList>();
  for(std::size_t i = 0; i < outputTypes.size(); i++)
    if(auto& main = m_mains[i]; !main && element.makes(outputTypes[i]))
      if(main = factories.makeMain(outputTypes[i], ctx); main)
      {
        main.node->prepare(*ctx.execState);
        main.node->reserve_requests(m_requestsRoom);
        ctx.setup.register_node({}, {}, main.node, commands);
      }

  std::vector<ossia::node_ptr> leaving;
  auto before = std::move(m_pads);
  m_pads.clear();
  m_pads.reserve(element.pads().size());
  for(auto& pad : element.pads())
  {
    PadExecution p{.id = pad.id};
    if(auto it = ossia::find_if(before, [&](auto& e) { return e.id == pad.id; });
       it != before.end())
    {
      p = std::move(*it);
      before.erase(it);
    }
    else
    {
      p.pad = std::make_shared<ossia::rack_pad>(pad.id);
      p.pad->now.pan = pad.pan;
      p.pad->now.volume = pad.volume;
    }

    std::shared_ptr<ossia::time_process> graph;
    if(auto model = element.graph(pad))
      if(auto comp = m_children->component(model->id()))
        graph = comp->OSSIAProcessPtr();
    if(graph != p.graph)
    {
      p.graph = std::move(graph);
      p.generation++;
    }
    updateEvents(p, pad);
    updateMixes(p, pad, leaving, commands);
    m_pads.push_back(std::move(p));
  }
  for(auto& p : before)
    for(auto& mix : p.mixes)
      if(mix)
        leaving.push_back(mix.node);

  auto up = std::make_shared<rack_process::update>();
  up->layout = makeLayout();
  up->cables = makeCables();
  if(!leaving.empty())
    retire(leaving);
  for(const auto& c : m_retiredCables)
    if(ossia::any_of(m_outputs, [&](auto& o) { return o.in == c.in; })
       || ossia::any_of(m_mains, [&](auto& o) { return o.in == c.in; }))
      up->cables.push_back(c);

  const auto same = [](const rack_process::cable& a, const rack_process::cable& b) {
    return a.out_node == b.out_node && a.out == b.out && a.in_node == b.in_node
           && a.in == b.in;
  };
  up->kept.reserve(up->cables.size());
  for(auto& c : up->cables)
  {
    const auto it = ossia::find_if(m_cables, [&](auto& o) { return same(o, c); });
    up->kept.push_back(it != m_cables.end() ? int(it - m_cables.begin()) : -1);
  }
  m_cables = up->cables;
  for(const auto& c : up->cables)
    if(c.out)
      up->merges.add_cable(c.in);
  up->merges.make();

  up->next.edges.reserve(up->cables.size());
  const auto add_nodes = [&](const std::vector<ossia::node_ptr>& nodes) {
    up->next.nodes.insert(up->next.nodes.end(), nodes.begin(), nodes.end());
  };
  for(std::size_t i = 0; i < m_pads.size(); i++)
  {
    const auto& p = m_pads[i];
    for(auto& mix : p.mixes)
      if(mix)
        up->next.nodes.push_back(mix.node);
    if(!p.graph)
      continue;
    const auto graph = dynamic_cast<ossia::node_graph_process*>(p.graph.get());
    const bool timed = graph && !element.pads()[i].runsFreely;
    up->next.graphs.push_back({p.graph, p.pad, timed ? &graph->children : nullptr});
  }
  for(auto& child : element.nodes)
    if(auto comp = m_children->component(child.id()))
      if(auto p = comp->OSSIAProcessPtr();
         p && !ossia::any_of(m_pads, [&](auto& pad) { return pad.graph == p; }))
        up->next.graphs.push_back({std::move(p), nullptr});
  for(auto& main : m_mains)
    if(main)
      up->next.nodes.push_back(main.node);
  add_nodes(m_retired);

  commands.push_back([up, proc = m_proc, g = std::weak_ptr{ctx.execGraph},
                      gcq_ptr = ctx.weakGCQueue()]() mutable {
    if(auto graph = g.lock())
      proc->apply(*graph, *up);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(up)));
  });
  commands.run_all();
}

void Executor::retire(const std::vector<ossia::node_ptr>& nodes)
{
  m_retired.insert(m_retired.end(), nodes.begin(), nodes.end());
  for(const auto& c : m_cables)
    if(c.out && ossia::contains(nodes, c.out_node))
      m_retiredCables.push_back(c);
  QTimer::singleShot(200, this, [this, nodes] { removeRetired(nodes); });
}

void Executor::removeRetired(const std::vector<ossia::node_ptr>& nodes)
{
  if(!m_ready)
    return;
  for(auto& n : nodes)
    ossia::remove_erase(m_retired, n);
  ossia::remove_erase_if(
      m_retiredCables, [&](auto& c) { return ossia::contains(nodes, c.out_node); });
  rebuild();

  Execution::Transaction commands{system()};
  for(auto& n : nodes)
    system().setup.unregister_node({}, {}, n, commands);
  commands.run_all();
}

void Executor::stop()
{
  m_children->stop();
  ProcessComponent::stop();
  process().setLights(false, {});
}

void Executor::aboutToSeek(ossia::time_value date)
{
  m_children->aboutToSeek(contentDate(date));
}

void Executor::reserveRequests(std::size_t count)
{
  ProcessComponent::reserveRequests(count);
  m_children->reserveRequests(count);
  reserveNodes(count);
}

void Executor::setRestartable(bool b, ossia::time_value from)
{
  ProcessComponent::setRestartable(b, from);
  if(b)
    reserveNodes(ossia::graph_node::split_requests);
}

void Executor::reserveNodes(std::size_t count)
{
  if(count <= m_requestsRoom || !m_proc)
    return;
  m_requestsRoom = count;
  reserveNodeRequests(m_proc->rack, count);
  for(const auto& p : m_pads)
    for(const auto& mix : p.mixes)
      reserveNodeRequests(mix.node, count);
  for(const auto& main : m_mains)
    reserveNodeRequests(main.node, count);
  for(const auto& n : m_retired)
    reserveNodeRequests(n, count);
}

void Executor::cleanup()
{
  auto& element = process();
  element.nodes.mutable_added.disconnect<&Executor::childChanged>(this);
  element.nodes.removed.disconnect<&Executor::childRemoved>(this);
  QObject::disconnect(&element, nullptr, this, nullptr);
  m_ready = false;
  element.setLights(false, {});
  auto& setup = system().setup;
  for(auto& p : m_pads)
    for(auto& mix : p.mixes)
      if(mix)
        setup.unregister_node({}, {}, mix.node);
  for(auto& main : m_mains)
    if(main)
      setup.unregister_node({}, {}, main.node);
  for(auto& n : m_retired)
    setup.unregister_node({}, {}, n);
  m_mains = {};
  m_pads.clear();
  m_retired.clear();
  m_retiredCables.clear();
  m_cables.clear();
  m_outputs.clear();
  m_children->clear();
  m_proc.reset();
  m_output.reset();
  ProcessComponent::cleanup();
}
}
