// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Graph.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/Algorithms/ContainersAccessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/model/ModelMetadata.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/pod_vector.hpp>

#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/breadth_first_search.hpp>
#include <boost/graph/connected_components.hpp>
#include <boost/graph/depth_first_search.hpp>
#include <boost/graph/labeled_graph.hpp>
#include <boost/graph/strong_components.hpp>
#include <boost/graph/topological_sort.hpp>
#include <boost/range/iterator_range.hpp>

#include <QTimer>
namespace Scenario
{
struct PathDetectorState
{
  ossia::hash_set<Scenario::TimeSyncModel*> nodes;
};

struct PathDetector : public boost::default_dfs_visitor
{
  // because these geniuses of boost decided to pass the visitor by value...
  std::shared_ptr<PathDetectorState> state{std::make_shared<PathDetectorState>()};

  void discover_vertex(Scenario::Graph::vertex_descriptor i, const Scenario::Graph& g)
  {
    state->nodes.insert(g[i]);
  }
};

TimenodeGraph::TimenodeGraph(const Scenario::ProcessModel& scenar)
    : m_scenario{scenar}
{
  for(auto& tn : scenar.getTimeSyncs())
  {
    m_vertices[&tn] = boost::add_vertex(&tn, m_graph);
  }

  for(auto& cst : scenar.getIntervals())
  {
    m_edges[&cst] = boost::add_edge(
                        m_vertices[&Scenario::startTimeSync(cst, scenar)],
                        m_vertices[&Scenario::endTimeSync(cst, scenar)], &cst, m_graph)
                        .first;
  }

  scenar.intervals.added.connect<&TimenodeGraph::intervalsChanged>(this);
  scenar.intervals.removed.connect<&TimenodeGraph::intervalsChanged>(this);
  scenar.timeSyncs.added.connect<&TimenodeGraph::timeSyncsChanged>(this);
  scenar.timeSyncs.removed.connect<&TimenodeGraph::timeSyncsChanged>(this);
}

bool TimenodeGraph::hasPath(
    const TimeSyncModel& t1, const TimeSyncModel& t2) const noexcept
{
  // First find the vertex matching the time sync after our interval
  auto first_vertex = vertices().at(&t1);

  // Do a depth-first search from where we're starting
  PathDetector vis;
  std::vector<boost::default_color_type> color_map(boost::num_vertices(graph()));

  boost::depth_first_visit(
      graph(), first_vertex, vis,
      boost::make_iterator_property_map(
          color_map.begin(), boost::get(boost::vertex_index, graph()), color_map[0]));

  return vis.state->nodes.contains((TimeSyncModel*)&t2);
}

bool TimenodeGraph::hasCycles() const noexcept
{
  return m_cycles;
}

void TimenodeGraph::recompute()
{
  m_recomputing = false;
  if(m_scenario.context().document.closing())
    return;

  m_cycles = false;
  m_vertices.clear();
  m_edges.clear();
  m_graph.clear();

  for(auto& tn : m_scenario.getTimeSyncs())
  {
    m_vertices[&tn] = boost::add_vertex(&tn, m_graph);
  }

  for(auto& cst : m_scenario.getIntervals())
  {
    cst.consistency.setValid(true);
    m_edges[&cst]
        = boost::add_edge(
              m_vertices[&Scenario::startTimeSync(cst, m_scenario)],
              m_vertices[&Scenario::endTimeSync(cst, m_scenario)], &cst, m_graph)
              .first;
  }

  findCycles();
}

void TimenodeGraph::findCycles()
{
  // Only the graph intervals can make a cycle
  using GraphalGraph
      = boost::adjacency_list<boost::vecS, boost::vecS, boost::directedS>;
  GraphalGraph graphal(boost::num_vertices(m_graph));

  const auto index = boost::get(boost::vertex_index, m_graph);
  for(const auto& [itv, edge] : m_edges)
    if(itv->graphal())
      boost::add_edge(
          index[boost::source(edge, m_graph)], index[boost::target(edge, m_graph)],
          graphal);
  if(boost::num_edges(graphal) == 0)
    return;

  // An interval is in a cycle when its two ends can reach each other
  ossia::int_vector component(boost::num_vertices(graphal));
  boost::strong_components(
      graphal, boost::make_iterator_property_map(
                   component.begin(), boost::get(boost::vertex_index, graphal)));

  for(auto& itv : m_scenario.getIntervals())
  {
    const auto edge = m_edges.at(&itv);
    const auto start = index[boost::source(edge, m_graph)];
    const auto end = index[boost::target(edge, m_graph)];
    if(start == end || component[start] != component[end])
      continue;
    // The others are shown as invalid along with the graph interval they double
    if(!itv.graphal() && !boost::edge(start, end, graphal).second)
      continue;

    m_cycles = true;
    itv.consistency.setValid(false);
  }
}

void TimenodeGraph::writeGraphviz()
{
#if 0
  auto get_name = [](auto* elt) { return elt->metadata().getName().toStdString(); };

  std::stringstream s;
  boost::write_graphviz(
      s, m_graph,
      [&](auto& out, const auto& v) {
    out << "[label=\"" << get_name(this->m_graph[v]) << "\"]";
      },
      [&](auto& out, const auto& v) {
    out << "[label=\"" << get_name(this->m_graph[v]) << "\"]";
  });

  std::cout << s.str() << std::endl << std::flush;

#endif
}
/*
TimenodeGraphComponents TimenodeGraph::components()
{
  ossia::int_vector component(boost::num_vertices(m_graph));
  int num = boost::connected_components(m_graph, &component[0]);

  std::vector<TimenodeGraphConnectedComponent> comps(num);
  for (auto vtx : m_vertices)
  {
    auto& comp = comps[component[vtx.second]];
    comp.syncs.push_back(vtx.first);
    for (auto& cst : Scenario::previousIntervals(*vtx.first, m_scenario))
    {
      comp.intervals.push_back(&m_scenario.interval(cst));
    }
    for (auto& cst : Scenario::nextIntervals(*vtx.first, m_scenario))
    {
      comp.intervals.push_back(&m_scenario.interval(cst));
    }
  }
  return {m_scenario, comps};
}
*/
void TimenodeGraph::intervalsChanged(const IntervalModel&)
{
  recomputeLater();
}

void TimenodeGraph::timeSyncsChanged(const TimeSyncModel&)
{
  recomputeLater();
}

void TimenodeGraph::recomputeLater()
{
  // Once for all the changes made in the meantime
  if(m_recomputing)
    return;
  m_recomputing = true;
  QTimer::singleShot(8, (QObject*)&m_scenario, [self = QPointer<TimenodeGraph>(this)] {
    if(self)
      self->recompute();
  });
}

bool TimenodeGraphComponents::isInMain(const EventModel& c) const
{
  return isInMain(Scenario::parentTimeSync(c, parentScenario(c)));
}
bool TimenodeGraphComponents::isInMain(const StateModel& c) const
{
  return isInMain(Scenario::parentTimeSync(c, parentScenario(c)));
}
bool TimenodeGraphComponents::isInMain(const TimeSyncModel& c) const
{
  auto rs = &scenario.startTimeSync();

  auto it = ossia::find_if(comps, [&](const auto& comp) {
    return ossia::contains(comp.syncs, rs) && ossia::contains(comp.syncs, &c);
  });
  return it != comps.end();
}

bool TimenodeGraphComponents::isInMain(const IntervalModel& c) const
{
  auto rs = &scenario.startTimeSync();

  auto it = ossia::find_if(comps, [&](const auto& comp) {
    return ossia::contains(comp.syncs, rs) && ossia::contains(comp.intervals, &c);
  });
  return it != comps.end();
}

const TimenodeGraphConnectedComponent&
TimenodeGraphComponents::component(const Scenario::TimeSyncModel& c) const
{
  auto it = ossia::find_if(
      comps, [&](const auto& comp) { return ossia::contains(comp.syncs, &c); });
  SCORE_ASSERT(it != comps.end());
  return *it;
}

bool TimenodeGraphConnectedComponent::isMain(const ProcessModel& root) const
{
  auto rs = &root.startTimeSync();
  return ossia::contains(syncs, rs);
}
}
