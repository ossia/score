#include "MessageRows.hpp"

#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>

#include <array>

namespace Scenario
{
namespace
{
//! Shown in the row of its only child
bool isInChild(const Process::MessageNode& n) noexcept
{
  return n.parent() && !n.hasValue() && n.childCount() == 1;
}

const Process::MessageNode& shownWith(const Process::MessageNode& n) noexcept
{
  const auto* res = &n;
  while(isInChild(*res))
    res = &*res->begin();
  return *res;
}

//! The first node of its row, whose parent is that of the row
const Process::MessageNode& firstOfRow(const Process::MessageNode& n) noexcept
{
  const auto* res = &n;
  while(isInChild(*res->parent()))
    res = res->parent();
  return *res;
}

int rowOf(const Process::MessageNode& n) noexcept
{
  const auto& first = firstOfRow(n);
  return first.parent()->indexOfChild(&first);
}
}

MessageRows::MessageRows(MessageItemModel& messages, QObject* parent)
    : QAbstractProxyModel{parent}
{
  setSourceModel(&messages);
  con(messages, &QAbstractItemModel::modelAboutToBeReset, this,
      [this] { beginResetModel(); });
  con(messages, &QAbstractItemModel::modelReset, this, [this] {
    renew();
    endResetModel();
  });
  con(messages, &QAbstractItemModel::dataChanged, this,
      [this](const QModelIndex& from, const QModelIndex& to) {
    if(from.isValid() && to.isValid())
      nodesChanged(
          {.first = *nodeOf(from),
           .from = from.row(),
           .last = *nodeOf(to),
           .to = to.row(),
           .column = from.column(),
           .lastColumn = to.column()});
  });
}

MessageRows::~MessageRows() = default;

MessageItemModel& MessageRows::messages() const noexcept
{
  return *static_cast<MessageItemModel*>(sourceModel());
}

// The model only looks at the node and the column
QModelIndex MessageRows::sourceOf(const QModelIndex& index) const
{
  return index.isValid()
             ? createSourceIndex(0, index.column(), index.internalPointer())
             : QModelIndex{};
}

int MessageRows::columnCount(const QModelIndex&) const
{
  return int(MessageItemModel::Column::Count);
}

QModelIndex MessageRows::sibling(int row, int column, const QModelIndex& index) const
{
  if(index.isValid() && row == index.row() && column >= 0 && column < columnCount({}))
    return createIndex(row, column, index.internalPointer());
  return this->index(row, column, index.parent());
}

QVariant
MessageRows::headerData(int section, Qt::Orientation orientation, int role) const
{
  return messages().headerData(section, orientation, role);
}

QVariant MessageRows::data(const QModelIndex& index, int role) const
{
  if(!index.isValid())
    return {};
  if(index.column() == int(MessageItemModel::Column::Name))
  {
    const auto& node = *nodeOf(index);
    switch(role)
    {
      case Qt::DisplayRole:
        return text(node);
      case Qt::EditRole:
        return names(node) > 1 ? text(node) : node.displayName();
      case Qt::ToolTipRole: {
        const auto address = Process::address(node).toString();
        const auto status = messages().data(sourceOf(index), role).toString();
        return status.isEmpty() ? address : address + QLatin1Char('\n') + status;
      }
      default:
        break;
    }
  }
  return messages().data(sourceOf(index), role);
}

bool MessageRows::setData(const QModelIndex& index, const QVariant& value, int role)
{
  if(!index.isValid())
    return false;
  if(index.column() == int(MessageItemModel::Column::Name))
  {
    const auto& node = *nodeOf(index);
    return role == Qt::EditRole
           && messages().rename(node, names(node), value.toString());
  }
  return messages().setData(sourceOf(index), value, role);
}

Qt::ItemFlags MessageRows::flags(const QModelIndex& index) const
{
  return messages().flags(sourceOf(index));
}

QModelIndex MessageRows::mapToSource(const QModelIndex& index) const
{
  if(!index.isValid())
    return {};
  const auto& node = *nodeOf(index);
  return createSourceIndex(
      node.parent()->indexOfChild(&node), index.column(), index.internalPointer());
}

QModelIndex MessageRows::mapFromSource(const QModelIndex& index) const
{
  return index.isValid() ? indexOf(*nodeOf(index), index.column()) : QModelIndex{};
}

QModelIndex MessageTreeRows::indexOf(const Node& node, int column) const
{
  if(!node.parent())
    return {};
  const auto& shown = shownWith(node);
  return createIndex(rowOf(shown), column, &shown);
}

QModelIndex
MessageTreeRows::index(int row, int column, const QModelIndex& parent) const
{
  if(column < 0 || column >= columnCount({}) || parent.column() > 0)
    return {};
  // It keeps the children of the last nodes at hand
  const auto child = messages().index(row, 0, sourceOf(parent));
  if(!child.isValid())
    return {};
  return createIndex(row, column, &shownWith(*nodeOf(child)));
}

QModelIndex MessageTreeRows::parent(const QModelIndex& child) const
{
  if(!child.isValid())
    return {};
  const auto& parent = *firstOfRow(*nodeOf(child)).parent();
  return parent.parent() ? createIndex(rowOf(parent), 0, &parent) : QModelIndex{};
}

int MessageTreeRows::rowCount(const QModelIndex& parent) const
{
  if(parent.column() > 0)
    return 0;
  return parent.isValid() ? nodeOf(parent)->childCount()
                          : messages().rootNode().childCount();
}

QString MessageTreeRows::text(const Node& node) const
{
  QString res = node.displayName();
  const auto* first = &firstOfRow(node);
  for(const auto* n = &node; n != first;)
  {
    n = n->parent();
    const bool device = !n->parent()->parent();
    res.prepend(n->displayName() + (device ? QStringLiteral(":/") : QStringLiteral("/")));
  }
  if(!node.parent()->parent())
    res += QLatin1Char(':');
  return res;
}

int MessageTreeRows::names(const Node& node) const
{
  int res = 1;
  const auto* first = &firstOfRow(node);
  for(const auto* n = &node; n != first; n = n->parent())
    res++;
  return res;
}

void MessageTreeRows::nodesChanged(const Changed& c)
{
  // Those in the row of their only child are not under a row of their own
  if(&c.first == &c.last)
    dataChanged(indexOf(c.first, c.column), indexOf(c.first, c.lastColumn));
  else
    dataChanged(
        createIndex(c.from, c.column, &shownWith(c.first)),
        createIndex(c.to, c.lastColumn, &shownWith(c.last)));
}

MessageListRows::MessageListRows(MessageItemModel& messages, QObject* parent)
    : MessageRows{messages, parent}
{
  MessageListRows::renew();
}

void MessageListRows::renew()
{
  m_messages.clear();
  messages().rootNode().visit([this](const Node& n) {
    if(n.parent() && n.hasValue())
      m_messages.push_back(&n);
  });
}

QModelIndex MessageListRows::indexOf(const Node& node, int column) const
{
  const auto it = ossia::find(m_messages, &node);
  return it != m_messages.end()
             ? createIndex(int(std::distance(m_messages.begin(), it)), column, &node)
             : QModelIndex{};
}

QModelIndex
MessageListRows::index(int row, int column, const QModelIndex& parent) const
{
  if(parent.isValid() || column < 0 || column >= columnCount({})
     || !ossia::valid_index(row, m_messages))
    return {};
  return createIndex(row, column, m_messages[row]);
}

QModelIndex MessageListRows::parent(const QModelIndex&) const
{
  return {};
}

int MessageListRows::rowCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : int(m_messages.size());
}

QString MessageListRows::text(const Node& node) const
{
  return Process::address(node).toString();
}

int MessageListRows::names(const Node&) const
{
  return 1;
}

void MessageListRows::nodesChanged(const Changed& c)
{
  if(m_messages.empty())
    return;
  // A name is in the addresses of all that is below
  if(&c.first == &c.last && c.column != int(MessageItemModel::Column::Name))
  {
    if(const auto index = indexOf(c.first, c.column); index.isValid())
      dataChanged(index, index.siblingAtColumn(c.lastColumn));
  }
  else
  {
    dataChanged(
        index(0, c.column, {}), index(int(m_messages.size()) - 1, c.lastColumn, {}));
  }
}
}
