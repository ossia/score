#include "ObjectItemModel.hpp"

#include <Process/ProcessHost.hpp>

#include <State/MessageListSerialization.hpp>

#include <Device/Node/NodeListMimeSerialization.hpp>

#include <Process/OfflineAction/OfflineAction.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Commands/State/RemoveStateProcess.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenarioContainer.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Effect/EffectFactory.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Effect/EffectLayer.hpp>
#include <LocalTree/EventComponent.hpp>
#include <LocalTree/IntervalComponent.hpp>
#include <LocalTree/ProcessComponent.hpp>
#include <LocalTree/StateComponent.hpp>
#include <LocalTree/TimeSyncComponent.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ArrowButton.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/TextLabel.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDebug>
#include <QHeaderView>
#include <QMenu>
#include <QToolButton>

#include <ranges>
#include <utility>
#include <vector>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::ObjectItemModel)
namespace Scenario
{

namespace
{
//! The process whose parent is an interval or a state, above @p proc and the
//! process hosts holding it.
const Process::ProcessModel* outermostProcess(const Process::ProcessModel* proc)
{
  while(auto host = qobject_cast<const Process::ProcessModel*>(proc->parent()))
  {
    if(!host->asHost())
      break;
    proc = host;
  }
  return proc;
}

//! The row of @p proc under its interval, state or host.
int rowInParent(const Process::ProcessModel& proc)
{
  auto row = [&](const auto& map) {
    int i = 0;
    for(auto& p : map)
    {
      if(&p == &proc)
        return i;
      i++;
    }
    return -1;
  };
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(proc.parent()))
    return row(itv->processes);
  if(auto st = qobject_cast<Scenario::StateModel*>(proc.parent()))
    return row(st->stateProcesses);
  if(auto host = Process::asHost(proc.parent()))
    return row(host->childProcesses());
  return -1;
}

//! What is in a clip, for the clip
const Scenario::IntervalModel* contentOf(const QObject& object)
{
  for(const auto child : object.children())
    if(const auto base = dynamic_cast<const Scenario::BaseScenarioContainer*>(child))
      return &base->interval();
  return nullptr;
}
}

ObjectItemModel::ObjectItemModel(const score::DocumentContext& ctx, QObject* parent)
    : QAbstractItemModel{parent}
    , m_ctx{ctx}
{
}

void ObjectItemModel::setSelected(QList<const IdentifiedObjectAbstract*> objs)
{
  QList<const QObject*> root{};
  for(const QObject* sel : objs)
  {
    if(auto cst = qobject_cast<const Scenario::IntervalModel*>(sel))
    {
      root.push_back(cst);
    }
    else if(auto ts = qobject_cast<const Scenario::TimeSyncModel*>(sel))
    {
      root.push_back(ts);
    }
  }

  for(const QObject* sel : objs)
  {
    if(auto ev = qobject_cast<const Scenario::EventModel*>(sel))
    {
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*ev);
      auto& parent_ts = Scenario::parentTimeSync(*ev, scenar);
      if(parent_ts.events().size() > 1 || parent_ts.active())
        root.push_back(&parent_ts);
      else if(!root.contains(&parent_ts))
        root.push_back(ev);
    }
    else if(auto st = qobject_cast<const Scenario::StateModel*>(sel))
    {
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*st);
      auto& parent_ev = Scenario::parentEvent(*st, scenar);
      auto& parent_ts = Scenario::parentTimeSync(parent_ev, scenar);
      if(parent_ev.states().size() > 1 || parent_ev.active())
      {
        if(parent_ts.events().size() > 1 || parent_ts.active())
          root.push_back(&parent_ts);
        else if(!root.contains(&parent_ev) && !root.contains(&parent_ts))
          root.push_back(&parent_ev);
      }
      else if(parent_ts.active() || parent_ts.events().size() > 1)
      {
        root.push_back(&parent_ts);
      }
      else if(!root.contains(&parent_ev) && !root.contains(&parent_ts))
      {
        root.push_back(st);
      }
    }
    else if(auto proc = qobject_cast<const Process::ProcessModel*>(sel))
    {
      proc = outermostProcess(proc);
      if(auto state = qobject_cast<Scenario::StateModel*>(proc->parent()))
      {
        Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*state);
        root.push_back(&Scenario::parentTimeSync(*state, scenar));
      }
      else if(auto itv = qobject_cast<Scenario::IntervalModel*>(proc->parent()))
      {
        root.push_back(itv);
      }
    }
    else if(sel)
    {
      if(const auto content = contentOf(*sel))
        root.push_back(content);
    }
  }

  root = QSet<const QObject*>{root.begin(), root.end()}.values();
  if(root != m_root)
  {
    cleanConnections();

    beginResetModel();
    m_root = root;
    endResetModel();

    setupConnections();
  }
}

QModelIndex
ObjectItemModel::indexOf(const QObject* object, const QModelIndex& parent) const
{
  for(int i = 0, n = rowCount(parent); i < n; i++)
  {
    const auto idx = index(i, 0, parent);
    if(idx.internalPointer() == object)
      return idx;
    if(const auto child = indexOf(object, idx); child.isValid())
      return child;
  }
  return {};
}

void ObjectItemModel::nameChanged(const QObject* object)
{
  if(const auto idx = indexOf(object, {}); idx.isValid())
    dataChanged(idx, idx);
}

template <typename T>
void ObjectItemModel::follow(const T& object)
{
  m_aliveMap.insert(&object, &object);
  const auto update = [this, &object] { nameChanged(&object); };
  if constexpr(std::is_same_v<T, Process::ProcessModel>)
    m_itemCon.push_back(
        con(object, &Process::ProcessModel::prettyNameChanged, this, update));
  else
    m_itemCon.push_back(
        con(object.metadata(), &score::ModelMetadata::NameChanged, this, update));
}

