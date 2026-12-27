#include "Execution.hpp"

#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QPointer>
#include <QTimer>

#include <EffectSequencer/LaneSeam.hpp>
#include <Nodal/Process.hpp>

#include <algorithm>

namespace EffectSequencer
{
static_assert(int(CutMode::Both) == int(ossia::lane_cut::both));
static_assert(int(CutMode::Input) == int(ossia::lane_cut::input));
static_assert(int(CutMode::Output) == int(ossia::lane_cut::output));
static_assert(int(Plays::WithScore) == int(ossia::lane_plays::score));
static_assert(int(Plays::Always) == int(ossia::lane_plays::always));
static_assert(int(Plays::DuringSteps) == int(ossia::lane_plays::steps));
static_assert(std::tuple_size_v<StepPorts> == ossia::lane_event_count);
using per_hit = ossia::effect_pattern::lane;
static_assert(int(Process::VelocityPerHit) == int(per_hit::velocity_per_hit));
static_assert(int(Process::TimingPerHit) == int(per_hit::offset_per_hit));
static_assert(int(Process::GatePerHit) == int(per_hit::gate_per_hit));

effects_process::effects_process(
    std::shared_ptr<ossia::effect_grid_node> g, ossia::node_ptr output,
    std::shared_ptr<ossia::effect_routing> r)
    : ossia::hosting_node_process{std::move(output)}
    , grid{std::move(g)}
    , routing{std::move(r)}
{
}

void effects_process::state_impl(const ossia::token_request& req)
{
  if(grid->requested_tokens.empty())
    grid->begin_gates();
  grid->request(req);
  for(auto& n : m_content.nodes)
    n->request(req);
  node->request(req);
  for(const auto& [p, lane] : m_content.lanes)
    children.set_idle(*p, !grid->needs(*lane, req));
  grid->preview();
  children.state(req);
}

static void startNode(ossia::graph_node& n)
{
  // What was requested of the last run is yet to play.
  if(!n.requested_tokens.empty())
    n.request_restart();
  else if(auto e = dynamic_cast<ossia::effect_node*>(&n))
    e->start();
}

void effects_process::start()
{
  if(grid->requested_tokens.empty())
    grid->start();
  else
    grid->request_restart();
  for(auto& n : m_content.nodes)
    startNode(*n);
  startNode(*node);
  ossia::hosting_node_process::start();
}

void effects_process::stop()
{
  ossia::hosting_node_process::stop();
}

void effects_process::transport_impl(ossia::time_value date)
{
  grid->transport();
  ossia::hosting_node_process::transport_impl(date);
}

void effects_process::offset_impl(ossia::time_value date)
{
  grid->transport();
  ossia::hosting_node_process::offset_impl(date);
}

void effects_process::loop_impl(ossia::time_value date)
{
  grid->transport();
  ossia::hosting_node_process::loop_impl(date);
}

void effects_process::replace(
    ossia::graph_interface& g, const ossia::effect_chain& chain, content& c)
{
  for(auto& [p, lane] : m_content.lanes)
  {
    children.set_gate(*p, nullptr);
    if(ossia::none_of(c.lanes, [&](const auto& l) { return l.first == p; }))
      children.set_starts(*p, nullptr);
  }
  std::swap(m_content, c);
  ossia::connect(g, chain, m_content.edges, c.edges);
  update_gates();
}

void effects_process::update_gates() noexcept
{
  // One that rings still has something to say
  for(auto& [p, lane] : m_content.lanes)
  {
    children.set_gate(
        *p, lane->cut == ossia::lane_cut::input ? nullptr : &lane->gate);
    children.set_starts(*p, lane->from_start ? &lane->starts : nullptr);
  }
}

ossia::effect_pattern compile(const Pattern& p, const std::vector<Lane>& lanes)
{
  ossia::effect_pattern res;
  res.length = p.length;
  res.division = p.division;
  res.lanes.resize(lanes.size());
  for(std::size_t i = 0; i < lanes.size(); i++)
  {
    auto src = p.find(lanes[i].id);
    if(!src)
      continue;
    auto& dst = res.lanes[i];
    dst.length = src->length;
    dst.division = src->division;
    dst.random_per_hit = src->randomPerHit;
    dst.steps.reserve(src->steps.size());
    for(std::size_t k = 0; k < src->steps.size(); k++)
    {
      const auto& t = src->trigs[k];
      dst.steps.push_back(
          {.chance = t.chance,
           .state = ossia::effect_step::state_t(src->steps[k]),
           .condition = t.condition,
           .cycle_a = t.cycleA,
           .cycle_b = t.cycleB,
           .ratchet = t.ratchet,
           .velocity = t.velocity,
           .velocity_random = t.velocityRandom,
           .offset = t.offset,
           .offset_random = t.offsetRandom,
           .gate = t.gate,
           .gate_random = t.gateRandom,
           .pace = t.pace});
    }
  }
  return res;
}

Executor::Executor(Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "EffectSequencerComponent", parent}
{
  auto routing = std::make_shared<ossia::effect_routing>();
  routing->parallel = element.routing() == Routing::Parallel;

  auto grid = std::make_shared<ossia::effect_grid_node>(routing);
  auto output = ossia::make_effect_output(routing, ctx.setup.graphicsForward());
  grid->prepare(*ctx.execState);
  output->prepare(*ctx.execState);

  m_ends = {grid->root_inputs(), output->root_outputs()};
  auto ends = makeEnds();
  grid->root_inputs() = std::move(ends.in);
  output->root_outputs() = std::move(ends.out);

  m_proc = std::make_shared<effects_process>(grid, output, routing);
  m_chain.grid = grid;
  m_chain.output = output;
  this->node = output;
  m_ossia_process = m_proc;
  ctx.setup.input_nodes[output.get()] = grid;

  // Nothing goes from the lanes to where the sequencer plays but through its
  // output: they have no bus.
  m_children = std::make_unique<Execution::HostedProcesses>(
      *this, element,
      std::shared_ptr<ossia::child_processes>{m_proc, &m_proc->children},
      ossia::node_ptr{});

  setupControls();
}

Executor::~Executor() = default;

auto Executor::makeEnds() const -> Ends
{
  Ends res;
  res.in.reserve(m_ends.in.size());
  res.out.reserve(m_ends.out.size());
  const auto add = [&](bool listed) {
    for(std::size_t k = 0; k < signalCount; k++)
    {
      if(process().hasInlet(NoteRack::outputTypes[k]) == listed)
        res.in.push_back(m_ends.in[k]);
      if(process().hasOutlet(NoteRack::outputTypes[k]) == listed)
        res.out.push_back(m_ends.out[k]);
    }
  };
  add(true);
  res.in.insert(res.in.end(), m_ends.in.begin() + signalCount, m_ends.in.end());
  add(false);
  return res;
}

void Executor::updateEnds()
{
  if(!m_ready || !m_ossia_process)
    return;
  Execution::Transaction commands{system()};
  commands.push_back([proc = m_proc, ends = std::make_unique<Ends>(makeEnds()),
                      gcq = system().weakGCQueue()]() mutable {
    std::swap(proc->grid->root_inputs(), ends->in);
    std::swap(proc->node->root_outputs(), ends->out);
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(ends)));
  });
  portsReplaced(&commands);
  commands.run_all();
  rebuildLater();
}

