#pragma once
#include <score/tools/Debug.hpp>
#include <Library/ProcessSearch.hpp>

#include <QFileSystemModel>
#include <QSortFilterProxyModel>

#include <score_plugin_library_export.h>

namespace Library
{
class SCORE_PLUGIN_LIBRARY_TEST_EXPORT RecursiveFilterProxy : public QSortFilterProxyModel
{
public:
  using QSortFilterProxyModel::QSortFilterProxyModel;

  const QString& pattern() const noexcept;
  void setPattern(const QString& p);

protected:
  QString m_textPattern;
  QStringList m_words;

  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  bool filterAcceptsRow(int srcRow, const QModelIndex& srcParent) const override;
  virtual bool filterAcceptsRowItself(int srcRow, const QModelIndex& srcParent) const
      = 0;
  bool hasAcceptedChildren(int srcRow, const QModelIndex& srcParent) const;
};

class SCORE_PLUGIN_LIBRARY_TEST_EXPORT ProcessFilterProxy : public RecursiveFilterProxy
{
public:
  explicit ProcessFilterProxy(QObject* parent = nullptr);
  void setSourceModel(QAbstractItemModel* model) override;
  void setPorts(int input, int output);
  void setCategory(const QString& path);
  bool filterAcceptsRow(int row, const QModelIndex& parent) const override
  { return filterAcceptsRowItself(row, parent); }
  bool filterAcceptsRowItself(int srcRow, const QModelIndex& srcParent) const final;
private:
  ProcessFacets m_facets;
  QMetaObject::Connection m_indexReady;
};

class FileSystemRecursiveFilterProxy final : public RecursiveFilterProxy
{
public:
  using RecursiveFilterProxy::RecursiveFilterProxy;

  QModelIndex fixedRootIndex{};

private:
  bool isChildOfRoot(const QModelIndex& m) const noexcept
  {
    if(!m.isValid())
    {
      return false;
    }
    if(m == fixedRootIndex)
      return true;
    if(auto parent = m.parent(); parent == fixedRootIndex)
    {
      return true;
    }
    else
    {
      return isChildOfRoot(parent);
    }
  }

  QFileSystemModel* sourceModel() const noexcept
  {
    return static_cast<QFileSystemModel*>(QSortFilterProxyModel::sourceModel());
  }

  bool filterAcceptsRowItself(int srcRow, const QModelIndex& srcParent) const override
  {
    QModelIndex index = sourceModel()->index(srcRow, 0, srcParent);
    const QVariant& data = sourceModel()->data(index);

    return data.toString().contains(m_textPattern, Qt::CaseInsensitive);
  }

  bool filterAcceptsRow(int srcRow, const QModelIndex& srcParent) const override
  {
    const QModelIndex index = sourceModel()->index(srcRow, 0, srcParent);
    if(!isChildOfRoot(index))
    {
      return false;
    }

    if(filterAcceptsRowItself(srcRow, srcParent))
    {
      return true;
    }

    // Accept if any of the parents is accepted on its own
    for(QModelIndex parent = srcParent; parent.isValid(); parent = parent.parent())
    {
      // We went up to the root. We know that we are a child due to the startsWith.
      if(parent == fixedRootIndex)
        return false;

      if(filterAcceptsRowItself(parent.row(), parent.parent()))
      {
        return true;
      }
    }

    // Accept if any of the children is accepted on its own
    return hasAcceptedChildren(srcRow, srcParent);
  }
};
}
