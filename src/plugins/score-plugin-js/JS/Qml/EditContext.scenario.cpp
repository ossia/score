#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Process/ProcessHost.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Event/SplitEvent.hpp>
#include <Scenario/Commands/TimeSync/SplitTimeSync.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Metadata/ChangeElementComments.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/TimeSync/AddTrigger.hpp>
#include <Scenario/Commands/TimeSync/RemoveTrigger.hpp>
#include <Scenario/Commands/TimeSync/SetAutoTrigger.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Commands/Metadata/ChangeElementTags.hpp>
#include <Scenario/Commands/TimeSync/SetTrigger.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>

#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableReference.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Scenario/Commands/State/RebindReference.hpp>
#include <Scenario/Commands/State/RemoveStateProcess.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/NodeLayout.hpp>
#include <Scenario/Document/ScenarioDocument/CentralNodalDisplay.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <JS/ApplicationPlugin.hpp>

#include <core/document/Document.hpp>

#include <QJsonArray>
#include <JS/Commands/ScriptCommand.hpp>
#include <JS/Commands/ScriptMacro.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/ParseDuration.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMap.hpp>

#include <ossia/dataflow/texture_port.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QDebug>
#include <QJsonDocument>

#include <QMetaType>
#include <QSize>
#include <QTime>
#include <QTimer>

#include <private/qv4engine_p.h>

#include <cmath>
#include <limits>
#include <iterator>
#include <optional>
namespace JS
{

template <typename From>
static void registerRenderSizeConverter()
{
  using To = std::optional<QSize>;
  if(QMetaType::hasRegisteredConverterFunction<From, To>())
    return;
  QMetaType::registerConverter<From, To>([](const From& sz) -> To {
    const QSize s = QSizeF(sz).toSize();
    if(s.isEmpty())
      return std::nullopt;
    return s;
  });
}

// A texture inlet's format is a std::optional<ossia::texture_format>, which
// a script value cannot reach by itself: `port.textureFormat = 7` (or
// "RGBA16F") is converted here. A negative number, an empty string or "Auto"
// clears it.
static std::optional<ossia::texture_format> textureFormatFromInt(int v)
{
  if(v < 0 || v > ossia::texture_format::D32F)
    return std::nullopt;
  return ossia::texture_format(v);
}

static std::optional<ossia::texture_format> textureFormatFromName(const QString& name)
{
  using enum ossia::texture_format;
  static constexpr std::pair<const char*, ossia::texture_format> names[]{
      {"RGBA8", RGBA8},     {"BGRA8", BGRA8},     {"R8", R8},
      {"RG8", RG8},         {"R16", R16},         {"RG16", RG16},
      {"RED_OR_ALPHA8", RED_OR_ALPHA8},           {"RGBA16F", RGBA16F},
      {"RGBA32F", RGBA32F}, {"R16F", R16F},       {"R32F", R32F},
      {"RGB10A2", RGB10A2}, {"D16", D16},         {"D24", D24},
      {"D24S8", D24S8},     {"D32F", D32F}};
  for(const auto& [n, fmt] : names)
    if(name.compare(QLatin1String(n), Qt::CaseInsensitive) == 0)
      return fmt;
  if(!name.isEmpty() && name.compare(QLatin1String("Auto"), Qt::CaseInsensitive) != 0)
    qWarning() << "Score: unknown texture format" << name;
  return std::nullopt;
}

template <typename From, typename F>
static void registerTextureFormatConverter(F f)
{
  using To = std::optional<ossia::texture_format>;
  if(QMetaType::hasRegisteredConverterFunction<From, To>())
    return;
  QMetaType::registerConverter<From, To>(f);
}

EditJsContext::EditJsContext()
{
  registerRenderSizeConverter<QSize>();
  registerRenderSizeConverter<QSizeF>();
  registerTextureFormatConverter<int>(textureFormatFromInt);
  registerTextureFormatConverter<double>(
      [](double v) { return textureFormatFromInt(int(v)); });
  registerTextureFormatConverter<QString>(textureFormatFromName);

  connect(
      &DocumentEdits::instance(), &DocumentEdits::closing, this,
      [this](score::Document* doc) {
    if(!m_macro || m_macroDocument != doc)
      return;
    if(m_macroOpen)
      qWarning() << "Editor: the document was closed with a macro open on it";
    // Nothing to undo in a document that goes away, and nothing to commit to.
    m_macro->discard();
    m_macro.reset();
    m_macroOpen = false;
    m_macroKept = false;
    m_macroDocument = nullptr;
  });
}

EditJsContext::~EditJsContext() { }

void EditJsContext::startMacro()
{
  startMacro(QString{}, QJSValue{});
}

void EditJsContext::startMacro(QString name)
{
  startMacro(std::move(name), QJSValue{});
}

void EditJsContext::startMacro(QString name, QJSValue options)
{
  auto doc = ctx();
  if(!doc)
    return;
  if(m_macro && !m_macroOpen)
  {
    raise(QStringLiteral("Editor.startMacro: an edit is being made"));
    return;
  }
  if(m_macro)
  {
    qWarning() << "Editor.startMacro: a macro was open already, what it had applied was"
               << "rolled back";
    rollbackMacro();
  }

  openMacro(std::move(name), *doc);
  m_macroKept = options.property(QStringLiteral("keep")).toBool();
  if(!m_macroKept)
  {
    QMetaObject::invokeMethod(this, [this, serial = m_macroSerial] {
      closeForgottenMacro(serial);
    }, Qt::QueuedConnection);
  }
}

void EditJsContext::openMacro(QString name, const score::DocumentContext& doc)
{
  // An edit in progress was applied before the macro: it is a step before it.
  doc.dispatcher.commit();
  m_macro = std::make_unique<Macro>(new ScriptMacro{std::move(name)}, doc);
  m_macroDocument = &doc.document;
  m_macroOpen = true;
  m_macroKept = false;
  ++m_macroSerial;
}

void EditJsContext::rollbackMacro()
{
  if(!m_macro)
    return;
  auto doc = m_macroDocument;
  m_macro.reset();
  m_macroOpen = false;
  m_macroKept = false;
  m_macroDocument = nullptr;
  // The undo stack did not move: handles, lists and observers hear it here.
  if(doc)
    DocumentEdits::instance().rolledBack(doc);
}

void EditJsContext::closeForgottenMacro(int serial)
{
  if(!m_macro || !m_macroOpen || m_macroKept || serial != m_macroSerial)
    return;

  // The script that opened it is still running, in an event loop of its own
  // (a dialog): it may end its macro yet.
  if(auto engine = qjsEngine(this); engine && engine->handle()->currentStackFrame)
  {
    QTimer::singleShot(20, this, [this, serial] { closeForgottenMacro(serial); });
    return;
  }

  qWarning() << "Editor.startMacro: the macro was left open by the script that opened"
             << "it and was rolled back. End it with endMacro(), use withMacro(), or"
             << "keep it across events with startMacro(name, {keep: true})";
  rollbackMacro();
}

bool EditJsContext::inMacro(const score::DocumentContext& doc) const noexcept
{
  return m_macro && m_macroDocument == &doc.document;
}

void EditJsContext::withMacro(QJSValue fn)
{
  withMacro(QString{}, std::move(fn));
}

void EditJsContext::withMacro(QString name, QJSValue fn)
{
  if(!fn.isCallable())
  {
    fail(QStringLiteral("Editor.withMacro: the argument is not a function"));
    return;
  }
  auto doc = ctx();
  if(!doc)
    return;

  // A nested call joins the enclosing macro.
  const bool nested = inMacro(*doc);
  if(m_macro && !nested)
  {
    raise(QStringLiteral("Editor.withMacro: a macro is open on another document"));
    return;
  }
  if(!nested)
    openMacro(std::move(name), *doc);

  // QJSValue::call() returns the error instead of throwing.
  auto res = fn.call();
  if(res.isError())
  {
    // The macro a nested call joined is rolled back by who opened it, which
    // gets the error.
    if(!nested)
      rollbackMacro();
    if(auto engine = qjsEngine(this); engine && engine->handle()->currentStackFrame)
      engine->throwError(res);
    else
      qWarning() << "Editor.withMacro: the function threw, nothing was applied:"
                 << res.toString();
    return;
  }

  if(!nested)
    endMacro();
}

void EditJsContext::endMacro()
{
  if(this->m_macro)
    this->m_macro->commit();
  this->m_macro.reset();
  m_macroOpen = false;
  m_macroKept = false;
  m_macroDocument = nullptr;
}

namespace
{
//! A QJSValue as the JSON a ScriptCommand can carry, wrapped in an array: a
//! JSON document cannot hold a bare number or string. An undefined payload is
//! empty.
QByteArray payloadToJson(const QJSValue& v)
{
  if(v.isUndefined() || v.isNull())
    return {};
  return QJsonDocument{QJsonArray{QJsonValue::fromVariant(v.toVariant())}}.toJson(
      QJsonDocument::Compact);
}
}

void EditJsContext::registerCommandHandler(QString name, QJSValue fn)
{
  if(!fn.isCallable())
  {
    fail(QStringLiteral("Editor.registerCommandHandler: %1 is not a function").arg(name));
    return;
  }
  if(name.isEmpty())
  {
    fail(QStringLiteral("Editor.registerCommandHandler: the name cannot be empty"));
    return;
  }
  score::GUIAppContext()
      .guiApplicationPlugin<JS::ApplicationPlugin>()
      .registerCommandHandler(name, fn, qjsEngine(this));
}

void EditJsContext::pushCommand(QString name, QJSValue undoPayload, QJSValue redoPayload)
{
  auto doc = ctx();
  if(!doc)
    return;
  if(name.isEmpty())
  {
    fail(QStringLiteral("Editor.pushCommand: the name cannot be empty"));
    return;
  }

  auto [m, _] = macro(*doc);
  m->submit(new JS::ScriptCommand{
      name, payloadToJson(undoPayload), payloadToJson(redoPayload)});
}

void EditJsContext::submit(Macro& m, score::Command* c)
{
  m.submit(c);
}

QObject* EditJsContext::rootInterval()
{
  auto doc = ctx();
  if(!doc)
    return {};

  auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->document);