template <typename Processes>
void ObjectItemModel::followProcesses(const Processes& processes)
{
  processes.added
      .template connect<&ObjectItemModel::recompute<const Process::ProcessModel&>>(*this);
  processes.removed
      .template connect<&ObjectItemModel::recompute<const Process::ProcessModel&>>(*this);
  processes.orderChanged.template connect<&ObjectItemModel::recompute<>>(*this);

  for(const auto& proc : processes)
    watchProcess(proc);
}

void ObjectItemModel::removeNestedRoots()
{
  ossia::hash_set<const QObject*> nested;
  const auto addStates = [&](const EventModel& ev, const ScenarioInterface& scenar) {
    for(const auto& id : ev.states())
      if(const auto* st = scenar.findState(id))
        nested.insert(st);
  };
  for(const auto* obj : std::as_const(m_root))
  {
    if(auto ts = qobject_cast<const Scenario::TimeSyncModel*>(obj))
    {
      const auto& scenar = Scenario::parentScenario(*ts);
      for(const auto& id : ts->events())
        if(const auto* ev = scenar.findEvent(id))
        {
          nested.insert(ev);
          addStates(*ev, scenar);
        }
    }
    else if(auto ev = qobject_cast<const Scenario::EventModel*>(obj))
    {
      addStates(*ev, Scenario::parentScenario(*ev));
    }
  }
  m_root.removeIf([&](const QObject* obj) { return nested.contains(obj); });
}

void ObjectItemModel::setupConnections()
{
  if(m_root.empty())
    return;
  m_aliveMap.clear();

  for(auto obj : m_root)
  {
    if(auto cst = qobject_cast<const Scenario::IntervalModel*>(obj))
    {
      follow(*cst);
      followProcesses(cst->processes);
    }
    else if(auto tn = qobject_cast<const Scenario::TimeSyncModel*>(obj))
    {
      auto& scenar = Scenario::parentScenario(*tn);
      follow(*tn);
      m_itemCon.push_back(
          connect(tn, &TimeSyncModel::newEvent, this, [this] { recompute(); }));
      m_itemCon.push_back(
          connect(tn, &TimeSyncModel::eventRemoved, this, [this] { recompute(); }));

      for(const auto& ev : tn->events())
      {
        if(auto* eptr = scenar.findEvent(ev))
        {
          follow(*eptr);
          m_itemCon.push_back(
              connect(eptr, &EventModel::statesChanged, this, [this] { recompute(); }));
          for(const auto& st : eptr->states())
          {
            if(auto* sptr = scenar.findState(st))
            {
              follow(*sptr);
              followProcesses(sptr->stateProcesses);
            }
          }
        }
      }
    }
    else if(auto ev = qobject_cast<const Scenario::EventModel*>(obj))
    {
      auto& scenar = Scenario::parentScenario(*ev);
      auto& e = *ev;
      follow(e);
      m_itemCon.push_back(
          con(e, &EventModel::statesChanged, this, [this] { recompute(); }));

      for(const auto& st : e.states())
      {
        if(auto* sptr = scenar.findState(st))
        {
          follow(*sptr);
          followProcesses(sptr->stateProcesses);
        }
      }
    }
    else if(auto st = qobject_cast<const Scenario::StateModel*>(obj))
    {
      auto& s = *st;
      follow(s);
      followProcesses(s.stateProcesses);
    }

    m_itemCon.push_back(connect(obj, &QObject::destroyed, this, [this, obj] {
      m_root.removeOne(obj);
      cleanConnections();

      beginResetModel();
      endResetModel();

      setupConnections();
    }));
  }
}

void ObjectItemModel::watchProcess(const Process::ProcessModel& proc)
{
  follow(proc);
  if(auto host = proc.asHost())
    followProcesses(host->childProcesses());
}

void ObjectItemModel::cleanConnections()
{
  this->removeAll();
  disconnect(m_con);
  for(auto& con : m_itemCon)
    QObject::disconnect(con);
  m_itemCon.clear();
}

QModelIndex ObjectItemModel::index(int row, int column, const QModelIndex& parent) const
{
  auto sel = (QObject*)parent.internalPointer();
  if(isAlive(sel))
  {
    if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
    {
      if(row < (int)cst->processes.size())
      {
        auto it = cst->processes.begin();
        std::advance(it, row);
        SCORE_ASSERT(row < rowCount(parent));
        return createIndex(row, column, &*(it));
      }
      else
      {
        qWarning("Interval: wrong size! ");
      }
    }
    else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
    {
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*ev);
      if(row < (int)ev->states().size())
      {
        auto it = ev->states().begin();
        std::advance(it, row);

        if(auto st = scenar.findState(*it))
        {
          SCORE_ASSERT(row < rowCount(parent));
          return createIndex(row, column, st);
        }
      }
      else
      {
        qWarning() << "Event: wrong size! " << row;
      }
    }
    else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
    {
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*tn);
      if(row < (int)tn->events().size())
      {
        auto it = tn->events().begin();
        std::advance(it, row);

        if(auto ev = scenar.findEvent(*it))
        {
          SCORE_ASSERT(row < rowCount(parent));
          return createIndex(row, column, ev);
        }
      }
      else
      {
        qWarning("TN: wrong size! ");
      }
    }
    else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
    {
      if(row < (int)st->stateProcesses.size())
      {
        auto it = st->stateProcesses.begin();
        std::advance(it, row);
        auto& proc = *it;

        SCORE_ASSERT(row < rowCount(parent));
        return createIndex(row, column, &proc);
      }
      else
      {
        qWarning() << "State: wrong size! " << row;
      }
    }
    else if(auto host = Process::asHost(sel))
    {
      auto& children = host->childProcesses();
      if(row >= 0 && row < (int)children.size())
      {
        auto it = children.begin();
        std::advance(it, row);
        return createIndex(row, column, &*it);
      }
    }
    else
    {
      return QModelIndex{};
    }
  }
  else if(!m_root.empty() && row >= 0)
  {
    if(row >= rowCount(parent))
    {
      qWarning("FIXME");
      return QModelIndex{};
    }
    return createIndex(row, column, (void*)m_root[row]);
  }
  else
  {
    return QModelIndex{};
  }
  return QModelIndex{};
}

