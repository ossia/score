// Launching and stopping intervals from the GUI thread, and the model
// settings a launcher needs: execution modes, exclusive groups, quantization,
// loops, tempo.
#include <Process/Commands/Properties.hpp>
#include <Process/Process.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Scenario/Properties.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/ParseDuration.hpp>
#include <JS/Qml/ParseOptions.hpp>
#include <JS/Qml/ParseQuantization.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/document/Document.hpp>

#include <Transport/DocumentPlugin.hpp>

#include <ossia/math/safe_math.hpp>

#include <QPointer>
#include <QTimer>

namespace JS
{
namespace
{
Execution::ScenarioComponentBase* scenarioComponent(const Scenario::IntervalModel& itv)
{
  auto sc = qobject_cast<Scenario::ProcessModel*>(itv.parent());
  if(!sc)
    return nullptr;
  return score::findComponent<Execution::ScenarioComponentBase>(sc->components());
}

//! The launches asked while the document of `exec` was stopped: the document
//! starts once and they are carried out together, in the order they were
//! asked, as if asked while playing. The last launch of an interval counts.
struct PendingLaunches final : QObject
{
  struct Launch
  {
    QPointer<Scenario::IntervalModel> interval;
    QPointer<const Scenario::IntervalModel> legato, after;
    Execution::ScenarioComponentBase::LaunchOptions options;
  };
  std::vector<Launch> launches;

  static QString name() { return QStringLiteral("JS::PendingLaunches"); }
  static PendingLaunches* of(Execution::DocumentPlugin& exec)
  {
    return static_cast<PendingLaunches*>(
        exec.findChild<QObject*>(name(), Qt::FindDirectChildrenOnly));
  }

