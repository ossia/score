#include "Executor.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QPointer>
#include <QTimer>

#include <Dataset/GpuFeeder.hpp>
#include <Dataset/StreamWindow.hpp>

#if defined(SCORE_DATASET_GPU)
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/TexturePort.hpp>

#include <Dataset/GpuNode.hpp>
#endif

namespace Dataset
{
dataset_process::dataset_process(ossia::node_ptr n)
{
  node = std::move(n);
}

dataset_process::~dataset_process() = default;

void dataset_process::state_impl(const ossia::token_request& req)
{
  node->request(req);
  if(gpu)
    gpu->request(req);
}

void dataset_process::offset_impl(ossia::time_value) { }
void dataset_process::transport_impl(ossia::time_value) { }

void dataset_process::stop()
{
  if(node)
    node->all_notes_off();
}

NodeParams Executor::params(const ProcessModel& proc) noexcept
{
  RawTime raw;
  if(proc.timeOutput() == TimeOutput::Raw)
  {
    std::span<const int64_t> times;
    if(const auto& s = proc.stream())
      times = s->schema.time.get();
    else if(const auto& t = proc.table())
      times = t->time.get();
    raw = rawTimeFormat(proc.recipe(), times);
  }
  return NodeParams{
      .interpolation = proc.interpolation(),
      .missing = proc.missing(),
      .rowOutput = proc.rowOutput(),
      .maxEventsPerTick = proc.maxEventsPerTick(),
      .timeOutput = proc.timeOutput(),
      .timeFromFirstRow
      = proc.recipe().timeColumn >= 0 && isAbsolute(proc.recipe().timeUnit),
      .rawNsPerUnit = raw.nsPerUnit,
      .rawInt = raw.isInt,
      .maxGap = std::clamp<int64_t>(
          ossia::convert<int>(proc.maxGap().value()), 0, Playback::maxMissingScan)};
}

std::shared_ptr<dataset_node>
Executor::makeNode(const ProcessModel& proc, int bufferSize)
{
  // From the outlets themselves: the setup maps them to the node's by index.
  std::vector<NodeOutput> outputs;
  outputs.reserve(proc.outlets().size());
  const auto columns = proc.columnOutputs();
  for(auto* outlet : proc.outlets())
  {
    const int id = outlet->id().val();
    // Those of the GPU node, after the others
    if(ProcessModel::isGpuOutlet(id))
      continue;
    if(ProcessModel::isGroupOutlet(id))
    {
      NodeOutput o{NodeOutput::Group, -1};
      auto it = std::find_if(columns.begin(), columns.end(), [&](const auto& c) {
        return c.id == id;
      });
      if(it != columns.end())
        o.members.assign(it->columns.begin(), it->columns.end());
      outputs.push_back(o);
      continue;
    }
    if(id == ProcessModel::rowOutletId)
      outputs.push_back({NodeOutput::Row, -1});
    else if(id == ProcessModel::flagsOutletId)
      outputs.push_back({NodeOutput::Flags, -1});
    else if(id == ProcessModel::timeOutletId)
      outputs.push_back({NodeOutput::Time, -1});
    else if(id == ProcessModel::rowIndexOutletId)
      outputs.push_back({NodeOutput::RowIndex, -1});
    else
      outputs.push_back({NodeOutput::Column, id - ProcessModel::columnOutletId(0)});
  }

  // A streamed table: the window the process filled for it, else one that
  // starts filling around its first row now
  std::shared_ptr<StreamWindow> window;
  if(const auto& s = proc.stream())
  {
    proc.prepareWindow();
    if(window = proc.takeWindow(); !window)
      window = StreamWindow::create(s);
  }

  auto node = std::make_shared<dataset_node>(
      proc.table(), outputs, proc.timing(), proc.range(), params(proc),
      ossia::convert<float>(proc.speed().value()),
      ossia::convert<bool>(proc.loop().value()), bufferSize, std::move(window),
      proc.calendar());
  node->set_time_scale(proc.timeScale().ratio());
  return node;
}

Executor::Executor(ProcessModel& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "DatasetComponent", parent}
{
  if constexpr(ProcessModel::gpuAvailable())
  {
    m_feed = std::make_shared<GpuFeed>();
    m_feeder = std::make_unique<GpuFeeder>(m_feed);
  }
  auto n = makeNode(element, ctx.execState->setupBufferSize());
  n->prepare(*ctx.execState);
  m_builtWith = element.table();
  this->node = n;
  m_ossia_process = std::make_shared<dataset_process>(n);
  {
    Execution::Transaction commands{ctx};
    recreateGpu(commands);
    n->set_gpu_feed(m_feed);
    commands.run_all();
  }
  updateGpu();

  // The node is built again when what it plays changes: its outlets, its
  // table, its span. Outlets are rebuilt before tableChanged is sent.
  con(element, &ProcessModel::outletsChanged, this, [this] {
    recreate(true);
    updateGpu();
  });
  con(element, &ProcessModel::tableChanged, this, [this] {
    if(process().table() != m_builtWith)
      recreate(false);
    updateGpu();
  });
  con(element, &ProcessModel::timingChanged, this, [this] { recreate(false); });
  con(element, &ProcessModel::rangeChanged, this, [this] { recreate(false); });
  con(element, &ProcessModel::gpuOutputsChanged, this, [this] { updateGpu(); });

  const auto update = [this] {
    if(auto n = currentNode())
      in_exec([n, p = params(process())] { n->set_params(p); });
  };
  con(element, &ProcessModel::interpolationChanged, this, update);
  con(element, &ProcessModel::missingChanged, this, update);
  con(element, &ProcessModel::rowOutputChanged, this, update);
  con(element, &ProcessModel::maxEventsPerTickChanged, this, update);
  con(element, &ProcessModel::timeOutputChanged, this, update);
  // The unit of the times: what the Time outlet sends as in the file
  con(element, &ProcessModel::recipeChanged, this, update);
  // Times that become dates, or no longer are, of a table not read again
  con(element, &ProcessModel::recipeChanged, this, [this] {
    if(auto n = currentNode(); n && n->calendar() != process().calendar())
      recreate(false);
  });

  con(element, &ProcessModel::timeScaleChanged, this, [this](const TimeScale& s) {
    // On the calendar or not: the times of the rows change, as with a range
    if(auto n = currentNode(); n && n->calendar() != process().calendar())
      recreate(false);
    else if(n)
      in_exec([n, r = s.ratio()] { n->set_time_scale(r); });
  });
  con(element.speed(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) {
    if(auto n = currentNode())
      in_exec([n, s = ossia::convert<float>(v)] { n->set_speed(s); });
  });
  con(element.maxGap(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) {
    if(auto n = currentNode())
      in_exec([n, g = ossia::convert<int>(v)] { n->set_max_gap(g); });
  });
  con(element.loop(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) {
    if(auto n = currentNode())
      in_exec([n, l = ossia::convert<bool>(v)] { n->set_loop(l); });
  });

  // The process can be deleted before this component (removed while playing)
  con(ctx.doc.execTimer, &QTimer::timeout, this, [this, element = QPointer{&element}] {
    if(!element)
      return;
    if(auto n = currentNode())
    {
      dataset_node::Shown s;
      if(n->shown.consume(s))
        element->setPlayhead(
            s.row, s.row >= 0 ? double(s.time) * 1e-9 : -1., s.groupFirst, s.groupLast);
      if(const auto& w = n->window())
      {
        element->setStreamMisses(w->misses());
        m_streamErrors.update(
            element->prettyName(), w->failed() ? w->error() : QString{});
      }
    }
    if(m_feeder)
    {
      m_feeder->poll();
      m_gpuErrors.update(
          QObject::tr("%1 (GPU outputs)").arg(element->prettyName()), m_feeder->error());
    }
  });
}

void ReadErrorLog::update(const QString& what, const QString& error)
{
  if(error == m_reported)
    return;
  if(error.isEmpty())
    qInfo().noquote() << QObject::tr("Dataset: reloaded %1").arg(what);
  else
    qWarning().noquote() << QObject::tr("Dataset: cannot read %1: %2").arg(what, error);
  m_reported = error;
}

Executor::~Executor() = default;

std::shared_ptr<dataset_node> Executor::currentNode() const noexcept
{
  return std::static_pointer_cast<dataset_node>(this->node);
}

void Executor::stop()
{
  ProcessComponent::stop();
  process().setPlayhead(-1, -1.);
  // The next play starts from rows read meanwhile
  process().prepareWindow();
}

void Executor::recreate(bool outlets)
{
  const Execution::Context& ctx = system();
  auto& setup = ctx.setup;
  auto old_node = this->node;

  Execution::Transaction commands{ctx};
  if(old_node)
  {
    // By node and not by port: the outlets it was registered with may be
    // deleted already.
    setup.unregister_node_soft({}, {}, old_node, commands);
    commands.push_back([g = std::weak_ptr{ctx.execGraph}, old_node] {
      if(auto graph = g.lock())
        graph->remove_node(old_node);
      old_node->clear();
    });
  }

  auto n = makeNode(process(), ctx.execState->setupBufferSize());
  n->prepare(*ctx.execState);
  m_builtWith = process().table();
  this->node = n;

  // The old node, and the table with it, leave in the commands: they are
  // freed with them on the UI thread, not in the audio callback.
  setup.replace_node(m_ossia_process, n, commands);
  setup.register_node(process(), n, commands);
  if(outlets)
    recreateGpu(commands);
  // That of the GPU node there now
  n->set_gpu_feed(m_feed);
  nodeChanged(old_node, n, &commands);
  commands.run_all();
}

void Executor::recreateGpu(Execution::Transaction& commands)
{
#if defined(SCORE_DATASET_GPU)
  const Execution::Context& ctx = system();
  auto& setup = ctx.setup;
  std::weak_ptr<ossia::time_process> proc = m_ossia_process;

  // In the order of the process's outlets, that of the outputs: the order of
  // the GPU node's outlets
  Process::Outlets outs;
  std::vector<GpuOutputKind> kinds;
  for(auto* o : process().outlets())
  {
    if(!ProcessModel::isGpuOutlet(o->id().val()))
      continue;
    outs.push_back(o);
    kinds.push_back(
        o->type() == Process::PortType::Texture ? GpuOutputKind::Buffer
                                                : GpuOutputKind::Geometry);
  }

  // The same outlets: the node stays, with its registration, and its GpuNode
  // with the payload it consumed already.
  if(m_gpuNode && outs.size() == m_gpuOutlets.size()
     && std::equal(outs.begin(), outs.end(), m_gpuOutlets.begin(),
                   [](auto* o, const auto& kept) { return kept == o; }))
    return;
  m_gpuOutlets.clear();

  if(auto old = std::exchange(m_gpuNode, {}))
  {
    setup.unregister_node_soft({}, {}, old, commands);
    // Out of the graph only: the node owns its ports, which are freed with it
    // when the command that holds it is collected, on the UI thread.
    commands.push_back([g = std::weak_ptr{ctx.execGraph}, proc, old] {
      if(auto p = std::static_pointer_cast<dataset_process>(proc.lock()); p && p->gpu == old)
        p->gpu.reset();
      if(auto graph = g.lock())
        graph->remove_node(old);
    });
  }

  for(auto* o : process().outlets())
    if(auto t = qobject_cast<Gfx::TextureOutlet*>(o))
      t->nodeId = score::gfx::invalid_node_index;
  if(outs.empty())
    return;

  // A feed of its own: the old GpuNode, still in the render graph until it
  // is collected, may have consumed the last payload of the one there, or
  // would take the next. It starts with the last payload.
  m_feed = std::make_shared<GpuFeed>();
  if(m_feeder)
    m_feeder->setFeed(m_feed);

  int32_t gfxId{};
  auto n = makeGpuExecNode(
      ctx.doc.plugin<Gfx::DocumentPlugin>().exec, m_feed, std::move(kinds), gfxId);
  for(auto* o : outs)
    if(auto t = qobject_cast<Gfx::TextureOutlet*>(o))
      t->nodeId = gfxId;
  setup.register_node({}, outs, n, commands);
  commands.push_back([proc, n] {
    if(auto p = std::static_pointer_cast<dataset_process>(proc.lock()))
      p->gpu = n;
  });
  m_gpuNode = std::move(n);
  m_gpuOutlets.assign(outs.begin(), outs.end());
#else
  (void)commands;
#endif
}

void Executor::updateGpu()
{
  if(!m_feeder)
    return;
  const auto& p = process();
  // Without GPU outlets the feeder keeps no table
  if(!m_gpuNode)
  {
    m_feeder->set({}, {}, {});
    return;
  }
  const auto& t = p.table();
  const auto& s = p.stream();
  PackRows info;
  if(s)
    info = {&s->schema.columns, nullptr,           0, s->schema.time.get(),
            s->schema.rate,     s->schema.rows};
  else if(t)
    info = PackRows::of(*t);
  // In the order of the GPU node's outlets: an output whose outlet is not
  // there yet (no table) packs nothing
  std::vector<ResolvedOutput> outputs;
  outputs.reserve(m_gpuOutlets.size());
  for(const auto& outlet : m_gpuOutlets)
  {
    ResolvedOutput r;
    if(outlet)
      for(const auto& o : p.gpuOutputs())
        if(ProcessModel::gpuOutletId(o.key) == outlet->id().val())
        {
          r = resolveOutput(o, info);
          // Not of the kind of the GPU node's port: wait for its rebuild
          if(r.kind
             != (outlet->type() == Process::PortType::Texture ? GpuOutputKind::Buffer
                                                              : GpuOutputKind::Geometry))
            r = {};
          break;
        }
    outputs.push_back(std::move(r));
  }
  m_feeder->set(s ? TablePtr{} : t, s, std::move(outputs));
}

void Executor::cleanup()
{
#if defined(SCORE_DATASET_GPU)
  m_gpuOutlets.clear();
  if(auto n = std::exchange(m_gpuNode, {}))
  {
    Process::Outlets outs;
    for(auto* o : process().outlets())
    {
      if(ProcessModel::isGpuOutlet(o->id().val()))
        outs.push_back(o);
      if(auto t = qobject_cast<Gfx::TextureOutlet*>(o))
        t->nodeId = score::gfx::invalid_node_index;
    }
    // Not SetupContext::unregister_node: it clears the node on audio, which
    // frees the ports a gfx_exec_node owns. The node and its ports go to the
    // UI thread through the GC queue.
    Execution::Transaction commands{system()};
    system().setup.unregister_node_soft({}, outs, n, commands);
    commands.push_back([g = std::weak_ptr{system().execGraph},
                        proc = std::weak_ptr{m_ossia_process}, gcq = weak_gc,
                        n]() mutable {
      if(auto p = std::static_pointer_cast<dataset_process>(proc.lock()))
        p->gpu.reset();
      if(auto graph = g.lock())
        graph->remove_node(n);
      if(auto q = gcq.lock())
        q->enqueue(Execution::gc(std::move(n)));
    });
    commands.run_all();
  }
#endif
  m_feeder.reset();
  ProcessComponent_T::cleanup();
}
}
