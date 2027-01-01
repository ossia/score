#include "Handle.hpp"

#include <State/OSSIASerializationImpl.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#if defined(SCORE_JS_HAS_CLIPS)
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif

#include <Scenario/Commands/Metadata/ChangeElementTags.hpp>
#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/detail/algorithms.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QQmlEngine>
#include <QUrl>

#include <wobjectimpl.h>

W_OBJECT_IMPL(JS::Handle)
W_OBJECT_IMPL(JS::DocumentEdits)

namespace JS
{
DocumentEdits& DocumentEdits::instance()
{
  static DocumentEdits self;
  return self;
}

score::ModelMetadata* metadataOf(const QObject* obj) noexcept
{
  return Scenario::Command::ChangeElementTags::metadataOf(obj);
}

namespace
{
std::optional<ObjectPath> pathInDocument(const score::Document& doc, const QObject* obj)
{
  try
  {
    auto full = ObjectPath::pathBetweenObjects(&doc.model(), obj);
    auto& v = full.vec();
    if(v.size() < 2)
      return std::nullopt;
    return ObjectPath{{v.begin() + 1, v.end()}};
  }
  catch(...)
  {
    return std::nullopt;
  }
}

Handle* own(Handle* h)
{
  if(h)
    QQmlEngine::setObjectOwnership(h, QQmlEngine::JavaScriptOwnership);
  return h;
}

QObject* handleOf(QObject* obj)
{
  return obj ? Handle::make(obj) : nullptr;
}

//! The scenario `obj` (an interval, a state, an event or a sync) is part of.
Scenario::ScenarioInterface* scenarioOf(const QObject* obj) noexcept
{
  return obj ? dynamic_cast<Scenario::ScenarioInterface*>(obj->parent()) : nullptr;
}

QVariantList handleList(const std::vector<QObject*>& objs)
{
  QVariantList res;
  res.reserve(objs.size());
  for(auto o : objs)
    if(auto h = handleOf(o))
      res.push_back(QVariant::fromValue(h));
  return res;
}

double msecs(const TimeVal& t) noexcept
{
  return t.infinite() ? -1. : t.msec();
}

template <typename Ports>
int indexOf(const Ports& ports, const Process::Port* p) noexcept
{
  for(int i = 0, n = std::ssize(ports); i < n; i++)
    if(ports[i] == p)
      return i;
  return -1;
}

//! How many ports before the index-th have its name.
template <typename Ports>
int occurrenceOf(const Ports& ports, int index) noexcept
{
  int n = 0;
  for(int i = 0; i < index; i++)
    if(ports[i]->name() == ports[index]->name())
      n++;
  return n;
}

// What a port name may not hold as is in a path.
constexpr auto portNameKept = " !$&'()*+,;=:@[]{}";
}

QString Handle::portSuffix(const PortRef& port)
{
  if(port.kind == Kind::Object)
    return {};
  auto str = port.kind == Kind::Inlet ? QStringLiteral("inlet") : QStringLiteral("outlet");
  if(port.name.isEmpty())
    return str + QLatin1Char('#') + QString::number(port.index);
  str += QLatin1Char(':')
         + QString::fromUtf8(QUrl::toPercentEncoding(port.name, portNameKept));
  if(port.occurrence > 0)
    str += QLatin1Char('#') + QString::number(port.occurrence);
  return str;
}

Handle::PortRef Handle::takePortSuffix(QString& path)
{
  PortRef res;
  const auto slash = path.lastIndexOf(QLatin1Char('/'));
  const auto last = QStringView{path}.mid(slash + 1);
  for(auto [prefix, kind] : {std::pair{QLatin1String("inlet"), Kind::Inlet},
                             std::pair{QLatin1String("outlet"), Kind::Outlet}})
  {
    if(!last.startsWith(prefix))
      continue;
    const auto rest = last.mid(prefix.size());
    if(rest.startsWith(QLatin1Char(':')))
    {
      auto name = rest.mid(1);
      if(const auto hash = name.lastIndexOf(QLatin1Char('#')); hash >= 0)
      {
        res.occurrence = name.mid(hash + 1).toInt();
        name = name.left(hash);
      }
      res.name = QUrl::fromPercentEncoding(name.toUtf8());
    }
    else if(rest.startsWith(QLatin1Char('#')))
    {
      res.index = rest.mid(1).toInt();
    }
    else
    {
      continue;
    }
    res.kind = kind;
    path.truncate(slash + 1);
    break;
  }
  return res;
}

Handle::Handle(
    score::Document& doc, ObjectPath path, Kind kind, QString portName, int portIndex,
    int portOccurrence)
    : m_doc{&doc}
    , m_path{std::move(path)}
    , m_portName{std::move(portName)}
    , m_portIndex{portIndex}
    , m_portOccurrence{std::max(portOccurrence, 0)}
    , m_kind{kind}
{
  connect(
      &doc.commandStack(), &score::CommandStack::indexChanged, this, [this] {
    onStackChanged();
    changed();
  });
  connect(
      &DocumentEdits::instance(), &DocumentEdits::edited, this,
      [this](score::Document* d) {
    if(d != m_doc)
      return;
    onEdited();
    changed();
  });
  connect(
      &DocumentEdits::instance(), &DocumentEdits::rolledBack, this,
      [this](score::Document* d, int64_t since) {
    if(d != m_doc)
      return;
    onRolledBack(since);
    changed();
  });
  resolve();
}

void Handle::watch(QObject* obj) const
{
  QObject::disconnect(m_watch);
  if(!obj)
    return;
  auto self = const_cast<Handle*>(this);
  m_watch = connect(obj, &QObject::destroyed, self, [self] {
    if(self->m_life != Life::Alive || !self->m_doc)
      return;
    self->m_life = Life::Dying;
    self->m_replaced = false;
    self->m_sizeAtDeath = self->m_doc->commandStack().undoable().size();
    self->m_editAtDeath = DocumentEdits::instance().count();
  });
}

void Handle::onStackChanged()
{
  if(!m_doc)
    return;
  const auto& stack = m_doc->commandStack();
  const auto& undoable = stack.undoable();
  const auto& redoable = stack.redoable();
  auto in = [&](const auto& cmds) {
    for(auto c : cmds)
      if(c == m_killer)
        return true;
    return false;
  };
  // What took the object away may have put it back since.
  if(m_life == Life::Dying)
    resolveObject();

  switch(m_life)
  {
    case Life::Dying:
      // A command pushed or redone is on top of the undo stack, one undone on
      // top of the redo stack.
      m_killedForward = undoable.size() > m_sizeAtDeath;
      m_killer = m_killedForward ? (undoable.empty() ? nullptr : undoable.top())
                                 : (redoable.empty() ? nullptr : redoable.top());
      m_life = m_killer ? Life::Dead : Life::Gone;
      break;
    case Life::Dead: {
      const bool revived = m_killedForward ? in(redoable) : in(undoable);
      if(revived)
      {
        m_life = Life::Alive;
        m_cache.clear();
        resolveObject();
      }
      else if(!in(undoable) && !in(redoable))
      {
        m_life = Life::Gone;
      }
      break;
    }
    case Life::Alive:
    case Life::Gone:
      break;
  }
  if(!m_lastName.isEmpty())
    resolve();
}

void Handle::onEdited()
{
  if(m_life == Life::Dying && !m_replaced)
    m_replaced = !resolveObject();
  if(!m_lastName.isEmpty())
    resolve();
}

void Handle::onRolledBack(int64_t since)
{
  // What removed it before is still applied.
  if(m_life != Life::Dying || m_editAtDeath <= since)
    return;
  m_replaced = false;
  // Either the rollback put the object back, or the object was made by what
  // was rolled back and no command will ever bring it back.
  if(!resolveObject())
    m_life = Life::Gone;
}

Handle::~Handle() = default;

Handle* Handle::make(QObject* obj)
{
  if(!obj)
    return nullptr;

  if(auto h = qobject_cast<Handle*>(obj))
  {
    if(!h->m_doc)
      return nullptr;
    auto copy = new Handle{*h->m_doc,     h->m_path,      h->m_kind,
                           h->m_portName, h->m_portIndex, h->m_portOccurrence};
    copy->m_userPort = h->m_userPort;
    copy->m_lastName = h->m_lastName;
    copy->m_lastOccurrence = h->m_lastOccurrence;
    if(h->m_life != Life::Alive)
    {
      copy->watch(nullptr);
      copy->m_cache.clear();
      copy->m_life = h->m_life;
      copy->m_replaced = h->m_replaced;
      copy->m_sizeAtDeath = h->m_sizeAtDeath;
      copy->m_editAtDeath = h->m_editAtDeath;
      copy->m_killer = h->m_killer;
      copy->m_killedForward = h->m_killedForward;
    }
    return own(copy);
  }

  auto doc = score::IDocument::try_documentFromObject(*obj);
  if(!doc)
    return nullptr;

  if(auto port = qobject_cast<Process::Port*>(obj))
  {
    if(auto proc = Process::parentProcess(port))
    {
      if(auto procPath = pathInDocument(*doc, proc))
      {
        if(auto inl = qobject_cast<Process::Inlet*>(port))
        {
          if(int idx = indexOf(proc->inlets(), inl); idx >= 0)
            return own(new Handle{
                *doc, *procPath, Kind::Inlet, port->name(), idx,
                occurrenceOf(proc->inlets(), idx)});
        }
        else if(auto outl = qobject_cast<Process::Outlet*>(port))
        {
          if(int idx = indexOf(proc->outlets(), outl); idx >= 0)
            return own(new Handle{
                *doc, *procPath, Kind::Outlet, port->name(), idx,
                occurrenceOf(proc->outlets(), idx)});
        }
      }
    }
  }

  if(auto path = pathInDocument(*doc, obj))
    return own(new Handle{*doc, std::move(*path)});
  return nullptr;
}

Handle* Handle::makePort(
    const Handle& process, Kind kind, QString name, int index, int occurrence)
{
  if(!process.m_doc || process.m_kind != Kind::Object)
    return nullptr;
  return own(new Handle{
      *process.m_doc, process.m_path, kind, std::move(name), index, occurrence});
}

namespace
{
//! The ports of a process, or of an interval (its audio outlet).
std::vector<Process::Port*> portsOf(QObject* obj, bool inlets)
{
  std::vector<Process::Port*> res;
  if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
  {
    if(inlets)
      res.assign(proc->inlets().begin(), proc->inlets().end());
    else
      res.assign(proc->outlets().begin(), proc->outlets().end());
  }
  else if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj); itv && !inlets && itv->outlet)
  {
    res.push_back(itv->outlet.get());
  }
  return res;
}

