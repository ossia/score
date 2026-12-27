#include "SceneMessagesModel.hpp"

#include <State/MessageListSerialization.hpp>
#include <State/ValueConversion.hpp>

#include <Process/Dataflow/PortItem.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>

#include <ossia-qt/metatypes.hpp>

#include <QMimeData>

namespace Scenario
{
SceneMessagesModel::SceneMessagesModel(
    const IntervalModel& interval, const score::DocumentContext& ctx, QObject* parent)
    : QAbstractTableModel{parent}
    , m_interval{interval}
    , m_ctx{ctx}
{
}

void SceneMessagesModel::setScene(std::optional<Id<Process::Scene>> scene)
{
  m_scene = scene;
  refresh();
}

void SceneMessagesModel::refresh()
{
  const auto s = m_interval.scenes();
  const auto scene = s && m_scene ? s->find(*m_scene) : nullptr;
  auto messages = scene ? scene->messages : State::MessageList{};
  if(messages == m_messages)
    return;
  beginResetModel();
  m_messages = std::move(messages);
  endResetModel();
}

void SceneMessagesModel::remove(std::vector<int> rows)
{
  if(!m_scene || rows.empty())
    return;
  auto messages = m_messages;
  std::sort(rows.begin(), rows.end(), std::greater<>{});
  for(int row : rows)
    if(ossia::valid_index(row, messages))
      messages.erase(messages.begin() + row);
  CommandDispatcher<>{m_ctx.commandStack}.submit(
      new Command::SetSceneMessages{m_interval, *m_scene, std::move(messages)});
}

int SceneMessagesModel::rowCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : m_messages.size();
}

int SceneMessagesModel::columnCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : 2;
}

QVariant SceneMessagesModel::data(const QModelIndex& index, int role) const
{
  if(!ossia::valid_index(index.row(), m_messages))
    return {};
  const auto& m = m_messages[index.row()];
  switch(role)
  {
    case Qt::DisplayRole:
    case Qt::EditRole:
      return index.column() == 0 ? m.address.toString()
                                 : State::convert::toPrettyString(m.value);
    case OssiaValueRole:
      return index.column() == 1 ? QVariant::fromValue(m.value) : QVariant{};
    case Qt::ForegroundRole:
      if(launchedInterval(m.address.address, m_ctx) == &m_interval)
        return score::Skin::instance().Warn2.main.brush;
      return {};
    case Qt::ToolTipRole:
      if(launchedInterval(m.address.address, m_ctx) == &m_interval)
        return tr("Not sent: a scene does not launch the scenes of its own interval");
      return index.column() == 0 ? m.address.toString()
                                 : State::convert::toPrettyString(m.value);
    default:
      return {};
  }
}

QVariant SceneMessagesModel::headerData(int section, Qt::Orientation o, int role) const
{
  if(o != Qt::Horizontal || role != Qt::DisplayRole)
    return QAbstractTableModel::headerData(section, o, role);
  return section == 0 ? tr("Address") : tr("Value");
}

bool SceneMessagesModel::setData(const QModelIndex& index, const QVariant& v, int role)
{
  if(role != Qt::EditRole || !m_scene || !ossia::valid_index(index.row(), m_messages))
    return false;
  auto messages = m_messages;
  auto& m = messages[index.row()];
  if(index.column() == 0)
  {
    auto addr = State::parseAddressAccessor(v.toString());
    if(!addr)
      return false;
    m.address = std::move(*addr);
  }
  else
  {
    auto value = v.value<ossia::value>();
    if(!value.valid())
      return false;
    m.value = std::move(value);
  }
  if(messages == m_messages)
    return true;
  CommandDispatcher<>{m_ctx.commandStack}.submit(
      new Command::SetSceneMessages{m_interval, *m_scene, std::move(messages)});
  return true;
}

Qt::ItemFlags SceneMessagesModel::flags(const QModelIndex& index) const
{
  if(!index.isValid())
    return Qt::ItemIsDropEnabled;
  return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable
         | Qt::ItemIsDropEnabled;
}

Qt::DropActions SceneMessagesModel::supportedDropActions() const
{
  return Qt::CopyAction | Qt::MoveAction;
}

QStringList SceneMessagesModel::mimeTypes() const
{
  return {score::mime::messagelist(), score::mime::layerdata(), score::mime::port()};
}

bool SceneMessagesModel::dropMimeData(
    const QMimeData* mime, Qt::DropAction, int, int, const QModelIndex&)
{
  return mime && m_scene && dropInSceneState(m_interval, *m_scene, *mime, m_ctx);
}
}
