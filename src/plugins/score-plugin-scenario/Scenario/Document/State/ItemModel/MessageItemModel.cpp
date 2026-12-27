// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MessageItemModel.hpp"

#include <QBrush>

#include <score/model/Skin.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>
#include <State/ValueConversion.hpp>

#include <Process/State/MessageNode.hpp>

#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/model/tree/TreeNodeItemModel.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/std/Optional.hpp>

#include <ossia/network/value/value_traits.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QObject>
#include <QString>
#include <QUrl>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Scenario::MessageItemModel)
namespace Scenario
{
class StateModel;
MessageItemModel::MessageItemModel(const StateModel& sm, QObject* parent)
    : TreeNodeBasedItemModel<Process::MessageNode>{parent}
    , stateModel{sm}
    , m_rootNode{}
{
  this->setObjectName("Scenario::MessageItemModel");
}

static bool sameName(
    const MessageItemModel::node_type& lhs, const MessageItemModel::node_type& rhs)
{
  return lhs.name.name == rhs.name.name && lhs.name.qualifiers == rhs.name.qualifiers;
}

// The same nodes, with a value or not, but for one that can be renamed: the rows of
// the views stay
static bool sameRows(
    const MessageItemModel::node_type& lhs, const MessageItemModel::node_type& rhs,
    int& renamed)
{
  if(lhs.childCount() != rhs.childCount() || lhs.hasValue() != rhs.hasValue())
    return false;
  if(!sameName(lhs, rhs) && ++renamed > 1)
    return false;
  return std::equal(
      lhs.begin(), lhs.end(), rhs.begin(),
      [&](const auto& l, const auto& r) { return sameRows(l, r, renamed); });
}

template <typename Tree>
void MessageItemModel::setTree(Tree&& tree)
{
  int renamed = 0;
  if(sameRows(m_rootNode, tree, renamed))
  {
    replaceValues(m_rootNode, tree);
    valuesReplaced();
    return;
  }
  beginResetModel();
  m_rootNode = std::forward<Tree>(tree);
  endResetModel();
}

void MessageItemModel::replaceValues(node_type& current, const node_type& tree)
{
  // Told for each run of children: one by one, thousands would be looked for each time
  std::pair<node_type*, int> first{}, last{};
  const auto tell = [&] {
    if(first.first)
      dataChanged(
          createIndex(first.second, int(Column::Value), first.first),
          createIndex(last.second, int(Column::Count) - 1, last.first));
    first.first = nullptr;
  };
  auto from = tree.begin();
  int row = 0;
  for(auto& child : current)
  {
    if(!sameName(child, *from))
    {
      child.name = from->name;
      const auto index = createIndex(row, int(Column::Name), &child);
      dataChanged(index, index);
    }
    const bool changed = child.value() != from->value();
    child.values = from->values;
    child.anchor = from->anchor;
    if(changed)
    {
      last = {&child, row};
      if(!first.first)
        first = last;
    }
    else
    {
      tell();
    }
    ++from;
    ++row;
  }
  tell();

  from = tree.begin();
  for(auto& child : current)
    replaceValues(child, *from++);
}

MessageItemModel& MessageItemModel::operator=(const MessageItemModel& other)
{
  setTree(other.m_rootNode);
  return *this;
}

MessageItemModel& MessageItemModel::operator=(const node_type& n)
{
  setTree(n);
  return *this;
}

MessageItemModel& MessageItemModel::operator=(node_type&& n)
{
  setTree(std::move(n));
  return *this;
}

int MessageItemModel::columnCount(const QModelIndex& parent) const
{
  return (int)Column::Count;
}

QVariant
addressData(const State::Address& address, int role, const score::DocumentContext& ctx)
{
  if(role != Qt::ForegroundRole && role != Qt::ToolTipRole)
    return {};
  const auto status = LocalTree::addressStatus(address, ctx);
  if(status == LocalTree::AddressStatus::Found)
    return {};
  if(role == Qt::ForegroundRole)
    return QBrush{score::Skin::instance().Warn2.color()};
  return LocalTree::describe(status);
}

static QVariant nameColumnData(
    const MessageItemModel::node_type& node, int role, const score::DocumentContext& ctx)
{
  if(role == Qt::DisplayRole || role == Qt::EditRole)
  {
    return node.displayName();
  }
  else if(role == Qt::ForegroundRole || role == Qt::ToolTipRole)
  {
    if(node.hasValue())
    {
      auto status = LocalTree::addressStatus(Process::address(node).address, ctx);
      if(status != LocalTree::AddressStatus::Found)
      {
        if(role == Qt::ForegroundRole)
          return QBrush{score::Skin::instance().Warn2.color()};
        return LocalTree::describe(status);
      }
    }
  }

  return {};
}

QVariant valueColumnData(const MessageItemModel::node_type& node, int role)
{
  const auto& value = node.value();
  return value ? valueData(*value, role) : QVariant{};
}

QVariant valueData(const ossia::value& val, int role)
{
  if(role == Qt::DisplayRole || role == Qt::EditRole)
  {
    if(ossia::is_array(val))
    {
      return State::convert::toPrettyString(val);
    }
    else if(role == Qt::DisplayRole && val.get_type() == ossia::val_type::STRING)
    {
      return State::convert::stringCellText(
          QByteArray::fromStdString(*val.target<std::string>()));
    }
    else
    {
      return State::convert::value<QVariant>(val);
    }
  }
  else if(role == Qt::ToolTipRole)
  {
    if(const auto* s = val.target<std::string>())
    {
      const auto tip = State::convert::stringCellToolTip(QByteArray::fromStdString(*s));
      if(!tip.isEmpty())
        return tip;
    }
  }
  else if(role == OssiaValueRole)
  {
    return QVariant::fromValue(val);
  }

  return {};
}

QVariant MessageItemModel::data(const QModelIndex& index, int role) const
{
  const int col = index.column();

  if(col < 0 || col >= (int)Column::Count)
    return {};

  auto& node = nodeFromModelIndex(index);

  switch((Column)col)
  {
    case Column::Name: {
      return nameColumnData(node, role, stateModel.context());
    }
    case Column::Value: {
      if(role == Qt::DisplayRole && node.hasValue()
         && LocalTree::isProcessState(Process::address(node).address, stateModel.context()))
        if(auto s = node.value()->target<std::string>())
          return tr("Process state, %1 bytes").arg(s->size());
      return valueColumnData(node, role);
    }
    default:
      break;
  }

  return {};
}

QVariant
MessageItemModel::headerData(int section, Qt::Orientation orientation, int role) const
{
  if(orientation == Qt::Horizontal && role == Qt::DisplayRole)
  {
    if(section == 0)
      return tr("Address");
    else if(section == 1)
      return tr("Value");
  }

  return QAbstractItemModel::headerData(section, orientation, role);
}

bool MessageItemModel::setHeaderData(
    int section, Qt::Orientation orientation, const QVariant& value, int role)
{
  return false;
}

QStringList MessageItemModel::mimeTypes() const
{
  return {score::mime::messagelist()};
}

struct SelectedNodes
{
  /**
   * @brief parents The topmost parents of the selected parameters
   */
  std::vector<Process::MessageNode*> parents;

