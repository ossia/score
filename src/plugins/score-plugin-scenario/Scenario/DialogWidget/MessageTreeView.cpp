// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MessageTreeView.hpp"

#include <Device/Node/DeviceNode.hpp>

#include <Process/State/MessageNode.hpp>

#include <Scenario/Commands/State/RemoveMessageNodes.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemDelegate.hpp>
#include <Scenario/Document/State/ItemModel/MessageRows.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/tools/Bind.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAbstractItemView>
#include <QAction>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStyleOption>
#include <QScopedValueRollback>
#include <qnamespace.h>

#include <algorithm>

class QWidget;
namespace Scenario
{
namespace
{
class MessageColumns final : public QObject
{
public:
  MessageColumns(QAbstractItemView& view, QHeaderView& header)
      : QObject{&header}
      , m_view{view}
      , m_header{header}
  {
    header.setStretchLastSection(false);
    header.setSectionResizeMode(0, QHeaderView::Interactive);
    header.setSectionResizeMode(1, QHeaderView::Stretch);
    connect(&header, &QHeaderView::sectionResized, this, [this](int section) {
      if(section == 0 && !m_fitting)
        m_chosen = true;
    });
    connect(view.model(), &QAbstractItemModel::modelReset, this, [this] { fit(); });
    header.viewport()->installEventFilter(this);
    fit();
  }

private:
  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::Resize || event->type() == QEvent::Show)
      fit();
    return QObject::eventFilter(watched, event);
  }

  void fit()
  {
    if(m_chosen || m_fitting)
      return;
    const QScopedValueRollback fitting{m_fitting, true};
    const int wanted
        = std::max(m_view.sizeHintForColumn(0), m_header.sectionSizeHint(0));
    const int least = m_header.minimumSectionSize();
    const int room = m_header.viewport()->width()
                     - std::max(least, m_header.viewport()->width() / 4);
    m_header.resizeSection(0, std::max(least, std::min(wanted, room)));
  }

  QAbstractItemView& m_view;
  QHeaderView& m_header;
  bool m_fitting{};
  bool m_chosen{};
};
}

void setupMessageColumns(QAbstractItemView& view, QHeaderView& header)
{
  new MessageColumns{view, header};
}

MessageTreeView::MessageTreeView(const StateModel& model, QWidget* parent)
    : QTreeView{parent}
    , m_model{model}
    , m_dispatcher{score::IDocument::documentContext(model).commandStack}
{
  setAllColumnsShowFocus(true);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::AnyKeyPressed);

  setDragEnabled(true);
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  setDropIndicatorShown(true);
  setDefaultDropAction(Qt::CopyAction);
  setDragDropOverwriteMode(false);
  setUniformRowHeights(true);

  this->setModel(&m_model.messages());
  this->setItemDelegate(
      new ValueItemDelegate{(int)MessageItemModel::Column::Value, this});

  m_removeNodesAction = new QAction(tr("Remove Nodes"), this);
  // Del is what every other tree in the application answers to; Backspace is
  // kept because that is what this one has always used.
  m_removeNodesAction->setShortcuts({QKeySequence{Qt::Key_Backspace},
                                     QKeySequence{Qt::Key_Delete}});
  m_removeNodesAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_removeNodesAction->setEnabled(true);
  connect(m_removeNodesAction, &QAction::triggered, this, &MessageTreeView::removeNodes);
  addAction(m_removeNodesAction);

  expandAll();
  con(m_model.messages(), &MessageItemModel::modelReset, this, &QTreeView::expandAll);

  setupMessageColumns(*this, *header());

  this->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
  this->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
}

MessageTreeView::~MessageTreeView() = default;

void MessageTreeView::removeNodes()
{
  auto indexes = selectedIndexes();

  std::vector<const Process::MessageNode*> nodes;
  for(auto index : indexes)
  {
    auto& n = model().nodeFromModelIndex(index);
    if(n.parent())
      nodes.push_back(&n);
  }

  auto cmd = new Command::RemoveMessageNodes(m_model, filterUniqueParents(nodes));

  CommandDispatcher<> dispatcher{
      score::IDocument::documentContext(m_model).commandStack};
  dispatcher.submit(cmd);
}

void MessageTreeView::contextMenuEvent(QContextMenuEvent* event)
{
  QMenu contextMenu{this};

  contextMenu.addAction(m_removeNodesAction);
  contextMenu.exec(event->globalPos());
}
}