  explicit PendingLaunches(Execution::DocumentPlugin& exec)
      : QObject{&exec}
  {
    setObjectName(name());
    // The execution components are there one turn after the start.
    connect(&exec, &Execution::DocumentPlugin::started, this, [this] {
      QTimer::singleShot(0, this, [this] { flush(); });
    });
    if(auto transport = exec.context().doc.findPlugin<Transport::DocumentPlugin>())
      connect(transport, &Transport::DocumentPlugin::stop, this, [this] {
        launches.clear();
        close();
      });
    if(auto plug = score::GUIAppContext()
                       .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
      connect(
          &plug->execution(), &Scenario::ScenarioExecution::launchDropped, this,
          [this](Scenario::IntervalModel* itv) {
        if(itv)
          std::erase_if(launches, [itv](const Launch& l) {
            return l.interval == itv || (l.options.after && l.after == itv);
          });
      });
    QTimer::singleShot(5000, this, [this] {
      if(!launches.empty())
        qWarning() << "Editor.launch: the document did not start, nothing was launched";
      close();
    });
  }

  void add(
      Scenario::IntervalModel& itv,
      const Execution::ScenarioComponentBase::LaunchOptions& opt)
  {
    remove(itv);
    launches.push_back({&itv, opt.legatoFrom, opt.after, opt});
  }

  bool remove(const Scenario::IntervalModel& itv)
  {
    return std::erase_if(launches, [&](const Launch& l) { return l.interval == &itv; })
           > 0;
  }

  void flush()
  {
    for(auto& l : std::exchange(launches, {}))
    {
      if(!l.interval || (l.options.after && !l.after))
        continue;
      if(!l.legato)
        l.options.legatoFrom = nullptr;
      if(auto comp = scenarioComponent(*l.interval))
        comp->launchInterval(*l.interval, l.options);
      else
        qWarning().noquote() << QStringLiteral("Editor.launch: %1 is not playing")
                                    .arg(describeObject(l.interval));
    }
    close();
  }

  //! Launches asked from now on are not for this list.
  void close()
  {
    setObjectName({});
    deleteLater();
  }
};
}

//! False if no launch of `itv` was waiting for its document to start.
static bool forgetPendingLaunch(Scenario::IntervalModel& itv)
{
  auto exec
      = score::IDocument::documentContext(itv).findPlugin<Execution::DocumentPlugin>();
  auto pending = exec ? PendingLaunches::of(*exec) : nullptr;
  const bool forgotten = pending && pending->remove(itv);
  if(auto plug = score::GUIAppContext()
                     .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
    plug->execution().launchDropped(&itv);
  return forgotten;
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

bool EditJsContext::quantizeOption(
    const QJSValue& options, const char* function, std::optional<double>& rate) const
{
  for(auto key : {"quantization", "quantize"})
  {
    if(!hasOption(options, key))
      continue;
    rate = parseQuantization(options.property(QLatin1String(key)));
    if(!rate)
    {
      raise(QStringLiteral("Editor.%1: %2 is %3")
                .arg(
                    QLatin1String(function), QLatin1String(key),
                    QLatin1String(quantizationHelp)));
      return false;
    }
  }
  return true;
}

bool EditJsContext::timeOption(
    const QJSValue& options, const char* function, const char* key,
    std::optional<TimeVal>& time) const
{
  if(!hasOption(options, key))
    return true;
  time = timeArgument(options.property(QLatin1String(key)), function, key);
  return time.has_value();
}

std::optional<int> EditJsContext::newPlace(
    double index, std::size_t count, const char* function) const
{
  if(index == -1.)
    return int(count);
  if(index >= 0. && index <= double(count) && index == std::trunc(index))
    return int(index);
  raise(QStringLiteral("Editor.%1: the index goes from 0 to %2, or is -1 for the end")
            .arg(QLatin1String(function))
            .arg(count));
  return std::nullopt;
}

void EditJsContext::launch(QObject* obj, QJSValue options)
{
  if(!readArguments("launch", {&obj}, {}, {&options}))
    return;
  obj = unwrap(obj);
  if(requestClip(obj, ClipRequest::Launch, options, "launch"))
    return;
  auto itv = require<Scenario::IntervalModel>(
      obj, "launch", "an interval or a clip of a launcher");
  if(!itv || !readCtx())
    return;

  Execution::ScenarioComponentBase::LaunchOptions opt;
  std::optional<double> rate;
  if(!checkOptions(
         options, "launch",
         {"quantize", "quantization", "at", "from", "fadeIn", "legatoFrom", "after"})
     || !quantizeOption(options, "launch", rate))
    return;
  opt.quantization = rate.value_or(opt.quantization);
  if(options.isObject())
  {
    std::optional<TimeVal> from, fade;
    if(!timeOption(options, "launch", "at", opt.at)
       || !timeOption(options, "launch", "from", from)
       || !timeOption(options, "launch", "fadeIn", fade))
      return;
    opt.from = from.value_or(TimeVal{});
    opt.fade = fade.value_or(TimeVal{});
    if(hasOption(options, "after"))
    {
      if(opt.at || opt.quantization >= 0. || hasOption(options, "legatoFrom"))
      {
        raise(QStringLiteral(
            "Editor.launch: after says when the interval starts; it does not go with "
            "at, quantize or legatoFrom"));
        return;
      }
      opt.after = qobject_cast<Scenario::IntervalModel*>(
          unwrap(options.property(QStringLiteral("after")).toQObject()));
      if(!opt.after || opt.after == itv || opt.after->parent() != itv->parent())
      {
        raise(QStringLiteral(
            "Editor.launch: after is another interval of the same scenario"));
        return;
      }
    }
    if(hasOption(options, "legatoFrom"))
    {
      opt.legatoFrom = qobject_cast<Scenario::IntervalModel*>(
          unwrap(options.property(QStringLiteral("legatoFrom")).toQObject()));
      if(!opt.legatoFrom || opt.legatoFrom->parent() != itv->parent())
      {
        raise(QStringLiteral(
            "Editor.launch: legatoFrom is an interval of the same scenario"));
        return;
      }
    }
  }

  auto doc = shownDocumentOf(*itv, "launch");
  auto exec = doc ? doc->context().findPlugin<Execution::DocumentPlugin>() : nullptr;
  if(!exec)
    return;

  auto pending = PendingLaunches::of(*exec);
  if(exec->isPlaying() && !pending)
  {
    if(auto comp = scenarioComponent(*itv))
      comp->launchInterval(*itv, opt);
    else
      raise(QStringLiteral("Editor.launch: %1 is not playing").arg(describeObject(itv)));
    return;
  }

  // Stopped, or started for launches that are still waiting: this one joins
  // them, after those asked before it.
  if(pending)
  {
    pending->add(*itv, opt);
    return;
  }
  pending = new PendingLaunches{*exec};
  pending->add(*itv, opt);
  if(auto plug = score::GUIAppContext()
                     .findGuiApplicationPlugin<Engine::ApplicationPlugin>())
    plug->execution().request_play_global(true);
}

void EditJsContext::release(QObject* obj)
{
  obj = unwrap(obj);
  if(!requestClip(obj, ClipRequest::Release, {}, "release"))
    raise(QStringLiteral("Editor.release: expected a clip of a launcher, got %1")
              .arg(describeObject(obj)));
}

void EditJsContext::stop(QObject* obj, QJSValue options)
{
  if(!readArguments("stop", {&obj}, {}, {&options}))
    return;
  obj = unwrap(obj);
  if(requestClip(obj, ClipRequest::Stop, options, "stop"))
    return;
  auto itv = require<Scenario::IntervalModel>(
      obj, "stop", "an interval, a clip launcher or one of its clips");
  if(!itv || !readCtx())
    return;
  Execution::ScenarioComponentBase::StopOptions opt;
  std::optional<double> rate;
  if(!checkOptions(
         options, "stop", {"quantize", "quantization", "at", "fadeOut", "mode"})
     || !quantizeOption(options, "stop", rate))
    return;
  opt.quantization = rate.value_or(opt.quantization);
  if(options.isObject())
  {
    std::optional<TimeVal> fade;
    if(!timeOption(options, "stop", "at", opt.at)
       || !timeOption(options, "stop", "fadeOut", fade))
      return;
    opt.fade = fade.value_or(TimeVal{});
    if(hasOption(options, "mode"))
    {
      const auto m = options.property(QStringLiteral("mode")).toString();
      using M = Execution::ScenarioComponentBase::StopMode;
      if(m == QLatin1String("finish"))
        opt.mode = M::Finish;
      else if(m == QLatin1String("loopEnd"))
        opt.mode = M::LoopEnd;
      else if(m != QLatin1String("stop"))
      {
        raise(QStringLiteral(
            "Editor.stop: mode is one of \"stop\", \"finish\", \"loopEnd\""));
        return;
      }
    }
  }
  const bool forgotten = forgetPendingLaunch(*itv);
  if(auto comp = scenarioComponent(*itv))
    comp->stopInterval(*itv, opt);
  else if(!forgotten)
    raise(QStringLiteral("Editor.stop: %1 is not playing").arg(describeObject(itv)));
}

void EditJsContext::cancel(QObject* obj)
{
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "cancel", "an interval");
  if(!itv || !readCtx())
    return;
  const bool forgotten = forgetPendingLaunch(*itv);
  if(auto comp = scenarioComponent(*itv))
    comp->cancelInterval(*itv);
  else if(!forgotten)
    raise(QStringLiteral("Editor.cancel: %1 is not playing").arg(describeObject(itv)));
}

void EditJsContext::setExecutionMode(QObject* obj, QString mode)
{
  obj = unwrap(obj);
  auto sc = require<Scenario::ProcessModel>(obj, "setExecutionMode", "a scenario");
  auto doc = ctx();
  if(!sc || !doc)
    return;
  bool exclusive{}, groups{};
  if(mode == QLatin1String("exclusive"))
    exclusive = true;
  else if(mode == QLatin1String("groups"))
    groups = true;
  else if(mode != QLatin1String("parallel"))
  {
    raise(QStringLiteral(
        "Editor.setExecutionMode: mode is one of \"parallel\", \"exclusive\", "
        "\"groups\""));
    return;
  }
  auto [m, _] = macro(*doc);
  if(sc->exclusive() != exclusive)
    submit(*m, new Scenario::Command::SetScenarioExclusive{*sc, exclusive});
  if(sc->exclusiveGroups() != groups)
    submit(*m, new Scenario::Command::SetScenarioExclusiveGroups{*sc, groups});
}

QString EditJsContext::executionMode(QObject* obj)
{
  obj = unwrap(obj);
  auto sc = require<Scenario::ProcessModel>(obj, "executionMode", "a scenario");
  if(!sc)
    return {};
  return sc->exclusive()         ? QStringLiteral("exclusive")
         : sc->exclusiveGroups() ? QStringLiteral("groups")
                                 : QStringLiteral("parallel");
}

void EditJsContext::setExclusiveGroup(QObject* obj, int group)
{
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "setExclusiveGroup", "an interval");
  auto doc = ctx();
  if(!itv || !doc)
    return;
  if(group > Scenario::IntervalModel::maxExclusiveGroup)
  {
    raise(QStringLiteral("Editor.setExclusiveGroup: a group between 0 and %1, or -1")
              .arg(Scenario::IntervalModel::maxExclusiveGroup));
    return;
  }
  auto [m, _] = macro(*doc);
  submit(
      *m, new Scenario::Command::SetIntervalExclusiveGroup{*itv, std::max(group, -1)});
}

void EditJsContext::setQuantization(QObject* obj, QJSValue rate)
{
  if(!readArguments("setQuantization", {&obj}, {&rate}))
    return;
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "setQuantization", "an interval");
  auto doc = ctx();
  if(!itv || !doc)
    return;
  // null: none of its own, the parents' applies.
  const auto q = rate.isNull() || rate.isUndefined() ? std::optional{-1.}
                                                     : parseQuantization(rate);
  if(!q)
  {
    raise(QStringLiteral("Editor.setQuantization: expected null, %1")
              .arg(QLatin1String(quantizationHelp)));
    return;
  }
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetIntervalQuantizationRate{*itv, *q});
}

