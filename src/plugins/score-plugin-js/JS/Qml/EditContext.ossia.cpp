#include <State/OSSIASerializationImpl.hpp>

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/ParseDuration.hpp>

#include <Transport/DocumentPlugin.hpp>

#include <ossia/editor/scenario/time_value.hpp>
#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <limits>

namespace JS
{

QString EditJsContext::portName(QObject* obj)
{
  obj = unwrap(obj);
  if(auto p = qobject_cast<Process::Port*>(obj))
    return p->name();
  return {};
}

QString EditJsContext::valueType(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return {};
  auto port = expect<Process::ControlInlet>(obj, "valueType", "a control inlet");
  if(!port)
    return {};

  auto& v = port->value();
  if(!v.valid())
    return {};

  QString ret;
  ossia::apply_nonnull([&](const auto& t) {
    using type = std::decay_t<decltype(t)>;
    ret = Metadata<Json_k, type>::get();
  }, v);
  return ret;
}

void EditJsContext::play()
{
  if(!onShownDocument("play"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_play_global(true);
}

void EditJsContext::playFromHere(QString date)
{
  if(auto t = timeArgument(date, "playFromHere", "the date"))
    playFromHere(t->msec());
}

void EditJsContext::playIntervalFromHere(QObject* interval, QString date)
{
  if(auto t = timeArgument(date, "playIntervalFromHere", "the date"))
    playIntervalFromHere(interval, t->msec());
}

void EditJsContext::playFromHere(double ms)
{
  const auto time = timeFromMsecs(ms);
  if(!time)
  {
    fail(QStringLiteral(
        "Editor.playFromHere: not a finite, positive number of milliseconds"));
    return;
  }
  if(!onShownDocument("playFromHere"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_play_from_here(*time);
}

void EditJsContext::playIntervalFromHere(QObject* interval, double ms)
{
  interval = unwrap(interval);
  auto itv = qobject_cast<Scenario::IntervalModel*>(interval);
  const auto time = timeFromMsecs(ms);
  if(!itv || !time)
  {
    fail(QStringLiteral("Editor.playIntervalFromHere: needs an interval and a finite, "
                        "positive number of milliseconds"));
    return;
  }
  if(!shownDocumentOf(*itv, "playIntervalFromHere"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_play_from_here(*itv, *time);
}

void EditJsContext::pause()
{
  if(!onShownDocument("pause"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_play_global(false);
}

void EditJsContext::resume()
{
  play();
}

void EditJsContext::play(QObject* obj)
{
  obj = unwrap(obj);
  if(obj && !shownDocumentOf(*obj, "play"))
    return;
  if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
  {
    // Same path as the interval's play button; works without a GUI.
    if(auto engine = score::GUIAppContext()
                         .findGuiApplicationPlugin<Engine::ApplicationPlugin>())
    {
      if(!engine->execution().can_play_interval(*itv))
        return fail(QStringLiteral(
            "Editor.play: while the score plays, this interval cannot be played alone"));
      engine->execution().request_play_interval(*itv);
    }
  }
  else if(auto state = qobject_cast<Scenario::StateModel*>(obj))
  {
    if(auto plug = score::GUIAppContext()
                       .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
      plug->execution().playState(&Scenario::parentScenario(*state), state->id());
  }
  else
  {
    fail(QStringLiteral("Editor.play: expected an interval or a state, got %1")
             .arg(describeObject(obj)));
  }
}

QJSValue EditJsContext::stop()
{
  if(!readCtx())
    return {};
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug && onShownDocument("stop"))
    plug->execution().request_stop();
  return whenStopped();
}

void EditJsContext::stop(QObject* obj)
{
  obj = unwrap(obj);
  if(requestClip(obj, ClipRequest::Stop, {}, "stop"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(!plug)
    return;
  if(auto itv = expect<Scenario::IntervalModel>(obj, "stop", "an interval"))
    if(shownDocumentOf(*itv, "stop"))
    {
      if(!plug->execution().can_play_interval(*itv))
        return fail(QStringLiteral(
            "Editor.stop: while the score plays, this interval cannot be stopped alone"));
      plug->execution().request_stop_interval(*itv);
    }
}

void EditJsContext::reinitialize()
{
  if(!onShownDocument("reinitialize"))
    return;
  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_reinitialize_from_localtree();
}

void EditJsContext::scrub(double dx)
{
  // TimeVal::fromMsecs converts to int64 flicks: NaN, infinities and values
  // past that range are undefined behaviour there.
  if(!ossia::safe_isfinite(dx))
  {
    fail(QStringLiteral("Editor.scrub: not a finite number of milliseconds"));
    return;
  }
  constexpr double max_ms
      = double(std::numeric_limits<int64_t>::max()) / ossia::flicks_per_millisecond<double>
        / 2.;
  dx = std::clamp(dx, -max_ms, max_ms);
  if(!onShownDocument("scrub"))
    return;

  auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  if(plug)
    plug->execution().request_transport_from_localtree(TimeVal::fromMsecs(dx));
}

QObject* EditJsContext::transport()
{
  auto doc = readCtx();
  if(!doc)
    return nullptr;
  return doc->findPlugin<Transport::DocumentPlugin>();
}
}