void Executor::setupControls()
{
  auto& element = process();
  auto grid = m_proc->grid;
  grid->current_pattern = element.currentPattern();

  element.patternSelect->setupExecution(grid->pattern_select, this);
  con(*element.patternSelect, &Process::ControlInlet::valueChanged, this,
      [this, grid](const ossia::value& v) {
    in_exec([grid, c = ossia::convert<int>(v)] {
      grid->select_pattern(c);
    });
  });

  con(element, &Model::patternAsked, this,
      [this, grid](int n) { in_exec([grid, n] { grid->select_pattern(n); }); });
  // What a scene plays depends on the patterns there are.
  con(element, &Model::patternsChanged, this,
      [&setup = system().setup, &element] { setup.updateFollower(*element.patternSelect); });

  const auto control = [&](Process::ControlInlet& port, ossia::inlet& in, auto set) {
    port.setupExecution(in, this);
    set(*grid, port.value());
    con(port, &Process::ControlInlet::valueChanged, this,
        [this, grid, set](const ossia::value& v) {
      in_exec([grid, set, v] { set(*grid, v); });
    });
  };
  using grid_t = ossia::effect_grid_node;
  control(
      *element.quantization, grid->switch_quantification,
      [](grid_t& n, const ossia::value& v) { n.set_rate(ossia::convert<float>(v)); });
  control(*element.fill, grid->fill_in, [](grid_t& n, const ossia::value& v) {
    n.fill = ossia::convert<bool>(v);
  });
  control(*element.density, grid->density_in, [](grid_t& n, const ossia::value& v) {
    n.set_density(ossia::convert<float>(v));
  });
  control(*element.velocity, grid->velocity_in, [](grid_t& n, const ossia::value& v) {
    n.set_velocity_scale(ossia::convert<float>(v));
  });
  control(*element.swing, grid->swing_in, [](grid_t& n, const ossia::value& v) {
    n.set_swing(ossia::convert<float>(v));
  });
  control(*element.ratchet, grid->ratchet_in, [](grid_t& n, const ossia::value& v) {
    n.set_ratchet_scale(ossia::convert<float>(v));
  });
  control(*element.pace, grid->pace_in, [](grid_t& n, const ossia::value& v) {
    n.set_pace_offset(ossia::convert<float>(v));
  });
  control(*element.repeatTime, grid->repeat_time_in, [](grid_t& n, const ossia::value& v) {
    n.set_repeat_time(ossia::convert<ossia::vec2f>(v));
  });
  control(*element.inputLevel, grid->input_level_in, [](grid_t& n, const ossia::value& v) {
    n.set_input_level(ossia::convert<float>(v));
  });
}