bool hasPorts(QObject* obj)
{
  return qobject_cast<Process::ProcessModel*>(obj)
         || qobject_cast<Scenario::IntervalModel*>(obj);
}
}

Process::Port* Handle::resolvePort(QObject& owner) const noexcept
{
  const auto ports = portsOf(&owner, m_kind == Kind::Inlet);
  const auto named = [&](const QString& name, int skip) -> Process::Port* {
    for(auto p : ports)
      if(p->name() == name && skip-- == 0)
        return p;
    return nullptr;
  };

  Process::Port* res = ossia::contains(ports, m_userPort.data()) ? m_userPort.data()
                                                                 : nullptr;
  if(!res && !m_lastName.isEmpty())
    res = named(m_lastName, m_lastOccurrence);
  if(!res)
  {
    if(!m_portName.isEmpty())
      res = named(m_portName, m_portOccurrence);
    else if(ossia::valid_index(m_portIndex, ports))
      res = ports[m_portIndex];
  }

  const auto proc = res ? qobject_cast<Process::ProcessModel*>(&owner) : nullptr;
  if(const auto own = proc ? proc->userPorts() : nullptr; own && own->contains(*res))
  {
    m_userPort = res;
    m_lastName = res->name();
    m_lastOccurrence = occurrenceOf(ports, int(ossia::find(ports, res) - ports.begin()));
  }
  return res;
}

