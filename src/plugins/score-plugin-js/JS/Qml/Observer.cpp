#include "Observer.hpp"

#include <State/OSSIASerializationImpl.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#if defined(SCORE_JS_HAS_CLIPS)
#include <Clips/ClipModel.hpp>
#include <Clips/Launcher/LauncherClip.hpp>
#include <Clips/Track/TrackClip.hpp>
#endif

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/VariantToJs.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QChildEvent>
#include <QDebug>
#include <QJSEngine>

#include <wobjectimpl.h>

W_OBJECT_IMPL(JS::Observation)

namespace JS
{
namespace
{
struct Name
{
  const char* str;
  Observation::What what;
};
constexpr Name names[]{
    {"value", Observation::What::Value},
    {"name", Observation::What::Name},
    {"label", Observation::What::Label},
    {"comment", Observation::What::Comment},
    {"tags", Observation::What::Tags},
    {"processes", Observation::What::Processes},
    {"children", Observation::What::Children},
    {"ports", Observation::What::Ports},
    {"cables", Observation::What::Cables},
    {"executing", Observation::What::Executing},
    {"position", Observation::What::Position},
    {"date", Observation::What::Date},
    {"duration", Observation::What::Duration},
    {"waiting", Observation::What::Waiting},
    {"pending", Observation::What::Pending},
    {"runs", Observation::What::Runs},
    {"scene", Observation::What::Scene},
    {"triggered", Observation::What::Triggered},
    {"alive", Observation::What::Alive},
    {"undoIndex", Observation::What::UndoIndex},
    {"devices", Observation::What::Devices},
    {"playing", Observation::What::Playing},
};

bool isModelChild(const QObject* c) noexcept
{
  return qobject_cast<const IdentifiedObjectAbstract*>(c) && metadataOf(c);
}

QString pathKey(const QObject* obj)
{
  if(auto id = qobject_cast<const IdentifiedObjectAbstract*>(obj))
    return obj->objectName() + QLatin1Char('.') + QString::number(id->id_val());
  return {};
}

QStringList portKeys(const Process::ProcessModel& proc)
{
  QStringList res;
  for(auto p : proc.inlets())
    res.push_back(QStringLiteral("in:") + p->name());
  for(auto p : proc.outlets())
    res.push_back(QStringLiteral("out:") + p->name());
  return res;
}

//! An interval, or what a clip plays
Scenario::IntervalModel* playedBy(QObject* obj) noexcept
{
#if defined(SCORE_JS_HAS_CLIPS)
  if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
    return &clip->content();
  if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
    return &clip->content();
#endif
  return qobject_cast<Scenario::IntervalModel*>(obj);
}

std::vector<Process::Port*> allPorts(QObject* obj)
{
  std::vector<Process::Port*> res;
  if(auto port = qobject_cast<Process::Port*>(obj))
  {
    res.push_back(port);
  }
  else if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
  {
    for(auto p : proc->inlets())
      res.push_back(p);
    for(auto p : proc->outlets())
      res.push_back(p);
  }
  return res;
}
}

std::optional<Observation::What> Observation::parse(const QString& what) noexcept
{
  for(const auto& n : names)
    if(what == QLatin1String(n.str))
      return n.what;
  return std::nullopt;
}

bool Observation::isDocumentLevel(What w) noexcept
{
  return w == What::UndoIndex || w == What::Devices || w == What::Playing;
}

QString Observation::accepted()
{
  QStringList l;
  for(const auto& n : names)
    l.push_back(QString::fromLatin1(n.str));
  return l.join(QStringLiteral(", "));
}

Observation::Observation(
    QJSEngine& engine, score::Document& doc, const Handle* target, What what,
    QJSValue callback, QObject* parent, bool initial)
    : QObject{parent}
    , m_engine{&engine}
    , m_doc{&doc}
    , m_what{what}
    , m_callback{std::move(callback)}
{
  if(target)
  {
    // A copy of the target owned by this observation: the script may let its
    // own handle go.
    m_target = Handle::make(const_cast<Handle*>(target));
    if(m_target)
    {
      m_target->setParent(this);
      QJSEngine::setObjectOwnership(m_target, QJSEngine::CppOwnership);
    }
  }

  // Undo, redo and every new command: a target that went away may be back.
  connect(&doc.commandStack(), &score::CommandStack::indexChanged, this, [this] {
    if(!m_attached)
      schedule();
  });
  // The edits of an open macro, and a macro reverted, do not move the stack.
  const auto edited = [this](score::Document* d) {
    if(d == m_doc && !m_attached)
      schedule();
  };
  connect(&DocumentEdits::instance(), &DocumentEdits::edited, this, edited);
  connect(&DocumentEdits::instance(), &DocumentEdits::rolledBack, this, edited);

  attach();
  if(initial)
    schedule();
  else if(auto obj = m_target ? m_target->resolve() : nullptr; obj || !m_target)
    m_last = snapshot(obj);
}

Observation::~Observation()
{
  detach();
}

void Observation::dispose()
{
  if(m_disposed)
    return;
  m_disposed = true;
  detach();
  m_callback = QJSValue{};
  deleteLater();
}

void Observation::detach()
{
  for(auto& c : m_connections)
    QObject::disconnect(c);
  m_connections.clear();
  if(m_attached)
    m_attached->removeEventFilter(this);
  m_attached.clear();
}

void Observation::schedule()
{
  if(m_pending || m_disposed)
    return;
  m_pending = true;
  QMetaObject::invokeMethod(this, [this] { fire(); }, Qt::QueuedConnection);
}

void Observation::attach()
{
  detach();
  if(!m_doc)
    return;

  auto s = [this] { schedule(); };
  auto& cons = m_connections;

  if(isDocumentLevel(m_what))
  {
    auto& ctx = m_doc->context();
    switch(m_what)
    {
      case What::UndoIndex:
        cons.push_back(connect(
            &m_doc->commandStack(), &score::CommandStack::indexChanged, this, s));
        break;
      case What::Devices:
        if(auto plug = ctx.findPlugin<Explorer::DeviceDocumentPlugin>())
        {
          cons.push_back(connect(&plug->list(), &Device::DeviceList::deviceAdded, this, s));
          cons.push_back(
              connect(&plug->list(), &Device::DeviceList::deviceRemoved, this, s));
        }
        break;
      case What::Playing:
        if(auto plug = ctx.findPlugin<Execution::DocumentPlugin>())
        {
          cons.push_back(connect(plug, &Execution::DocumentPlugin::started, this, s));
          cons.push_back(connect(plug, &Execution::DocumentPlugin::finished, this, s));
          cons.push_back(connect(plug, &Execution::DocumentPlugin::cleared, this, s));
        }
        break;
      default:
        break;
    }
    // m_attached stays null: indexChanged must not try to re-attach these.
    m_attached = m_doc.data();
    return;
  }

  QObject* obj = m_target ? m_target->resolve() : nullptr;
  if(!obj)
    return;
  m_attached = obj;
  cons.push_back(connect(obj, &QObject::destroyed, this, [this] {
    m_attached.clear();
    schedule();
  }));

  auto md = metadataOf(obj);
  switch(m_what)
  {
    case What::Value:
      if(auto in = qobject_cast<Process::ControlInlet*>(obj))
        cons.push_back(connect(in, &Process::ControlInlet::valueChanged, this, s));
      else if(auto out = qobject_cast<Process::ControlOutlet*>(obj))
        cons.push_back(connect(out, &Process::ControlOutlet::valueChanged, this, s));
      break;
    case What::Name:
      if(auto port = qobject_cast<Process::Port*>(obj))
        cons.push_back(connect(port, &Process::Port::nameChanged, this, s));
      else if(md)
        cons.push_back(connect(md, &score::ModelMetadata::NameChanged, this, s));
      break;
    case What::Label:
      if(md)
        cons.push_back(connect(md, &score::ModelMetadata::LabelChanged, this, s));
      break;
    case What::Comment:
      if(md)
        cons.push_back(connect(md, &score::ModelMetadata::CommentChanged, this, s));
      break;
    case What::Tags:
      if(md)
        cons.push_back(connect(md, &score::ModelMetadata::TagsChanged, this, s));
      break;
    case What::Processes:
    case What::Children:
      obj->installEventFilter(this);
      break;
    case What::Ports:
      if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
      {
        cons.push_back(connect(proc, &Process::ProcessModel::inletsChanged, this, s));
        cons.push_back(connect(proc, &Process::ProcessModel::outletsChanged, this, s));
        cons.push_back(connect(proc, &Process::ProcessModel::controlAdded, this, s));
        cons.push_back(connect(proc, &Process::ProcessModel::controlRemoved, this, s));
        cons.push_back(
            connect(proc, &Process::ProcessModel::controlOutletAdded, this, s));
        cons.push_back(
            connect(proc, &Process::ProcessModel::controlOutletRemoved, this, s));
      }
      break;
    case What::Cables:
      for(auto port : allPorts(obj))
        cons.push_back(connect(port, &Process::Port::cablesChanged, this, s));
      if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
      {
        // The ports themselves may be rebuilt: follow the new ones.
        auto reattach = [this] {
          attach();
          schedule();
        };
        cons.push_back(connect(proc, &Process::ProcessModel::inletsChanged, this, reattach));
        cons.push_back(
            connect(proc, &Process::ProcessModel::outletsChanged, this, reattach));
      }
      break;
    case What::Executing:
      if(auto itv = playedBy(obj))
        cons.push_back(
            connect(itv, &Scenario::IntervalModel::executingChanged, this, s));
      else if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
      {
        cons.push_back(connect(proc, &Process::ProcessModel::startExecution, this, s));
        cons.push_back(connect(proc, &Process::ProcessModel::stopExecution, this, s));
      }
      break;
    case What::Position:
      if(auto itv = playedBy(obj))
        cons.push_back(connect(
            &itv->duration, &Scenario::IntervalDurations::positionChanged, this,
            s));
      break;
    case What::Date:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        cons.push_back(connect(itv, &Scenario::IntervalModel::dateChanged, this, s));
      else if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        cons.push_back(connect(ts, &Scenario::TimeSyncModel::dateChanged, this, s));
#if defined(SCORE_JS_HAS_CLIPS)
      else if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
        cons.push_back(connect(clip, &Clips::TrackClip::placementChanged, this, s));
#endif
      break;
    case What::Duration:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        cons.push_back(connect(
            &itv->duration, &Scenario::IntervalDurations::defaultDurationChanged, this,
            s));
#if defined(SCORE_JS_HAS_CLIPS)
      else if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
        cons.push_back(connect(clip, &Clips::TrackClip::placementChanged, this, s));
      else if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
        cons.push_back(connect(clip, &Clips::LauncherClip::placementChanged, this, s));
#endif
      break;
    case What::Waiting:
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
      {
        cons.push_back(connect(ts, &Scenario::TimeSyncModel::waitingChanged, this, s));
        cons.push_back(
            connect(ts, &Scenario::TimeSyncModel::awaitingTriggerChanged, this, s));
      }
      break;
    case What::Pending:
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        cons.push_back(
            connect(ts, &Scenario::TimeSyncModel::pendingTriggerChanged, this, s));
      break;
    case What::Runs:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        cons.push_back(connect(itv, &Scenario::IntervalModel::runCountChanged, this, s));
      break;
    case What::Scene:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
      {
        // It has the scenes of the nearest one with some, which can change
        for(QObject* p = itv; p; p = p->parent())
        {
          if(auto around = qobject_cast<Scenario::IntervalModel*>(p))
          {
            cons.push_back(connect(
                around, &Scenario::IntervalModel::sceneStatusChanged, this, s));
            cons.push_back(
                connect(around, &Scenario::IntervalModel::scenesChanged, this, s));
          }
        }
      }
      break;
    case What::Triggered:
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        cons.push_back(connect(ts, &Scenario::TimeSyncModel::fired, this, [this] {
          m_fired++;
          schedule();
        }));
      break;
    case What::Alive:
    default:
      break;
  }
  // One of them is for the end of the object
  m_follows = cons.size() > 1 || m_what == What::Alive || m_what == What::Processes
              || m_what == What::Children;
}

bool Observation::eventFilter(QObject* watched, QEvent* event)
{
  if(watched == m_attached
     && (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildRemoved))
    schedule();
  return false;
}

std::optional<QVariant> Observation::snapshot(QObject* obj) const
{
  if(isDocumentLevel(m_what))
  {
    if(!m_doc)
      return std::nullopt;
    auto& ctx = m_doc->context();
    switch(m_what)
    {
      case What::UndoIndex:
        return QVariant{m_doc->commandStack().currentIndex()};
      case What::Devices: {
        QStringList names;
        if(auto plug = ctx.findPlugin<Explorer::DeviceDocumentPlugin>())
          for(auto dev : plug->list().devices())
            names.push_back(dev->name());
        return QVariant{names};
      }
      case What::Playing: {
        auto plug = ctx.findPlugin<Execution::DocumentPlugin>();
        return QVariant{plug && plug->isPlaying()};
      }
      default:
        return std::nullopt;
    }
  }

  if(m_what == What::Alive)
    return QVariant{obj != nullptr};
  if(!obj)
    return std::nullopt;

  auto md = metadataOf(obj);
  switch(m_what)
  {
    case What::Value: {
      const ossia::value* v{};
      if(auto in = qobject_cast<Process::ControlInlet*>(obj))
        v = &in->value();
      else if(auto out = qobject_cast<Process::ControlOutlet*>(obj))
        v = &out->value();
      if(!v || !v->valid())
        return QVariant{};
      return v->apply(ossia::qt::ossia_to_qvariant{});
    }
    case What::Name:
      if(auto port = qobject_cast<Process::Port*>(obj))
        return QVariant{port->name()};
      return QVariant{md ? md->getName() : QString{}};
    case What::Label:
      return QVariant{md ? md->getLabel() : QString{}};
    case What::Comment:
      return QVariant{md ? md->getComment() : QString{}};
    case What::Tags:
      return QVariant{md ? md->getTags() : QVariantMap{}};
    case What::Processes:
    case What::Children: {
      QStringList keys;
      for(auto c : obj->children())
      {
        if(!isModelChild(c))
          continue;
        if(m_what == What::Processes && !qobject_cast<Process::ProcessModel*>(c))
          continue;
        keys.push_back(pathKey(c));
      }
      return QVariant{keys};
    }
    case What::Ports:
      if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
        return QVariant{portKeys(*proc)};
      return QVariant{QStringList{}};
    case What::Cables: {
      QStringList keys;
      for(auto port : allPorts(obj))
        for(const auto& c : port->cables())
          keys.push_back(c.unsafePath().toString());
      return QVariant{keys};
    }
    case What::Executing:
      if(auto itv = playedBy(obj))
        return QVariant{itv->executing()};
      if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
        return QVariant{proc->executing()};
      return QVariant{false};
    case What::Position:
      // The model keeps how far it played as a share of its nominal duration.
      if(auto itv = playedBy(obj))
        return QVariant{
            itv->duration.playPercentage() * itv->duration.defaultDuration().msec()};
      return QVariant{0.};
    case What::Date:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        return QVariant{itv->date().msec()};
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        return QVariant{ts->date().msec()};
#if defined(SCORE_JS_HAS_CLIPS)
      if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
        return QVariant{clip->start().msec()};
#endif
      return QVariant{0.};
    case What::Duration:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        return QVariant{itv->duration.defaultDuration().msec()};
#if defined(SCORE_JS_HAS_CLIPS)
      if(auto clip = qobject_cast<Clips::TrackClip*>(obj))
        return QVariant{clip->clip().settings().length.msec()};
      if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
        return QVariant{clip->clip().settings().length.msec()};
#endif
      return QVariant{0.};
    case What::Waiting:
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        return QVariant{ts->awaitingTrigger() || ts->waiting()};
      return QVariant{false};
    case What::Pending:
      if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
        return QVariant{ts->pendingTrigger()};
      return QVariant{false};
    case What::Runs:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        return QVariant{itv->runCount()};
      return QVariant{0};
    case What::Scene:
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
        if(auto src = Scenario::closestParentWithScenes(*itv))
          if(const auto& scene = src.interval->sceneStatus().current)
            return QVariant{src.settings->nameOf(*scene)};
      return QVariant{};
    case What::Triggered:
      // How many times the sync fired since the observation started.
      return QVariant{m_fired};
    default:
      return std::nullopt;
  }
}

QJSValue Observation::toJs(const QVariant& v) const
{
  auto& engine = *m_engine;
  auto obj = m_target ? m_target->resolve() : nullptr;

  auto handles = [&](auto&& range) {
    QVariantList l;
    for(QObject* o : range)
      if(auto h = Handle::make(o))
        l.push_back(QVariant::fromValue(static_cast<QObject*>(h)));
    return variantToJs(engine, l);
  };

  switch(m_what)
  {
    case What::Processes:
    case What::Children: {
      QList<QObject*> objs;
      if(obj)
        for(auto c : obj->children())
          if(isModelChild(c)
             && (m_what == What::Children || qobject_cast<Process::ProcessModel*>(c)))
            objs.push_back(c);
      return handles(objs);
    }
    case What::Ports: {
      auto res = engine.newObject();
      QList<QObject*> ins, outs;
      if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
      {
        for(auto p : proc->inlets())
          ins.push_back(p);
        for(auto p : proc->outlets())
          outs.push_back(p);
      }
      res.setProperty(QStringLiteral("inlets"), handles(ins));
      res.setProperty(QStringLiteral("outlets"), handles(outs));
      return res;
    }
    case What::Cables: {
      QList<QObject*> objs;
      if(m_doc)
        for(auto port : allPorts(obj))
          for(const auto& c : port->cables())
            if(auto cable = c.try_find(m_doc->context()))
              objs.push_back(cable);
      return handles(objs);
    }
    default:
      return variantToJs(engine, v);
  }
}

void Observation::fire()
{
  m_pending = false;
  if(m_disposed || !m_engine || !m_doc)
    return;

  if(!isDocumentLevel(m_what))
  {
    QObject* obj = m_target ? m_target->resolve() : nullptr;
    if(obj != m_attached.data())
      attach();
  }

  auto cur = snapshot(m_target ? m_target->resolve() : nullptr);
  // A target that does not resolve has nothing to report until it is back.
  if(!cur)
    return;
  if(m_last
     && (m_what == What::Tags ? score::sameTagValue(*m_last, *cur) : *m_last == *cur))
    return;
  const auto previous = std::exchange(m_last, cur);

  if(!m_callback.isCallable())
    return;

  // A copy: the callback may dispose this observation.
  auto cb = m_callback;
  const QPointer engine = qjsEngine(this);
  QJSValueList args{toJs(*cur)};
  if(m_what == What::Scene)
    args.push_back(toJs(previous.value_or(QVariant{})));
  auto res = cb.call(args);
  if(res.isError())
  {
    qWarning().noquote() << "Editor.observe: the callback threw:" << res.toString()
                         << "at line" << res.property("lineNumber").toInt();
    if(engine)
      DocumentEdits::instance().scriptFailed(engine);
  }
}
}
