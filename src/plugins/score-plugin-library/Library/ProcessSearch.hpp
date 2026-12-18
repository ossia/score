#pragma once
#include <Library/ProcessEntry.hpp>
#include <score/model/tree/TreeNode.hpp>

namespace Library
{
struct ProcessFacets
{
  enum { AnyPort = -2, DynamicPorts = -1 }; // Otherwise a Process::PortType.
  int input{AnyPort}, output{AnyPort};
  QStringList category;

  bool matches(const TreeNode<ProcessData>& node, const QStringList& words) const noexcept
  {
    if(!category.isEmpty())
    {
      bool inside = false;
      for(const TreeNode<ProcessData>* ancestor = &node; ancestor && !inside; ancestor = ancestor->parent())
      {
        const TreeNode<ProcessData>* dir = ancestor;
        auto i = category.size();
        while(i && dir && dir->prettyName == category[i-1]) { --i; dir = dir->parent(); }
        inside = !i && dir && !dir->parent();
      }
      if(!inside) return false;
    }
    if(input != AnyPort || output != AnyPort)
    {
      if(node.key == Process::ProcessModelFactory::ConcreteKey{} || !node.descriptor) return false;
      const auto matches = [](int facet, const std::optional<std::vector<Process::PortType>>& ports) {
        if(facet == AnyPort) return true;
        if(facet == DynamicPorts) return !ports;
        return ports && ossia::contains(*ports, static_cast<Process::PortType>(facet));
      };
      if(!matches(input, node.descriptor->inlets) || !matches(output, node.descriptor->outlets))
        return false;
    }
    for(const auto& word : words)
    {
      if(node.searchText.contains(word, Qt::CaseInsensitive)) continue;
      const TreeNode<ProcessData>* dir = &node;
      while(dir && !dir->prettyName.contains(word, Qt::CaseInsensitive)) dir = dir->parent();
      if(!dir) return false;
    }
    return true;
  }
};
}