Handle::PortRef Handle::portRef() const
{
  if(!m_lastName.isEmpty())
    return {m_kind, m_lastName, m_portIndex, m_lastOccurrence};
  return {m_kind, m_portName, m_portIndex, m_portOccurrence};
}

QObject* Handle::resolve() const noexcept
{
  auto obj = resolveObject();
  if(!obj || m_kind == Kind::Object)
    return obj;
  return hasPorts(obj) ? resolvePort(*obj) : nullptr;
}

QObject* Handle::resolveObject() const noexcept
{
  if(!m_doc)
    return nullptr;
  // While dying, an object found at the same place is the object put back.
  if(m_life != Life::Alive && (m_life != Life::Dying || m_replaced))
    return nullptr;

  // The cached object is still the one at this place if it is alive, still
  // has a parent and is still found under that parent with the same name.
  if(auto cur = m_cache.data())
  {
    auto id = qobject_cast<IdentifiedObjectAbstract*>(cur);
    if(id && cur->parent() && id->id_val() == m_path.vec().back().id()
       && cur->objectName() == m_path.vec().back().objectName())
      return cur;
  }

  m_cache.clear();
  if(m_path.vec().empty())
    return nullptr;

  QObject* obj = m_path.findObject(m_doc->context());
  if(!obj)
    return nullptr;

  m_life = Life::Alive;
  watch(obj);
  m_cache = obj;
  return obj;
}