bool ObjectItemModel::isAlive(QObject* obj) const
{
  if(!obj)
    return false;

  auto it = m_aliveMap.find(obj);
  if(it != m_aliveMap.end())
  {
    if(it->isNull())
    {
      m_aliveMap.erase(it);
      return false;
    }
    return true;
  }
  return false;
}

QModelIndex ObjectItemModel::parent(const QModelIndex& child) const
{
  auto sel = (QObject*)child.internalPointer();
  if(!isAlive(sel))
    return QModelIndex{};

  if(qobject_cast<Scenario::IntervalModel*>(sel))
  {
    return QModelIndex{};
  }
  else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
  {
    Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*ev);
    auto& tn = Scenario::parentTimeSync(*ev, scenar);
    auto idx = m_root.indexOf(&tn);
    if(idx >= 0)
      return createIndex(idx, 0, (void*)m_root[idx]);
    else
      return QModelIndex{};
  }
  else if(qobject_cast<Scenario::TimeSyncModel*>(sel))
  {
    return QModelIndex{};
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
  {
    Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*st);
    auto& tn = Scenario::parentTimeSync(*st, scenar);
    auto it = ossia::find(tn.events(), st->eventId());
    SCORE_ASSERT(it != tn.events().end());
    auto idx = std::distance(tn.events().begin(), it);
    if(idx >= 0)
    {
      if(ossia::contains(m_root, st))
      {
        return QModelIndex{};
      }
      else
      {
        auto& parent_event = Scenario::parentEvent(*st, scenar);
        return createIndex(idx, 0, (void*)&parent_event);
      }
    }
    else
      return QModelIndex{};
  }
  else if(auto stp = qobject_cast<Process::ProcessModel*>(sel))
  {
    if(auto state = qobject_cast<Scenario::StateModel*>(stp->parent()))
    {
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*state);
      auto& ev = Scenario::parentEvent(*state, scenar);
      auto it = ossia::find(ev.states(), state->id());
      SCORE_ASSERT(it != ev.states().end());
      auto idx = std::distance(ev.states().begin(), it);

      if(idx >= 0)
        return createIndex(idx, 0, state);
      else
        return QModelIndex{};
    }
    else if(auto cst = qobject_cast<Scenario::IntervalModel*>(stp->parent()))
    {
      auto idx = m_root.indexOf(cst);
      if(idx >= 0)
        return createIndex(idx, 0, (void*)m_root[idx]);
      else
        return QModelIndex{};
    }
    else if(auto host = qobject_cast<Process::ProcessModel*>(stp->parent());
            host && host->asHost())
    {
      const int row = rowInParent(*host);
      if(row >= 0)
        return createIndex(row, 0, host);
      return QModelIndex{};
    }
  }

  return QModelIndex{};
}

QVariant
ObjectItemModel::headerData(int section, Qt::Orientation orientation, int role) const
{
  if(role == Qt::DisplayRole)
  {
    if(section == 0)
    {
      return tr("Object");
    }
    return tr("Info");
  }
  else
  {
    return QAbstractItemModel::headerData(section, orientation, role);
  }
}

int ObjectItemModel::rowCount(const QModelIndex& parent) const
{
  auto sel = (QObject*)parent.internalPointer();
  if(isAlive(sel))
  {
    if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
    {
      return cst->processes.size();
    }
    else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
    {
      return ev->states().size();
    }
    else if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(sel))
    {
      return ts->events().size();
    }
    else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
    {
      return st->stateProcesses.size();
    }
    else if(auto host = Process::asHost(sel))
    {
      return host->childProcesses().size();
    }
    else
    {
      return 0;
    }
  }
  else if(parent == QModelIndex())
  {
    return m_root.size();
  }
  else
  {
    return 0;
  }
}

int ObjectItemModel::columnCount(const QModelIndex& parent) const
{
  return 1;
}

