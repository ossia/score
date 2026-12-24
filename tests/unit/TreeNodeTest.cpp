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

//! Counts the steps made up the tree
struct CountingNode
{
  CountingNode* up{};
  static inline std::size_t steps{};
  CountingNode* parent() const noexcept
  {
    steps++;
    return up;
  }
};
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

TEST_CASE("filterUniqueParents: many nodes, as few", "[tree]")
{
  Node root;
  Nodes selected, expected;
  for(int i = 0; i < 100; i++)
  {
    auto& a = root.emplace_back(Data{i}, &root);
    auto& b = a.emplace_back(Data{i}, &a);
    auto& c = b.emplace_back(Data{i}, &b);
    // Under a selected node, on its own, or before the node it is under
    switch(i % 3)
    {
      case 0:
        selected.insert(selected.end(), {&a, &c, &a});
        expected.push_back(&a);
        break;
      case 1:
        selected.insert(selected.end(), {&c, &c});
        expected.push_back(&c);
        break;
      case 2:
        selected.insert(selected.end(), {&c, &b, &root});
        expected.push_back(&b);
        break;
    }
  }
  // The root once, where it comes first
  expected.insert(expected.begin() + 3, &root);
  CHECK(filterUniqueParents(selected) == expected);
}

TEST_CASE("filterUniqueParents: its work follows the size of the selection", "[tree]")
{
  CountingNode root, device{&root}, folder{&device};
  const auto steps = [&](std::size_t count) {
    std::vector<CountingNode> rows(count, CountingNode{&folder});
    std::vector<CountingNode*> selected;
    for(auto& row : rows)
      selected.insert(selected.end(), {&row, &row});
    CountingNode::steps = 0;
    CHECK(filterUniqueParents(selected).size() == count);
    return CountingNode::steps;
  };
  CHECK(steps(4000) <= 5 * steps(1000));
}
