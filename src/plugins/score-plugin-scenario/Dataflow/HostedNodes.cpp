#include "HostedNodes.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QTimer>

namespace Dataflow
{
HostedNodes::HostedNodes(
    const Process::ProcessModel& host, const Process::Context& ctx,
    QGraphicsItem* parent, QObject* owner)
    : QObject{owner}
    , m_host{host}
    , m_context{ctx}
    , m_parent{parent}
{
  auto h = host.asHost();
  SCORE_ASSERT(h);
  auto& children = const_cast<Process::ProcessHost*>(h)->childProcesses();
  for(auto& child : children)
    on_created(child);
  children.mutable_added.connect<&HostedNodes::on_created>(*this);
  children.removing.connect<&HostedNodes::on_removing>(*this);

  if(auto itv = Scenario::closestParentInterval(host.parent()))
  {
    // Each child plays in its own time, from when it started, over its own
    // duration (the node loops it when the child loops).
    con(ctx.execTimer, &QTimer::timeout, this, [this, h] {
      for(auto* node : m_nodes)
      {
        const auto whole = node->model().duration();
        const auto date = h->childDate(node->model());
        const float p = date && whole > TimeVal::zero() ? float(*date / whole) : 0.f;
        node->setPlayPercentage(p, whole);
      }
    });
    auto reset = [this] {
      for(auto* node : m_nodes)
        node->setPlayPercentage(0.f, TimeVal{});
    };
    connect(&host, &Process::ProcessModel::stopExecution, this, reset);
    connect(&host, &Process::ProcessModel::resetExecution, this, reset);
  }
}

HostedNodes::~HostedNodes()
{
  qDeleteAll(m_nodes);
}

void HostedNodes::setParentDuration(const TimeVal& d)
{
  for(auto* node : m_nodes)
    node->setParentDuration(d);
}

void HostedNodes::on_created(Process::ProcessModel& n)
{
  auto item = new Process::NodeItem{n, m_context, m_host.duration(), m_parent};
  item->setPos(n.position());
  // Moved onto a cable between two of its siblings, it goes in between.
  item->dropOnCableHandler = [this](
                                 const Process::ProcessModel& proc,
                                 const Process::Cable& cbl, score::Dispatcher& disp) {
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        m_context.document);
    Scenario::insertProcessInCable(disp, m_context, doc, proc, cbl);
  };
  item->canDropOnCableHandler
      = [this](const Process::ProcessModel& proc, const Process::Cable& cbl) {
    return Scenario::canInsertProcessInCable(m_context, proc, cbl);
  };
  // On the inputs or the outputs of the host, it is dropped in the host.
  if(Process::ownedByHost(n))
    item->setAcceptDrops(false);
  else
    connect(
        item, &Process::NodeItem::dropReceived, this,
        [this, item](const QPointF&, const QMimeData& mime) {
      auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
          m_context.document);
      auto drop = new Scenario::DropOnNode{*item, doc, m_context};
      drop->drop(mime);
      drop->deleteLater();
    });
  connect(item, &Process::NodeItem::geometryChanged, this, [this] {
    if(onGeometryChanged)
      onGeometryChanged();
  });
  m_nodes.push_back(item);
  if(onGeometryChanged)
    onGeometryChanged();
}

void HostedNodes::on_removing(const Process::ProcessModel& n)
{
  const auto it
      = ossia::find_if(m_nodes, [&](auto* node) { return &node->model() == &n; });
  if(it == m_nodes.end())
    return;
  delete *it;
  m_nodes.erase(it);
  if(onGeometryChanged)
    onGeometryChanged();
}
}
