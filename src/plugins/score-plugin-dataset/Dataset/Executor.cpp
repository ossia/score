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

#include <Dataset/StreamWindow.hpp>

namespace Dataset
{
NodeParams Executor::params(const ProcessModel& proc) noexcept
{
  return NodeParams{
      .interpolation = proc.interpolation(),
      .missing = proc.missing(),
      .rowOutput = proc.rowOutput(),
      .maxEventsPerTick = proc.maxEventsPerTick(),
      .timeOutput = proc.timeOutput(),
      .timeFromFirstRow
      = proc.recipe().timeColumn >= 0 && isAbsolute(proc.recipe().timeUnit)};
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
    if(ProcessModel::isGroupOutlet(id))
    {
      NodeOutput o{NodeOutput::Group, -1};
      auto it = std::find_if(columns.begin(), columns.end(), [&](const auto& c) {
        return c.id == id;
      });
      if(it != columns.end() && it->columns.size() <= o.members.size())
      {
        o.count = int(it->columns.size());
        std::copy(it->columns.begin(), it->columns.end(), o.members.begin());
      }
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

  // A streamed table: its window starts filling around its first row now
  std::shared_ptr<StreamWindow> window;
  if(const auto& s = proc.stream())
    window = StreamWindow::create(s);

  return std::make_shared<dataset_node>(
      proc.table(), outputs, proc.timing(), proc.range(), params(proc),
      ossia::convert<float>(proc.speed().value()),
      ossia::convert<bool>(proc.loop().value()), bufferSize, std::move(window));
}

Executor::Executor(ProcessModel& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "DatasetComponent", parent}
{
  auto n = makeNode(element, ctx.execState->bufferSize);
  n->prepare(*ctx.execState);
  m_builtWith = element.table();
  this->node = n;
  m_ossia_process = std::make_shared<ossia::node_process>(n);

  // The node is built again when what it plays changes: its outlets, its
  // table, its span. Outlets are rebuilt before tableChanged is sent.
  con(element, &ProcessModel::outletsChanged, this, [this] { recreate(); });
  con(element, &ProcessModel::tableChanged, this, [this] {
    if(process().table() != m_builtWith)
      recreate();
  });
  con(element, &ProcessModel::timingChanged, this, [this] { recreate(); });
  con(element, &ProcessModel::rangeChanged, this, [this] { recreate(); });

  const auto update = [this] {
    if(auto n = currentNode())
      in_exec([n, p = params(process())] { n->set_params(p); });
  };
  con(element, &ProcessModel::interpolationChanged, this, update);
  con(element, &ProcessModel::missingChanged, this, update);
  con(element, &ProcessModel::rowOutputChanged, this, update);
  con(element, &ProcessModel::maxEventsPerTickChanged, this, update);
  con(element, &ProcessModel::timeOutputChanged, this, update);

  con(element.speed(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) {
    if(auto n = currentNode())
      in_exec([n, s = ossia::convert<float>(v)] { n->set_speed(s); });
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
        element->setStreamMisses(w->misses());
    }
  });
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
}

void Executor::recreate()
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

  auto n = makeNode(process(), ctx.execState->bufferSize);
  n->prepare(*ctx.execState);
  m_builtWith = process().table();
  this->node = n;

  // The old node, and the table with it, leave in the commands: they are
  // freed with them on the UI thread, not in the audio callback.
  setup.replace_node(m_ossia_process, n, commands);
  setup.register_node(process(), n, commands);
  nodeChanged(old_node, n, &commands);
  commands.run_all();
}
}
