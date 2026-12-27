#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementTags.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/Observer.hpp>
#include <JS/Qml/ParseOptions.hpp>
#include <JS/Qml/QmlObjects.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/model/path/ObjectPath.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QJsonValue>
#include <QQmlEngine>
#include <QThread>

#include <private/qqmlcontextdata_p.h>
#include <private/qv4engine_p.h>

namespace JS
{
QString describeObject(const QObject* obj)
{
  if(!obj)
    return QStringLiteral("null");
  if(auto port = qobject_cast<const Process::Port*>(obj))
    return QStringLiteral("%1 \"%2\"")
        .arg(
            qobject_cast<const Process::Inlet*>(port) ? QStringLiteral("inlet")
                                                      : QStringLiteral("outlet"),
            port->name());

  QString kind;
  if(qobject_cast<const Scenario::IntervalModel*>(obj))
    kind = QStringLiteral("interval");
  else if(qobject_cast<const Scenario::StateModel*>(obj))
    kind = QStringLiteral("state");
  else if(qobject_cast<const Scenario::EventModel*>(obj))
    kind = QStringLiteral("event");
  else if(qobject_cast<const Scenario::TimeSyncModel*>(obj))
    kind = QStringLiteral("sync");
  else if(qobject_cast<const Scenario::ProcessModel*>(obj))
    kind = QStringLiteral("scenario");
  else if(qobject_cast<const Process::ProcessModel*>(obj))
    kind = QStringLiteral("process");
  else if(qobject_cast<const Process::Cable*>(obj))
    kind = QStringLiteral("cable");
  else
    kind = QString::fromUtf8(obj->metaObject()->className());

  if(auto md = obj->findChild<score::ModelMetadata*>({}, Qt::FindDirectChildrenOnly))
    if(!md->getName().isEmpty())
      return QStringLiteral("%1 \"%2\"").arg(kind, md->getName());
  return kind;
}

namespace
{
QString describe(const QObject* obj)
{
  return describeObject(obj);
}

//! JSON-compatible: what a tag can hold and what the document can save.
QVariant normalizeTagValue(const QJSValue& v)
{
  return QJsonValue::fromVariant(v.toVariant()).toVariant();
}
}

void EditJsContext::raise(const QString& message) const
{
  auto engine = qjsEngine(this);
  if(engine && onGuiThread() && engine->thread() == QThread::currentThread()
     && engine->handle()->currentStackFrame)
    engine->throwError(QJSValue::GenericError, message);
  else
    qWarning().noquote() << message;
}

EditJsContext::Modes& EditJsContext::modes()
{
  auto ui = callingScriptUI();
  if(!ui)
    return m_modes;
  auto it = m_uiModes.find(ui);
  if(it == m_uiModes.end())
  {
    it = m_uiModes.try_emplace(ui).first;
    connect(ui, &QObject::destroyed, this, [this, ui] { m_uiModes.erase(ui); });
  }
  return it->second;
}

const EditJsContext::Modes& EditJsContext::modes() const
{
  static const Modes defaults;
  auto ui = callingScriptUI();
  if(!ui)
    return m_modes;
  auto it = m_uiModes.find(ui);
  return it != m_uiModes.end() ? it->second : defaults;
}

void EditJsContext::fail(const QString& message) const
{
  if(modes().strict)
    raise(message);
  else
    qWarning().noquote() << message;
}

void EditJsContext::unavailable(const char* function, const char* what) const
{
  raise(QStringLiteral("Editor.%1: this score has no %2")
            .arg(QLatin1String(function), QLatin1String(what)));
}

bool EditJsContext::checkOptions(
    const QJSValue& options, const char* function,
    std::initializer_list<const char*> keys) const
{
  const auto error = optionsError(options, keys);
  if(!error.isEmpty())
    raise(QStringLiteral("Editor.%1: %2").arg(QLatin1String(function), error));
  return error.isEmpty();
}

QObject* EditJsContext::ret(QObject* obj) const
{
  if(!obj || qobject_cast<Handle*>(obj) || !modes().handles)
    return obj;
  if(auto h = Handle::make(obj))
    return h;
  return obj;
}

QObject* EditJsContext::unwrap(QObject* obj) const
{
  if(!obj)
    return nullptr;

  score::Document* doc{};
  if(auto h = qobject_cast<Handle*>(obj))
  {
    doc = h->document();
    obj = h->resolve();
    if(!obj)
    {
      raise(QStringLiteral("Editor: the handle %1 no longer refers to anything")
                .arg(h->path()));
      return nullptr;
    }
  }
  else
  {
    doc = score::IDocument::try_documentFromObject(*obj);
  }

  if(doc && doc != currentDocument())
  {
    raise(QStringLiteral("Editor: %1 belongs to another document than the one this "
                         "script works on")
              .arg(describeObject(obj)));
    return nullptr;
  }
  return obj;
}

QObject* EditJsContext::callingContextObject() const
{
  auto engine = qjsEngine(this);
  if(!engine)
    return nullptr;
  const auto ctx = engine->handle()->callingQmlContext();
  for(auto d = ctx.data(); d; d = d->parent().data())
    if(auto obj = d->contextObject())
      return obj;
  return nullptr;
}

QObject* EditJsContext::callingScriptUI() const
{
  auto engine = qjsEngine(this);
  if(!engine)
    return nullptr;
  const auto ctx = engine->handle()->callingQmlContext();
  for(auto d = ctx.data(); d; d = d->parent().data())
    if(auto ui = qobject_cast<ScriptUI*>(d->contextObject()))
      return ui;
  return nullptr;
}

QObject* EditJsContext::handle(QJSValue v)
{
  auto doc = readCtx();
  if(!doc)
    return nullptr;

  if(v.isString())
  {
    auto str = v.toString();
    const auto port = Handle::takePortSuffix(str);
    auto path = ObjectPath::fromString(str);
    if(path.vec().empty())
    {
      raise(QStringLiteral("Editor.handle: \"%1\" is not a path").arg(v.toString()));
      return nullptr;
    }
    auto h = new Handle{doc->document, std::move(path), port.kind,
                        port.name,     port.index,      port.occurrence};
    QQmlEngine::setObjectOwnership(h, QQmlEngine::JavaScriptOwnership);
    if(!h->alive())
    {
      delete h;
      return nullptr;
    }
    return h;
  }

  auto obj = v.toQObject();
  if(!obj)
    return nullptr;
  auto h = Handle::make(obj);
  if(!h)
    raise(QStringLiteral("Editor.handle: %1 is not part of a document").arg(describe(obj)));
  return h;
}

QVariantList EditJsContext::findByTag(QString key)
{
  return findByTag(std::move(key), QJSValue{QJSValue::UndefinedValue});
}

QVariantList EditJsContext::findByTag(QString key, QJSValue value)
{
  if(!readArguments("findByTag", {}, {}, {&value}))
    return {};
  QVariantList res;
  auto doc = readCtx();
  if(!doc)
    return res;

  const bool any = value.isUndefined();
  const auto expected = any ? QVariant{} : normalizeTagValue(value);
  for(auto md : doc->document.model().findChildren<score::ModelMetadata*>())
  {
    const auto& tags = md->getTags();
    auto it = tags.constFind(key);
    if(it == tags.cend())
      continue;
    if(!any && !score::sameTagValue(*it, expected))
      continue;
    if(auto h = Handle::make(md->parent()))
      res.push_back(QVariant::fromValue(static_cast<QObject*>(h)));
  }
  return res;
}

QJSValue EditJsContext::observe(QString what, QJSValue callback)
{
  return observe(QJSValue{QJSValue::NullValue}, std::move(what), std::move(callback));
}

QJSValue EditJsContext::observe(QJSValue target, QString what, QJSValue callback)
{
  return observe(std::move(target), std::move(what), std::move(callback), QJSValue{});
}

QJSValue EditJsContext::observe(
    QJSValue target, QString what, QJSValue callback, QJSValue options)
{
  if(!readArguments("observe", {}, {}, {&options}))
    return {};
  const bool initial = options.isBool()
                           ? options.toBool()
                           : options.property(QStringLiteral("initial")).toBool();
  auto doc = readCtx();
  if(!doc || (!options.isBool() && !checkOptions(options, "observe", {"initial"})))
    return {};
  auto engine = qjsEngine(this);
  if(!engine)
    return {};

  const auto kind = Observation::parse(what);
  if(!kind)
  {
    raise(QStringLiteral("Editor.observe: unknown \"%1\", expected one of: %2")
             .arg(what, Observation::accepted()));
    return {};
  }
  if(!callback.isCallable())
  {
    raise(QStringLiteral("Editor.observe: the callback is not a function"));
    return {};
  }

  Handle* targetHandle{};
  std::unique_ptr<Handle> owned;
  if(!Observation::isDocumentLevel(*kind))
  {
    auto obj = target.toQObject();
    if(!obj)
    {
      raise(QStringLiteral("Editor.observe: \"%1\" needs an object or a handle").arg(what));
      return {};
    }
    targetHandle = qobject_cast<Handle*>(obj);
    if(!targetHandle)
    {
      owned.reset(Handle::make(obj));
      targetHandle = owned.get();
    }
    if(!targetHandle)
    {
      raise(QStringLiteral("Editor.observe: %1 is not part of a document")
               .arg(describe(obj)));
      return {};
    }
    if(!targetHandle->alive())
    {
      raise(QStringLiteral("Editor.observe: the handle %1 no longer refers to anything")
               .arg(targetHandle->path()));
      return {};
    }
  }
  else if(!target.isNull() && !target.isUndefined())
  {
    raise(QStringLiteral("Editor.observe: \"%1\" is observed on the document: pass null "
                        "as target, or call Editor.observe(\"%1\", callback)")
             .arg(what));
    return {};
  }

  auto obs = new Observation{
      *engine, doc->document, targetHandle, *kind, callback, this, initial};
  if(!obs->follows())
  {
    delete obs;
    raise(QStringLiteral("Editor.observe: %1 has no \"%2\"")
              .arg(describe(target.toQObject()), what));
    return {};
  }
  QJSEngine::setObjectOwnership(obs, QJSEngine::CppOwnership);

  // Gone with the script that asked for it: a ScriptUI closed or reloaded, a
  // delegate destroyed.
  if(auto owner = callingContextObject())
    connect(owner, &QObject::destroyed, obs, &Observation::dispose);

  auto make = engine->evaluate(QStringLiteral(
      "(function(o) { const f = function() { try { o.dispose(); } catch(e) { } };"
      " f.dispose = f; return f; })"));
  return make.call({engine->newQObject(obs)});
}

void EditJsContext::setTagsImpl(QObject* obj, QVariantMap tags, const char* function)
{
  auto doc = ctx();
  if(!doc)
    return;
  if(!obj)
  {
    raise(QStringLiteral("Editor.%1: expected an object or a handle, got null")
             .arg(QLatin1String(function)));
    return;
  }
  auto md = Scenario::Command::ChangeElementTags::metadataOf(obj);
  if(!md)
  {
    raise(QStringLiteral("Editor.%1: %2 cannot hold tags")
             .arg(QLatin1String(function), describe(obj)));
    return;
  }
  if(score::sameTagValue(md->getTags(), tags))
    return;

  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::ChangeElementTags{*obj, std::move(tags)});
}