void Executor::lazy_init()
{
  auto& element = process();
  m_children->init();
  // After the children's own, so that they have their nodes by then.
  element.nodes.mutable_added.connect<&Executor::childChanged>(this);
  element.nodes.removed.connect<&Executor::childRemoved>(this);
  for(auto& child : element.nodes)
    childChanged(child);

  // The others are registered with the nodes of the process. All of them are
  // from there on, whether they are shown or not.
  auto& setup = system().setup;
  Execution::Transaction commands{system()};
  for(std::size_t k = 0; k < signalCount; k++)
  {
    const auto type = NoteRack::outputTypes[k];
    if(auto port = element.inlet(type); port && !element.hasInlet(type))
      setup.register_inlet(*port, m_ends.in[k], m_proc->grid, commands);
    if(auto port = element.outlet(type); port && !element.hasOutlet(type))
      setup.register_outlet(*port, m_ends.out[k], node, commands);
  }
  commands.run_all();

  con(element, &Process::ProcessModel::inletsChanged, this, [this] { updateEnds(); });
  con(element, &Process::ProcessModel::outletsChanged, this, [this] { updateEnds(); });
  con(element, &Model::signalsChanged, this, [this] { rebuildLater(); });
  con(element, &Model::lanesChanged, this, [this] { rebuild(); });
  con(element, &Model::patternsChanged, this, [this] { updatePatterns(); });
  con(element, &Model::routingChanged, this, [this] { rebuild(); });
  con(element, &Model::bypassedChanged, this, [this](bool b) {
    if(b && !m_chain.direct)
      rebuild();
  });
  const auto input = [this] {
    if(!m_fadesInput && fadesInput())
      rebuildLater();
  };
  con(*element.inputLevel, &Process::ControlInlet::valueChanged, this, input);
  con(*element.inputLevel, &Process::Port::cablesChanged, this, input);
  con(*element.inputLevel, &Process::Port::addressChanged, this, input);
  con(system().doc.execTimer, &QTimer::timeout, this, [this] { showPlaying(); });
  con(element, &Process::ProcessModel::startExecution, this,
      [this] { m_stopped = false; });
  con(element, &Process::ProcessModel::stopExecution, this, [this] {
    m_stopped = true;
    process().setPlaying({});
  });

  m_ready = true;
  rebuild();
}

