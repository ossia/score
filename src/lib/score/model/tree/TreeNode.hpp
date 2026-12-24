#pragma once
#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/ssize.hpp>

#include <list>
#include <vector>

/**
 * @brief Base type for a tree data structure.
 *
 * This class adds a tree structure around a data type.
 * It can then be used in abstract item models easily.
 */

template <typename T>
auto& child_at(const std::list<T>& list, int index)
{
  SCORE_ASSERT(index >= 0 && index < std::ssize(list));
  auto it = list.begin();
  std::advance(it, index);
  return *it;
}

template <typename T>
auto& child_at(std::list<T>& list, int index)
{
  SCORE_ASSERT(index >= 0 && index < std::ssize(list));
  auto it = list.begin();
  std::advance(it, index);
  return *it;
}

template <typename T>
int index_of_child(const std::list<T>& list, const T* child)
{
  int i = 0;
  const auto end = list.end();
  for(auto it = list.begin(); it != end; ++it)
  {
    if(&(*it) == child)
      return i;
    i++;
  }

  return -1;
}

template <typename DataType>
class TreeNode : public DataType
{
private:
  TreeNode* m_parent{};
  std::list<TreeNode> m_children;
  using impl_type = std::list<TreeNode>;

public:
  using iterator = typename impl_type::iterator;
  using const_iterator = typename impl_type::const_iterator;

  auto begin() noexcept { return m_children.begin(); }
  auto begin() const noexcept { return cbegin(); }
  auto cbegin() const noexcept { return m_children.cbegin(); }

  auto end() noexcept { return m_children.end(); }
  auto end() const noexcept { return cend(); }
  auto cend() const noexcept { return m_children.cend(); }

  TreeNode() = default;

  // The parent has to be set afterwards.
  TreeNode(const TreeNode& other) noexcept
      : DataType(static_cast<const DataType&>(other))
      , m_parent{other.m_parent}
      , m_children(other.m_children)
  {
    for(auto& child : m_children)
      child.setParent(this);
  }

  TreeNode(TreeNode&& other) noexcept
      : DataType(std::move(static_cast<DataType&&>(other)))
      , m_parent{other.m_parent}
      , m_children(std::move(other.m_children))
  {
    for(auto& child : m_children)
      child.setParent(this);
  }

  TreeNode& operator=(const TreeNode& source) noexcept
  {
    static_cast<DataType&>(*this) = static_cast<const DataType&>(source);
    m_parent = source.m_parent;

    m_children = source.m_children;
    for(auto& child : m_children)
    {
      child.setParent(this);
    }

    return *this;
  }

  TreeNode& operator=(TreeNode&& source) noexcept
  {
    static_cast<DataType&>(*this) = static_cast<DataType&&>(source);
    m_parent = source.m_parent;

    m_children = std::move(source.m_children);
    for(auto& child : m_children)
    {
      child.setParent(this);
    }

    return *this;
  }

  TreeNode(DataType data, TreeNode* parent) noexcept
      : DataType(std::move(data))
      , m_parent{parent}
  {
  }

  // Clone
  explicit TreeNode(TreeNode source, TreeNode* parent) noexcept
      : TreeNode{std::move(source)}
  {
    m_parent = parent;
  }

  void push_back(const TreeNode& child) noexcept
  {
    m_children.push_back(child);

    auto& cld = m_children.back();
    cld.setParent(this);
  }

  void push_back(TreeNode&& child) noexcept
  {
    m_children.push_back(std::move(child));

    auto& cld = m_children.back();
    cld.setParent(this);
  }

  template <typename... Args>
  auto& emplace_back(Args&&... args) noexcept
  {
    m_children.emplace_back(std::forward<Args>(args)...);

    auto& cld = m_children.back();
    cld.setParent(this);
    return cld;
  }

  template <typename... Args>
  auto& insert(Args&&... args) noexcept
  {
    auto& n = *m_children.insert(std::forward<Args>(args)...);
    n.setParent(this);
    return n;
  }

  template <typename... Args>
  auto& emplace(Args&&... args) noexcept
  {
    auto& n = *m_children.emplace(std::forward<Args>(args)...);
    n.setParent(this);
    return n;
  }

  TreeNode* parent() const noexcept { return m_parent; }

  bool hasChild(std::size_t index) const noexcept { return m_children.size() > index; }

  TreeNode& childAt(int index) noexcept { return child_at(m_children, index); }

