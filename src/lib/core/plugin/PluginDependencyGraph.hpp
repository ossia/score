#pragma once
#include <score/plugins/Addon.hpp>
#include <score/plugins/qt_interfaces/GUIApplicationPlugin_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>
#include <score/tools/std/HashMap.hpp>

#include <core/application/ApplicationLocale.hpp>

#include <ossia/detail/pod_vector.hpp>

#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/topological_sort.hpp>

#include <QDebug>

#include <chrono>
#include <exception>
#include <memory>
#include <set>
namespace score
{
namespace PluginLoader
{
/**
 * @brief Allows to load plug-ins in the order they all require each other.
 *
 * \todo generalize this to make it usable for all kind of plug-ins,
 * and if possible DocumentPlugin.
 */
struct PluginDependencyGraph
{
  struct GraphVertex
  {
    GraphVertex()
        : addon{}
    {
    }
    explicit GraphVertex(const score::Addon* add)
        : addon{add}
    {
    }
    const score::Addon* addon{};
  };

  using Graph
      = boost::adjacency_list<boost::vecS, boost::vecS, boost::directedS, GraphVertex>;

public:
  explicit PluginDependencyGraph(const std::vector<score::Addon>& addons)
  {
    if(addons.empty())
      return;

    const std::size_t n = addons.size();

    // An add-on without a plug-in, e.g. a blacklisted one, is listed for the
    // package manager but has nothing to load.
    score::hash_map<PluginKey, std::size_t> keys;
    keys.reserve(n);
    std::vector<std::vector<PluginKey>> required(n);
    std::vector<char> loadable(n);
    for(std::size_t i = 0; i < n; i++)
    {
      if(const auto& addon = addons[i]; addon.plugin)
      {
        keys[addon.key] = i;
        PluginLocaleGuard guard;
        required[i] = addon.plugin->required();
        loadable[i] = true;
      }
    }

    // An add-on is loaded only if all of its requirements are, transitively:
    // decided before the graph exists, as removing a vertex of a vecS graph
    // renumbers the following ones.
    std::vector<const score::Addon*> not_loaded;
    for(bool changed = true; changed;)
    {
      changed = false;
      for(std::size_t i = 0; i < n; i++)
      {
        if(!loadable[i])
          continue;
        for(const auto& k : required[i])
        {
          auto it = keys.find(k);
          if(it == keys.end() || !loadable[it->second])
          {
            loadable[i] = false;
            not_loaded.push_back(&addons[i]);
            changed = true;
            break;
          }
        }
      }
    }

    if(!not_loaded.empty())
      qDebug() << not_loaded.size()
               << "plugins were not loaded due to a dependency problem.";

    std::vector<int64_t> vertex(n, -1);
    for(std::size_t i = 0; i < n; i++)
      if(loadable[i])
        vertex[i] = boost::add_vertex(GraphVertex{&addons[i]}, m_graph);

    // If A depends on B, then there is an edge from A to B: the topological
    // sort lists B first.
    for(std::size_t i = 0; i < n; i++)
      if(loadable[i])
        for(const auto& k : required[i])
          boost::add_edge(vertex[i], vertex[keys.find(k)->second], m_graph);

    // Then do a topological sort, to detect cycles and to be able to iterate
    // easily afterwards.
    ossia::int_vector topo_order;
    topo_order.reserve(n);

    try
    {
      boost::topological_sort(m_graph, std::back_inserter(topo_order));
      m_sorted.reserve(topo_order.size());
      for(auto e : topo_order)
      {
        if(m_graph[e].addon)
          m_sorted.push_back(*m_graph[e].addon);
      }
    }
    catch(const std::exception& e)
    {
      qDebug() << "Invalid plug-in graph: " << e.what();
      m_graph.clear();
      m_sorted.clear();
    }
  }

  auto& sortedAddons() const { return m_sorted; }

private:
  Graph m_graph;
  std::vector<score::Addon> m_sorted;
};
}
}