  return ret(&root.baseInterval());
}

QVariantList EditJsContext::automate(QObject* interval, QString addr)
{
  interval = unwrap(interval);
  auto doc = ctx();
  if(!doc)
    return {};
  auto itv = expect<Scenario::IntervalModel>(interval, "automate", "an interval");
  if(!itv)
    return {};

  auto [m, _] = macro(*doc);

  QVariantList created;
  for(auto proc : m->automate(*itv, addr))
    if(proc)
      created.push_back(QVariant::fromValue(ret(proc)));
  return created;
}

EditJsContext::MacroClear EditJsContext::macro(const score::DocumentContext& doc)
{
  if(inMacro(doc))
    return MacroClear{m_macro, false};

  // An edit in progress was applied first: it goes on the stack first.
  doc.dispatcher.commit();
  if(m_macro)
  {
    // An edit of another document is a step of that document.
    if(m_otherMacro)
      return MacroClear{m_otherMacro, false};
    m_otherMacro = std::make_unique<Macro>(new ScriptMacro, doc);
    return MacroClear{m_otherMacro, true};
  }

  m_macro = std::make_unique<Macro>(new ScriptMacro, doc);
  m_macroDocument = &doc.document;
  return MacroClear{m_macro, true};
}

EditJsContext::MacroClear::~MacroClear()
{
  if(clearOnDelete && macro)
  {
    macro->commit();
    macro.reset();
  }
}
static std::optional<TimeVal>
parseDuration(const EditJsContext& self, const char* function, const QString& dur)
{
  if(auto t = JS::parseDuration(dur))
    return *t;
  self.fail(QStringLiteral("Editor.%1: cannot read the duration \"%2\" (flicks, "
                           "\"500ms\", \"2s\", \"1min\" or \"H:MM:SS.zzz\")")
                .arg(QLatin1String(function), dur));
  return std::nullopt;
}

QObject* EditJsContext::createProcess(QObject* interval, QString name, QString data)
{
  interval = unwrap(interval);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);

  // Processes that take a file open it themselves, and they do not know about
  // the library prefixes. Without this a "<LIBRARY>:/..." shader silently loads
  // as empty and the process is created with no content at all.
  if(data.startsWith('<'))
    data = locateFilePath(data);

  std::optional<score::uuids::uuid> maybe_uid;
  {
    if(name.trimmed().length() == 36)
    {
      try
      {
        auto uid_str = name.toLatin1();
        maybe_uid = score::uuids::string_generator::compute(
            uid_str.data(), uid_str.data() + uid_str.length());
      }
      catch(...)
      {
      }
    }
    else
    {
    }
  }

  auto& factories = doc->app.interfaces<Process::ProcessFactoryList>();
  Process::ProcessModelFactory* f{};
  if(maybe_uid)
  {
    const auto k = UuidKey<Process::ProcessModel>{*maybe_uid};
    for(auto& fact : factories)
    {
      if(fact.concreteKey() == k)
      {
        f = &fact;
        break;
      }
    }
  }
  else
  {
    for(auto& fact : factories)
    {
      if(fact.prettyName().compare(name, Qt::CaseInsensitive) == 0)
      {
        f = &fact;
        break;
      }
    }
  }
  if(!f)
  {
    fail(QStringLiteral("Editor.createProcess: there is no process named \"%1\"; "
                        "Editor.availableProcesses() lists them")
             .arg(name));
    return ret(nullptr);
  }

  Process::ProcessModel* created{};
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(interval))
  {
    auto [m, _] = macro(*doc);
    created = m->createProcessInNewSlot(*itv, f->concreteKey(), data, {});
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(interval))
  {
    auto [m, _] = macro(*doc);
    created = m->createProcess(*st, f->concreteKey(), data);
  }
  else if(auto host = Process::asHost(interval))
  {
    // Laid out in a row in the host's node view, in creation order.
    const auto n = std::ssize(host->childProcesses());
    auto [m, _] = macro(*doc);
    auto cmd = new Scenario::Command::AddChildProcess{
        host->hostProcess(), f->concreteKey(), data, QPointF(20. + 220. * n, 20.)};
    m->submit(cmd);
    auto& children = host->childProcesses();
    if(auto it = children.find(cmd->processId()); it != children.end())
      created = &*it;
  }
  else
  {
    fail(QStringLiteral(
             "Editor.createProcess: expected an interval, a state or a process "
             "hosting processes, got %1")
             .arg(describeObject(interval)));
    return ret(nullptr);
  }
  if(!created)
    fail(QStringLiteral("Editor.createProcess: \"%1\" could not be created from \"%2\"")
             .arg(name, data));
  return ret(created);
}

// Intervals and states host processes in an ordered EntityMap, which inserts
// at the front: index 0 is the most recently added process. Process hosts
// (Nodal, a JS process) keep theirs in creation order. Either order is stable
// for a given document, which is what an index-based accessor needs; scripts
// that care about timeline order should sort on what they need.
static std::optional<std::vector<Process::ProcessModel*>> hostedProcesses(QObject* obj)
{
  std::vector<Process::ProcessModel*> res;
  auto collect = [&](auto& map) {
    for(auto& p : map)
      res.push_back(&p);
    return res;
  };
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return collect(itv->processes);
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    return collect(st->stateProcesses);
  if(auto host = Process::asHost(obj))
    return collect(host->childProcesses());
  return std::nullopt;
}

