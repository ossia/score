#include "RecursiveFilterProxy.hpp"

#include "ProcessesItemModel.hpp"

namespace Library
{

const QString& RecursiveFilterProxy::pattern() const noexcept
{
  return m_textPattern;
}

void RecursiveFilterProxy::setPattern(const QString& p)
{
  beginResetModel();
  // auto old = m_textPattern;
  m_textPattern = p;
  endResetModel();
  // if(!p.contains(old))
  //  invalidateFilter();
}

int RecursiveFilterProxy::columnCount(const QModelIndex& parent) const
{
  return 1;
}

bool RecursiveFilterProxy::filterAcceptsRow(
    int srcRow, const QModelIndex& srcParent) const
{
  if(filterAcceptsRowItself(srcRow, srcParent))
  {
    return true;
  }

  // Accept if any of the parents is accepted on its own
  for(QModelIndex parent = srcParent; parent.isValid(); parent = parent.parent())
    if(filterAcceptsRowItself(parent.row(), parent.parent()))
    {
      return true;
    }

  // Accept if any of the children is accepted on its own
  return hasAcceptedChildren(srcRow, srcParent);
}

bool RecursiveFilterProxy::hasAcceptedChildren(
    int srcRow, const QModelIndex& srcParent) const
{
  QModelIndex index = sourceModel()->index(srcRow, 0, srcParent);

  if(!index.isValid())
    return false;

  SCORE_ASSERT(index.model());
  const int childCount = index.model()->rowCount(index);

  if(childCount == 0)
    return false;

  for(int i = 0; i < childCount; ++i)
  {
    if(filterAcceptsRowItself(i, index))
      return true;

    if(hasAcceptedChildren(i, index))
      return true;
  }

  return false;
}

QModelIndex RecursiveFilterProxy::bestMatch(const QModelIndex& folder) const
{
  QModelIndex res = folder;
  while(hasChildren(res))
  {
    // A folder not read yet says that it has something, without giving it
    const auto first = index(0, 0, res);
    if(!first.isValid())
      break;
    res = first;
  }
  return res == folder ? QModelIndex{} : res;
}

void ProcessFilterProxy::setSourceModel(QAbstractItemModel* model)
{
  SCORE_ASSERT(!sourceModel());
  // Before the proxy itself hears of the change. What is added is looked at when
  // it is asked for.
  const auto forget = [this] { m_ranks.clear(); };
  connect(model, &QAbstractItemModel::dataChanged, this, forget);
  connect(model, &QAbstractItemModel::rowsRemoved, this, forget);
  connect(model, &QAbstractItemModel::modelReset, this, forget);
  RecursiveFilterProxy::setSourceModel(model);
}

void ProcessFilterProxy::setPattern(const QString& p)
{
  m_query = SearchQuery{p};
  m_ranks.clear();
  sort(m_query.empty() ? -1 : 0);
  RecursiveFilterProxy::setPattern(p);
}

QModelIndex ProcessFilterProxy::bestMatch(const QModelIndex& folder) const
{
  QModelIndex res = folder;
  while(hasChildren(res))
  {
    const auto first = index(0, 0, res);
    if(!first.isValid())
      break;
    res = first;
    if(const auto rank = rankOf(mapToSource(res)); rank.own == rank.best)
    {
      const auto model = static_cast<const ProcessesItemModel*>(sourceModel());
      if(model->nodeFromModelIndex(mapToSource(res)).key != Process::ProcessData{}.key)
        break;
    }
  }
  return res == folder ? QModelIndex{} : res;
}

auto ProcessFilterProxy::computeRanks(const ProcessNode& node, const QString& where) const
    -> Rank
{
  using Kind = SearchQuery::Kind;
  const auto kind = node.key == Process::ProcessData{}.key ? Kind::Folder
                    : node.customData.isEmpty()            ? Kind::Process
                                                           : Kind::File;
  // Among processes which answer as well, the shortest name, as in the picker
  constexpr int longest = 255;
  int own = no_answer;
  if(const auto rank = m_query.rank(kind, node.prettyName, node.searchText, where))
    own = *rank * (longest + 1)
          + (kind == Kind::Process ? std::min(int(node.prettyName.size()), longest) : 0);
  Rank res{own, own};
  if(node.hasChildren())
  {
    const QString inside = where + node.prettyName + QLatin1Char(' ');
    for(const ProcessNode& child : node)
      res.best = std::min(res.best, computeRanks(child, inside).best);
  }
  m_ranks[&node] = res;
  return res;
}

auto ProcessFilterProxy::rankOf(const QModelIndex& source) const -> Rank
{
  const auto& node
      = static_cast<const ProcessesItemModel*>(sourceModel())->nodeFromModelIndex(source);
  if(const auto it = m_ranks.find(&node); it != m_ranks.end())
    return it->second;

  QString where;
  for(auto p = node.parent(); p && p->parent(); p = p->parent())
    where = p->prettyName + QLatin1Char(' ') + where;
  const auto res = computeRanks(node, where);
  for(auto p = node.parent(); p; p = p->parent())
    if(const auto it = m_ranks.find(p); it != m_ranks.end())
      it->second.best = std::min(it->second.best, res.best);
  return res;
}

bool ProcessFilterProxy::filterAcceptsRow(int srcRow, const QModelIndex& srcParent) const
{
  return m_query.empty()
         || rankOf(sourceModel()->index(srcRow, 0, srcParent)).best != no_answer;
}

bool ProcessFilterProxy::filterAcceptsRowItself(
    int srcRow, const QModelIndex& srcParent) const
{
  return m_query.empty()
         || rankOf(sourceModel()->index(srcRow, 0, srcParent)).own != no_answer;
}

bool ProcessFilterProxy::lessThan(
    const QModelIndex& left, const QModelIndex& right) const
{
  const int l = rankOf(left).best;
  const int r = rankOf(right).best;
  return l != r ? l < r : left.row() < right.row();
}
}