QVariant ObjectItemModel::data(const QModelIndex& index, int role) const
{
  auto sel = (QObject*)index.internalPointer();
  if(!isAlive(sel))
    return {};
  if(role == Qt::SizeHintRole)
  {
    return QSize{200, 20};
  }
  if(role == Qt::FontRole)
  {
    return score::Skin::instance().Medium10Pt;
  }

  if(index.column() == 0)
  {
    if(role == Qt::DisplayRole || role == Qt::EditRole)
    {
      if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
      {
        return cst->metadata().getName();
      }
      else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
      {
        return ev->metadata().getName();
      }
      else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
      {
        return tn->metadata().getName();
      }
      else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
      {
        return st->metadata().getName();
      }
      else if(auto stp = qobject_cast<Process::ProcessModel*>(sel))
      {
        if(const auto own = Process::nameInHost(*stp);
           stp->metadata().touchedName() || own != stp->metadata().getName())
          return own;

        auto name = stp->prettyName();
        if(name.isEmpty())
          name = stp->prettyShortName();
        if(name.isEmpty())
          name = stp->metadata().getName();
        if(name.isEmpty())
          name = "Process";

        return name;
      }
    }
    else if(role == Qt::DecorationRole)
    {
      if(qobject_cast<Scenario::IntervalModel*>(sel))
      {
        static const QIcon icon(":/icons/interval.png");
        return icon;
      }
      else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
      {
        if(ev->condition() == State::Expression{})
        {
          static const QIcon icon(":/icons/event.png");
          return icon;
        }
        else
        {
          static const QIcon icon(":/icons/cond.png");
          return icon;
        }
      }
      else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
      {
        if(!tn->active())
        {
          static const QIcon icon(":/icons/timenode.png");
          return icon;
        }
        else
        {
          static const QIcon icon(":/icons/trigger.png");
          return icon;
        }
      }
      else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
      {
        if(st->messages().rootNode().hasChildren())
        {
          static const QIcon icon(":/icons/state.png");
          return icon;
        }
        else
        {
          static const QIcon icon(":/icons/state_empty.png");
          return icon;
        }
      }
      else if(auto pm = qobject_cast<Process::ProcessModel*>(sel))
      {
        return Process::getCategoryIcon(pm->category());
      }
    }
    else if(role == Qt::ToolTipRole)
    {
      if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
      {
        return QString{tr("Start : ") + cst->date().toString()};
      }
      else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
      {
        return ev->condition().toPrettyString();
      }
      else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
      {
        return tn->expression().toPrettyString();
      }
      /*
      else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
      {
        return {};
      }
      else if(auto p = qobject_cast<Process::ProcessModel*>(sel))
      {
        return {};
      }
      */
    }
  }
  return {};
}

Qt::ItemFlags ObjectItemModel::flags(const QModelIndex& index) const
{
  Qt::ItemFlags f = QAbstractItemModel::flags(index);
  f |= Qt::ItemIsSelectable;
  f |= Qt::ItemIsEnabled;
  f |= Qt::ItemIsEditable;
  f |= Qt::ItemIsDropEnabled;

  auto p = (QObject*)index.internalPointer();
  if(qobject_cast<Process::ProcessModel*>(p))
  {
    f |= Qt::ItemIsDragEnabled;
  }

  return f;
}

bool ObjectItemModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
  if(index.column() == 0)
  {
    auto sel = (QObject*)index.internalPointer();
    if(!isAlive(sel))
      return {};

    CommandDispatcher<> disp{m_ctx.commandStack};
    auto new_name = value.toString();

    auto sanitize = [&](auto* ptr) {
      if(new_name == ptr->metadata().getName())
        return false;
      using T = std::remove_reference_t<decltype(*ptr)>;
      if(new_name.isEmpty())
        new_name = QString("%1.0").arg(Metadata<PrettyName_k, T>::get());
      return true;
    };

    if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
    {
      if(!sanitize(cst))
        return false;

      disp.submit<Command::ChangeElementName<Scenario::IntervalModel>>(*cst, new_name);
      return true;
    }
    else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
    {
      if(!sanitize(ev))
        return false;

      disp.submit<Command::ChangeElementName<Scenario::EventModel>>(*ev, new_name);
      return true;
    }
    else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
    {
      if(!sanitize(tn))
        return false;

      disp.submit<Command::ChangeElementName<Scenario::TimeSyncModel>>(*tn, new_name);
      return true;
    }
    else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
    {
      if(!sanitize(st))
        return false;

      disp.submit<Command::ChangeElementName<Scenario::StateModel>>(*st, new_name);
      return true;
    }
    else if(auto p = qobject_cast<Process::ProcessModel*>(sel))
    {
      if(new_name == p->metadata().getName())
        return false;
      if(new_name.isEmpty())
        new_name = QString("%1.0").arg(p->objectName());

      disp.submit<Command::ChangeElementName<Process::ProcessModel>>(*p, new_name);
      return true;
    }
  }
  return false;
}

QMimeData* ObjectItemModel::mimeData(const QModelIndexList& indexes) const
{
  if(indexes.size() != 1)
    return nullptr;

  auto p = (QObject*)indexes.front().internalPointer();
  if(!p)
    return nullptr;

  auto q = qobject_cast<Process::ProcessModel*>(p);
  if(!q)
    return nullptr;

  auto m = new QMimeData;
  m->setData(
      "score/object-item-model-index",
      score::marshall<DataStream>(Path<Process::ProcessModel>{*q}));
  // What a process dragged anywhere else carries: dropped on an interval it
  // moves there, on a scenario it moves to a new box
  {
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcess(r, *q);
    r.obj["Path"] = score::IDocument::path(*q);
    r.stream.EndObject();
    m->setData(score::mime::layerdata(), r.toByteArray());
  }
  return m;
}