void Executor::childChanged(Process::ProcessModel& child)
{
  con(child, &Process::ProcessModel::inletsChanged, this, [this] { rebuildLater(); });
  con(child, &Process::ProcessModel::outletsChanged, this, [this] { rebuildLater(); });
  if(auto nodal = qobject_cast<Nodal::Model*>(&child))
    con(*nodal, &Nodal::Model::innerCablesChanged, this, [this] { rebuildLater(); });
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

void Executor::rebuildLater()
{
  if(std::exchange(m_rebuilding, true))
    return;
  QMetaObject::invokeMethod(this, [this] {
    if(m_rebuilding)
      rebuild();
  }, Qt::QueuedConnection);
}

std::vector<ossia::effect_pattern> Executor::compilePatterns() const
{
  std::vector<ossia::effect_pattern> res;
  res.reserve(process().patterns().size());
  for(auto& p : process().patterns())
    res.push_back(compile(p, process().lanes()));
  return res;
}

ossia::effect_chain Executor::makeChain() const
{
  auto& element = process();
  auto& setup = system().setup;
  ossia::effect_chain chain;
  chain.grid = m_chain.grid;
  chain.output = m_chain.output;
  chain.parallel = element.routing() == Routing::Parallel;
  // Once only: the way stays there for the fade back
  chain.direct = m_chain.direct || element.bypassed();
  for(std::size_t k = 0; k < signalCount; k++)
    chain.outputs |= uint8_t(element.hasOutlet(NoteRack::outputTypes[k])) << k;
  for(std::size_t k = 0; k < signalCount; k++)
    chain.ends[k] = m_dry[k].node;
  for(std::size_t i = 0; i < m_lanes.size(); i++)
  {
    const auto& e = m_lanes[i];
    ossia::effect_chain::lane l{.state = e.lane, .event_node = e.events};
    for(std::size_t k = 0; k < signalCount; k++)
    {
      l.signals[k].feed = e.feeds[k];
      l.signals[k].mix = e.mixes[k].node;
    }
    if(auto graph = element.graph(element.lanes()[i]))
    {
      const auto ports = lanePorts(*graph);
      for(std::size_t k = 0; k < signalCount; k++)
      {
        auto& s = l.signals[k];
        if(auto it = setup.inlets.find(ports.in[k]); s.feed && it != setup.inlets.end())
          std::tie(s.in_node, s.in) = it->second;
        if(auto it = setup.outlets.find(ports.out[k]); s.mix && it != setup.outlets.end())
          std::tie(s.out_node, s.out) = it->second;
      }
      if(auto& s = l.signals[NoteRack::outputIndex(Process::PortType::Audio)]; s.mix)
        if(auto comp = m_children->component(graph->id()); comp && comp->OSSIAProcessPtr())
          if((s.more_node = Execution::propagationNode(*comp->OSSIAProcessPtr())))
            s.more = s.more_node->root_outputs().front();
      const auto events = stepPorts(*graph);
      for(std::size_t k = 0; k < events.size(); k++)
        if(auto it = setup.inlets.find(events[k]); it != setup.inlets.end())
          l.events[k] = it->second;
      // Another process than a Nodal has nothing to cable: its steps say it.
      if(const auto nodal = qobject_cast<const Nodal::Model*>(graph))
      {
        l.level_node = e.level;
        if(auto it = setup.outlets.find(cabledMixPort(*nodal)); it != setup.outlets.end())
          l.level = it->second;
      }
    }
    chain.lanes.push_back(std::move(l));
  }
  return chain;
}

std::vector<ossia::node_ptr> Executor::nodesOf(const LaneExecution& e)
{
  std::vector<ossia::node_ptr> res;
  res.reserve(2 * signalCount + 2);
  for(const auto& feed : e.feeds)
    if(feed)
      res.push_back(feed);
  for(const auto& mix : e.mixes)
    if(mix)
      res.push_back(mix.node);
  if(e.events)
    res.push_back(e.events);
  if(e.level)
    res.push_back(e.level);
  return res;
}

//! What does not run does not ring.
static ossia::lane_cut cutOf(const Lane& l) noexcept
{
  return l.plays == Plays::DuringSteps ? ossia::lane_cut::both : ossia::lane_cut(l.cut);
}

auto Executor::makeLane(const Lane& l, Execution::Transaction& commands) const
    -> LaneExecution
{
  LaneExecution e{.id = l.id, .lane = std::make_shared<ossia::effect_lane>(l.id)};
  e.lane->mix = l.mix;
  e.lane->pan = l.pan;
  e.lane->volume = l.volume;
  e.lane->cut = cutOf(l);
  e.lane->plays = ossia::lane_plays(l.plays);
  e.lane->enabled = isEnabled(process().lanes(), l);
  e.lane->held_notes = l.heldNotes;
  e.lane->from_start = l.restarts;
  e.events = ossia::make_effect_events(e.lane);
  e.level = ossia::make_effect_level(e.lane);
  for(const auto& n : {e.events, e.level})
  {
    n->prepare(*system().execState);
    n->reserve_requests(m_requestsRoom);
    system().setup.register_node({}, {}, n, commands);
  }
  return e;
}

void Executor::updateNodes(
    LaneExecution& e, const LaneSignals& used, std::vector<ossia::node_ptr>& leaving,
    Execution::Transaction& commands) const
{
  auto& ctx = system();
  const auto& factories = score::AppComponents().interfaces<Execution::OutputMixFactoryList>();
  const auto add = [&](const ossia::node_ptr& n) {
    n->prepare(*ctx.execState);
    n->reserve_requests(m_requestsRoom);
    ctx.setup.register_node({}, {}, n, commands);
  };
  for(std::size_t k = 0; k < signalCount; k++)
  {
    const auto type = NoteRack::outputTypes[k];
    if(auto& feed = e.feeds[k]; used.hasIn(type) && !feed)
    {
      feed = ossia::make_effect_feed(int(k), e.lane);
      if(feed)
        add(feed);
    }
    else if(!used.hasIn(type) && feed)
    {
      leaving.push_back(std::exchange(feed, {}));
    }
    if(auto& mix = e.mixes[k]; used.hasOut(type) && !mix)
    {
      mix = factories.makeLane(type, e.lane, m_proc->grid, m_proc->routing, ctx);
      if(mix)
        add(mix.node);
    }
    else if(!used.hasOut(type) && mix)
    {
      leaving.push_back(std::exchange(mix, {}).node);
    }
  }
}

bool Executor::fadesInput() const noexcept
{
  const auto& port = *process().inputLevel;
  return ossia::convert<float>(port.value()) < 1.f || !port.cables().empty()
         || port.address().isSet();
}

void Executor::updateDry(Execution::Transaction& commands)
{
  if(!m_fadesInput && !(m_fadesInput = fadesInput()))
    return;
  auto& ctx = system();
  const auto& factories
      = score::AppComponents().interfaces<Execution::OutputMixFactoryList>();
  for(std::size_t k = 0; k < signalCount; k++)
  {
    const auto type = NoteRack::outputTypes[k];
    if(m_dry[k] || !process().hasOutlet(type))
      continue;
    m_dry[k] = factories.makeDry(type, m_proc->grid, m_proc->routing, ctx);
    if(!m_dry[k])
      continue;
    m_dry[k].node->prepare(*ctx.execState);
    m_dry[k].node->reserve_requests(m_requestsRoom);
    ctx.setup.register_node({}, {}, m_dry[k].node, commands);
  }
}

void Executor::showOutlets() const
{
  const auto& factories = score::AppComponents().interfaces<Execution::OutputMixFactoryList>();
  for(std::size_t k = 0; k < signalCount; k++)
  {
    const auto outlet = process().signalOut[k].get();
    if(!outlet)
      continue;
    const auto last = std::find_if(m_lanes.rbegin(), m_lanes.rend(), [k](const auto& e) {
      return bool(e.mixes[k]);
    });
    factories.show(
        *outlet, m_dry[k]                 ? m_dry[k]
                 : last != m_lanes.rend() ? last->mixes[k]
                                          : Execution::OutputMix{});
  }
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

  std::vector<ossia::node_ptr> leaving;
  auto before = std::move(m_lanes);
  m_lanes.clear();
  m_lanes.reserve(element.lanes().size());
  for(auto& l : element.lanes())
  {
    if(auto it = ossia::find_if(before, [&](auto& e) { return e.id == l.id; });
       it != before.end())
    {
      m_lanes.push_back(std::move(*it));
      before.erase(it);
    }
    else
    {
      m_lanes.push_back(makeLane(l, commands));
    }
    updateNodes(m_lanes.back(), element.signalsOf(l), leaving, commands);
  }
  for(auto& e : before)
    for(auto& n : nodesOf(e))
      leaving.push_back(std::move(n));

  updateDry(commands);

  auto chain = makeChain();
  if(std::exchange(m_built, true) && leaving.empty() && chain == m_chain)
  {
    commands.run_all();
    updateSettings();
    return;
  }
  m_chain = chain;
  showOutlets();

  // The content, the chain and the lanes the audio thread had come back in
  // there, to be freed with the command.
  struct update
  {
    effects_process::content content;
    ossia::effect_chain chain;
    ossia::effect_grid_node::lane_list lanes;
    std::vector<ossia::effect_pattern> patterns;
    ossia::midi_merge_rooms merges;
  };
  auto up = std::make_shared<update>();
  up->patterns = compilePatterns();
  up->content.edges.reserve(ossia::effect_chain::max_edges(m_lanes.size()));
  for(std::size_t i = 0; i < m_lanes.size(); i++)
  {
    auto& e = m_lanes[i];
    up->lanes.push_back(e.lane);
    for(auto& n : nodesOf(e))
      up->content.nodes.push_back(std::move(n));
    if(auto graph = element.graph(element.lanes()[i]))
      if(auto comp = m_children->component(graph->id()))
        up->content.lanes.emplace_back(comp->OSSIAProcessPtr(), e.lane);
  }
  for(const auto& mix : m_dry)
    if(mix)
      up->content.nodes.push_back(mix.node);
  up->merges = ossia::make_merge_rooms(chain);
  up->chain = std::move(chain);

  commands.push_back([up, proc = m_proc, g = std::weak_ptr{ctx.execGraph},
                      gcq_ptr = ctx.weakGCQueue()]() mutable {
    if(auto graph = g.lock())
    {
      proc->routing->parallel = up->chain.parallel;
      up->merges.install();
      proc->replace(*graph, up->chain, up->content);
      proc->grid->replace(up->lanes, up->patterns);
    }
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(up)));
  });
  for(auto& n : leaving)
    ctx.setup.unregister_node({}, {}, n, commands);
  commands.run_all();
  updateSettings();
}

