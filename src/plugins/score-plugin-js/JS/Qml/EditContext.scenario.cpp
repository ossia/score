#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Process/ProcessHost.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#if defined(SCORE_JS_HAS_CLIPS)
#include <Clips/Launcher/LauncherClip.hpp>
#include <Clips/Track/TrackClip.hpp>
#endif
#include <Scenario/Commands/Scene/SceneProcessCommands.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Event/SplitEvent.hpp>
#include <Scenario/Commands/TimeSync/SplitTimeSync.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Metadata/ChangeElementComments.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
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
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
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
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <JS/ApplicationPlugin.hpp>

#include <core/document/Document.hpp>

#include <QJsonArray>
#include <JS/Commands/ScriptCommand.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/ParseDuration.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMap.hpp>

#include <ossia/dataflow/texture_port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/math/safe_math.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QDebug>
#include <QJsonDocument>

#include <QMetaType>
#include <QSize>
#include <QTime>

#include <algorithm>
#include <cmath>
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

EditJsContext::EditJsContext()
{
  registerRenderSizeConverter<QSize>();
  registerRenderSizeConverter<QSizeF>();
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
  auto doc = readCtx();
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

//! Two seconds, with a warning, for a text that cannot be read; nothing in
//! strict mode, where that is an error.
static std::optional<TimeVal>
boxDuration(const EditJsContext& self, const char* function, const QString& dur)
{
  if(auto t = JS::parseDuration(dur); t && !t->infinite())
    return t;
  self.fail(QStringLiteral(
                "Editor.%1: cannot read the duration \"%2\" (flicks, "
                "\"500ms\", \"2s\", \"1min\" or \"H:MM:SS.zzz\")%3")
                .arg(
                    QLatin1String(function), dur,
                    self.strict() ? QString{} : QStringLiteral("; using 2 s")));
  if(self.strict())
    return std::nullopt;
  return TimeVal{ossia::flicks_per_second<int64_t> * 2};
}

Process::ProcessModelFactory*
findProcess(const score::DocumentContext& ctx, const QString& name)
{
  auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();
  if(name.trimmed().length() == 36)
  {
    try
    {
      if(auto f = factories.get(UuidKey<Process::ProcessModel>::fromString(name.trimmed())))
        return f;
    }
    catch(...)
    {
    }
  }
  auto it = ossia::find_if(factories, [&](const Process::ProcessModelFactory& f) {
    return f.prettyName().compare(name, Qt::CaseInsensitive) == 0;
  });
  return it != factories.end() ? &*it : nullptr;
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

  const auto f = findProcess(*doc, name);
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
  else if(holdsLanesOrPads(interval))
  {
    auto [m, _] = macro(*doc);
    created = createInLaneOrPad(*m, *interval, *f, data, *doc);
    if(!created)
      _.rollback();
  }
  else if(auto host = Process::asHost(interval))
  {
    auto [m, _] = macro(*doc);
    created = m->createChildProcess(
        host->hostProcess(), f->concreteKey(), data, Scenario::newChildPosition(*host));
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
  auto doc = readCtx();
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
  auto doc = readCtx();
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

#if defined(SCORE_JS_HAS_CLIPS)
  // A clip has the comment of what it plays
  if(auto placed = qobject_cast<Clips::TrackClip*>(sel))
    sel = &placed->content();
  else if(auto launched = qobject_cast<Clips::LauncherClip*>(sel))
    sel = &launched->content();
#endif

  if(!qobject_cast<Scenario::IntervalModel*>(sel) && !qobject_cast<Scenario::EventModel*>(sel)
     && !qobject_cast<Scenario::StateModel*>(sel)
     && !qobject_cast<Scenario::TimeSyncModel*>(sel)
     && !qobject_cast<Process::ProcessModel*>(sel))
  {
    fail(QStringLiteral(
             "Editor.setComment: expected an interval, event, state, sync, "
             "process or clip, got %1")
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
  process = unwrap(process);
  auto doc = ctx();
  if(!doc)
    return;
  auto p = expect<Process::ProcessModel>(process, "setFolded", "a process");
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
  interval = unwrap(interval);
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = expect<Scenario::IntervalModel>(interval, "autoLayout", "an interval");
  if(!itv)
    return;

  std::vector<const Process::ProcessModel*> nodes;
  nodes.reserve(processes.size());
  for(const auto& v : processes)
  {
    auto p = expect<Process::ProcessModel>(
        unwrap(v.value<QObject*>()), "autoLayout", "a list of processes");
    if(!p)
      return;
    if(p->parent() == itv)
      nodes.push_back(p);
  }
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
  if(!doc || renamePort(sel, new_name))
    return;

#if defined(SCORE_JS_HAS_CLIPS)
  // A clip has the name of what it plays
  auto placed = qobject_cast<Clips::TrackClip*>(sel);
  auto launched = qobject_cast<Clips::LauncherClip*>(sel);
  if(placed)
    sel = &placed->content();
  else if(launched)
    sel = &launched->content();
  if((placed || launched) && new_name.isEmpty())
    new_name = QStringLiteral("%1.0").arg(Metadata<PrettyName_k, Clips::TrackClip>::get());
#endif

  if(!qobject_cast<Scenario::IntervalModel*>(sel) && !qobject_cast<Scenario::EventModel*>(sel)
     && !qobject_cast<Scenario::StateModel*>(sel)
     && !qobject_cast<Scenario::TimeSyncModel*>(sel)
     && !qobject_cast<Process::ProcessModel*>(sel))
  {
    fail(QStringLiteral(
             "Editor.setName: expected an interval, event, state, sync, process, "
             "clip or port added by the user, got %1")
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
  if(duration.impl < 0)
  {
    self.fail(QStringLiteral("Editor.createBox: the duration cannot be negative"));
    return false;
  }
  if((start + duration).infinite())
  {
    self.fail(QStringLiteral("Editor.createBox: the box ends too late for a score"));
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

  const auto t0 = boxDuration(*this, "createBox", startTime);
  if(!t0)
    return ret(nullptr);
  const auto tdur = boxDuration(*this, "createBox", duration);
  if(!tdur)
    return ret(nullptr);

  if(!validBox(*this, *t0, *tdur))
    return ret(nullptr);

  return createBoxAt(*doc, *scenar, *t0, *tdur, y);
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

  if(!ossia::safe_isfinite(startTimeFlicks) || !ossia::safe_isfinite(durationFlicks))
  {
    fail(QStringLiteral("Editor.createBox: the start and the duration must be numbers"));
    return ret(nullptr);
  }
  const auto t0 = saturatedTime(startTimeFlicks);
  const auto tdur = saturatedTime(durationFlicks);
  if(!validBox(*this, t0, tdur))
    return ret(nullptr);

  return createBoxAt(*doc, *scenar, t0, tdur, y);
}

QObject* EditJsContext::createBoxAt(
    const score::DocumentContext& doc, const Scenario::ProcessModel& scenar, TimeVal start,
    TimeVal duration, double y)
{
  // As a box drawn from a double-click in the scenario: its time sync is a
  // start point with a trigger, in the same undo step.
  auto [m, _] = macro(doc);
  auto& itv = m->createBox(scenar, start, start + duration, y);
  Scenario::addStartOnPlayTrigger(*m, Scenario::startTimeSync(itv, scenar));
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
  const auto parsed = boxDuration(*this, "createIntervalAfter", duration);
  if(!parsed)
    return ret(nullptr);
  const auto tdur = *parsed;
  if(tdur.impl < 0)
  {
    fail(QStringLiteral("Editor.createIntervalAfter: the duration cannot be negative"));
    return ret(nullptr);
  }
  if((t0 + tdur).infinite())
  {
    fail(QStringLiteral(
        "Editor.createIntervalAfter: the interval ends too late for a score"));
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
  auto doc = readCtx();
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

  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
  auto doc = readCtx();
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

  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
  auto doc = readCtx();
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
  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endState", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endEvent", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto itv = expect<Scenario::IntervalModel>(obj, "endSync", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(itv->parent());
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
    else if(qobject_cast<Scenario::SceneModel*>(proc->parent()))
    {
      auto [m, _] = macro(*doc);
      submit(*m, new Scenario::Command::RemoveSceneProcess{*proc});
    }
    else if(auto host = Process::asHost(proc->parent()))
    {
      if(host->ownsChild(*proc))
      {
        fail(QStringLiteral("Editor.remove: remove the ports of the process instead"));
        return;
      }
      auto [m, _] = macro(*doc);
      while(auto link = Scenario::closeChain(*proc, *doc))
        submit(*m, link);
      if(auto cmd = host->forgetChild(*proc))
        submit(*m, cmd);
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
  else if(removeClip(obj) || removePort(obj))
  {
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

static QVariant messageToJs(const ossia::value& v)
{
  if(v.get_type() == ossia::val_type::IMPULSE)
    return QVariant::fromValue(nullptr);
  return v.apply(ossia::qt::ossia_to_qvariant{});
}

//! The value of a message from a script: messages() gives null for an impulse
static ossia::value messageValue(const QVariantMap& msg)
{
  const auto it = msg.find("value");
  if(it == msg.end())
    return {};
  if(!it->isValid() || it->isNull())
    return ossia::impulse{};
  return ossia::qt::qt_to_ossia{}(*it);
}

//! The messages of a list from a script; those that are not are left out
static Messages::DatedMessages datedMessages(const QVariantList& msgs, bool withValues)
{
  Messages::DatedMessages r;
  r.reserve(msgs.size());
  for(const QVariant& msg : msgs)
  {
    const QVariantMap obj = msg.toMap();
    bool ok{};
    const double date = obj["date"].toDouble(&ok);
    if(!ok || !ossia::safe_isfinite(date) || date < 0. || date > 1e12)
      continue;
    auto addr = State::parseAddressAccessor(obj["address"].toString());
    if(!addr)
      continue;
    auto val = messageValue(obj);
    if(withValues && !val.valid())
      continue;
    std::optional<Messages::Kind> kind;
    if(const auto it = obj.find("event"); it != obj.end())
      kind = it->toBool() ? Messages::Kind::Event : Messages::Kind::State;
    r.push_back(
        {TimeVal{int64_t(std::llround(date * ossia::flicks_per_millisecond<double>))},
         State::Message{std::move(*addr), std::move(val)}, kind});
  }
  return r;
}

QVariantList messagesToJs(const State::MessageList& messages)
{
  QVariantList ret;
  ret.reserve(messages.size());
  for(const auto& msg : messages)
  {
    ret.push_back(
        QVariantMap{
            {"address", msg.address.toString()},
            {"value", messageToJs(msg.value)}});
  }
  return ret;
}

State::MessageList messagesFromJs(const QVariantList& messages)
{
  State::MessageList res;
  res.reserve(messages.size());
  for(const QVariant& msg : messages)
  {
    const QVariantMap& obj = msg.toMap();
    if(auto addr = State::parseAddressAccessor(obj["address"].toString()))
      if(auto val = messageValue(obj); val.valid())
        res.push_back(State::Message{std::move(*addr), std::move(val)});
  }
  return res;
}

int firstNotMessage(const QVariantList& messages)
{
  for(qsizetype i = 0; i < messages.size(); i++)
  {
    const QVariantMap obj = messages[i].toMap();
    if(!obj["value"].isValid() || !messageValue(obj).valid()
       || !State::parseAddressAccessor(obj["address"].toString()))
      return int(i);
  }
  return -1;
}

QVariantList EditJsContext::messages(QObject* obj)
{
  obj = unwrap(obj);
  QVariantList ret;
  if(!obj)
    return ret;

  auto doc = readCtx();
  if(!doc)
    return ret;

  if(auto p = qobject_cast<Messages::ProcessModel*>(obj))
  {
    ret.reserve(p->messages().size());
    for(const auto& m : p->messages())
      if(const auto* lane = p->lane(m.lane))
        ret.push_back(
            QVariantMap{
                {"address", lane->address.toString()},
                {"value", messageToJs(m.value)},
                {"date", m.date.msec()},
                {"event", lane->kind == Messages::Kind::Event}});
    return ret;
  }

  auto s = expect<Scenario::StateModel>(obj, "messages", "a state or a Messages process");
  if(!s)
    return ret;

  return messagesToJs(Process::flatten(s->messages().rootNode()));
}

void EditJsContext::setMessages(QObject* obj, QVariantList msgs)
{
  obj = unwrap(obj);
  if(!obj)
    return;

  auto doc = ctx();
  if(!doc)
    return;

  if(auto p = qobject_cast<Messages::ProcessModel*>(obj))
  {
    if(auto c = Messages::replaceMessages(*p, datedMessages(msgs, true)); !c.empty())
    {
      auto [m, _] = macro(*doc);
      submit(*m, new Messages::EditMessages{*p, std::move(c)});
    }
    return;
  }

  auto s
      = expect<Scenario::StateModel>(obj, "setMessages", "a state or a Messages process");
  if(!s)
    return;

  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::ReplaceState{*s, messagesFromJs(msgs)});
}

void EditJsContext::addMessages(QObject* obj, QVariantList msgs)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto p = require<Messages::ProcessModel>(
      unwrap(obj), "addMessages", "a Messages process");
  if(!p)
    return;
  if(auto c = Messages::addMessages(*p, datedMessages(msgs, true)); !c.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Messages::EditMessages{*p, std::move(c)});
  }
}

void EditJsContext::removeMessages(QObject* obj, QVariantList msgs)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto p = require<Messages::ProcessModel>(
      unwrap(obj), "removeMessages", "a Messages process");
  if(!p)
    return;

  std::vector<int64_t> removed;
  for(const auto& m : datedMessages(msgs, false))
    if(const auto* lane = p->lane(m.message.address))
      for(auto i = p->firstAt(m.date);
          i < std::ssize(p->messages()) && p->messages()[i].date == m.date; i++)
        if(p->messages()[i].lane == lane->id)
          removed.push_back(i);
  std::ranges::sort(removed);
  removed.erase(std::ranges::unique(removed).begin(), removed.end());
  if(removed.empty())
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Messages::EditMessages{*p, Messages::removeMessages(*p, removed)});
}

void EditJsContext::replaceAddress(QObjectList objects, QString before, QString after)
{
  for(auto& o : objects)
  {
    const bool given = o;
    o = unwrap(o);
    if(o)
      continue;
    if(!given)
      fail(QStringLiteral("Editor.replaceAddress: expected objects, got null"));
    return;
  }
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
  auto scenar = obj ? dynamic_cast<Scenario::ScenarioInterface*>(obj->parent()) : nullptr;
  if(!scenar)
    return nullptr;
  if(auto ev = qobject_cast<Scenario::EventModel*>(obj))
    return &Scenario::parentTimeSync(*ev, *scenar);
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    return &Scenario::parentTimeSync(*st, *scenar);
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
    return &Scenario::endTimeSync(*itv, *scenar);
  return nullptr;
}

// A condition belongs to an event; a state means the event it sits on.
static const Scenario::EventModel* resolveEvent(QObject* obj)
{
  if(auto e = qobject_cast<Scenario::EventModel*>(obj))
    return e;
  if(auto st = qobject_cast<Scenario::StateModel*>(obj))
    if(auto scenar = dynamic_cast<Scenario::ScenarioInterface*>(st->parent()))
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

  using namespace Scenario::Command;
  if(auto cmd = doc->app.interfaces<TriggerCommandFactoryList>().make(
         &TriggerCommandFactory::make_addTriggerCommand, *ts))
  {
    auto [m, _] = macro(*doc);
    submit(*m, cmd);
  }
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
  auto doc = readCtx();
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
  auto doc = readCtx();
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
  auto doc = readCtx();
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

  using namespace Scenario::Command;
  if(auto cmd = doc->app.interfaces<TriggerCommandFactoryList>().make(
         &TriggerCommandFactory::make_removeTriggerCommand, *ts))
  {
    auto [m, _] = macro(*doc);
    submit(*m, cmd);
  }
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
  if(flicks.infinite())
  {
    fail(QStringLiteral("Editor.setIntervalDuration: the duration is too long for a score"));
    return;
  }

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
  if(flicks.infinite())
  {
    fail(QStringLiteral("Editor.setIntervalMinDuration: the duration is too long for a score"));
    return;
  }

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
  auto doc = readCtx();
  if(!doc)
    return;

  auto i = expect<Scenario::IntervalModel>(object, "setIntervalSpeed", "an interval");
  if(!i)
    return;

  i->duration.setSpeed(s);
}

void EditJsContext::setIntervalQuantization(QObject* object, double bars)
{
  object = unwrap(object);
  auto doc = ctx();
  if(!doc)
    return;

  auto i
      = expect<Scenario::IntervalModel>(object, "setIntervalQuantization", "an interval");
  if(!i || !ossia::safe_isfinite(bars))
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

static TimeVal
earliestDate(const Scenario::TimeSyncModel& sync, const Scenario::ProcessModel& scenar)
{
  auto res = TimeVal::zero();
  for(const auto& ev_id : sync.events())
  {
    for(const auto& st_id : scenar.events.at(ev_id).states())
    {
      const auto& previous = scenar.states.at(st_id).previousInterval();
      if(!previous)
        continue;
      const auto& itv = scenar.intervals.at(*previous);
      if(!itv.graphal())
        res = std::max(res, Scenario::startTimeSync(itv, scenar).date());
    }
  }
  return res;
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
    raise(QStringLiteral(
              "Editor.moveSync: expected a sync, a state or an event of a "
              "scenario, got %1")
              .arg(describeObject(obj)));
    return ret(nullptr);
  }
  const auto time = timeFromMsecs(ms);
  if(!time)
  {
    raise(QStringLiteral(
        "Editor.moveSync: the date must be a positive number of "
        "milliseconds"));
    return ret(nullptr);
  }
  if(ts == &scenar->startTimeSync() || ts->events().empty())
  {
    raise(QStringLiteral("Editor.moveSync: the start of a scenario does not move"));
    return ret(nullptr);
  }
  if(*time < earliestDate(*ts, *scenar))
  {
    raise(QStringLiteral(
              "Editor.moveSync: an interval that ends on this sync starts "
              "after %1 ms")
              .arg(ms));
    return ret(nullptr);
  }

  auto [m, _] = macro(*doc);
  submit(
      *m, new Scenario::Command::MoveEventMeta{
              *scenar, ts->events().front(), *time, 0.,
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
    raise(QStringLiteral("Editor.mergeSyncs: expected two syncs of the same scenario"));
    return ret(nullptr);
  }
  if(a == b)
    return ret(b);
  if(a == &scenar->startTimeSync())
  {
    raise(QStringLiteral(
        "Editor.mergeSyncs: the start of a scenario cannot be merged "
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
    raise(QStringLiteral(
        "Editor.mergeSyncs: these syncs are joined by intervals; "
        "merging them would make a loop"));
    return ret(nullptr);
  }
  if(b->date() < earliestDate(*a, *scenar))
  {
    raise(QStringLiteral(
        "Editor.mergeSyncs: an interval that ends on the first sync "
        "starts after the second one"));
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
  auto itv = require<Scenario::IntervalModel>(obj, "relink", "an interval");
  if(!itv)
    return ret(nullptr);
  auto scenar = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  auto st = qobject_cast<Scenario::StateModel*>(startObj);
  auto en = qobject_cast<Scenario::StateModel*>(endObj);
  if(!scenar || !st || !en || st->parent() != scenar || en->parent() != scenar)
  {
    raise(QStringLiteral(
        "Editor.relink: expected an interval and two states of its "
        "scenario"));
    return ret(nullptr);
  }
  if(!itv->processes.empty())
  {
    raise(QStringLiteral(
        "Editor.relink: only an interval without processes can be "
        "relinked; move its syncs instead"));
    return ret(nullptr);
  }
  if(st == en
     || &Scenario::parentTimeSync(*st, *scenar) == &Scenario::parentTimeSync(*en, *scenar))
  {
    raise(QStringLiteral("Editor.relink: an interval cannot go from a sync to itself"));
    return ret(nullptr);
  }
  if(st->nextInterval() && *st->nextInterval() != itv->id())
  {
    raise(QStringLiteral(
        "Editor.relink: the start state already has an interval "
        "after it"));
    return ret(nullptr);
  }
  if(en->previousInterval() && *en->previousInterval() != itv->id())
  {
    raise(QStringLiteral(
        "Editor.relink: the end state already has an interval "
        "before it"));
    return ret(nullptr);
  }

  const auto name = itv->metadata().getName();
  const auto tags = itv->metadata().getTags();
  auto startId = st->id();
  auto endId = en->id();

  auto [m, call] = macro(*doc);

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
    call.rollback();
    raise(QStringLiteral("Editor.relink: a state went away with the old interval"));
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
  auto itv = require<Scenario::IntervalModel>(obj, "setDuration", "an interval");
  if(!itv)
    return;
  const auto time = timeFromMsecs(ms);
  if(!time || time->impl == 0)
  {
    raise(QStringLiteral(
        "Editor.setDuration: the duration must be a positive number of "
        "milliseconds"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->resizeInterval(*itv, *time);
}

std::optional<TimeVal> EditJsContext::timeArgument(
    const QJSValue& v, const char* function, const char* name) const
{
  if(v.isNumber())
  {
    if(const auto t = timeFromMsecs(v.toNumber()))
      return t;
  }
  else if(v.isString())
  {
    // Text holding a bare number is milliseconds as a number is, where
    // parseDuration would read flicks.
    const auto text = v.toString();
    bool bare{};
    if(const double ms = text.toDouble(&bare); bare)
    {
      if(const auto t = timeFromMsecs(ms))
        return t;
    }
    else if(auto t = JS::parseDuration(text); t && !t->infinite())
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
  auto itv = require<Scenario::IntervalModel>(obj, "setMinDuration", "an interval");
  if(!itv)
    return;
  const auto time = timeFromMsecs(ms);
  if(!time)
  {
    raise(QStringLiteral("Editor.setMinDuration: expected 0 or more milliseconds"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->setIntervalMin(*itv, *time, ms == 0.);
}

void EditJsContext::setMaxDuration(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto itv = require<Scenario::IntervalModel>(obj, "setMaxDuration", "an interval");
  if(!itv)
    return;
  const bool infinite = ms < 0.;
  const auto time = infinite ? TimeVal{} : timeFromMsecs(ms);
  if(!time)
  {
    raise(QStringLiteral("Editor.setMaxDuration: expected milliseconds, or -1"));
    return;
  }
  auto [m, _] = macro(*doc);
  m->setIntervalMax(*itv, *time, infinite);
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
    raise(QStringLiteral(
              "Editor.setTriggerLatch: expected a sync, an interval, a state "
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
  if(!readArguments("createBox", {&obj}, {}, {&options}))
    return ret(nullptr);
  auto doc = ctx();
  if(!doc || !checkOptions(options, "createBox", {"startPoint", "trigger", "latch"}))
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
    raise(QStringLiteral("Editor.splitSync: expected a sync of a scenario, got %1")
              .arg(describeObject(obj)));
    return ret(nullptr);
  }
  std::vector<Id<Scenario::EventModel>> moving;
  moving.reserve(events.size());
  for(const auto& v : events)
  {
    auto ev = qobject_cast<Scenario::EventModel*>(unwrap(v.value<QObject*>()));
    if(!ev || ev->parent() != scenar || !ossia::contains(ts->events(), ev->id()))
    {
      raise(QStringLiteral("Editor.splitSync: every event must be one of the sync's"));
      return ret(nullptr);
    }
    if(ossia::contains(moving, ev->id()))
    {
      raise(QStringLiteral("Editor.splitSync: %1 is given twice").arg(describeObject(ev)));
      return ret(nullptr);
    }
    if(ossia::contains(moving, ev->id()))
    {
      fail(QStringLiteral("Editor.splitSync: %1 is given twice").arg(describeObject(ev)));
      return ret(nullptr);
    }
    moving.push_back(ev->id());
  }
  if(moving.empty() || moving.size() >= ts->events().size())
  {
    raise(QStringLiteral(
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
    raise(QStringLiteral("Editor.detachState: expected a state of a scenario, got %1")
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
    raise(QStringLiteral("Editor.freeY: expected a scenario, got %1")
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