bool ObjectItemModel::canDropMimeData(
    const QMimeData* data, Qt::DropAction action, int r, int column,
    const QModelIndex& parent) const
{
  if(!parent.isValid())
    return false;
  auto obj = score::unmarshall<Path<Process::ProcessModel>>(
      data->data("score/object-item-model-index"));
  auto other = obj.try_find(m_ctx);
  if(!other)
    return false;

  auto p = (QObject*)parent.internalPointer();
  // From another interval, onto this one or among its processes: moved here
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(p);
     itv && other->parent() != itv)
    return qobject_cast<Scenario::IntervalModel*>(other->parent()) != nullptr
           && data->hasFormat(score::mime::layerdata());
  if(r < 0)
    return false;

  auto row = std::size_t(r);
  Process::ProcessModel* the_proc{};
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(p))
  {
    if(row < itv->processes.size())
    {
      auto pb = itv->processes.map().m_order.begin();
      std::advance(pb, row);

      the_proc = *pb;
      // Row: the row before the process
      if(other == the_proc)
        return false;
    }
    else
    {
      return true;
    }
    return true;
  }
  else if(auto sta = qobject_cast<Scenario::StateModel*>(p))
  {
    if(other->parent() != sta)
      return false;

    if(row < sta->stateProcesses.size())
    {
      auto pb = sta->stateProcesses.map().m_order.begin();
      std::advance(pb, row);

      the_proc = *pb;
      // Row: the row before the process
      if(other == the_proc)
        return false;
    }
    else
    {
      return true;
    }
    return true;
  }
  else
  {
    the_proc = qobject_cast<Process::ProcessModel*>(p);

    if(!the_proc)
      return false;
    if(other == the_proc)
      return false;
    if(other->parent() != the_proc->parent())
      return false;
    return true;
  }

  return true;
}

bool ObjectItemModel::dropMimeData(
    const QMimeData* data, Qt::DropAction action, int r, int column,
    const QModelIndex& parent)
{
  using namespace Scenario::Command;
  if(!parent.isValid())
    return false;
  auto obj = score::unmarshall<Path<Process::ProcessModel>>(
      data->data("score/object-item-model-index"));
  auto other = obj.try_find(m_ctx);
  if(!other)
    return false;

  auto p = (QObject*)parent.internalPointer();
  // From another interval: as dropped on this one in the scenario
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(p);
     itv && other->parent() != itv)
    return qobject_cast<Scenario::IntervalModel*>(other->parent())
           && m_ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
               m_ctx, *itv, {}, *data);
  if(r < 0)
    return false;

  auto row = std::size_t(r);

  auto move_in_itv = [this, other](auto itv, std::size_t row) {
    if(other->parent() != itv)
      return false;

    if(row < itv->processes.size())
    {
      auto pb = itv->processes.map().m_order.begin();
      std::advance(pb, row);

      auto the_proc = *pb;
      // Row: the row before the process
      if(other == the_proc)
        return false;

      // put before row: row == 0 -> begin
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutProcessBefore{*itv, the_proc->id(), other->id()});
    }
    else if(row >= itv->processes.size())
    {
      // put at end
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutProcessBefore{*itv, {}, other->id()});
    }
    return true;
  };

  auto move_in_state = [this, other](auto sta, std::size_t row) {
    if(other->parent() != sta)
      return false;

    if(row < sta->stateProcesses.size())
    {
      auto pb = sta->stateProcesses.map().m_order.begin();
      std::advance(pb, row);

      auto the_proc = *pb;
      // Row: the row before the process
      if(other == the_proc)
        return false;

      // put before row: row == 0 -> begin
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutStateProcessBefore{*sta, the_proc->id(), other->id()});
    }
    else if(row >= sta->stateProcesses.size())
    {
      // put at end
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutStateProcessBefore{*sta, {}, other->id()});
    }
    return true;
  };

  if(auto itv = qobject_cast<Scenario::IntervalModel*>(p))
  {
    return move_in_itv(itv, row);
  }
  else if(auto sta = qobject_cast<Scenario::StateModel*>(p))
  {
    return move_in_state(sta, row);
  }
  else
  {
    auto the_proc = qobject_cast<Process::ProcessModel*>(p);

    if(!the_proc)
      return false;
    if(other == the_proc)
      return false;
    if(other->parent() != the_proc->parent())
      return false;

    if(auto itv = qobject_cast<Scenario::IntervalModel*>(the_proc->parent()))
    {
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutProcessBefore{*itv, the_proc->id(), other->id()});
    }
    else if(auto sta = qobject_cast<Scenario::StateModel*>(the_proc->parent()))
    {
      CommandDispatcher<> disp{m_ctx.dispatcher};
      disp.submit(new PutStateProcessBefore{*sta, the_proc->id(), other->id()});
    }
    return true;
  }
  return true;
}

Qt::DropActions ObjectItemModel::supportedDropActions() const
{
  return Qt::CopyAction | Qt::MoveAction | Qt::TargetMoveAction;
}

Qt::DropActions ObjectItemModel::supportedDragActions() const
{
  return Qt::CopyAction | Qt::MoveAction | Qt::TargetMoveAction;
}