int EditJsContext::processes(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return 0;
  auto procs = hostedProcesses(obj);
  if(!procs)
  {
    fail(QStringLiteral("Editor.processes: expected an interval, a state or a "
                        "process hosting processes, got %1")
             .arg(describeObject(obj)));
    return 0;
  }
  return std::ssize(*procs);
}

QObject* EditJsContext::process(QObject* obj, int index)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto procs = hostedProcesses(obj);
  if(!procs)
  {
    fail(QStringLiteral("Editor.process: expected an interval, a state or a "
                        "process hosting processes, got %1")
             .arg(describeObject(obj)));
    return ret(nullptr);
  }
  if(index < 0 || index >= std::ssize(*procs))
    return ret(nullptr);

  return ret((*procs)[index]);
}

QObject* EditJsContext::parentProcess(QObject* obj)
{
  obj = unwrap(obj);
  if(!obj)
    return ret(nullptr);
  if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
    return ret(proc);
  return ret(Process::parentProcess(obj));
}

QObject* EditJsContext::parentInterval(QObject* obj)
{
  obj = unwrap(obj);
  if(!obj)
    return ret(nullptr);
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return ret(itv);
  return ret(Scenario::closestParentInterval(obj));
}

void EditJsContext::loadPreset(QObject* process, QString json)
{
  process = unwrap(process);
  auto doc = ctx();
  if(!doc)
    return;
  auto* proc = expect<Process::ProcessModel>(process, "loadPreset", "a process");
  if(!proc)
    return;

  auto& factories = doc->app.interfaces<Process::ProcessFactoryList>();
  auto preset = Process::Preset::fromJson(factories, json.toUtf8());
  if(!preset)
  {
    fail(QStringLiteral("Editor.loadPreset: the text is not a preset"));
    return;
  }

  // Same command as a preset dropped from the library: for a process with
  // dynamic ports (ISF, JS...) it re-attaches the cables and emits
  // inletsChanged / outletsChanged, without which the rebuilt ports would not
  // reach the execution (ProcessModel::loadPreset alone does neither). Like
  // any command of the script, it is undoable and marks the document
  // modified. The scenario plugin's factory
  // matches every process, as for the library drops and the layer menus.
  auto& load_preset_ifaces = doc->app.interfaces<Process::LoadPresetCommandFactoryList>();
  if(auto cmd = load_preset_ifaces.make(
         &Process::LoadPresetCommandFactory::make, *proc, *preset, *doc))
  {
    auto [m, _] = macro(*doc);
    m->submit(cmd);
  }
  else
  {
    fail(QStringLiteral("Editor.loadPreset: the preset does not apply to %1")
             .arg(describeObject(proc)));
  }
}

QStringList EditJsContext::builtinPresets(QObject* process)
{
  QStringList res;
  process = unwrap(process);
  if(auto* proc = expect<Process::ProcessModel>(process, "builtinPresets", "a process"))
    for(const auto& p : proc->builtinPresets())
      res.push_back(QString::fromUtf8(p.toJson()));
  return res;
}

QString EditJsContext::savePreset(QObject* process)
{
  process = unwrap(process);
  auto* proc = expect<Process::ProcessModel>(process, "savePreset", "a process");
  if(!proc)
    return {};
  return QString::fromUtf8(proc->savePreset().toJson());
}

void EditJsContext::setComment(QObject* sel, QString comment)
{
  sel = unwrap(sel);
  using namespace Scenario;
  using namespace Scenario::Command;
  auto doc = ctx();
  if(!doc)
    return;
  if(!qobject_cast<Scenario::IntervalModel*>(sel) && !qobject_cast<Scenario::EventModel*>(sel)
     && !qobject_cast<Scenario::StateModel*>(sel)
     && !qobject_cast<Scenario::TimeSyncModel*>(sel)
     && !qobject_cast<Process::ProcessModel*>(sel))
  {
    fail(QStringLiteral(
             "Editor.setComment: expected an interval, event, state, sync or "
             "process, got %1")
             .arg(describeObject(sel)));
    return;
  }

  auto [m, _] = macro(*doc);

  auto apply = [&]<typename T>(T* ptr) {
    if(comment != ptr->metadata().getComment())
      m->submit(new ChangeElementComments<T>{*ptr, comment});
  };

  if(auto cst = qobject_cast<Scenario::IntervalModel*>(sel))
    apply(cst);
  else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
    apply(ev);
  else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
    apply(st);
  else if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(sel))
    apply(ts);
  else if(auto p = qobject_cast<Process::ProcessModel*>(sel))
    apply(p);
}

void EditJsContext::setFolded(QObject* process, bool folded)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto p = qobject_cast<Process::ProcessModel*>(process);
  if(!p)
    return;
  const auto mode = folded ? Process::FoldMode::Folded : Process::FoldMode::Unfolded;
  if(p->foldMode() == mode)
    return;
  auto [m, _] = macro(*doc);
  m->submit(new Process::SetNodeFoldMode{*p, mode});
}

void EditJsContext::autoLayout(QObject* interval)
{
  autoLayout(interval, {});
}

void EditJsContext::autoLayout(QObject* interval, QVariantList processes)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = qobject_cast<Scenario::IntervalModel*>(interval);
  if(!itv)
    return;

  std::vector<const Process::ProcessModel*> nodes;
  for(const auto& v : processes)
    if(auto p = qobject_cast<Process::ProcessModel*>(v.value<QObject*>()))
      if(p->parent() == itv)
        nodes.push_back(p);
  if(!processes.empty() && nodes.empty())
    return;

  std::vector<std::pair<const Process::ProcessModel*, QPointF>> positions;
  for(const auto& p : Scenario::layoutNodes(*itv, std::move(nodes), *doc))
    positions.emplace_back(p.process, p.position);
  auto cmd = std::make_unique<Process::SetNodePositions>(positions);
  if(!cmd->movesAnything())
    return;
  auto [m, _] = macro(*doc);
  m->submit(cmd.release());

  if(!processes.empty())
    return;
  if(auto pres = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
         doc->document);
     pres && &pres->displayedInterval() == itv)
    if(auto nodal = ossia::get_if<Scenario::CentralNodalDisplay>(&pres->display()))
      nodal->presenter->recenter();
}

void EditJsContext::setName(QObject* sel, QString new_name)
{
  sel = unwrap(sel);
  using namespace Scenario;
  using namespace Scenario::Command;
  auto doc = ctx();
  if(!doc)
    return;
  if(!qobject_cast<Scenario::IntervalModel*>(sel) && !qobject_cast<Scenario::EventModel*>(sel)
     && !qobject_cast<Scenario::StateModel*>(sel)
     && !qobject_cast<Scenario::TimeSyncModel*>(sel)
     && !qobject_cast<Process::ProcessModel*>(sel))
  {
    fail(QStringLiteral(
             "Editor.setName: expected an interval, event, state, sync or process, "
             "got %1")
             .arg(describeObject(sel)));
    return;
  }

  auto [m, _] = macro(*doc);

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
      return;

    m->submit(new ChangeElementName<Scenario::IntervalModel>{*cst, new_name});
  }
  else if(auto ev = qobject_cast<Scenario::EventModel*>(sel))
  {
    if(!sanitize(ev))
      return;

    m->submit(new ChangeElementName<Scenario::EventModel>{*ev, new_name});
  }
  else if(auto tn = qobject_cast<Scenario::TimeSyncModel*>(sel))
  {
    if(!sanitize(tn))
      return;

    m->submit(new ChangeElementName<Scenario::TimeSyncModel>{*tn, new_name});
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(sel))
  {
    if(!sanitize(st))
      return;

    m->submit(new ChangeElementName<Scenario::StateModel>{*st, new_name});
  }
  else if(auto p = qobject_cast<Process::ProcessModel*>(sel))
  {
    if(new_name == p->metadata().getName())
      return;

    if(new_name.isEmpty())
      new_name = QString("%1.0").arg(p->objectName());

    m->submit(new ChangeElementName<Process::ProcessModel>{*p, new_name});
  }
}