  /**
   * @brief messages The selected messages
   */
  std::vector<Process::MessageNode*> messages;
};

QMimeData* MessageItemModel::mimeData(const QModelIndexList& indexes) const
{
  SelectedNodes nodes;
  ossia::transform(
      indexes, std::back_inserter(nodes.parents),
      [&](const QModelIndex& idx) { return &nodeFromModelIndex(idx); });
  nodes.parents = filterUniqueParents(nodes.parents);

  State::MessageList messages;
  messages.reserve(nodes.parents.size());
  for(auto* node : nodes.parents)
  {
    ossia::insert_at_end(messages, flatten(*node));
  }

  if(!messages.empty())
  {
    auto mimeData = new QMimeData;
    Mime<State::MessageList>::Serializer s{*mimeData};
    s.serialize(messages);
    return mimeData;
  }

  return nullptr;
}

bool MessageItemModel::canDropMimeData(
    const QMimeData* data, Qt::DropAction action, int row, int column,
    const QModelIndex& parent) const
{
  if(action == Qt::IgnoreAction)
  {
    return true;
  }

  if(action != Qt::MoveAction && action != Qt::CopyAction)
  {
    return false;
  }

  if(!(data->hasFormat(score::mime::messagelist()) || data->hasUrls()))
  {
    return false;
  }

  return true;
}

bool MessageItemModel::dropMimeData(
    const QMimeData* data, Qt::DropAction action, int row, int column,
    const QModelIndex& parent)
{
  if(action == Qt::IgnoreAction)
  {
    return true;
  }

  if(action != Qt::MoveAction && action != Qt::CopyAction)
  {
    return false;
  }

  if(data->hasFormat(score::mime::messagelist()))
  {
    State::MessageList ml = MimeWriter<State::MessageList>{*data}.deserialize();

    auto cmd = new Command::AddMessagesToState{stateModel, std::move(ml)};

    // No reset around this: applying the command assigns a new tree to this
    // model, and that assignment resets it. Wrapping it in a second pair made
    // Qt warn and sent the views two overlapping resets for one edit.
    CommandDispatcher<> disp(score::IDocument::documentContext(stateModel).commandStack);
    disp.submit(cmd);
  }
  else if(data->hasUrls())
  {
    State::MessageList ml;
    for(const auto& u : data->urls())
    {
      auto path = u.toLocalFile();
      if(QFile f{path}; QFileInfo{f}.suffix() == "cues" && f.open(QIODevice::ReadOnly))
      {
        ossia::insert_at_end(ml, fromJson<State::MessageList>(f.readAll()));
      }
    }

    if(!ml.empty())
    {
      auto cmd = new Command::AddMessagesToState{stateModel, ml};
      CommandDispatcher<>{score::IDocument::documentContext(stateModel).commandStack}
          .submit(cmd);
    }
  }
  return false;
}

Qt::DropActions MessageItemModel::supportedDropActions() const
{
  return Qt::IgnoreAction | Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions MessageItemModel::supportedDragActions() const
{
  return Qt::CopyAction;
}

Qt::ItemFlags MessageItemModel::flags(const QModelIndex& index) const
{
  Qt::ItemFlags f = Qt::ItemIsEnabled;

  if(index.isValid())
  {
    f |= Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
    auto& node = nodeFromModelIndex(index);
    if((Column)index.column() != Column::Value || !node.hasValue()
       || !LocalTree::isProcessState(Process::address(node).address, stateModel.context()))
      f |= Qt::ItemIsEditable;
  }
  else
  {
    f |= Qt::ItemIsDropEnabled;
  }
  return f;
}

bool MessageItemModel::rename(const node_type& node, int names, const QString& text)
{
  auto parts = text.split(QLatin1Char('/'));
  if(parts.size() != names)
    return false;

  // From the end: the addresses of the parents are still theirs
  std::vector<std::pair<State::AddressAccessor, QString>> renamed;
  const auto* n = &node;
  for(auto it = parts.rbegin(); it != parts.rend(); ++it, n = n->parent())
  {
    if(!n->parent())
      return false;
    if(!n->parent()->parent() && it->endsWith(QLatin1Char(':')))
      it->chop(1);
    if(*it == n->displayName())
      continue;
    ossia::net::sanitize_name(*it);
    if(it->isEmpty())
      return false;
    renamed.emplace_back(Process::address(*n), *it);
  }
  if(renamed.empty())
    return false;

  MacroCommandDispatcher<Command::RenameMessagesMacro> disp{
      score::IDocument::documentContext(stateModel).commandStack};
  for(const auto& [address, name] : renamed)
    disp.submit(new Command::RenameAddressInState{
        stateModel, address, State::AddressAccessorHead{name, {}}});
  disp.commit();
  return true;
}

bool MessageItemModel::setData(
    const QModelIndex& index, const QVariant& value_received, int role)
{
  if(!index.isValid())
    return false;

  auto& n = nodeFromModelIndex(index);

  if(!n.parent())
    return false;

  auto col = Column(index.column());

  if(role == Qt::EditRole)
  {
    switch(col)
    {
      case Column::Name: {
        QString name = value_received.toString();
        ossia::net::sanitize_name(name);
        if(name.isEmpty())
          return false;

        // TODO check that name is unique across brethren
        // TODO accessor
        auto cmd = new Scenario::Command::RenameAddressInState{
            stateModel, address(n), {name, {}}};

        CommandDispatcher<> disp(
            score::IDocument::documentContext(stateModel).commandStack);
        disp.submit(cmd);
        return true;
      }

      case Column::Value: {
        if(!n.hasValue())
          return false;

        // A typed editor hands back the value itself; the stock one hands back
        // text, which still has to be read as the node's type.
        auto value = value_received.canConvert<ossia::value>()
                         ? value_received.value<ossia::value>()
                         : State::convert::fromQVariant(value_received);
        auto current_val = n.value();
        if(current_val && value.get_type() != current_val->get_type())
        {
          State::convert::convert(*current_val, value);
        }
        auto cmd = new Command::AddMessagesToState{
            stateModel, State::MessageList{{address(n), value}}};

        CommandDispatcher<> disp(
            score::IDocument::documentContext(stateModel).commandStack);
        disp.submit(cmd);
        return true;
      }
      default:
        break;
    }
  }

  return false;
}
}