bool Handle::alive() const noexcept
{
  return resolve() != nullptr;
}

QObject* Handle::object() const noexcept
{
  auto obj = resolve();
  if(obj)
    QQmlEngine::setObjectOwnership(obj, QQmlEngine::CppOwnership);
  return obj;
}

QString Handle::path() const
{
  return m_path.toString() + portSuffix(portRef());
}

QString Handle::type() const
{
  switch(m_kind)
  {
    case Kind::Inlet:
      return QStringLiteral("Inlet");
    case Kind::Outlet:
      return QStringLiteral("Outlet");
    default:
      break;
  }
  auto obj = resolve();
  if(!obj)
    return {};
  if(qobject_cast<Scenario::IntervalModel*>(obj))
    return QStringLiteral("Interval");
  if(qobject_cast<Scenario::StateModel*>(obj))
    return QStringLiteral("State");
  if(qobject_cast<Scenario::EventModel*>(obj))
    return QStringLiteral("Event");
  if(qobject_cast<Scenario::TimeSyncModel*>(obj))
    return QStringLiteral("Sync");
  if(qobject_cast<Scenario::CommentBlockModel*>(obj))
    return QStringLiteral("Comment");
  if(qobject_cast<Scenario::ProcessModel*>(obj))
    return QStringLiteral("Scenario");
#if defined(SCORE_JS_HAS_CLIPS)
  if(qobject_cast<Clips::Track::Model*>(obj))
    return QStringLiteral("Track");
  if(qobject_cast<Clips::TrackClip*>(obj))
    return QStringLiteral("Clip");
  if(qobject_cast<Clips::Launcher::Model*>(obj))
    return QStringLiteral("Launcher");
  if(qobject_cast<Clips::LauncherClip*>(obj))
    return QStringLiteral("LauncherClip");
#endif
  if(qobject_cast<Process::ProcessModel*>(obj))
    return QStringLiteral("Process");
  if(qobject_cast<Process::Inlet*>(obj))
    return QStringLiteral("Inlet");
  if(qobject_cast<Process::Outlet*>(obj))
    return QStringLiteral("Outlet");
  if(qobject_cast<Process::Cable*>(obj))
    return QStringLiteral("Cable");
  return QString::fromUtf8(obj->metaObject()->className());
}