static bool validBox(const EditJsContext& self, TimeVal start, TimeVal duration)
{
  if(start.impl < 0)
  {
    self.fail(QStringLiteral("Editor.createBox: the start cannot be negative"));
    return false;
  }
  if(duration.impl <= 0)
  {
    self.fail(QStringLiteral("Editor.createBox: the duration must be positive"));
    return false;
  }
  return true;
}

// A box goes in a scenario; an interval means the scenario it holds.
static Scenario::ProcessModel* boxScenario(const EditJsContext& self, QObject* obj)
{
  if(auto scenar = qobject_cast<Scenario::ProcessModel*>(obj))
    return scenar;
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
  {
    for(auto& proc : itv->processes)
      if(auto scenar = qobject_cast<Scenario::ProcessModel*>(&proc))
        return scenar;
    self.fail(QStringLiteral("Editor.createBox: %1 holds no scenario")
                  .arg(describeObject(itv)));
    return nullptr;
  }
  self.fail(QStringLiteral("Editor.createBox: expected a scenario or an interval holding "
                           "one, got %1")
                .arg(describeObject(obj)));
  return nullptr;
}

QObject*
EditJsContext::createBox(QObject* obj, QString startTime, QString duration, double y)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto scenar = boxScenario(*this, obj);
  if(!scenar)
    return ret(nullptr);

  auto t0 = parseDuration(*this, "createBox", startTime);
  if(!t0)
    return ret(nullptr);
  auto tdur = parseDuration(*this, "createBox", duration);
  if(!tdur)
    return ret(nullptr);

  if(!validBox(*this, *t0, *tdur))
    return ret(nullptr);

  auto [m, _] = macro(*doc);
  auto& itv = m->createBox(*scenar, *t0, *t0 + *tdur, y);
  return ret(&itv);
}

QObject* EditJsContext::createBox(
    QObject* obj, double startTimeFlicks, double durationFlicks, double y)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto scenar = boxScenario(*this, obj);
  if(!scenar)
    return ret(nullptr);

  if(!std::isfinite(startTimeFlicks) || !std::isfinite(durationFlicks))
  {
    fail(QStringLiteral("Editor.createBox: the start and the duration must be numbers"));
    return ret(nullptr);
  }
  auto t0 = TimeVal(startTimeFlicks);
  auto tdur = TimeVal(durationFlicks);
  if(!validBox(*this, t0, tdur))
    return ret(nullptr);

  auto [m, _] = macro(*doc);
  auto& itv = m->createBox(*scenar, t0, t0 + tdur, y);
  return ret(&itv);
}

QObject* EditJsContext::createState(QObject* ev, double y)
{
  ev = unwrap(ev);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);

  auto e = expect<Scenario::EventModel>(ev, "createState", "an event");
  if(!e)
    return ret(nullptr);

  auto scenar = qobject_cast<Scenario::ProcessModel*>(e->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor.createState: the event is not inside a scenario"));
    return ret(nullptr);
  }

  auto [m, _] = macro(*doc);
  return ret(&m->createState(*scenar, e->id(), y));
}

QObject* EditJsContext::createIntervalAfter(QObject* obj, QString duration, double y)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);

  auto state = expect<Scenario::StateModel>(obj, "createIntervalAfter", "a state");
  if(!state)
    return ret(nullptr);

  auto scenar = qobject_cast<Scenario::ProcessModel*>(state->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor.createIntervalAfter: the state is not inside a scenario"));
    return ret(nullptr);
  }

  auto& ev = Scenario::parentEvent(*state, *scenar);
  const auto t0 = ev.date();
  const auto parsed = parseDuration(*this, "createIntervalAfter", duration);
  if(!parsed)
    return ret(nullptr);
  const auto tdur = *parsed;
  if(tdur.impl <= 0)
  {
    fail(QStringLiteral("Editor.createIntervalAfter: the duration must be positive"));
    return ret(nullptr);
  }
  auto [m, _] = macro(*doc);

  if(state->nextInterval())
  {
    auto& new_state = m->createState(*scenar, ev.id(), y);
    auto& itv = m->createIntervalAfter(*scenar, new_state.id(), {t0 + tdur, y});
    return ret(&itv);
  }
  else
  {
    auto& itv = m->createIntervalAfter(*scenar, state->id(), {t0 + tdur, y});
    return ret(&itv);
  }
}

QObject* EditJsContext::createIntervalBetween(QObject* sState, QObject* eState)
{
  sState = unwrap(sState);
  eState = unwrap(eState);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);

  auto startState = expect<Scenario::StateModel>(sState, "createIntervalBetween", "a state");
  if(!startState)
    return ret(nullptr);
  auto endState = expect<Scenario::StateModel>(eState, "createIntervalBetween", "a state");
  if(!endState)
    return ret(nullptr);
  if(startState == endState)
  {
    fail(QStringLiteral(
        "Editor.createIntervalBetween: an interval cannot go from a state to itself"));
    return ret(nullptr);
  }
  if(startState->nextInterval())
  {
    fail(QStringLiteral("Editor.createIntervalBetween: the start state already has an "
                        "interval after it"));
    return ret(nullptr);
  }
  if(endState->previousInterval())
  {
    fail(QStringLiteral("Editor.createIntervalBetween: the end state already has an "
                        "interval before it"));
    return ret(nullptr);
  }

  auto scenar = qobject_cast<Scenario::ProcessModel*>(sState->parent());
  if(!scenar || scenar != endState->parent())
  {
    fail(QStringLiteral(
        "Editor.createIntervalBetween: both states must be in the same scenario"));
    return ret(nullptr);
  }

  // As when drawing one: a link that does not go forward in time is a jump.
  const auto& startSync = Scenario::parentTimeSync(*startState, *scenar);
  const auto& endSync = Scenario::parentTimeSync(*endState, *scenar);
  if(&startSync == &endSync)
  {
    fail(QStringLiteral(
        "Editor.createIntervalBetween: an interval cannot go from a sync to itself"));
    return ret(nullptr);
  }
  const bool graphal = endSync.date() <= startSync.date();

  auto [m, _] = macro(*doc);
  auto& itv = m->createInterval(*scenar, startState->id(), endState->id(), graphal);
  return ret(&itv);
}

QObject* EditJsContext::startState(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = qobject_cast<Scenario::IntervalModel*>(obj);
  if(!itv)
  {
    // Maybe it's the start state of the scenario ?
    auto scenar = expect<Scenario::ProcessModel>(obj, "startState", "an interval or a scenario");
    if(!scenar)
      return ret(nullptr);
    auto& ev = scenar->startEvent();
    if(ev.states().empty())
      return ret(nullptr);
    return ret(&scenar->states.at(*ev.states().begin()));
  }

  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::startState(*itv, *scenar));
}

QObject* EditJsContext::startEvent(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = qobject_cast<Scenario::IntervalModel*>(obj);
  if(!itv)
  {
    // Maybe it's the start event of the scenario ?
    auto scenar = expect<Scenario::ProcessModel>(obj, "startEvent", "an interval or a scenario");
    if(!scenar)
      return ret(nullptr);
    return ret(&scenar->startEvent());
  }

  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::startEvent(*itv, *scenar));
}

QObject* EditJsContext::startSync(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = qobject_cast<Scenario::IntervalModel*>(obj);
  if(!itv)
  {
    // Maybe it's the start event of the scenario ?
    auto scenar = expect<Scenario::ProcessModel>(obj, "startSync", "an interval or a scenario");
    if(!scenar)
      return ret(nullptr);
    return ret(&scenar->startTimeSync());
  }
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::startTimeSync(*itv, *scenar));
}