void Executor::updateSettings()
{
  auto& lanes = process().lanes();
  for(std::size_t i = 0; i < std::min(m_lanes.size(), lanes.size()); i++)
  {
    auto& l = lanes[i];
    in_exec([lane = m_lanes[i].lane, mix = l.mix, pan = l.pan, volume = l.volume,
             cut = cutOf(l), plays = ossia::lane_plays(l.plays),
             enabled = isEnabled(lanes, l), held = l.heldNotes,
             from_start = l.restarts] {
      lane->mix = mix;
      lane->pan = pan;
      lane->volume = volume;
      lane->cut = cut;
      lane->plays = plays;
      lane->enabled = enabled;
      lane->held_notes = held;
      lane->from_start = from_start;
    });
  }
  in_exec([proc = m_proc] { proc->update_gates(); });
  reserveRestarts();
}

void Executor::updatePatterns()
{
  if(!m_ready || !m_ossia_process)
    return;
  // Patterns and lanes change together in one command, which says so twice:
  // what is there now is what the lanes of the engine are for.
  ossia::effect_grid_node::lane_list lanes;
  std::vector<Lane> model;
  for(auto& e : m_lanes)
  {
    lanes.push_back(e.lane);
    model.push_back(Lane{.id = e.id});
  }
  std::vector<ossia::effect_pattern> patterns;
  patterns.reserve(process().patterns().size());
  for(auto& p : process().patterns())
    patterns.push_back(compile(p, model));
  in_exec([grid = m_proc->grid, lanes = std::move(lanes),
           patterns = std::move(patterns)]() mutable { grid->replace(lanes, patterns); });
}