QString Handle::processType() const
{
  auto proc = qobject_cast<Process::ProcessModel*>(resolve());
  if(!proc || !m_doc)
    return {};
  auto& factories = m_doc->context().app.interfaces<Process::ProcessFactoryList>();
  if(auto f = factories.get(proc->concreteKey()))
    return f->prettyName();
  return {};
}

int Handle::id() const
{
  if(auto obj = qobject_cast<IdentifiedObjectAbstract*>(resolve()))
    return obj->id_val();
  return -1;
}

QString Handle::name() const
{
  auto obj = resolve();
  if(auto port = qobject_cast<Process::Port*>(obj))
    return port->name();
  if(auto md = metadataOf(obj))
    return md->getName();
  return {};
}

QString Handle::label() const
{
  if(auto md = metadataOf(resolve()))
    return md->getLabel();
  return {};
}

QString Handle::comment() const
{
  if(auto md = metadataOf(resolve()))
    return md->getComment();
  return {};
}

QVariantMap Handle::tags() const
{
  if(auto md = metadataOf(resolve()))
    return md->getTags();
  return {};
}

QVariant Handle::tag(const QString& key) const
{
  return tags().value(key);
}

QObject* Handle::parentHandle() const
{
  auto obj = resolve();
  if(!obj)
    return nullptr;
  if(m_kind != Kind::Object)
    return process();
  auto p = obj->parent();
  if(!p || qobject_cast<score::DocumentModel*>(p))
    return nullptr;
  // The document's own model delegate is the root, not a parent of anything
  if(qobject_cast<score::DocumentModel*>(p->parent()))
    return nullptr;
  return handleOf(p);
}

QObject* Handle::process() const
{
  auto obj = resolve();
  if(!obj)
    return nullptr;
  if(m_kind != Kind::Object)
  {
    if(!m_doc)
      return nullptr;
    return own(new Handle{*m_doc, m_path});
  }
  if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
    return handleOf(proc);
  return handleOf(Process::parentProcess(obj));
}

QObject* Handle::interval() const
{
  auto obj = resolve();
  if(!obj)
    return nullptr;
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return handleOf(itv);
  return handleOf(Scenario::closestParentInterval(obj));
}

QVariantList Handle::processes() const
{
  QVariantList res;
  auto obj = resolve();
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
  {
    for(auto& p : itv->processes)
      res.push_back(QVariant::fromValue(handleOf(&p)));
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(obj))
  {
    for(auto& p : st->stateProcesses)
      res.push_back(QVariant::fromValue(handleOf(&p)));
  }
  else if(auto host = Process::asHost(obj))
  {
    for(auto& p : host->childProcesses())
      res.push_back(QVariant::fromValue(handleOf(&p)));
  }
  return res;
}

QVariantList Handle::childHandles() const
{
  QVariantList res;
  auto obj = resolve();
  if(!obj || m_kind != Kind::Object)
    return res;
  for(auto c : obj->children())
    if(qobject_cast<IdentifiedObjectAbstract*>(c) && metadataOf(c))
      res.push_back(QVariant::fromValue(handleOf(c)));
  return res;
}

QVariantList Handle::inlets() const
{
  QVariantList res;
  if(auto proc = qobject_cast<Process::ProcessModel*>(resolve()); proc && m_kind == Kind::Object)
  {
    const auto& ports = proc->inlets();
    for(int i = 0, n = std::ssize(ports); i < n; i++)
      res.push_back(QVariant::fromValue(static_cast<QObject*>(
          makePort(*this, Kind::Inlet, ports[i]->name(), i, occurrenceOf(ports, i)))));
  }
  return res;
}