QObject* EditJsContext::endState(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endState", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::endState(*itv, *scenar));
}

QObject* EditJsContext::endEvent(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endEvent", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::endEvent(*itv, *scenar));
}

QObject* EditJsContext::endSync(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endSync", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
  {
    fail(QStringLiteral("Editor: the interval is not inside a scenario"));
    return ret(nullptr);
  }

  return ret(&Scenario::endTimeSync(*itv, *scenar));
}

void EditJsContext::remove(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  if(!obj)
  {
    fail(QStringLiteral("Editor.remove: expected an object or a handle, got null"));
    return;
  }

  if(auto proc = qobject_cast<Process::ProcessModel*>(obj))
  {
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(proc->parent()))
    {
      auto [m, _] = macro(*doc);
      m->removeProcess(*itv, proc->id());
    }
    else if(auto st = qobject_cast<Scenario::StateModel*>(proc->parent()))
    {
      auto [m, _] = macro(*doc);
      submit(*m, new Scenario::Command::RemoveStateProcess{*st, proc->id()});
    }
    else if(auto host = Process::asHost(proc->parent()))
    {
      auto [m, _] = macro(*doc);
      submit(*m, new Scenario::Command::RemoveChildProcess{host->hostProcess(), *proc});
    }
    else
    {
      fail(QStringLiteral(
               "Editor.remove: %1 is not in an interval, a state or a process host")
               .arg(describeObject(proc)));
    }
  }
  else if(auto cable = qobject_cast<Process::Cable*>(obj))
  {
    // Cables are parented to the document-level cable map rather than to a
    // scenario, so the generic branch below never matched one: removing a cable
    // from a script silently did nothing, which is what a script has to do to
    // reroute an existing connection.
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->document);
    auto [m, _] = macro(*doc);
    m->removeCable(root, *cable);
  }
  else if(auto scenar = qobject_cast<Scenario::ProcessModel*>(obj->parent());
          scenar && qobject_cast<IdentifiedObjectAbstract*>(obj))
  {
    auto [m, _] = macro(*doc);
    m->removeElements(*scenar, {static_cast<IdentifiedObjectAbstract*>(obj)});
  }
  else
  {
    fail(QStringLiteral("Editor.remove: cannot remove %1").arg(describeObject(obj)));
  }
}

QVariantList EditJsContext::messages(QObject* obj)
{
  obj = unwrap(obj);
  QVariantList ret;
  if(!obj)
    return ret;

  auto doc = ctx();
  if(!doc)
    return ret;

  auto s = expect<Scenario::StateModel>(obj, "messages", "a state");
  if(!s)
    return ret;

  auto msgs = Process::flatten(s->messages().rootNode());
  for(const auto& msg : msgs)
  {
    ret.push_back(
        QVariantMap{
            {"address", msg.address.toString()},
            {"value", msg.value.apply(ossia::qt::ossia_to_qvariant{})}});
  }
  return ret;
}

void EditJsContext::setMessages(QObject* obj, QVariantList msgs)
{
  obj = unwrap(obj);
  if(!obj)
    return;

  auto doc = ctx();
  if(!doc)
    return;

  auto s = expect<Scenario::StateModel>(obj, "setMessages", "a state");
  if(!s)
    return;

  State::MessageList state_msgs;
  for(const QVariant& msg : msgs)
  {
    const QVariantMap& obj = msg.toMap();
    if(auto addr = State::parseAddressAccessor(obj["address"].toString()))
      if(auto val = ossia::qt::qt_to_ossia{}(obj["value"]); val.valid())
        state_msgs.push_back(State::Message{std::move(*addr), std::move(val)});
  }

  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::ReplaceState{*s, state_msgs});
}

void EditJsContext::replaceAddress(QObjectList objects, QString before, QString after)
{
  for(auto& o : objects)
    o = unwrap(o);
  if(objects.empty())
    return;

  auto doc = ctx();
  if(!doc)
    return;

  auto addr_before = State::parseAddress(before);
  if(!addr_before)
  {
    fail(QStringLiteral("Editor.replaceAddress: \"%1\" is not an address").arg(before));
    return;
  }

  auto addr_after = State::parseAddress(after);
  if(!addr_after)
  {
    fail(QStringLiteral("Editor.replaceAddress: \"%1\" is not an address").arg(after));
    return;
  }

  auto& objs = objects;

  auto [m, _] = macro(*doc);
  m->findAndReplace(objs, *addr_before, *addr_after);
}

// A trigger belongs to a time sync: intervals mean their end, states and events
// the one they sit on.
static const Scenario::TimeSyncModel* resolveTimeSync(QObject* obj)
{
  if(auto t = qobject_cast<Scenario::TimeSyncModel*>(obj))
    return t;
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
  {
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(ev->parent()))
      return &Scenario::parentTimeSync(*ev, *scenar);
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(obj))
  {
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(st->parent()))
      return &Scenario::parentTimeSync(*st, *scenar);
  }
  else if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
  {
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent()))
      return &Scenario::endTimeSync(*itv, *scenar);
    if(auto base = qobject_cast<Scenario::BaseScenario*>(itv->parent()))
      return &base->endTimeSync();
  }
  return nullptr;
}

// Triggers are added and removed with the command matching the time sync's
// container, as the scenario's own trigger actions do
template <typename F>
static bool withTriggerCommand(const Scenario::TimeSyncModel& ts, F&& f)
{
  if(auto scenar = qobject_cast<Scenario::ProcessModel*>(ts.parent()))
  {
    f(*scenar);
    return true;
  }
  if(auto base = qobject_cast<Scenario::BaseScenario*>(ts.parent()))
  {
    f(*base);
    return true;
  }
  return false;
}

// A condition belongs to an event; a state means the event it sits on.
static const Scenario::EventModel* resolveEvent(QObject* obj)
{
  if(auto e = qobject_cast<Scenario::EventModel*>(obj))
    return e;
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(st->parent()))
      return &Scenario::parentEvent(*st, *scenar);
  return nullptr;
}

void EditJsContext::enableTrigger(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto ts = resolveTimeSync(obj);
  if(!ts)
  {
    fail(QStringLiteral("Editor.enableTrigger: expected a sync, an interval, a state or "
                        "an event, got %1")
             .arg(describeObject(obj)));
    return;
  }
  if(ts->active())
    return;

  auto [m, _] = macro(*doc);
  withTriggerCommand(*ts, [&]<typename Scenar>(Scenar&) {
    submit(*m, new Scenario::Command::AddTrigger<Scenar>{*ts});
  });
}

void EditJsContext::setScriptable(QObject* obj, bool scriptable)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto [m, _] = macro(*doc);
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    Scenario::Command::setEventScriptable(*ev, scriptable, *m);
  else if(auto p = qobject_cast<Process::Port*>(obj))
    submit(*m, new Process::SetPortScriptable{*p, scriptable});
  else if(auto p = qobject_cast<Process::ProcessModel*>(obj))
    submit(*m, new Process::SetProcessScriptable{*p, scriptable});
  else if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
    submit(*m, new Scenario::Command::SetTimeSyncScriptable{*ts, scriptable});
  else if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    submit(*m, new Scenario::Command::SetIntervalScriptable{*itv, scriptable});
  else
    fail(QStringLiteral("Editor.setScriptable: expected a port, a process, a sync or an "
                        "event, got %1")
             .arg(describeObject(obj)));
}

