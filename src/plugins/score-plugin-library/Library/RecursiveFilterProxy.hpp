#pragma once
#include <score/tools/Debug.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QFileSystemModel>
#include <QSortFilterProxyModel>

#include <Library/ProcessesItemModel.hpp>
#include <Library/Search.hpp>

#include <limits>
#include <score_plugin_library_export.h>

namespace Library
{
class SCORE_PLUGIN_LIBRARY_TEST_EXPORT RecursiveFilterProxy : public QSortFilterProxyModel
{
public:
  using QSortFilterProxyModel::QSortFilterProxyModel;

  const QString& pattern() const noexcept;
  virtual void setPattern(const QString& p);
  //! What to select below a folder once a pattern is there.
  virtual QModelIndex bestMatch(const QModelIndex& folder = {}) const;

protected:
  QString m_textPattern;

  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  bool filterAcceptsRow(int srcRow, const QModelIndex& srcParent) const override;
  virtual bool filterAcceptsRowItself(int srcRow, const QModelIndex& srcParent) const
      = 0;
  bool hasAcceptedChildren(int srcRow, const QModelIndex& srcParent) const;
};

//! The best answers come first, those of a folder with it.
class SCORE_PLUGIN_LIBRARY_TEST_EXPORT ProcessFilterProxy final
    : public RecursiveFilterProxy
{
public:
  using RecursiveFilterProxy::RecursiveFilterProxy;

  void setSourceModel(QAbstractItemModel* model) override;
  void setPattern(const QString& p) override;
  QModelIndex bestMatch(const QModelIndex& folder = {}) const override;

private:
  static constexpr int no_answer = std::numeric_limits<int>::max();
  struct Rank
  {
    int own{no_answer};
    //! With what is below it
    int best{no_answer};
  };

  bool filterAcceptsRow(int srcRow, const QModelIndex& srcParent) const override;
  bool filterAcceptsRowItself(int srcRow, const QModelIndex& srcParent) const override;
  bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

  Rank rankOf(const QModelIndex& source) const;
  Rank computeRanks(const ProcessNode& node, const QString& where) const;

  SearchQuery m_query;
  mutable ossia::hash_map<const ProcessNode*, Rank> m_ranks;
};

class FileSystemRecursiveFilterProxy final : public RecursiveFilterProxy
{
public:
  using RecursiveFilterProxy::RecursiveFilterProxy;

  //! The folder shown, in the source model: nothing outside of it is listed
  void setRoot(const QModelIndex& root)
  {
    if(root == m_root)
      return;
    m_root = root;
    invalidate();
  }

private:
  static bool isInside(QModelIndex m, const QModelIndex& folder) noexcept
  {
    for(; m.isValid(); m = m.parent())
      if(m == folder)
        return true;
    return false;
  }

  // Not a QModelIndex: folders can appear beside those above it
  QPersistentModelIndex m_root;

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
    if(!m_root.isValid())
      return false;

    // The folder and those above it stay, even when nothing in it matches: the
    // view would lose it and show the whole disk
    const QModelIndex index = sourceModel()->index(srcRow, 0, srcParent);
    if(isInside(m_root, index))
      return true;
    if(!isInside(index, m_root))
      return false;

    if(filterAcceptsRowItself(srcRow, srcParent))
    {
      return true;
    }

    // Accept if any of the parents is accepted on its own
    for(QModelIndex parent = srcParent; parent.isValid(); parent = parent.parent())
    {
      // We went up to the root. We know that we are a child due to the startsWith.
      if(parent == m_root)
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