QVariantList Handle::outlets() const
{
  QVariantList res;
  if(m_kind != Kind::Object)
    return res;
  const auto ports = portsOf(resolve(), false);
  for(int i = 0, n = std::ssize(ports); i < n; i++)
    res.push_back(QVariant::fromValue(static_cast<QObject*>(
        makePort(*this, Kind::Outlet, ports[i]->name(), i, occurrenceOf(ports, i)))));
  return res;
}

QObject* Handle::inlet(const QString& name) const
{
  if(m_kind != Kind::Object || name.isEmpty())
    return nullptr;
  for(auto p : portsOf(resolve(), true))
    if(p->name() == name)
      return makePort(*this, Kind::Inlet, name, -1);
  return nullptr;
}

QObject* Handle::inlet(int index) const
{
  auto proc = qobject_cast<Process::ProcessModel*>(resolve());
  if(m_kind != Kind::Object || !proc || index < 0 || index >= std::ssize(proc->inlets()))
    return nullptr;
  return makePort(*this, Kind::Inlet, {}, index);
}

QObject* Handle::outlet(const QString& name) const
{
  if(m_kind != Kind::Object || name.isEmpty())
    return nullptr;
  for(auto p : portsOf(resolve(), false))
    if(p->name() == name)
      return makePort(*this, Kind::Outlet, name, -1);
  return nullptr;
}

QObject* Handle::outlet(int index) const
{
  if(m_kind != Kind::Object || index < 0
     || index >= std::ssize(portsOf(resolve(), false)))
    return nullptr;
  return makePort(*this, Kind::Outlet, {}, index);
}

QObject* Handle::port(const QString& name) const
{
  auto proc = qobject_cast<Process::ProcessModel*>(resolve());
  if(m_kind != Kind::Object || !proc)
    return nullptr;
  for(auto p : proc->inlets())
    if(p->name() == name)
      return makePort(*this, Kind::Inlet, name, -1);
  for(auto p : proc->outlets())
    if(p->name() == name)
      return makePort(*this, Kind::Outlet, name, -1);
  return nullptr;
}

QVariant Handle::value() const
{
  auto obj = resolve();
  const ossia::value* v{};
  if(auto in = qobject_cast<Process::ControlInlet*>(obj))
    v = &in->value();
  else if(auto out = qobject_cast<Process::ControlOutlet*>(obj))
    v = &out->value();
  if(!v || !v->valid())
    return {};
  return v->apply(ossia::qt::ossia_to_qvariant{});
}

QVariantList Handle::cables() const
{
  QVariantList res;
  auto port = qobject_cast<Process::Port*>(resolve());
  if(!port || !m_doc)
    return res;
  for(const auto& path : port->cables())
    if(auto c = path.try_find(m_doc->context()))
      res.push_back(QVariant::fromValue(handleOf(c)));
  return res;
}

QObject* Handle::source() const
{
  auto c = qobject_cast<Process::Cable*>(resolve());
  if(!c || !m_doc)
    return nullptr;
  return handleOf(c->source().try_find(m_doc->context()));
}

QObject* Handle::sink() const
{
  auto c = qobject_cast<Process::Cable*>(resolve());
  if(!c || !m_doc)
    return nullptr;
  return handleOf(c->sink().try_find(m_doc->context()));
}

// Scenario graph

namespace
{
template <typename F>
auto withState(const QObject* obj, F&& f) -> decltype(f(
    std::declval<Scenario::StateModel&>(), std::declval<Scenario::ScenarioInterface&>()))
{
  auto st = qobject_cast<const Scenario::StateModel*>(obj);
  auto sc = scenarioOf(st);
  if(!st || !sc)
    return {};
  return f(const_cast<Scenario::StateModel&>(*st), *sc);
}
}

QObject* Handle::startState() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  return sc ? handleOf(&sc->state(itv->startState())) : nullptr;
}

