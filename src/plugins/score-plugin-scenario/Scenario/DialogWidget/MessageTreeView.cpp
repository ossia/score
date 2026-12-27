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
    header.setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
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

namespace
{
//! Of a level: enough to see it, without taking the room of the names
constexpr int step = 8;

MessageRows& makeRows(const StateModel& model, MessageTreeView::Look look, QObject* parent)
{
  if(look == MessageTreeView::Look::Tree)
    return *new MessageTreeRows{model.messages(), parent};
  return *new MessageListRows{model.messages(), parent};
}
}

MessageTreeView::MessageTreeView(const StateModel& model, QWidget* parent, Look look)
    : QTreeView{parent}
    , m_model{model}
    , m_rows{makeRows(model, look, this)}
    , m_dispatcher{score::IDocument::documentContext(model).commandStack}
{
  setAllColumnsShowFocus(true);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setEditTriggers(
      QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed
      | QAbstractItemView::AnyKeyPressed);
  setExpandsOnDoubleClick(false);

  setDragEnabled(true);
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  setDropIndicatorShown(true);
  setDefaultDropAction(Qt::CopyAction);
  setDragDropOverwriteMode(false);
  setUniformRowHeights(true);
  setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  setRootIsDecorated(look == Look::Tree);
  score::onSkinChange(this, [this, look] {
    setIndentation(look == Look::Tree ? score::scaledPixels(step) : 0);
  });

  setModel(&m_rows);
  setItemDelegate(
      new MessageItemDelegate{int(MessageItemModel::Column::Value), this});

  m_removeNodesAction = new QAction(tr("Remove Nodes"), this);
  // Del is what every other tree in the application answers to; Backspace is
  // kept because that is what this one has always used.
  m_removeNodesAction->setShortcuts(
      {QKeySequence{Qt::Key_Backspace}, QKeySequence{Qt::Key_Delete}});
  m_removeNodesAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  connect(m_removeNodesAction, &QAction::triggered, this, &MessageTreeView::removeNodes);
  addAction(m_removeNodesAction);
  m_removeValuesAction = new QAction(tr("Remove the value only"), this);
  connect(
      m_removeValuesAction, &QAction::triggered, this, &MessageTreeView::removeValues);

  expandAll();
  const auto folded = [this](const QModelIndex& index, bool b) {
    if(m_restoring)
      return;
    const auto address = Process::address(*MessageRows::nodeOf(index)).toString();
    if(b)
      m_folded.insert(address);
    else
      m_folded.erase(address);
  };
  connect(this, &QTreeView::collapsed, this, [folded](const QModelIndex& index) {
    folded(index, true);
  });
  connect(this, &QTreeView::expanded, this, [folded](const QModelIndex& index) {
    folded(index, false);
  });
  con(m_rows, &QAbstractItemModel::modelAboutToBeReset, this,
      &MessageTreeView::saveState);
  con(m_rows, &QAbstractItemModel::modelReset, this, &MessageTreeView::restoreState);

  setupMessageColumns(*this, *header());
  showTitles();

  setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
}

MessageTreeView::~MessageTreeView() = default;

std::vector<const Process::MessageNode*> MessageTreeView::selected() const
{
  std::vector<const Process::MessageNode*> nodes;
  const auto rows = selectionModel()->selectedRows();
  nodes.reserve(rows.size());
  for(const auto& index : rows)
    nodes.push_back(MessageRows::nodeOf(index));
  return nodes;
}

void MessageTreeView::removeNodes()
{
  if(const auto nodes = selected(); !nodes.empty())
    m_dispatcher.submit(
        new Command::RemoveMessageNodes{m_model, filterUniqueParents(nodes)});
}

void MessageTreeView::removeValues()
{
  auto nodes = selected();
  ossia::remove_erase_if(nodes, [](const auto* node) { return !node->hasValue(); });
  if(!nodes.empty())
    m_dispatcher.submit(new Command::RemoveMessageNodes{
        m_model, nodes, Command::RemoveMessageNodes::KeepBelow});
}

