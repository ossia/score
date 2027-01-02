#include "ProcessTreeView.hpp"


#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/Pixmap.hpp>
#if defined(__EMSCRIPTEN__)
#include <score/widgets/ItemViewDrag.hpp>

#include <QStyleOptionViewItem>
#endif

#include <QContextMenuEvent>
#include <QDrag>
#include <QMenu>
#include <QGuiApplication>
#include <QMimeData>
#include <QMouseEvent>
#include <QSortFilterProxyModel>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Library::ProcessTreeView)
namespace Library
{
Library::ProcessData* ProcessTreeView::dataFromViewIndex(QModelIndex idx)
{
  SCORE_ASSERT(idx.isValid());
  auto proxy = (QSortFilterProxyModel*)this->model();
  auto model_idx = proxy->mapToSource(idx);
  auto data = reinterpret_cast<TreeNode<ProcessData>*>(model_idx.internalPointer());
  return data;
}

void ProcessTreeView::reselect()
{
  if(auto* sm = selectionModel(); sm && !sm->selectedIndexes().isEmpty())
  {
    if(auto* data = dataFromViewIndex(sm->selectedIndexes().front()))
    {
      selected(*data);
      return;
    }
  }
  selected({});
}

void ProcessTreeView::selectionChanged(
    const QItemSelection& sel, const QItemSelection& desel)
{
  setDropIndicatorShown(true);

  if(!sel.isEmpty())
  {
    // guard against transient null internalPointer from async scan rebuild
    if(auto* data = dataFromViewIndex(sel.indexes().front()))
      selected(*data);
  }
  else if(desel.size() > 0)
  {
    selected({});
  }
}

QModelIndexList ProcessTreeView::selectedDraggableIndexes() const
{
  QModelIndexList indexes = selectedIndexes();
  auto m = QTreeView::model();
  auto isNotDragEnabled = [m](const QModelIndex& index) {
    return !(m->flags(index) & Qt::ItemIsDragEnabled);
  };
  indexes.erase(
      std::remove_if(indexes.begin(), indexes.end(), isNotDragEnabled), indexes.end());
  return indexes;
}

QItemSelectionModel::SelectionFlags
ProcessTreeView::selectionCommand(const QModelIndex& index, const QEvent* event) const
{
  // As in the list of presets: Ctrl says what to do where a snippet is dropped, and
  // does not deselect it when it is pressed
  if(index.isValid() && event
     && (event->type() == QEvent::MouseButtonPress
         || event->type() == QEvent::MouseButtonRelease)
     && (static_cast<const QMouseEvent*>(event)->modifiers() & Qt::ControlModifier))
    return QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows;
  return QTreeView::selectionCommand(index, event);
}

void ProcessTreeView::startDrag(Qt::DropActions)
{
  QModelIndexList indexes = selectedDraggableIndexes();
  if(indexes.count() == 1)
  {
    // auto proxy = (QSortFilterProxyModel*)this->model();
    // auto model_idx = proxy->mapFromSource(indexes.first());

    // QMimeData* data = proxy->mimeData(QModelIndexList{model_idx});
    QMimeData* data = QTreeView::model()->mimeData(indexes);
    if(!data)
      return;

    QDrag* drag = new QDrag(this);
    drag->setMimeData(data);
    score::CursorTheme::instance().setDragCursors(*drag);
#if defined(__EMSCRIPTEN__)
    QStyleOptionViewItem opt;
    initViewItemOption(&opt);
    score::setItemViewDragPixmap(*drag, *this, opt, indexes);
#endif
    drag->exec();
  }
}

void ProcessTreeView::contextMenuEvent(QContextMenuEvent* event)
{
  // What can be renamed: the snippets of the user's library. A double-click
  // adds them to the score, so this and F2 are how they are renamed.
  const auto index = indexAt(event->pos());
  if(!index.isValid() || !(model()->flags(index) & Qt::ItemIsEditable))
  {
    QTreeView::contextMenuEvent(event);
    return;
  }
  // Rows may come and go while the menu is open: the library is scanned
  QMenu menu{this};
  connect(
      menu.addAction(tr("Rename")), &QAction::triggered, this,
      [this, index = QPersistentModelIndex{index}] {
    if(!index.isValid())
      return;
    setCurrentIndex(index);
    edit(index);
  });
  menu.exec(event->globalPos());
  event->accept();
}

void ProcessTreeView::mouseDoubleClickEvent(QMouseEvent* event)
{
  auto index = indexAt(event->pos());
  if(index.isValid())
  {
    // guard against transient null internalPointer from async scan rebuild
    auto data = dataFromViewIndex(index);
    if(data && data->key != UuidKey<Process::ProcessModel>{})
    {
      doubleClicked(*data);
      event->accept();
      return;
    }
  }
  QTreeView::mouseDoubleClickEvent(event);
}

}