QObject* Handle::endState() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  return sc ? handleOf(&sc->state(itv->endState())) : nullptr;
}

QObject* Handle::startEvent() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  return sc ? handleOf(&sc->event(sc->state(itv->startState()).eventId())) : nullptr;
}

QObject* Handle::endEvent() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  return sc ? handleOf(&sc->event(sc->state(itv->endState()).eventId())) : nullptr;
}

QObject* Handle::startSync() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  if(!sc)
    return nullptr;
  auto& ev = sc->event(sc->state(itv->startState()).eventId());
  return handleOf(&sc->timeSync(ev.timeSync()));
}

QObject* Handle::endSync() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  auto sc = scenarioOf(itv);
  if(!sc)
    return nullptr;
  auto& ev = sc->event(sc->state(itv->endState()).eventId());
  return handleOf(&sc->timeSync(ev.timeSync()));
}

QObject* Handle::previousInterval() const
{
  return withState(resolve(), [](Scenario::StateModel& st, Scenario::ScenarioInterface& sc) -> QObject* {
    if(auto id = st.previousInterval())
      return handleOf(&sc.interval(*id));
    return nullptr;
  });
}

QObject* Handle::nextInterval() const
{
  return withState(resolve(), [](Scenario::StateModel& st, Scenario::ScenarioInterface& sc) -> QObject* {
    if(auto id = st.nextInterval())
      return handleOf(&sc.interval(*id));
    return nullptr;
  });
}

QObject* Handle::event() const
{
  return withState(resolve(), [](Scenario::StateModel& st, Scenario::ScenarioInterface& sc) -> QObject* {
    return handleOf(&sc.event(st.eventId()));
  });
}

QObject* Handle::sync() const
{
  auto obj = resolve();
  auto sc = scenarioOf(obj);
  if(!sc)
    return nullptr;
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    return handleOf(&sc->timeSync(sc->event(st->eventId()).timeSync()));
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return handleOf(&sc->timeSync(ev->timeSync()));
  return nullptr;
}

QVariantList Handle::events() const
{
  auto ts = qobject_cast<Scenario::TimeSyncModel*>(resolve());
  auto sc = scenarioOf(ts);
  std::vector<QObject*> res;
  if(sc)
    for(auto& id : ts->events())
      res.push_back(&sc->event(id));
  return handleList(res);
}

QVariantList Handle::states() const
{
  auto ev = qobject_cast<Scenario::EventModel*>(resolve());
  auto sc = scenarioOf(ev);
  std::vector<QObject*> res;
  if(sc)
    for(auto& id : ev->states())
      res.push_back(&sc->state(id));
  return handleList(res);
}

namespace
{
//! The states of a state, an event or a sync.
std::vector<Scenario::StateModel*>
statesUnder(const QObject* obj, Scenario::ScenarioInterface& sc)
{
  std::vector<Scenario::StateModel*> res;
  auto addEvent = [&](const Scenario::EventModel& ev) {
    for(auto& id : ev.states())
      res.push_back(&sc.state(id));
  };
  if(auto st = qobject_cast<const Scenario::StateModel*>(obj))
    res.push_back(const_cast<Scenario::StateModel*>(st));
  else if(auto ev = qobject_cast<const Scenario::EventModel*>(obj))
    addEvent(*ev);
  else if(auto ts = qobject_cast<const Scenario::TimeSyncModel*>(obj))
    for(auto& id : ts->events())
      addEvent(sc.event(id));
  return res;
}
}

QVariantList Handle::nextIntervals() const
{
  auto obj = resolve();
  auto sc = scenarioOf(obj);
  std::vector<QObject*> res;
  if(sc)
    for(auto st : statesUnder(obj, *sc))
      if(auto id = st->nextInterval())
        res.push_back(&sc->interval(*id));
  return handleList(res);
}