SelectionStackWidget::SelectionStackWidget(
    score::SelectionStack& s, QWidget* parent, ObjectWidget* objects)
    : QWidget{parent}
    , m_stack{s}
    , m_selector{s, objects}
{
  m_prev = new score::ArrowButton{Qt::LeftArrow, this};
  m_prev->setEnabled(m_stack.canUnselect());
  score::setHelp(m_prev, tr("Previous selection."));

  m_label = new TextLabel{"History", this};
  score::setHelp(m_label, tr("Go back and forth in the selected items."));

  m_next = new score::ArrowButton{Qt::RightArrow, this};
  m_next->setEnabled(m_stack.canReselect());
  score::setHelp(m_next, tr("Next selection."));

  m_left = new score::ArrowButton{Qt::LeftArrow, this};
  m_left->setEnabled(m_selector.hasLeft());
  score::setHelp(m_left, tr("Select the item to the left."));

  m_right = new score::ArrowButton{Qt::RightArrow, this};
  m_right->setEnabled(m_selector.hasRight());
  score::setHelp(m_right, tr("Select the item to the right."));

  m_up = new score::ArrowButton{Qt::UpArrow, this};
  m_up->setEnabled(m_selector.hasUp());
  score::setHelp(m_up, tr("Select the item above."));

  m_down = new score::ArrowButton{Qt::DownArrow, this};
  m_down->setEnabled(m_selector.hasDown());
  score::setHelp(m_down, tr("Select the item below."));

  auto lay = new score::MarginLess<QHBoxLayout>{this};
  lay->setSizeConstraint(QLayout::SetMinimumSize);
  lay->addWidget(m_prev, 0, Qt::AlignVCenter);
  lay->addWidget(m_label);
  lay->addWidget(m_next, 0, Qt::AlignVCenter);
  lay->addStretch(8);
  lay->addWidget(m_left, 0, Qt::AlignVCenter);
  lay->addWidget(m_up, 0, Qt::AlignVCenter);
  lay->addWidget(m_down, 0, Qt::AlignVCenter);
  lay->addWidget(m_right, 0, Qt::AlignVCenter);
  setLayout(lay);

  connect(m_prev, &QToolButton::pressed, [&]() { m_stack.unselect(); });
  connect(m_next, &QToolButton::pressed, [&]() { m_stack.reselect(); });

  connect(m_left, &QToolButton::pressed, [&]() { m_selector.selectLeft(); });
  connect(m_right, &QToolButton::pressed, [&]() { m_selector.selectRight(); });
  connect(m_up, &QToolButton::pressed, [&]() { m_selector.selectUp(); });
  connect(m_down, &QToolButton::pressed, [&]() { m_selector.selectDown(); });

  const auto update = [this] {
    m_prev->setEnabled(m_stack.canUnselect());
    m_next->setEnabled(m_stack.canReselect());
    m_left->setEnabled(m_selector.hasLeft());
    m_right->setEnabled(m_selector.hasRight());
    m_up->setEnabled(m_selector.hasUp());
    m_down->setEnabled(m_selector.hasDown());
  };
  con(m_stack, &score::SelectionStack::currentSelectionChanged, this, update);
  con(objects->model, &ObjectItemModel::changed, this, update);
}

ObjectPanelDelegate::ObjectPanelDelegate(const score::GUIApplicationContext& ctx)
    : score::PanelDelegate{ctx}
    , m_widget{new SizePolicyWidget}
    , m_lay{new QVBoxLayout{m_widget}}
    , m_searchWidget{new SearchWidget{ctx}}
{
  // The search field joins the layout only while a document is open: parent
  // it now so that it is freed with the panel even if none ever is.
  m_searchWidget->setParent(m_widget);
  m_searchWidget->setVisible(false);

  m_widget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  m_widget->setMinimumHeight(100);
  m_widget->setSizeHint({250, 100});
  m_widget->setMinimumWidth(250);
  score::setHelp(m_widget, 
      QObject::tr("Shows the currently selected items.\n"
                  "They can be renamed by double-clicking.\n"
                  "More options are available on the right-click menu."));
}

QWidget* ObjectPanelDelegate::widget()
{
  return m_widget;
}

const score::PanelStatus& ObjectPanelDelegate::defaultPanelStatus() const
{
  static const score::PanelStatus status{
      true,
      false,
      Qt::RightDockWidgetArea,
      8,
      QObject::tr("Objects"),
      "objects",
      QObject::tr("Ctrl+Shift+O")};

  return status;
}

void ObjectPanelDelegate::on_modelChanged(
    score::MaybeDocument oldm, score::MaybeDocument newm)
{
  using namespace score;
  delete m_objects;
  m_objects = nullptr;

  delete m_stack;
  m_stack = nullptr;

  m_lay->removeWidget(m_searchWidget);

  if(newm)
  {
    m_objects = new ObjectWidget{*newm, m_widget};

    m_objects->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::MinimumExpanding);

    SelectionStack& stack = newm->selectionStack;
    m_stack = new SelectionStackWidget{stack, m_widget, m_objects};

    m_lay->addWidget(m_stack);
    m_lay->addWidget(m_searchWidget);
    m_lay->addWidget(m_objects);

    setNewSelection(stack.currentSelection());
  }
  m_searchWidget->setVisible(bool(newm));
}

void ObjectPanelDelegate::setNewSelection(const Selection& sel)
{
  if(m_objects)
  {
    m_objects->model.setSelected(sel.toList());
    m_objects->unfoldAll();
    m_objects->showSelection();
    if(const auto rows = m_objects->selectionModel()->selectedRows(); !rows.empty())
      m_objects->scrollTo(rows.front());

    m_objects->header()->resizeSection(1, QHeaderView::Stretch);
    m_objects->header()->resizeSection(0, QHeaderView::ResizeToContents);
    if(m_objects->header()->sectionSize(0) < 140)
      m_objects->header()->resizeSection(0, 140);
  }
}

