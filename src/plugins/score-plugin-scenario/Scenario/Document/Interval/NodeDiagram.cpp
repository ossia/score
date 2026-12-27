#include "NodeDiagram.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Style/GridStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/NodeLayout.hpp>

#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace Scenario
{
namespace
{
//! How much of its colour what is drawn has
constexpr double line_strength = 0.9;
constexpr double fill_strength = 0.55;
//! Of the same, for what is muted, bypassed or turned off
constexpr double off_strength = 0.4;
//! Of a cell that plays, and of one that does not
constexpr double on_cell_strength = 1.;
constexpr double off_cell_strength[2]{0.24, 0.14};

const Process::ProcessModel*
owningProcess(const QObject* obj, const IdentifiedObjectAbstract& parent)
{
  for(; obj; obj = obj->parent())
    if(obj->parent() == &parent)
      return qobject_cast<const Process::ProcessModel*>(obj);
  return nullptr;
}
}

std::vector<const Process::ProcessModel*> nodesOf(const IdentifiedObjectAbstract& parent)
{
  std::vector<const Process::ProcessModel*> res;
  const auto addAll = [&](const auto& processes) {
    res.reserve(processes.size());
    for(const Process::ProcessModel& p : processes)
      res.push_back(&p);
  };
  if(const auto itv = qobject_cast<const IntervalModel*>(&parent))
    addAll(itv->processes);
  else if(const auto host = Process::asHost(&parent))
    addAll(host->childProcesses());
  return res;
}

std::vector<NodeLink> linksBetween(
    const std::vector<const Process::ProcessModel*>& nodes,
    const IdentifiedObjectAbstract& parent, const score::DocumentContext& ctx)
{
  std::vector<NodeLink> res;
  ossia::hash_map<const Process::ProcessModel*, int> index;
  index.reserve(nodes.size());
  for(int i = 0; i < std::ssize(nodes); i++)
    index[nodes[i]] = i;
  for(int i = 0; i < std::ssize(nodes); i++)
    for(const Process::Outlet* outlet : nodes[i]->outlets())
      for(const auto& path : outlet->cables())
      {
        const auto* cable = path.try_find(ctx);
        if(!cable)
          continue;
        const auto* inlet = cable->sink().try_find(ctx);
        if(!inlet)
          continue;
        const auto it = index.find(owningProcess(inlet, parent));
        if(it != index.end() && it->second != i)
          res.push_back({i, it->second, *cable, *outlet, *inlet});
      }
  return res;
}

Process::PortType nodeType(const Process::ProcessModel& process) noexcept
{
  if(!process.outlets().empty())
    return process.outlets().front()->type();
  if(!process.inlets().empty())
    return process.inlets().front()->type();
  return Process::PortType::Message;
}

CellGridSource::~CellGridSource() = default;

QSize CellGrid::cellSize(QSizeF room, double ratio) const noexcept
{
  if(columns <= 0 || rows() <= 0)
    return {};
  const auto fit = [ratio](double room, int count, int largest) {
    return std::min(int(largest * ratio), int(room * ratio / count));
  };
  const QSize cell{
      fit(room.width(), columns, largest.width()),
      fit(room.height(), rows(), largest.height())};
  if(cell.width() < smallest.width() * ratio || cell.height() < smallest.height() * ratio)
    return {};
  return cell;
}

void CellGrid::paint(
    QPainter& p, QSize cell, double ratio, const QColor& ground, const QColor& ink) const
{
  const int gap = std::max(1, int(ratio));
  const int across = cell.width() >= 3 * gap ? gap : 0;
  const int down = cell.height() >= 3 * gap ? gap : 0;
  const bool rounded = std::min(cell.width(), cell.height()) >= 5 * gap;
  p.save();
  p.setPen(Qt::NoPen);
  p.setRenderHint(QPainter::Antialiasing, rounded);
  for(int i = 0; i < std::ssize(cells); i++)
  {
    const auto& c = cells[i];
    if(c.state == None)
      continue;
    const int column = i % columns;
    const bool goesOn = column + 1 < columns && cells[i + 1].state == Tied;
    const bool odd = group > 0 && column / group % 2;
    const double strength = (c.state == Off ? off_cell_strength[odd] : on_cell_strength)
                            * (c.enabled ? 1. : off_strength);
    const QRect r{
        column * cell.width(), i / columns * cell.height(),
        cell.width() - (goesOn ? 0 : across), cell.height() - down};
    const auto colour = Process::mix(ground, ink, strength);
    if(rounded && !goesOn && c.state != Tied)
    {
      p.setBrush(colour);
      p.drawRoundedRect(r, gap, gap);
    }
    else
    {
      p.fillRect(r, colour);
    }
  }
  p.restore();
}

void paintSmallCable(QPainter& p, QPointF from, QPointF to, const QColor& color)
{
  const double reach = std::max(2., std::abs(to.x() - from.x()) / 2.);
  QPainterPath path{from};
  path.cubicTo(from + QPointF{reach, 0.}, to - QPointF{reach, 0.}, to);
  p.setPen(QPen{color, 1.});
  p.setBrush(Qt::NoBrush);
  p.drawPath(path);
}

NodeDiagram::NodeDiagram(
    const std::vector<const Process::ProcessModel*>& procs,
    const std::vector<NodeLink>& cables)
{
  nodes.reserve(procs.size());
  for(const auto* proc : procs)
  {
    const QRectF rect = estimatedNodeBounds(*proc).translated(proc->position());
    largest = largest.expandedTo(rect.size());
    nodes.push_back(
        {rect, nodeType(*proc), proc->nodeState() == Process::NodeState::On});
    bounds = bounds.united(rect);
  }

  links.reserve(cables.size());
  for(const auto& c : cables)
  {
    const auto& from = nodes[c.from].rect;
    const auto& to = nodes[c.to].rect;
    const Link link{
        {from.right(), from.center().y()},
        {to.left(), to.center().y()},
        c.outlet.type(),
        c.cable.enabled()};
    // Several cables between the same nodes are one line
    const auto same = ossia::find_if(links, [&](const Link& other) {
      return other.from == link.from && other.to == link.to && other.type == link.type;
    });
    if(same == links.end())
      links.push_back(link);
    else
      same->on |= link.on;
  }
}

void NodeDiagram::paint(QPainter& p, const QRectF& rect, const QColor& ground) const
{
  if(nodes.empty() || bounds.width() <= 0.)
    return;
  const double scale = rect.width() / bounds.width();
  const auto map = [&](QPointF pt) {
    return rect.topLeft() + (pt - bounds.topLeft()) * scale;
  };
  // Opaque, so that nothing goes through the nodes
  const auto colour = [&](Process::PortType type, double strength, bool on) {
    return Process::mix(
        ground, Process::portBrush(type).color(), on ? strength : strength * off_strength);
  };

  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);
  for(const auto& link : links)
  {
    paintSmallCable(
        p, map(link.from), map(link.to), colour(link.type, line_strength, link.on));
  }
  for(const auto& node : nodes)
  {
    const QRectF block{
        map(node.rect.topLeft()), (node.rect.size() * scale).expandedTo(QSizeF{3., 3.})};
    const double radius = std::min(2., block.height() / 4.);
    p.setPen(QPen{colour(node.type, line_strength, node.on), 1.});
    p.setBrush(colour(node.type, fill_strength, node.on));
    p.drawRoundedRect(block.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
  }
  p.restore();
}
}