void Executor::showPlaying()
{
  if(m_stopped || !m_ossia_process)
    return;
  constexpr auto relaxed = std::memory_order_relaxed;
  const auto& shown = m_proc->grid->shown;
  Model::Playing p;
  p.pattern = shown.pattern.load(relaxed);
  p.pending = shown.pending.load(relaxed);
  p.lanes.resize(m_lanes.size());
  for(std::size_t i = 0; i < m_lanes.size(); i++)
    p.lanes[i] = {shown.steps[i].load(relaxed), shown.on[i].load(relaxed)};
  process().setPlaying(std::move(p));
}

void Executor::stop()
{
  m_children->stop();
  ProcessComponent::stop();
  process().setPlaying({});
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

//! The content of a lane is requested once more for each start in a buffer.
void Executor::reserveRestarts()
{
  if(ossia::any_of(process().lanes(), [](const Lane& l) { return l.restarts; }))
    m_children->reserveRequests(
        std::max(m_requestsRoom, ossia::graph_node::split_requests));
}

void Executor::reserveNodes(std::size_t count)
{
  if(count <= m_requestsRoom || !m_proc)
    return;
  m_requestsRoom = count;
  reserveNodeRequests(m_proc->grid, count);
  for(const auto& lane : m_lanes)
    for(const auto& n : nodesOf(lane))
      reserveNodeRequests(n, count);
  for(const auto& mix : m_dry)
    if(mix)
      reserveNodeRequests(mix.node, count);
}

void Executor::cleanup()
{
  auto& element = process();
  element.nodes.mutable_added.disconnect<&Executor::childChanged>(this);
  element.nodes.removed.disconnect<&Executor::childRemoved>(this);
  QObject::disconnect(&element, nullptr, this, nullptr);
  auto& setup = system().setup;
  if(std::exchange(m_ready, false))
  {
    for(std::size_t k = 0; k < signalCount; k++)
    {
      const auto type = NoteRack::outputTypes[k];
      if(auto port = element.inlet(type); port && !element.hasInlet(type))
        setup.unregister_inlet(*port, m_proc->grid);
      if(auto port = element.outlet(type); port && !element.hasOutlet(type))
        setup.unregister_outlet(*port, node);
    }
  }
  for(auto& e : m_lanes)
    for(auto& n : nodesOf(e))
      setup.unregister_node({}, {}, n);
  for(auto& mix : m_dry)
    if(auto n = std::exchange(mix, {}).node)
      setup.unregister_node({}, {}, n);
  m_lanes.clear();
  showOutlets();
  m_ends = {};
  m_chain = {};
  m_children->clear();
  m_proc.reset();
  ProcessComponent::cleanup();
}
}