QString EditJsContext::scriptableAddress(QObject* obj)
{
  obj = unwrap(obj);
  if(auto p = qobject_cast<Process::Port*>(obj))
    return LocalTree::scriptableAddress(*p).toString();
  else if(auto p = qobject_cast<Process::ProcessModel*>(obj))
    return LocalTree::scriptableAddress(*p).toString();
  else if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
    return LocalTree::scriptableAddress(*ts).toString();
  else if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return LocalTree::scriptableAddress(*ev).toString();
  else if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return LocalTree::scriptableAddress(*itv).toString();
  return {};
}

QObjectList EditJsContext::references(QObject* obj)
{
  obj = unwrap(obj);
  QObjectList res;
  auto doc = ctx();
  if(!doc || !obj)
    return res;
  if(auto tree = doc->findPlugin<LocalTree::ScriptableTreeBase>())
    for(auto o : tree->referrers(*obj))
      res.push_back(ret(o));
  return res;
}

QObjectList EditJsContext::targets(QObject* obj)
{
  obj = unwrap(obj);
  QObjectList res;
  auto doc = ctx();
  if(!doc || !obj)
    return res;
  if(auto tree = doc->findPlugin<LocalTree::ScriptableTreeBase>())
    for(auto o : tree->targets(*obj))
      res.push_back(ret(o));
  return res;
}

void EditJsContext::rebind(QObject* obj, QString from, QString to)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc || !obj)
    return;
  auto f = State::Address::fromString(from);
  auto t = State::Address::fromString(to);
  if(!f || !t)
  {
    fail(QStringLiteral("Editor.rebind: \"%1\" is not an address").arg(!f ? from : to));
    return;
  }
  auto [m, _] = macro(*doc);
  Scenario::Command::rebindReference(*obj, *f, *t, *m);
}

QString EditJsContext::trigger(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return {};
  auto ts = resolveTimeSync(obj);
  if(!ts)
  {
    fail(QStringLiteral("Editor.trigger: expected a sync, an interval, a state or an "
                        "event, got %1")
             .arg(describeObject(obj)));
    return {};
  }
  auto exec = doc->findPlugin<Execution::DocumentPlugin>();
  QString outcome;
  if(!exec || !exec->isPlaying())
    outcome = QStringLiteral("dropped");
  else if(ts->awaitingTrigger() || ts->waiting())
    outcome = QStringLiteral("fired");
  else if(ts->latchTrigger())
    outcome = QStringLiteral("latched");
  else
    outcome = QStringLiteral("dropped");
  ts->triggeredByGui();
  return outcome;
}

void EditJsContext::disableTrigger(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto ts = resolveTimeSync(obj);
  if(!ts)
  {
    fail(QStringLiteral("Editor.disableTrigger: expected a sync, an interval, a state or "
                        "an event, got %1")
             .arg(describeObject(obj)));
    return;
  }
  if(!ts->active())
    return;

  auto [m, _] = macro(*doc);
  withTriggerCommand(*ts, [&]<typename Scenar>(Scenar&) {
    submit(*m, new Scenario::Command::RemoveTrigger<Scenar>{*ts});
  });
}

void EditJsContext::enableCondition(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto ev = resolveEvent(obj);
  if(!ev)
  {
    fail(QStringLiteral("Editor.enableCondition: expected an event or a state, got %1")
             .arg(describeObject(obj)));
    return;
  }
  if(ev->condition().hasChildren())
    return;

  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetCondition{*ev, State::defaultTrueExpression()});
}

void EditJsContext::disableCondition(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto ev = resolveEvent(obj);
  if(!ev)
  {
    fail(QStringLiteral("Editor.disableCondition: expected an event or a state, got %1")
             .arg(describeObject(obj)));
    return;
  }
  if(!ev->condition().hasChildren())
    return;

  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetCondition{*ev, State::Expression{}});
}

void EditJsContext::setExpression(QObject* obj, QString expression)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;

  auto parsed = State::parseExpression(expression);
  if(!parsed)
  {
    fail(QStringLiteral("Editor.setExpression: cannot parse \"%1\": expected e.g. "
                        "\"{ %device:/address% > 0.5 }\"")
             .arg(expression));
    return;
  }

  auto [m, _] = macro(*doc);
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
  {
    submit(*m, new Scenario::Command::SetCondition{*ev, std::move(*parsed)});
  }
  else if(auto st = qobject_cast<Scenario::StateModel*>(obj))
  {
    if(auto e = resolveEvent(st))
      submit(*m, new Scenario::Command::SetCondition{*e, std::move(*parsed)});
  }
  else if(auto ts = resolveTimeSync(obj))
  {
    submit(*m, new Scenario::Command::SetTrigger{*ts, std::move(*parsed)});
  }
  else
  {
    fail(QStringLiteral("Editor.setExpression: expected a sync, an interval, a state or "
                        "an event, got %1")
             .arg(describeObject(obj)));
  }
}

QString EditJsContext::expression(QObject* obj)
{
  obj = unwrap(obj);
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return ev->condition().toString();
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
  {
    if(auto e = resolveEvent(st))
      return e->condition().toString();
    return {};
  }
  if(auto ts = resolveTimeSync(obj))
    return ts->expression().toString();
  fail(QStringLiteral(
           "Editor.expression: expected a sync, an interval, a state or an event, got %1")
           .arg(describeObject(obj)));
  return {};
}

void EditJsContext::setIntervalDuration(QObject* object, TimeVal flicks)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalDuration", "an interval");
  if(!i)
    return;

  auto [m, _] = macro(*doc);
  m->resizeInterval(*i, flicks);
}
void EditJsContext::setIntervalMinDuration(QObject* object, TimeVal flicks)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalMinDuration", "an interval");
  if(!i)
    return;

  auto [m, _] = macro(*doc);
  m->setIntervalMin(*i, flicks, flicks.impl <= 0);
}

void EditJsContext::setIntervalMaxDuration(QObject* object, TimeVal flicks)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalMaxDuration", "an interval");
  if(!i)
    return;

  auto [m, _] = macro(*doc);
  m->setIntervalMax(*i, flicks, false);
}

void EditJsContext::setIntervalMaxInfinite(QObject* object, bool b)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalMaxInfinite", "an interval");
  if(!i)
    return;

  auto [m, _] = macro(*doc);
  m->setIntervalMax(*i, i->duration.maxDuration(), b);
}

void EditJsContext::setIntervalSpeed(QObject* object, double s)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalSpeed", "an interval");
  if(!i)
    return;

  i->duration.setSpeed(s);
}

void EditJsContext::setIntervalQuantization(QObject* object, double bars)
{
  auto doc = ctx();
  if(!doc)
    return;

  auto i = qobject_cast<Scenario::IntervalModel*>(object);
  if(!i || !std::isfinite(bars))
    return;

  auto [m, _] = macro(*doc);
  m->submit(new Scenario::Command::SetIntervalQuantizationRate{*i, bars});
}

void EditJsContext::setAutoTrigger(QObject* object, bool b)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto ts = expect<Scenario::TimeSyncModel>(object, "setAutoTrigger", "a sync");
  if(!ts)
    return;

  auto [m, _] = macro(*doc);
  m->setProperty<Scenario::TimeSyncModel::p_autotrigger>(*ts, b);
}

void EditJsContext::setProcessLoop(QObject* object, bool b)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto proc = expect<Process::ProcessModel>(object, "setProcessLoop", "a process");
  if(!proc)
    return;

  auto [m, _] = macro(*doc);
  m->setProperty<Process::ProcessModel::p_loops>(*proc, b);
}

namespace
{
//! The sync of a sync, a state or an event of a scenario.
Scenario::TimeSyncModel* ownSync(QObject* obj)
{
  if(auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj))
    return ts;
  if(auto scenar = obj ? qobject_cast<Scenario::ProcessModel*>(obj->parent()) : nullptr)
  {
    if(auto st = qobject_cast<Scenario::StateModel*>(obj))
      return const_cast<Scenario::TimeSyncModel*>(&Scenario::parentTimeSync(*st, *scenar));
    if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
      return const_cast<Scenario::TimeSyncModel*>(&Scenario::parentTimeSync(*ev, *scenar));
  }
  return nullptr;
}
}