QVariantList Handle::previousIntervals() const
{
  auto obj = resolve();
  auto sc = scenarioOf(obj);
  std::vector<QObject*> res;
  if(sc)
    for(auto st : statesUnder(obj, *sc))
      if(auto id = st->previousInterval())
        res.push_back(&sc->interval(*id));
  return handleList(res);
}

QVariantList Handle::intervals() const
{
  std::vector<QObject*> res;
  if(auto sc = qobject_cast<Scenario::ProcessModel*>(resolve()))
    for(auto& itv : sc->intervals)
      res.push_back(&itv);
  return handleList(res);
}

QVariantList Handle::syncs() const
{
  std::vector<QObject*> res;
  if(auto sc = qobject_cast<Scenario::ProcessModel*>(resolve()))
    for(auto& ts : sc->timeSyncs)
      res.push_back(&ts);
  return handleList(res);
}

bool Handle::graphal() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  return itv && itv->graphal();
}

bool Handle::startPoint() const
{
  auto ts = qobject_cast<Scenario::TimeSyncModel*>(resolve());
  return ts && ts->isStartPoint();
}

bool Handle::trigger() const
{
  auto ts = qobject_cast<Scenario::TimeSyncModel*>(resolve());
  return ts && ts->active();
}

bool Handle::triggerLatched() const
{
  auto ts = qobject_cast<Scenario::TimeSyncModel*>(resolve());
  return ts && ts->latchTrigger();
}

double Handle::date() const
{
  auto obj = resolve();
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return msecs(itv->date());
  if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
    return msecs(ts->date());
#if defined(SCORE_JS_HAS_CLIPS)
  if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
    return msecs(clip->start());
#endif
  auto sc = scenarioOf(obj);
  if(!sc)
    return 0.;
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    return msecs(sc->timeSync(sc->event(st->eventId()).timeSync()).date());
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return msecs(sc->timeSync(ev->timeSync()).date());
  return 0.;
}

double Handle::duration() const
{
  const auto obj = resolve();
#if defined(SCORE_JS_HAS_CLIPS)
  if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
    return msecs(clip->clip().settings().length);
  if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
    return msecs(clip->clip().settings().length);
#endif
  auto itv = qobject_cast<Scenario::IntervalModel*>(obj);
  return itv ? msecs(itv->duration.defaultDuration()) : 0.;
}

double Handle::minDuration() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  return itv ? msecs(itv->duration.minDuration()) : 0.;
}

double Handle::maxDuration() const
{
  auto itv = qobject_cast<Scenario::IntervalModel*>(resolve());
  return itv ? msecs(itv->duration.maxDuration()) : 0.;
}

double Handle::contentDuration() const
{
  auto obj = resolve();
  if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
    return msecs(proc->contentDuration());
  double res = 0.;
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    for(auto& proc : itv->processes)
      res = std::max(res, msecs(proc.contentDuration()));
  return res;
}

bool Handle::samePlace(const Handle& h) const noexcept
{
  if(h.m_doc != m_doc || h.m_kind != m_kind || h.m_path != m_path)
    return false;
  const auto a = portRef(), b = h.portRef();
  return a.name == b.name
         && (a.name.isEmpty() ? a.index == b.index : a.occurrence == b.occurrence);
}

bool Handle::equals(QObject* other) const
{
  if(!other)
    return false;
  if(auto h = qobject_cast<Handle*>(other))
  {
    if(h->m_doc != m_doc)
      return false;
    // Same place, and both alive or both dead: a dead handle is not the object
    // created at its place since.
    if(samePlace(*h))
      return (resolve() != nullptr) == (h->resolve() != nullptr);
    auto a = resolve();
    return a && a == h->resolve();
  }
  auto a = resolve();
  return a && a == other;
}

QString Handle::toString() const
{
  return QStringLiteral("Handle(%1%2)")
      .arg(path())
      .arg(alive() ? QString{} : QStringLiteral(", not alive"));
}
}