  const TreeNode& childAt(int index) const noexcept
  {
    return child_at(m_children, index);
  }

  // returns -1 if not found
  int indexOfChild(const TreeNode* child) const noexcept
  {
    return index_of_child(m_children, child);
  }

  auto iterOfChild(const TreeNode* child) noexcept
  {
    const auto end = m_children.end();
    for(auto it = m_children.begin(); it != end; ++it)
    {
      if(&*it == child)
        return it;
    }
    return end;
  }

  int childCount() const noexcept { return m_children.size(); }

  bool hasChildren() const noexcept { return !m_children.empty(); }

  const auto& children() const noexcept { return m_children; }

  auto takeChildren() noexcept
  {
    auto cld = std::move(m_children);
    m_children.clear();

    for(auto& child : cld)
      child.setParent(nullptr);

    return cld;
  }

  void moveChildren(TreeNode& newParent) noexcept
  {
    auto cld = std::move(m_children);
    m_children.clear();

    for(TreeNode& child : cld)
    {
      // This will repoint things correctly
      newParent.push_back(std::move(child));
    }
  }

  void reserve(std::size_t s) noexcept
  {
    // m_children.reserve(s);
  }
  void resize(std::size_t s) noexcept { m_children.resize(s); }

  auto erase(const_iterator it) noexcept { return m_children.erase(it); }

  //! The child at `from` put before the one at `before` (the end if it is the
  //! count), as QAbstractItemModel::beginMoveRows counts them.
  void moveChild(int from, int before) noexcept
  {
    auto src = m_children.begin();
    std::advance(src, from);
    auto dst = m_children.begin();
    std::advance(dst, before);
    m_children.splice(dst, m_children, src);
  }

  auto erase(const_iterator it_beg, const_iterator it_end) noexcept
  {
    return m_children.erase(it_beg, it_end);
  }

  void setParent(TreeNode* parent) noexcept { m_parent = parent; }

  template <typename Fun>
  void visit(Fun f) const noexcept(noexcept(f(std::declval<TreeNode>())))
  {
    f(*this);

    for(const auto& child : m_children)
    {
      child.visit(f);
    }
  }

  template <typename Fun>
  void visit_post(Fun f) const noexcept(noexcept(f(std::declval<TreeNode>())))
  {
    for(const auto& child : m_children)
    {
      child.visit_post(f);
    }

    f(*this);
  }
};

// True if gramps is a parent, grand-parent, etc. of node.
template <typename Node_T>
bool isAncestor(const Node_T& gramps, const Node_T* node) noexcept
{
  auto parent = node->parent();
  if(!parent)
    return false;

  if(node == &gramps)
    return true;

  return isAncestor(gramps, parent);
}

/**
 * @brief filterUniqueParents
 * @param nodes A list of nodes
 * @return Another list of nodes
 *
 * This function filters a list of node
 * by only keeping the nodes that had no ancestor.
 *
 * e.g. given the tree :
 *
 * a -> b -> d
 *        -> e
 *   -> c
 * f -> g
 *
 * If the input consists of b, d, the output will be b.
 * If the input consists of a, b, d, f, the output will be a, f.
 * If the input consists of d, e, the output will be d, e.
 * The order of the input is kept.
 */
template <typename Node_T>
std::vector<Node_T*> filterUniqueParents(const std::vector<Node_T*>& nodes) noexcept
{
  std::vector<Node_T*> cleaned_nodes;
  cleaned_nodes.reserve(nodes.size());

  const auto filter = [&](auto isNew, auto isSelected) {
    for(auto n : nodes)
      if(isNew(n))
        cleaned_nodes.push_back(n);

    // The invisible root is no parent
    ossia::remove_erase_if(cleaned_nodes, [&](const Node_T* n) {
      for(const Node_T* p = n->parent(); p && p->parent(); p = p->parent())
        if(isSelected(p))
          return true;
      return false;
    });
  };

  // Looking through a few nodes is faster than making a set of them
  if(nodes.size() <= 16)
  {
    filter(
        [&](const Node_T* n) { return !ossia::contains(cleaned_nodes, n); },
        [&](const Node_T* n) { return ossia::contains(nodes, n); });
  }
  else
  {
    ossia::hash_set<const Node_T*> set;
    set.reserve(nodes.size());
    filter(
        [&](const Node_T* n) { return set.insert(n).second; },
        [&](const Node_T* n) { return set.contains(n); });
  }

  return cleaned_nodes;
}
