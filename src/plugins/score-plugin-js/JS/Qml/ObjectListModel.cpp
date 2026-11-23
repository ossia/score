#include "ObjectListModel.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <JS/Qml/Handle.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QQmlEngine>
#include <QQmlInfo>
#include <QTimer>

#include <wobjectimpl.h>

#include <algorithm>

W_OBJECT_IMPL(JS::ObjectListModel)

namespace JS
{
namespace
{
enum Roles
{
  ObjectRole = Qt::UserRole + 1,
  NameRole,
  TagsRole,
  DateRole,
  DurationRole,
  YRole,
  IdRole
};

double dateOf(QObject* obj)
{
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return itv->date().msec();
  if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
    return ts->date().msec();
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return ev->date().msec();
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    if(auto sc = qobject_cast<Scenario::ProcessModel*>(st->parent()))
      if(auto ev = sc->events.find(st->eventId()); ev != sc->events.end())
        return ev->date().msec();
  return 0.;
}

double durationOf(QObject* obj)
{
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return itv->duration.defaultDuration().msec();
  if(auto p = qobject_cast<Process::ProcessModel*>(obj))
    return p->duration().msec();
  return 0.;
}

double yOf(QObject* obj)
{
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return itv->heightPercentage();
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    return st->heightPercentage();
  if(auto p = qobject_cast<Process::ProcessModel*>(obj))
    return p->position().y();
  return 0.;
}
}

struct ObjectListModel::Watcher
{
  QPointer<score::Document> document;
};

ObjectListModel::ObjectListModel(QObject* parent)
    : QAbstractListModel{parent}
    , m_watcher{std::make_unique<Watcher>()}
{
}

ObjectListModel::~ObjectListModel()
{
  for(auto& c : m_connections)
    QObject::disconnect(c);
}

void ObjectListModel::classBegin() { }

void ObjectListModel::componentComplete()
{
  m_complete = true;
  refresh();
}

void ObjectListModel::setTarget(const QJSValue& t)
{
  if(t.strictlyEquals(m_target))
    return;
  // A binding on a property of a handle gives a new handle of the same place
  // each time it is evaluated, which is after every edit.
  auto before = qobject_cast<Handle*>(m_target.toQObject());
  auto after = qobject_cast<Handle*>(t.toQObject());
  if(before && after && before->samePlace(*after))
  {
    m_target = t;
    return;
  }
  m_target = t;
  targetChanged();
  schedule();
}

void ObjectListModel::setType(const QString& t)
{
  if(t == m_type)
    return;
  m_type = t;
  static constexpr QLatin1String types[]{
      QLatin1String{"Interval"}, QLatin1String{"Sync"}, QLatin1String{"Event"},
      QLatin1String{"State"}, QLatin1String{"Process"}};
  if(!t.isEmpty() && !ossia::contains(types, t))
    qmlWarning(this) << "unknown type \"" << t
                     << "\", expected Interval, Sync, Event, State or Process";
  typeChanged();
  schedule();
}

void ObjectListModel::setTag(const QString& t)
{
  if(t == m_tag)
    return;
  m_tag = t;
  tagChanged();
  schedule();
}

void ObjectListModel::setSortBy(const QString& t)
{
  if(t == m_sortBy)
    return;
  m_sortBy = t;
  sortByChanged();
  schedule();
}

void ObjectListModel::schedule()
{
  if(!m_complete || std::exchange(m_scheduled, true))
    return;
  QTimer::singleShot(0, this, [this] { refresh(); });
}

QObject* ObjectListModel::resolveTarget() const
{
  auto obj = m_target.toQObject();
  if(auto h = qobject_cast<Handle*>(obj))
    return h->resolve();
  return obj;
}

void ObjectListModel::rewatch()
{
  auto obj = resolveTarget();
  auto doc = obj ? score::IDocument::try_documentFromObject(*obj) : nullptr;
  // A handle knows its document while what it names is gone: the list
  // follows it back after an undo.
  if(!doc)
    if(auto h = qobject_cast<Handle*>(m_target.toQObject()))
      doc = h->document();
  if(doc == m_watcher->document.data())
    return;
  for(auto& c : m_connections)
    QObject::disconnect(c);
  m_connections.clear();
  m_watcher->document = doc;
  // Every edit, undo and redo goes through the command stack.
  if(doc)
  {
    m_connections.push_back(connect(
        &doc->commandStack(), &score::CommandStack::indexChanged, this,
        [this] { schedule(); }));
    // Except those of a macro that is open or was reverted.
    const auto edited = [this](score::Document* d) {
      if(d == m_watcher->document)
        schedule();
    };
    auto& edits = DocumentEdits::instance();
    m_connections.push_back(connect(&edits, &DocumentEdits::edited, this, edited));
    m_connections.push_back(connect(&edits, &DocumentEdits::rolledBack, this, edited));
  }
}

std::vector<QObject*> ObjectListModel::compute() const
{
  std::vector<QObject*> res;
  auto obj = resolveTarget();
  if(!obj)
    return res;

  auto collect = [&](auto& map) {
    for(auto& o : map)
      res.push_back(&o);
  };
  if(auto sc = qobject_cast<Scenario::ProcessModel*>(obj))
  {
    if(m_type == QLatin1String("Interval"))
      collect(sc->intervals);
    else if(m_type == QLatin1String("Sync"))
      collect(sc->timeSyncs);
    else if(m_type == QLatin1String("Event"))
      collect(sc->events);
    else if(m_type == QLatin1String("State"))
      collect(sc->states);
  }
  else if(m_type == QLatin1String("Process"))
  {
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
      collect(itv->processes);
    else if(auto host = Process::asHost(obj))
      collect(host->childProcesses());
  }

  if(!m_tag.isEmpty())
    std::erase_if(res, [&](QObject* o) {
      auto md = metadataOf(o);
      return !md || !md->getTags().contains(m_tag);
    });

  // Each key is read once: a name is a child lookup, a date may be two.
  auto sortBy = [&](auto key) {
    using Key = decltype(key(res.front()));
    std::vector<std::pair<Key, QObject*>> keyed;
    keyed.reserve(res.size());
    for(auto o : res)
      keyed.emplace_back(key(o), o);
    std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) {
      return a.first < b.first;
    });
    for(std::size_t i = 0; i < res.size(); i++)
      res[i] = keyed[i].second;
  };
  if(res.size() < 2)
    return res;
  if(m_sortBy == QLatin1String("date"))
    sortBy(dateOf);
  else if(m_sortBy == QLatin1String("y"))
    sortBy(yOf);
  else if(m_sortBy == QLatin1String("name"))
    sortBy([](QObject* o) {
      auto md = metadataOf(o);
      return md ? md->getName() : QString{};
    });
  return res;
}

