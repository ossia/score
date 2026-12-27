#pragma once
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>

#include <span>
#include <type_traits>
#include <vector>

namespace Nodal
{
/**
 * New ports for a port_forward_node that is in the graph.
 *
 * Until it is applied the node still has its previous ports: the document may
 * stop before. Whatever the node does not have is freed with this.
 */
class PortsUpdate
{
public:
  PortsUpdate() = default;
  //! \p before and \p after: ranges of what has an `in` and an `out`.
  template <typename Pairs>
  PortsUpdate(
      const Pairs& before, const Pairs& after,
      std::span<ossia::inlet* const> more = {})
  {
    const auto has = [](const Pairs& pairs, const auto& p) {
      return ossia::any_of(pairs, [&](const auto& o) { return o.in == p.in; });
    };
    in.reserve(after.size() + more.size());
    out.reserve(after.size());
    for(const auto& p : after)
    {
      in.push_back(p.in);
      out.push_back(p.out);
      if(!has(before, p))
      {
        newIn.push_back(p.in);
        newOut.push_back(p.out);
      }
    }
    in.insert(in.end(), more.begin(), more.end());
    for(const auto& p : before)
    {
      if(!has(after, p))
      {
        oldIn.push_back(p.in);
        oldOut.push_back(p.out);
      }
    }
  }
  PortsUpdate(const PortsUpdate&) = delete;
  PortsUpdate& operator=(const PortsUpdate&) = delete;
  ~PortsUpdate()
  {
    for(auto p : m_applied ? oldIn : newIn)
      delete p;
    for(auto p : m_applied ? oldOut : newOut)
      delete p;
  }

  //! On the execution thread.
  void apply(ossia::nodes::port_forward_node& node, ossia::graph_interface* g)
  {
    if(g)
    {
      ossia::disconnect_off(*g, node, [this]<typename Port>(const Port* port) {
        if constexpr(std::is_same_v<Port, ossia::inlet>)
          return ossia::contains(oldIn, port);
        else
          return ossia::contains(oldOut, port);
      });
      for(auto p : oldIn)
        while(!p->sources.empty())
          g->disconnect(p->sources.back());
      for(auto p : oldOut)
        while(!p->targets.empty())
          g->disconnect(p->targets.back());
      g->mark_dirty();
    }
    std::swap(node.root_inputs(), in);
    std::swap(node.root_outputs(), out);
    m_applied = true;
  }

  ossia::inlets in;
  ossia::outlets out;
  //! Among those, the ones the node did not have.
  std::vector<ossia::inlet*> newIn;
  std::vector<ossia::outlet*> newOut;
  //! Those it had and that are not there anymore.
  std::vector<ossia::inlet*> oldIn;
  std::vector<ossia::outlet*> oldOut;

private:
  bool m_applied{};
};
}