void MessageTreeView::contextMenuEvent(QContextMenuEvent* event)
{
  const auto nodes = selected();
  m_removeNodesAction->setEnabled(!nodes.empty());

  QMenu contextMenu{this};
  contextMenu.addAction(m_removeNodesAction);
  // Where it is not the same as the other one
  if(ossia::any_of(nodes, [](const auto* node) {
       return node->hasValue() && node->hasChildren();
     }))
    contextMenu.addAction(m_removeValuesAction);
  contextMenu.exec(event->globalPos());
  m_removeNodesAction->setEnabled(true);
}

void MessageTreeView::drawBranches(
    QPainter* painter, const QRect& rect, const QModelIndex& index) const
{
  const int width = indentation();
  if(width <= 0)
    return;
  const int level = rect.width() / width - 1;
  const auto& pal = palette();

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, false);
  painter->setPen(QPen{
      score::mix(pal.color(QPalette::Base), pal.color(QPalette::Text), 0.22), 0});
  for(int i = 0; i < level; i++)
  {
    const int x = rect.left() + i * width + width / 2;
    painter->drawLine(x, rect.top(), x, rect.bottom());
  }
  painter->restore();

  if(m_rows.rowCount(index.siblingAtColumn(0)) == 0)
    return;
  // Over the line of its level, larger than a step
  const int size = score::scaledPixels(12);
  QStyleOption opt;
  opt.initFrom(this);
  opt.rect = {
      rect.left() + level * width + (width - size) / 2,
      rect.top() + (rect.height() - size) / 2, size, size};
  opt.state |= QStyle::State_Children | QStyle::State_Item;
  opt.state.setFlag(QStyle::State_Open, isExpanded(index.siblingAtColumn(0)));
  style()->drawPrimitive(QStyle::PE_IndicatorBranch, &opt, painter, this);
}

void MessageTreeView::changeEvent(QEvent* event)
{
  QTreeView::changeEvent(event);
  if(event->type() == QEvent::PaletteChange)
    showTitles();
}

//! As strong as the ends of the addresses under them
void MessageTreeView::showTitles()
{
  auto pal = header()->palette();
  const QColor ink = palette().color(QPalette::ButtonText);
  if(pal.color(QPalette::WindowText) == ink)
    return;
  pal.setColor(QPalette::WindowText, ink);
  header()->setPalette(pal);
}

void MessageTreeView::saveState()
{
  m_selected.clear();
  for(const auto* node : selected())
    m_selected.push_back(Process::address(*node));
  m_current.reset();
  if(const auto index = currentIndex(); index.isValid())
    m_current = Process::address(*MessageRows::nodeOf(index));
  m_scroll = verticalScrollBar()->value();
}

void MessageTreeView::restoreState()
{
  const QScopedValueRollback restoring{m_restoring, true};
  expandAll();

  auto& root = m_model.messages().rootNode();
  const auto indexOf = [&](const ::State::AddressAccessor& address) {
    const auto* node = Process::try_getNodeFromAddress(root, address);
    return node ? m_rows.indexOf(*node) : QModelIndex{};
  };
  if(!m_folded.empty())
  {
    // From the ends: a row that is folded has no layout of what is below
    std::vector<QModelIndex> folded;
    const auto find = [&](auto& self, const QModelIndex& parent) -> void {
      for(int i = 0, n = m_rows.rowCount(parent); i < n; i++)
      {
        const auto index = m_rows.index(i, 0, parent);
        if(m_rows.rowCount(index) == 0)
          continue;
        self(self, index);
        if(m_folded.contains(
               Process::address(*MessageRows::nodeOf(index)).toString()))
          folded.push_back(index);
      }
    };
    find(find, {});
    for(const auto& index : folded)
      collapse(index);
  }

  if(m_current)
    if(const auto index = indexOf(*m_current); index.isValid())
      selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
  QItemSelection selection;
  for(const auto& address : m_selected)
    if(const auto index = indexOf(address); index.isValid())
      selection.select(index, index);
  selectionModel()->select(
      selection, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  executeDelayedItemsLayout();
  verticalScrollBar()->setValue(m_scroll);
}
}