void EditJsContext::setLoopDuration(QObject* obj, QString duration)
{
  if(auto t = timeArgument(duration, "setLoopDuration", "the duration"))
    setLoopDuration(obj, t->msec());
}

void EditJsContext::setLoopDuration(QObject* obj, double ms)
{
  obj = unwrap(obj);
  auto proc = require<Process::ProcessModel>(obj, "setLoopDuration", "a process");
  auto doc = ctx();
  if(!proc || !doc)
    return;
  const auto time = timeFromMsecs(ms);
  if(!time || time->impl == 0)
  {
    raise(QStringLiteral("Editor.setLoopDuration: a positive number of milliseconds"));
    return;
  }
  auto [m, _] = macro(*doc);
  submit(*m, new Process::SetLoop{*proc, true});
  submit(*m, new Process::SetLoopDuration{*proc, *time});
}

void EditJsContext::setTempo(QObject* obj, double bpm)
{
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "setTempo", "an interval");
  auto doc = ctx();
  if(!itv || !doc)
    return;
  using T = Scenario::TempoProcess;
  if(!ossia::safe_isfinite(bpm) || bpm < T::min || bpm > T::max)
  {
    raise(QStringLiteral("Editor.setTempo: a tempo between %1 and %2 BPM")
              .arg(T::min)
              .arg(T::max));
    return;
  }
  auto [m, _] = macro(*doc);
  QObject* tempo = itv->tempoCurve();
  if(!tempo)
    tempo = createProcess(itv, QStringLiteral("Tempo"), {});
  if(!tempo)
    return;
  const double y = (bpm - T::min) / (T::max - T::min);
  setCurvePoints(tempo, {QVariantList{0., y}, QVariantList{1., y}});
}
}