QObject* EditJsContext::moveSync(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto ts = ownSync(obj);
  auto scenar = ts ? qobject_cast<Scenario::ProcessModel*>(ts->parent()) : nullptr;
  if(!scenar)
  {
    fail(QStringLiteral("Editor.moveSync: expected a sync, a state or an event of a "
                        "scenario, got %1")
             .arg(describeObject(obj)));
    return ret(nullptr);
  }
  if(!std::isfinite(ms) || ms < 0.)
  {
    fail(QStringLiteral("Editor.moveSync: the date must be a positive number of "
                        "milliseconds"));
    return ret(nullptr);
  }
  if(ts == &scenar->startTimeSync() || ts->events().empty())
  {
    fail(QStringLiteral("Editor.moveSync: the start of a scenario does not move"));
    return ret(nullptr);
  }

  auto [m, _] = macro(*doc);
  submit(
      *m, new Scenario::Command::MoveEventMeta{
              *scenar, ts->events().front(), TimeVal::fromMsecs(ms), 0.,
              ExpandMode::GrowShrink, LockMode::Free});
  return ret(ts);
}

QObject* EditJsContext::mergeSyncs(QObject* moving, QObject* into)
{
  moving = unwrap(moving);
  into = unwrap(into);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto a = ownSync(moving);
  auto b = ownSync(into);
  auto scenar = a ? qobject_cast<Scenario::ProcessModel*>(a->parent()) : nullptr;
  if(!a || !b || !scenar || b->parent() != scenar)
  {
    fail(QStringLiteral("Editor.mergeSyncs: expected two syncs of the same scenario"));
    return ret(nullptr);
  }
  if(a == b)
    return ret(b);
  if(a == &scenar->startTimeSync())
  {
    fail(QStringLiteral("Editor.mergeSyncs: the start of a scenario cannot be merged "
                        "into another sync; merge the other one into it"));
    return ret(nullptr);
  }

  // Merging two syncs joined by a chain of intervals would make it a cycle.
  const auto joined = [&](const Scenario::TimeSyncModel& from,
                          const Scenario::TimeSyncModel& to) {
    std::vector<const Scenario::TimeSyncModel*> stack{&from};
    ossia::hash_set<const Scenario::TimeSyncModel*> seen{&from};
    while(!stack.empty())
    {
      auto sync = stack.back();
      stack.pop_back();
      for(const auto& ev_id : sync->events())
      {
        for(const auto& st_id : scenar->events.at(ev_id).states())
        {
          const auto& state = scenar->states.at(st_id);
          if(!state.nextInterval())
            continue;
          const auto& itv = scenar->intervals.at(*state.nextInterval());
          if(itv.graphal())
            continue;
          auto& next = Scenario::endTimeSync(itv, *scenar);
          if(&next == &to)
            return true;
          if(seen.insert(&next).second)
            stack.push_back(&next);
        }
      }
    }
    return false;
  };
  if(joined(*a, *b) || joined(*b, *a))
  {
    fail(QStringLiteral("Editor.mergeSyncs: these syncs are joined by intervals; "
                        "merging them would make a loop"));
    return ret(nullptr);
  }

  auto [m, _] = macro(*doc);
  m->mergeTimeSyncs(*scenar, a->id(), b->id());
  return ret(b);
}