void ObjectListModel::watch(QObject* obj)
{
  // Not every removal is a command of the undo stack: a drag that is
  // cancelled takes back what it did without one.
  if(obj)
    connect(obj, &QObject::destroyed, this, [this] { schedule(); });
}

QList<int> ObjectListModel::update(Row& row)
{
  QList<int> roles;
  auto o = row.object.data();
  if(!o)
    return roles;
  auto set = [&](auto& cached, auto&& current, std::initializer_list<int> r) {
    if(cached == current)
      return;
    cached = std::forward<decltype(current)>(current);
    roles.append(r);
  };
  auto md = metadataOf(o);
  set(row.name, md ? md->getName() : QString{}, {Qt::DisplayRole, NameRole});
  if(auto tags = md ? md->getTags() : QVariantMap{}; !score::sameTagValue(row.tags, tags))
  {
    row.tags = std::move(tags);
    roles.append(TagsRole);
  }
  set(row.date, dateOf(o), {DateRole});
  set(row.duration, durationOf(o), {DurationRole});
  set(row.y, yOf(o), {YRole});
  return roles;
}

void ObjectListModel::refresh()
{
  m_scheduled = false;
  rewatch();

  // A row follows its object when a command took it away and put it back.
  for(auto& row : m_rows)
  {
    if(auto h = qobject_cast<Handle*>(row.handle); h && !row.object)
    {
      row.object = h->resolve();
      watch(row.object);
    }
  }

  const auto next = compute();
  const ossia::hash_set<QObject*> kept(next.begin(), next.end());
  const int before = count();

  // Rows whose object is gone or filtered out leave, from the end.
  for(int i = int(m_rows.size()) - 1; i >= 0; i--)
  {
    auto o = m_rows[i].object.data();
    if(!o || !kept.contains(o))
    {
      beginRemoveRows({}, i, i);
      delete m_rows[i].handle;
      m_rows.erase(m_rows.begin() + i);
      endRemoveRows();
    }
  }

  // Then each position takes its object: moved if it was there, else new.
  for(int i = 0; i < int(next.size()); i++)
  {
    if(i < int(m_rows.size()) && m_rows[i].object == next[i])
      continue;
    auto it = std::find_if(m_rows.begin() + i, m_rows.end(), [&](const Row& r) {
      return r.object == next[i];
    });
    if(it != m_rows.end())
    {
      const int from = int(it - m_rows.begin());
      beginMoveRows({}, from, from, {}, i);
      auto row = std::move(*it);
      m_rows.erase(it);
      m_rows.insert(m_rows.begin() + i, std::move(row));
      endMoveRows();
    }
    else
    {
      beginInsertRows({}, i, i);
      Row row{next[i], Handle::make(next[i])};
      if(row.handle)
      {
        // Held by the row, not by the scripts that read it.
        QQmlEngine::setObjectOwnership(row.handle, QQmlEngine::CppOwnership);
        row.handle->setParent(this);
      }
      update(row);
      watch(next[i]);
      m_rows.insert(m_rows.begin() + i, std::move(row));
      endInsertRows();
    }
  }

  // Only the rows that show something else than they did are told.
  for(int i = 0; i < int(m_rows.size()); i++)
    if(const auto roles = update(m_rows[i]); !roles.isEmpty())
      dataChanged(index(i), index(i), roles);
  if(before != count())
    countChanged();
}

int ObjectListModel::rowCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant ObjectListModel::data(const QModelIndex& index, int role) const
{
  if(!index.isValid() || index.row() >= int(m_rows.size()))
    return {};
  auto& row = m_rows[index.row()];
  auto o = row.object.data();
  if(!o)
    return {};
  switch(role)
  {
    case ObjectRole:
      return QVariant::fromValue(row.handle);
    case Qt::DisplayRole:
    case NameRole:
      if(auto md = metadataOf(o))
        return md->getName();
      return {};
    case TagsRole:
      if(auto md = metadataOf(o))
        return md->getTags();
      return QVariantMap{};
    case DateRole:
      return dateOf(o);
    case DurationRole:
      return durationOf(o);
    case YRole:
      return yOf(o);
    case IdRole:
      if(auto id = qobject_cast<IdentifiedObjectAbstract*>(o))
        return id->id_val();
      return -1;
  }
  return {};
}

QHash<int, QByteArray> ObjectListModel::roleNames() const
{
  return {
      {ObjectRole, "object"},  {NameRole, "name"}, {TagsRole, "tags"},
      {DateRole, "date"},      {DurationRole, "duration"},
      {YRole, "y"},            {IdRole, "objectId"}};
}

QObject* ObjectListModel::get(int row) const
{
  if(row < 0 || row >= int(m_rows.size()))
    return nullptr;
  return m_rows[row].handle;
}
}