ObjectWidget::ObjectWidget(const score::DocumentContext& ctx, QWidget* par)
    : QTreeView{par}
    , model{ctx, this}
    , m_ctx{ctx}
{
  setModel(&model);

  setAnimated(true);
  setAlternatingRowColors(true);
  setMidLineWidth(40);
  setUniformRowHeights(true);
  setWordWrap(false);
  setMouseTracking(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  header()->hide();

  connect(this, &QTreeView::collapsed, this, [this](const QModelIndex& idx) {
    m_folded.insert(idx.internalPointer());
  });
  connect(this, &QTreeView::expanded, this, [this](const QModelIndex& idx) {
    m_folded.erase(idx.internalPointer());
  });
  con(model, &QAbstractItemModel::modelAboutToBeReset, this,
      [this] { m_current = currentIndex().internalPointer(); });
  con(model, &ObjectItemModel::changed, this, &ObjectWidget::restoreState);
}

void ObjectWidget::unfoldAll()
{
  m_folded.clear();
  expandAll();
}

void ObjectWidget::showSelection()
{
  const auto cur_sel = m_ctx.selectionStack.currentSelection();
  QItemSelection toSelect, toDeselect;
  for(auto idx = model.index(0, 0, {}); idx.isValid(); idx = indexBelow(idx))
  {
    const auto ptr = static_cast<IdentifiedObjectAbstract*>(idx.internalPointer());
    (cur_sel.contains(ptr) ? toSelect : toDeselect)
        .append(QItemSelectionRange{idx, idx});
  }

  updatingSelection = true;
  selectionModel()->select(
      toSelect, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  selectionModel()->select(
      toDeselect, QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
  updatingSelection = false;
}

void ObjectWidget::restoreState()
{
  const auto folded = std::exchange(m_folded, {});
  expandAll();
  showSelection();

  QModelIndex current;
  std::vector<QModelIndex> toFold;
  for(auto idx = model.index(0, 0, {}); idx.isValid(); idx = indexBelow(idx))
  {
    if(idx.internalPointer() == m_current)
      current = idx;
    if(folded.contains(idx.internalPointer()))
      toFold.push_back(idx);
  }
  if(current.isValid())
    selectionModel()->setCurrentIndex(current, QItemSelectionModel::NoUpdate);

  setAnimated(false);
  for(const auto& idx : toFold | std::views::reverse)
    collapse(idx);
  setAnimated(true);
}

void ObjectWidget::selectionChanged(
    const QItemSelection& selected, const QItemSelection& deselected)
{
  if((selected.size() > 0 || deselected.size() > 0) && !updatingSelection)
  {
    score::SelectionDispatcher d{m_ctx.selectionStack};
    auto sel = this->selectedIndexes();
    if(!sel.empty())
    {
      auto obj = (IdentifiedObjectAbstract*)sel.at(0).internalPointer();
      d.select(Selection{obj});
    }
    else
    {
      d.deselect();
    }
  }
}

void ObjectWidget::contextMenuEvent(QContextMenuEvent* ev)
{
  auto point = ev->pos();
  auto index = indexAt(point);
  if(index.isValid())
  {
    const QPointer<QObject> ptr = (QObject*)index.internalPointer();
    if(!ptr)
      return;

    const QPointer<QMenu> m = new QMenu{this};
    m->addAction(tr("Copy remote control path"), [ptr] {
      std::string path;
      if(auto cst = qobject_cast<Scenario::IntervalModel*>(ptr))
      {
        if(auto lt = findComponent<LocalTree::Interval>(cst->components()))
          path = lt->node().get_device().get_name() + ":" + lt->node().osc_address();
      }
      else if(auto ev = qobject_cast<Scenario::EventModel*>(ptr))
      {
        if(auto lt = findComponent<LocalTree::Event>(ev->components()))
          path = lt->node().get_device().get_name() + ":" + lt->node().osc_address();
      }
      else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(ptr))
      {
        if(auto lt = findComponent<LocalTree::TimeSync>(tn->components()))
          path = lt->node().get_device().get_name() + ":" + lt->node().osc_address();
      }
      else if(auto st = qobject_cast<Scenario::StateModel*>(ptr))
      {
        if(auto lt = findComponent<LocalTree::State>(st->components()))
          path = lt->node().get_device().get_name() + ":" + lt->node().osc_address();
      }
      else if(auto p = qobject_cast<Process::ProcessModel*>(ptr))
      {
        if(auto lt = findComponent<LocalTree::ProcessComponent>(p->components()))
          path = lt->node().get_device().get_name() + ":" + lt->node().osc_address();
      }
      if(!path.empty())
      {
        auto& cb = *qApp->clipboard();
        cb.setText(QString::fromStdString(path));
      }
    });

    if(auto cst = qobject_cast<Scenario::IntervalModel*>(ptr))
    {
      auto addproc = new QAction{tr("Add process"), m};
      m->addAction(addproc);
      QPointer<Scenario::IntervalModel> itv = cst;
      connect(addproc, &QAction::triggered, this, [this, itv] {
        if(!itv)
          return;
        pickProcess(
            m_ctx.app, Process::ProcessFlags::SupportsTemporal,
            [ctx = &m_ctx, itv](const Library::PickedProcess& p) {
          if(!itv)
            return;
          addPickedProcessAndSelect(*ctx, new Command::AddProcessInNewSlot, *itv, p);
        });
      });
    }
    else if(auto state = qobject_cast<Scenario::StateModel*>(ptr))
    {
      auto addproc = new QAction{tr("Add process"), m};
      m->addAction(addproc);
      QPointer<Scenario::StateModel> st = state;
      connect(addproc, &QAction::triggered, this, [this, st] {
        if(!st)
          return;
        // A state takes no preset, but a process made from a file keeps it
        pickProcess(
            m_ctx.app, Process::ProcessFlags::SupportsState,
            [ctx = &m_ctx, st](const Library::PickedProcess& p) {
          if(!st)
            return;
          CommandDispatcher<> disp{ctx->commandStack};
          disp.submit<Scenario::Command::AddStateProcessToState>(*st, p.key, p.customData);
        }, Library::PickerOptions{{}, false});
      });
    }
    else if(auto proc = qobject_cast<Process::ProcessModel*>(ptr))
    {
      const QPointer<Process::ProcessModel> process = proc;
      if(qobject_cast<Scenario::StateModel*>(proc->parent()))
      {
        auto deleteact = new QAction{tr("Remove"), m};
        m->addAction(deleteact);
        connect(deleteact, &QAction::triggered, this, [this, process] {
          if(!process)
            return;
          auto state = qobject_cast<Scenario::StateModel*>(process->parent());
          if(!state)
            return;
          CommandDispatcher<> c{m_ctx.commandStack};
          c.submit<Scenario::Command::RemoveStateProcess>(*state, process->id());
        });
      }
      else if(qobject_cast<Scenario::IntervalModel*>(proc->parent()))
      {
        auto deleteact = new QAction{tr("Remove"), m};
        m->addAction(deleteact);
        connect(deleteact, &QAction::triggered, this, [this, process] {
          if(!process)
            return;
          Scenario::removeIntervalProcesses({process.data()}, score::RemovalLinks::Reconnect, m_ctx);
        });
        auto duplicate = new QAction{tr("Duplicate"), m};
        m->addAction(duplicate);
        connect(duplicate, &QAction::triggered, this, [this, process] {
          if(!process)
            return;
          if(auto itv = qobject_cast<Scenario::IntervalModel*>(process->parent()))
            Scenario::duplicateProcess(*itv, *process, m_ctx);
        });
      }

      // Add actions for potential offline processings applicable to the selected process
      auto& offline_actions = m_ctx.app.interfaces<Process::OfflineActionList>();
      if(auto matching = offline_actions.actionsForProcess(proc->concreteKey());
         !matching.empty())
      {
        m->addSeparator();

        auto offline_menu = m->addMenu(tr("Offline processing"));
        for(auto* offline_act : matching)
        {
          auto qact = offline_menu->addAction(offline_act->title());
          connect(
              qact, &QAction::triggered, this,
              [offline_act, process, &ctx = m_ctx] {
                if(process)
                  offline_act->apply(*process, ctx);
              },
              Qt::QueuedConnection);
        }
      }
    }

    m->exec(mapToGlobal(point));
    if(m)
      m->deleteLater();
  }
}

NeighbourSelector::NeighbourSelector(score::SelectionStack& s, ObjectWidget* objects)
    : m_stack{s}
    , m_objects{objects}
    , m_selectionDispatcher{s}
{
}

bool NeighbourSelector::hasLeft() const
{
  for(const auto& obj : m_stack.currentSelection())
  {
    if(qobject_cast<const IntervalModel*>(obj.data()))
    {
      // Interval always have previous state
      return true;
    }
    else if(auto state = qobject_cast<const StateModel*>(obj.data()))
    {
      if(state->previousInterval())
        return true;
    }
  }
  return false;
}

bool NeighbourSelector::hasRight() const
{
  for(const auto& obj : m_stack.currentSelection())
  {
    if(qobject_cast<const IntervalModel*>(obj.data()))
    {
      // Interval always have previous state
      return true;
    }
    else if(auto state = qobject_cast<const StateModel*>(obj.data()))
    {
      if(state->nextInterval())
        return true;
    }
  }
  return false;
}

bool NeighbourSelector::hasUp() const
{
  auto cur_idx = m_objects->selectionModel()->currentIndex();
  auto idx = m_objects->indexAbove(cur_idx);
  bool res = idx.isValid();
  return res;
}

bool NeighbourSelector::hasDown() const
{
  auto cur_idx = m_objects->selectionModel()->currentIndex();
  auto idx = m_objects->indexBelow(cur_idx);
  bool res = idx.isValid();
  return res;
}

void NeighbourSelector::selectRight()
{
  Selection sel{};

  for(const auto& obj : m_stack.currentSelection())
  {
    if(auto interval = qobject_cast<const IntervalModel*>(obj.data()))
    {
      // Interval always have previous state
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*interval);
      sel.append(scenar.state(interval->endState()));
    }
    else if(auto state = qobject_cast<const StateModel*>(obj.data()))
    {
      if(state->nextInterval())
      {
        Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*state);
        sel.append(scenar.interval(*state->nextInterval()));
      }
    }
  }

  if(!sel.empty())
    m_selectionDispatcher.select(sel);
}