QObject* EditJsContext::relink(QObject* obj, QObject* startObj, QObject* endObj)
{
  obj = unwrap(obj);
  startObj = unwrap(startObj);
  endObj = unwrap(endObj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "relink", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  auto st = qobject_cast<Scenario::StateModel*>(startObj);
  auto en = qobject_cast<Scenario::StateModel*>(endObj);
  if(!scenar || !st || !en || st->parent() != scenar || en->parent() != scenar)
  {
    fail(QStringLiteral("Editor.relink: expected an interval and two states of its "
                        "scenario"));
    return ret(nullptr);
  }
  if(!itv->processes.empty())
  {
    fail(QStringLiteral("Editor.relink: only an interval without processes can be "
                        "relinked; move its syncs instead"));
    return ret(nullptr);
  }
  if(st == en
     || &Scenario::parentTimeSync(*st, *scenar) == &Scenario::parentTimeSync(*en, *scenar))
  {
    fail(QStringLiteral("Editor.relink: an interval cannot go from a sync to itself"));
    return ret(nullptr);
  }
  if(st->nextInterval() && *st->nextInterval() != itv->id())
  {
    fail(QStringLiteral("Editor.relink: the start state already has an interval "
                        "after it"));
    return ret(nullptr);
  }
  if(en->previousInterval() && *en->previousInterval() != itv->id())
  {
    fail(QStringLiteral("Editor.relink: the end state already has an interval "
                        "before it"));
    return ret(nullptr);
  }

  const auto name = itv->metadata().getName();
  const auto tags = itv->metadata().getTags();
  auto startId = st->id();
  auto endId = en->id();

  auto [m, _] = macro(*doc);

  // Removing the interval takes with it those of its own states that nothing
  // else holds: one that is given as an end of the new link, as its start or
  // as its end, is replaced by a new state on its event first.
  auto goesWithInterval = [&](const Scenario::StateModel& s) {
    if(!s.empty())
      return false;
    if(s.id() == itv->startState())
      return !s.previousInterval();
    if(s.id() == itv->endState())
      return !s.nextInterval();
    return false;
  };
  if(goesWithInterval(*st))
    startId = m->createState(*scenar, st->eventId(), st->heightPercentage()).id();
  if(goesWithInterval(*en))
    endId = m->createState(*scenar, en->eventId(), en->heightPercentage()).id();

  m->removeElements(*scenar, {itv});

  // Removing the interval may take states that were left alone with it.
  if(scenar->states.find(startId) == scenar->states.end()
     || scenar->states.find(endId) == scenar->states.end())
  {
    fail(QStringLiteral("Editor.relink: a state went away with the old interval"));
    return ret(nullptr);
  }
  auto& newStart = scenar->states.at(startId);
  auto& newEnd = scenar->states.at(endId);
  const bool graphal = Scenario::parentTimeSync(newEnd, *scenar).date()
                       <= Scenario::parentTimeSync(newStart, *scenar).date();
  auto& created = m->createInterval(*scenar, startId, endId, graphal);
  submit(*m, new Scenario::Command::ChangeElementName{created, name});
  if(!tags.isEmpty())
    submit(*m, new Scenario::Command::ChangeElementTags{created, tags});
  return ret(&created);
}

void EditJsContext::setDuration(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = expect<Scenario::IntervalModel>(obj, "setDuration", "an interval");
  if(!itv)
    return;
  if(!std::isfinite(ms) || ms <= 0.)
  {
    fail(QStringLiteral("Editor.setDuration: the duration must be a positive number of "
                        "milliseconds"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->resizeInterval(*itv, TimeVal::fromMsecs(ms));
}

std::optional<TimeVal> EditJsContext::timeArgument(
    const QJSValue& v, const char* function, const char* name) const
{
  // TimeVal::fromMsecs converts to int64 flicks: undefined past that range.
  constexpr double max_ms
      = double(std::numeric_limits<int64_t>::max()) / ossia::flicks_per_millisecond<double>
        / 2.;
  if(v.isNumber())
  {
    if(const double ms = v.toNumber(); std::isfinite(ms) && ms >= 0. && ms < max_ms)
      return TimeVal::fromMsecs(ms);
  }
  else if(v.isString())
  {
    // Text holding a bare number is milliseconds as a number is, where
    // parseDuration would read flicks.
    const auto text = v.toString();
    bool bare{};
    if(const double ms = text.toDouble(&bare); bare)
    {
      if(std::isfinite(ms) && ms >= 0. && ms < max_ms)
        return TimeVal::fromMsecs(ms);
    }
    else if(auto t = JS::parseDuration(text))
    {
      return t;
    }
  }
  raise(QStringLiteral(
            "Editor.%1: %2 is a positive number of milliseconds or a duration with "
            "its unit (\"500ms\", \"2s\", \"1min\", \"H:MM:SS.zzz\"), got %3")
            .arg(QLatin1String(function), QLatin1String(name), v.toString()));
  return std::nullopt;
}

void EditJsContext::setDuration(QObject* obj, QString duration)
{
  if(auto t = timeArgument(duration, "setDuration", "the duration"))
    setDuration(obj, t->msec());
}

void EditJsContext::setMinDuration(QObject* obj, QString duration)
{
  if(auto t = timeArgument(duration, "setMinDuration", "the duration"))
    setMinDuration(obj, t->msec());
}

void EditJsContext::setMaxDuration(QObject* obj, QString duration)
{
  if(auto t = timeArgument(duration, "setMaxDuration", "the duration"))
    setMaxDuration(obj, t->msec());
}

QObject* EditJsContext::moveSync(QObject* obj, QString date)
{
  if(auto t = timeArgument(date, "moveSync", "the date"))
    return moveSync(obj, t->msec());
  return ret(nullptr);
}

void EditJsContext::setMinDuration(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = expect<Scenario::IntervalModel>(obj, "setMinDuration", "an interval");
  if(!itv)
    return;
  if(!std::isfinite(ms) || ms < 0.)
  {
    fail(QStringLiteral("Editor.setMinDuration: expected 0 or more milliseconds"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->setIntervalMin(*itv, TimeVal::fromMsecs(ms), ms == 0.);
}

void EditJsContext::setMaxDuration(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = expect<Scenario::IntervalModel>(obj, "setMaxDuration", "an interval");
  if(!itv)
    return;
  const bool infinite = ms < 0.;
  if(!infinite && !std::isfinite(ms))
  {
    fail(QStringLiteral("Editor.setMaxDuration: expected milliseconds, or -1"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->setIntervalMax(*itv, infinite ? TimeVal{} : TimeVal::fromMsecs(ms), infinite);
}

void EditJsContext::setTriggerLatch(QObject* obj, bool latch)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto ts = ownSync(obj);
  if(!ts)
    ts = const_cast<Scenario::TimeSyncModel*>(resolveTimeSync(obj));
  if(!ts)
  {
    fail(QStringLiteral("Editor.setTriggerLatch: expected a sync, an interval, a state "
                        "or an event, got %1")
             .arg(describeObject(obj)));
    return;
  }
  if(ts->latchTrigger() == latch)
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetTimeSyncLatchTrigger{*ts, latch});
}

QObject* EditJsContext::createBox(
    QObject* obj, QString startTime, QString duration, double y, QJSValue options)
{
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  // The box and what the options set on it are one undo step.
  auto [m, _] = macro(*doc);
  auto box = createBox(obj, std::move(startTime), std::move(duration), y);
  auto itv = qobject_cast<Scenario::IntervalModel*>(unwrap(box));
  if(!itv || !options.isObject())
    return box;
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(!scenar)
    return box;
  auto& start = Scenario::startTimeSync(*itv, *scenar);

  const bool startPoint = options.property(QStringLiteral("startPoint")).toBool();
  const bool trigger = options.property(QStringLiteral("trigger")).toBool();
  if(startPoint)
    submit(*m, new Scenario::Command::SetTimeSyncIsStartPoint{start, true});
  if(trigger || startPoint)
    enableTrigger(&start);
  // The engine only starts a start point through its trigger: one that is
  // always true starts the box with the scenario.
  if(startPoint && !trigger)
    submit(*m, new Scenario::Command::SetTrigger{start, State::defaultTrueExpression()});
  if(options.property(QStringLiteral("latch")).toBool())
    submit(*m, new Scenario::Command::SetTimeSyncLatchTrigger{start, true});
  return box;
}
}

namespace JS
{
QObject* EditJsContext::splitSync(QObject* obj, QVariantList events)
{
  obj = unwrap(obj);
  auto doc = ctx();
  auto ts = qobject_cast<Scenario::TimeSyncModel*>(obj);
  auto scenar = ts ? qobject_cast<Scenario::ProcessModel*>(ts->parent()) : nullptr;
  if(!doc || !ts || !scenar)
  {
    fail(QStringLiteral("Editor.splitSync: expected a sync of a scenario, got %1")
             .arg(describeObject(obj)));
    return ret(nullptr);
  }
  std::vector<Id<Scenario::EventModel>> moving;
  for(const auto& v : events)
  {
    auto ev = qobject_cast<Scenario::EventModel*>(unwrap(v.value<QObject*>()));
    if(!ev || ev->timeSync() != ts->id())
    {
      fail(QStringLiteral("Editor.splitSync: every event must be one of the sync's"));
      return ret(nullptr);
    }
    moving.push_back(ev->id());
  }
  if(moving.empty() || moving.size() >= ts->events().size())
  {
    fail(QStringLiteral(
        "Editor.splitSync: move some of the sync's events, not none or all of them"));
    return ret(nullptr);
  }
  auto [m, _] = macro(*doc);
  auto cmd = new Scenario::Command::SplitTimeSync{*ts, moving};
  submit(*m, cmd);
  auto it = scenar->timeSyncs.find(cmd->newTimeSync());
  return ret(it != scenar->timeSyncs.end() ? &*it : nullptr);
}

QObject* EditJsContext::detachState(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  auto st = qobject_cast<Scenario::StateModel*>(obj);
  auto scenar = st ? qobject_cast<Scenario::ProcessModel*>(st->parent()) : nullptr;
  if(!doc || !st || !scenar)
  {
    fail(QStringLiteral("Editor.detachState: expected a state of a scenario, got %1")
             .arg(describeObject(obj)));
    return ret(nullptr);
  }
  auto [m, _] = macro(*doc);
  auto evId = st->eventId();
  if(scenar->events.at(evId).states().size() > 1)
  {
    auto cmd = new Scenario::Command::SplitEvent{*scenar, evId, {st->id()}};
    submit(*m, cmd);
    evId = cmd->newEvent();
  }
  auto& ev = scenar->events.at(evId);
  auto& ts = scenar->timeSyncs.at(ev.timeSync());
  if(ts.events().size() > 1)
  {
    auto cmd = new Scenario::Command::SplitTimeSync{ts, {evId}};
    submit(*m, cmd);
    return ret(&scenar->timeSyncs.at(cmd->newTimeSync()));
  }
  return ret(&ts);
}

double EditJsContext::freeY(QObject* obj, double startMs, double durationMs, double from)
{
  obj = unwrap(obj);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(obj);
  if(!scenar)
  {
    fail(QStringLiteral("Editor.freeY: expected a scenario, got %1")
             .arg(describeObject(obj)));
    return 1.;
  }
  const double end = startMs + std::max(durationMs, 0.);
  // Boxes are drawn about this tall, in the scenario's 0 to 1 height.
  constexpr double band = 0.06;
  std::vector<double> taken;
  for(auto& itv : scenar->intervals)
  {
    const double a = itv.date().msec();
    const double b = a + itv.duration.defaultDuration().msec();
    if(b > startMs && a < end)
      taken.push_back(itv.heightPercentage());
  }
  for(double y = std::clamp(from, 0., 1.); y <= 0.95; y += 0.01)
  {
    bool free = true;
    for(double t : taken)
      if(std::abs(t - y) < band)
        free = false;
    if(free)
      return y;
  }
  return 1.;
}
}
