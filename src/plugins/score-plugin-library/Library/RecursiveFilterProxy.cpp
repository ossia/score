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
  if(m_textPattern == p) return;
  m_textPattern = p;
  m_words = p.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  invalidateFilter();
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

ProcessFilterProxy::ProcessFilterProxy(QObject* parent) : RecursiveFilterProxy{parent}
{
  setRecursiveFilteringEnabled(true);
}

void ProcessFilterProxy::setSourceModel(QAbstractItemModel* model)
{
  disconnect(m_indexReady);
  RecursiveFilterProxy::setSourceModel(model);
  if(auto processes = qobject_cast<ProcessesItemModel*>(model))
    m_indexReady = connect(processes, &ProcessesItemModel::searchIndexChanged, this, [this] {
      if(!m_words.isEmpty() || m_facets.input != ProcessFacets::AnyPort || m_facets.output != ProcessFacets::AnyPort) invalidateFilter();
    });
}

void ProcessFilterProxy::setPorts(int input, int output)
{
  if(input == m_facets.input && output == m_facets.output) return;
  m_facets.input = input;
  m_facets.output = output;
  invalidateFilter();
}

void ProcessFilterProxy::setCategory(const QString& path)
{
  m_facets.category = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  invalidateFilter();
}

bool ProcessFilterProxy::filterAcceptsRowItself(int row, const QModelIndex& parent) const
{
  const auto model = static_cast<const ProcessesItemModel*>(sourceModel());
  const auto& node = model->nodeFromModelIndex(model->index(row, 0, parent));
  return m_facets.matches(node, m_words);
}
}