void NeighbourSelector::selectLeft()
{
  Selection sel{};

  for(const auto& obj : m_stack.currentSelection())
  {
    if(auto interval = qobject_cast<const IntervalModel*>(obj.data()))
    {
      // Interval always have previous state
      Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*interval);
      sel.append(scenar.state(interval->startState()));
    }
    else if(auto state = qobject_cast<const StateModel*>(obj.data()))
    {
      if(state->previousInterval())
      {
        Scenario::ScenarioInterface& scenar = Scenario::parentScenario(*state);
        sel.append(scenar.interval(*state->previousInterval()));
      }
    }
  }

  if(!sel.empty())
    m_selectionDispatcher.select(sel);
}

void NeighbourSelector::selectUp()
{
  auto cur_idx = m_objects->selectionModel()->currentIndex();
  auto idx = m_objects->indexAbove(cur_idx);
  if(idx.isValid())
  {
    Selection sel{};
    sel.append((IdentifiedObjectAbstract*)idx.internalPointer());
    m_selectionDispatcher.select(sel);
  }
}

void NeighbourSelector::selectDown()
{
  auto cur_idx = m_objects->selectionModel()->currentIndex();
  auto idx = m_objects->indexBelow(cur_idx);
  if(idx.isValid())
  {
    Selection sel{};
    sel.append((IdentifiedObjectAbstract*)idx.internalPointer());
    m_selectionDispatcher.select(sel);
  }
}

}