void EditJsContext::setTag(QObject* obj, QString key, QJSValue value)
{
  if(!readArguments("setTag", {&obj}, {}, {&value}))
    return;
  obj = unwrap(obj);
  auto md = Scenario::Command::ChangeElementTags::metadataOf(obj);
  auto tags = md ? md->getTags() : QVariantMap{};
  if(value.isUndefined())
    tags.remove(key);
  else
    tags.insert(key, normalizeTagValue(value));
  setTagsImpl(obj, std::move(tags), "setTag");
}

void EditJsContext::setTags(QObject* obj, QJSValue tags)
{
  if(!readArguments("setTags", {&obj}, {}, {&tags}))
    return;
  obj = unwrap(obj);
  if(!tags.isObject() || tags.isArray())
  {
    raise(QStringLiteral("Editor.setTags: expected an object of tags"));
    return;
  }
  setTagsImpl(obj, normalizeTagValue(tags).toMap(), "setTags");
}

void EditJsContext::removeTag(QObject* obj, QString key)
{
  setTag(obj, std::move(key), QJSValue{QJSValue::UndefinedValue});
}

QVariantMap EditJsContext::tags(QObject* obj)
{
  obj = unwrap(obj);
  if(!readCtx())
    return {};
  if(auto md = Scenario::Command::ChangeElementTags::metadataOf(obj))
    return md->getTags();
  return {};
}

QVariant EditJsContext::tag(QObject* obj, QString key)
{
  return tags(obj).value(key);
}

bool EditJsContext::isPlaying()
{
  auto doc = readCtx();
  if(!doc)
    return false;
  auto plug = doc->findPlugin<Execution::DocumentPlugin>();
  return plug && plug->isPlaying();
}

QJSValue EditJsContext::whenStopped()
{
  auto doc = readCtx();
  auto engine = qjsEngine(this);
  if(!doc || !engine)
    return {};

  auto pair = engine
                  ->evaluate(QStringLiteral(
                      "(function() { let r; const p = new Promise(res => { r = res; });"
                      " return [p, r]; })"))
                  .call();
  auto promise = pair.property(0);
  auto resolve = pair.property(1);

  auto plug = doc->findPlugin<Execution::DocumentPlugin>();
  if(!plug || !plug->isPlaying())
  {
    resolve.call();
    return promise;
  }

  auto con = std::make_shared<QMetaObject::Connection>();
  *con = connect(plug, &Execution::DocumentPlugin::cleared, this, [plug, con, resolve] {
    if(plug->isPlaying())
      return;
    QObject::disconnect(*con);
    auto r = resolve;
    r.call();
  });
  return promise;
}
}
