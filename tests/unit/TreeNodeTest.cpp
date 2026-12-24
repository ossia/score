#include <score/model/tree/TreeNode.hpp>

#include <catch2/catch_all.hpp>

#include <algorithm>
#include <vector>

namespace
{
struct Data
{
  int value{};
};
using Node = TreeNode<Data>;
using Nodes = std::vector<Node*>;
}

TEST_CASE("filterUniqueParents: one of each, without their children", "[tree]")
{
  Node root;
  auto& a = root.emplace_back(Data{1}, &root);
  auto& b = a.emplace_back(Data{2}, &a);
  auto& c = b.emplace_back(Data{3}, &b);
  auto& d = root.emplace_back(Data{4}, &root);

  CHECK(filterUniqueParents(Nodes{&b, &c}) == Nodes{&b});
  CHECK(filterUniqueParents(Nodes{&c, &a, &b, &d, &d}) == Nodes{&a, &d});
  CHECK(filterUniqueParents(Nodes{}).empty());
}

TEST_CASE("filterUniqueParents: in the order given", "[tree]")
{
  Node root;
  Nodes nodes;
  for(int i = 0; i < 4; i++)
    nodes.push_back(&root.emplace_back(Data{i}, &root));

  std::sort(nodes.begin(), nodes.end());
  do
  {
    CHECK(filterUniqueParents(nodes) == nodes);
  } while(std::next_permutation(nodes.begin(), nodes.end()));
}
