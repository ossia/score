#include "ExecutionController.hpp"

#include <Process/ProcessHost.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/Settings/Model.hpp>
#include <Execution/Clock/ClockFactory.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/Settings/ExecutorModel.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/tools/Bind.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/state/state.hpp>

#include <QGuiApplication>
#include <QMainWindow>

#include <Transport/DocumentPlugin.hpp>
#include <Transport/TransportInterface.hpp>

#include <utility>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Execution::ExecutionController)

/**
 * Execution state-machine explanation:
 *
 * * There are multiple sources for what controls the transport:
 * - From the GUI
 * - From the local tree or remote control plug-in
 * - From an external software (e.g. JACK transport)
 * - Automatically (e.g. --autoplay argument on command-line)
 *
 * * No matter the transport source, if there's a GUI its state must be consistent
 *   with what happens.
 *
 * Thus:
 * * The do_*** functions are requests
 * * The trigger_*** functions will perform the action and set the GUI state correctly
 * * The on_*** contain the actual implementation of the transport operation
 *
 * Notes on QAction:
 * * QAction::toggle(); -> will send toggled(true/false);
 * * QAction::trigger(); -> will send toggled(true/false); triggered(true/false);
 * * QAction::check(b); -> will send toggled(b);
 * * GUI: like QAction::trigger
 *
 * Thus, triggered can be used to differentiate between
 * * called from the GUI
 * * called from the software
 *
 * Example of call sequence:
 *
 * * Pressing the "global play button" (stop -> play):
 *   -> QAction::toggled(true)
 *     -> GUI changes (see TransportActions ctor)
 *   -> QAction::triggered(true)
 *     -> ApplicationPlugin::request_play_global(true)
 *     -> TransportInterface::requestPlay()
 *   -> the transport implementation eventually sends the "play()" signal
 *     -> &ApplicationPlugin::trigger_play_global
 *
 * * Pressing the "global play button" (play -> pause):
 *   -> QAction::toggled(false)
 *     -> GUI changes (see TransportActions ctor)
 *   -> QAction::triggered(false)
 *     -> ApplicationPlugin::request_play_global(false)
 *     -> TransportInterface::requestPause()
 *   -> the transport implementation eventually sends the "pause()" signal
 *     -> &ApplicationPlugin::trigger_pause()
 *
 * * Playing with "play from here":
 *   -> ApplicationPlugin::request_play(true, t)
 *   -> TransportInterface::requestTransport(t)
 *   -> TransportInterface::requestPlay
 *   -> The transport implementation eventually sends the "transport()" signal
 *     -> ??
 *   -> The transport implementation eventually sends the "play()" signal
 *     -> &ApplicationPlugin::trigger_play_global
 *
 * * Starting the transport from QJackCtl with a GUI
 *   -> the transport implementation eventually sends the "play()" signal
 *     -> &ApplicationPlugin::trigger_play_global
 *
 * * Starting the transport from QJackCtl without a GUI
 *   -> the transport implementation eventually sends the "play()" signal
 *     -> &ApplicationPlugin::trigger_play_global
 *
 * * Receiving a "/play" message to the local tree with a GUI
 *   -> ApplicationPlugin::request_play
 *   -> TransportInterface::requestPlay
 *   -> The transport implementation eventually sends the "play()" signal
 *     -> &ApplicationPlugin::trigger_play_global
 *
 * * Receiving a "/play" message to the local tree without a GUI
 */

namespace Execution
{
ExecutionController::ExecutionController(const score::GUIApplicationContext& ctx)
    : context{ctx}
    , m_scenario{ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()}
    , m_actions{m_scenario.transportActions()}
{
  m_resetTimer.setSingleShot(true);
  m_resetTimer.setInterval(50);
  connect(&m_resetTimer, &QTimer::timeout, this, &ExecutionController::finish_reset);

  if(ctx.applicationSettings.gui)
  {
    auto& acts = ctx.actions;
    using namespace Actions;
    connect(
        acts.action<Play>().action(), &QAction::triggered, this,
        &ExecutionController::request_play_local, Qt::QueuedConnection);

    // Keep the click tied to this interval even if the view changes before the
    // queued request runs, or while waiting for the transport to answer.
    connect(acts.action<PlayWithoutTrigger>().action(), &QAction::triggered, this, [this] {
      const auto* pres = currentScenarioPresenter();
      if(!pres || !pres->displayedElements.initialized())
        return;
      const QPointer<Scenario::IntervalModel> interval{&pres->displayedInterval()};
      const auto play = [this, interval, request = ++m_skipStartRequest] {
        if(interval && canSkipStart(*interval, request))
        {
          m_intervalsToPlay.push_back(
              {interval, {}, interval->startMarker(), interval.data(), request});
          m_transport->requestPlay();
        }
      };
      QMetaObject::invokeMethod(this, play, Qt::QueuedConnection);
    });

    connect(
        acts.action<PlayGlobal>().action(), &QAction::triggered, this,
        &ExecutionController::request_play_global, Qt::QueuedConnection);

    connect(
        acts.action<Stop>().action(), &QAction::triggered, this,
        &ExecutionController::request_stop, Qt::QueuedConnection);

    connect(
        acts.action<Reinitialize>().action(), &QAction::triggered, this,
        &ExecutionController::trigger_reinitialize, Qt::QueuedConnection);
  }

  // Requests from the scenario: views, scripts, remote controls, with or
  // without a GUI.
  {
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::playAtDate, this,
        qOverload<TimeVal>(&ExecutionController::request_play_from_here));
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::playDocument, this,
        [this] {
      if(!m_playing)
        request_play_global(true);
    });
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::resumeDocument, this,
        [this] {
      if(m_clock && m_clock->paused())
        request_play_global(true);
    });
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::stopDocument, this,
        &ExecutionController::request_stop);
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::playIntervalAtDate,
        this, [this](Scenario::IntervalModel* itv, const TimeVal& t) {
      if(itv)
        request_play_from_here(*itv, t);
    });
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::jumpInInterval, this,
        [this](Scenario::IntervalModel* itv, const TimeVal& t, double rate, double late) {
      if(itv)
        request_jump(*itv, t, rate, late);
    });
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::beginScrub, this,
        &ExecutionController::request_begin_scrub);
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::scrub, this,
        &ExecutionController::request_scrub);
    connect(
        &m_scenario.execution(), &Scenario::ScenarioExecution::endScrub, this,
        &ExecutionController::request_end_scrub);
  }
}

ExecutionController::~ExecutionController()
{
  if(m_transport)
    m_transport->teardown();
}

TransportInterface& ExecutionController::transport() const noexcept
{
  return *m_transport;
}

bool ExecutionController::canSkipStart(
    const Scenario::IntervalModel& itv, uint64_t request) const
{
  if(request != m_skipStartRequest || m_playing || closing())
    return false;
  const auto* pres = currentScenarioPresenter();
  return pres && pres->displayedElements.initialized() && &pres->displayedInterval() == &itv
         && pres->displayedElements.startTimeSync().active();
}

void ExecutionController::cancelSkipStart()
{
  // A click can still be queued on the GUI thread, waiting for transport,
  // or already captured by a deferred transition.
  ++m_skipStartRequest;
  ossia::remove_erase_if(m_intervalsToPlay, [](const auto& p) { return p.skipStart; });
}

void ExecutionController::request_play_global(bool b)
{
  cancelSkipStart();
  if(b)
  {
    this->m_requestLocalPlay = false;
    m_transport->requestPlay();
  }
  else
  {
    m_transport->requestPause();
  }
}

void ExecutionController::request_play_local(bool b)
{
  cancelSkipStart();
  if(b)
  {
    this->m_requestLocalPlay = true;
    m_transport->requestPlay();
  }
  else
  {
    m_transport->requestPause();
  }
}

void ExecutionController::request_play_interval(
    Scenario::IntervalModel& itv, exec_setup_fun setup, TimeVal t, const QObject* needed)
{
  m_intervalsToPlay.push_back(
      {&itv, std::move(setup), t, needed ? needed : static_cast<const QObject*>(&itv)});
  m_transport->requestPlay();
}

void ExecutionController::request_stop_interval(Scenario::IntervalModel& itv)
{
  // After a play of the interval asked in the same transition
  if(deferIfInTransition([this, itv = QPointer<Scenario::IntervalModel>{&itv}] {
       if(itv)
         request_stop_interval(*itv);
     }))
    return;
  m_scenario.execution().launchDropped(&itv);
  stop_interval(itv);
}

void ExecutionController::request_stop()
{
  ++m_skipStartRequest;
  m_transport->requestStop();
}

void ExecutionController::request_stop_now()
{
  request_stop();
  // Not trigger_stop(), which waits for the end of a transition
  if(has_execution())
    stop_now();
}

struct ExecutionController::TransitionScope
{
  explicit TransitionScope(ExecutionController& c) noexcept
      : self{c}
  {
    ++self.m_transition;
  }
  ~TransitionScope()
  {
    if(--self.m_transition == 0 && !self.m_deferred.empty()
       && !std::exchange(self.m_deferredPosted, true))
      QMetaObject::invokeMethod(
          &self, &ExecutionController::runDeferred, Qt::QueuedConnection);
  }
  ExecutionController& self;
};

bool ExecutionController::deferIfInTransition(std::function<void()> fun)
{
  // Starting, stopping or reloading the execution notifies observers (scripts
  // watching "playing" among them) before it is done; a request they make
  // then runs once the transition is over, not inside it. The end of the
  // transition schedules them: an event loop running inside the transition
  // (a dialog) has nothing to deliver meanwhile.
  if(m_transition == 0)
    return false;
  m_deferred.push_back({currentDocument(), std::move(fun)});
  return true;
}

void ExecutionController::runDeferred()
{
  m_deferredPosted = false;
  // Inside another transition: its end schedules them again.
  if(m_transition != 0)
    return;
  auto deferred = std::exchange(m_deferred, {});
  for(auto& [document, fun] : deferred)
    if(document && document == currentDocument() && !closing())
      fun();
}

void ExecutionController::trigger_play()
{
  // Asked before the close, by the network for instance: the execution of the
  // document is already torn down
  if(closing())
  {
    m_intervalsToPlay.clear();
    m_requestLocalPlay = false;
    return;
  }

  if(m_transition != 0)
  {
    // The transition under way ends by making the next play a global one, and
    // another play asked in it would take the intervals of this one.
    deferIfInTransition([this, local = m_requestLocalPlay,
                         intervals = std::exchange(m_intervalsToPlay, {})]() mutable {
      m_requestLocalPlay = local;
      m_intervalsToPlay = std::move(intervals);
      trigger_play();
    });
    return;
  }
  TransitionScope scope{*this};

  if(!m_intervalsToPlay.empty())
  {
    // The transport may answer once their document is closed
    auto intervals = std::exchange(m_intervalsToPlay, {});
    ossia::remove_erase_if(intervals, [this](const IntervalToPlay& p) {
      return !p.interval || !p.needed
             || (p.skipStart && !canSkipStart(*p.interval, p.skipStart))
             || score::IDocument::documentContext(*p.interval).document.closing();
    });
    if(!intervals.empty())
      m_actions.onPlayLocal();
    for(auto& to_play : intervals)
      if(to_play.interval && to_play.needed)
        play_interval(
            *to_play.interval, std::move(to_play.setup), to_play.t, to_play.skipStart != 0);
  }
  else if(this->m_requestLocalPlay)
  {
    m_actions.onPlayLocal();
    on_play_local(true);
  }
  else
  {
    m_actions.onPlayGlobal();
    on_play_global(true);
  }

  // Note: we set this here so that external "play" request are global
  // as it makes more sense:
  // local play is just for checking a sub-part of the score, but the external tools's times will
  // always be relative to the whole general score
  this->m_requestLocalPlay = false;
}

void ExecutionController::trigger_pause()
{
  if(deferIfInTransition([this] { trigger_pause(); }))
    return;
  TransitionScope scope{*this};
  m_actions.onPause();
  on_pause();
}

void ExecutionController::trigger_stop()
{
  if(deferIfInTransition([this] { trigger_stop(); }))
    return;
  stop_now();
}

void ExecutionController::stop_now()
{
  cancelSkipStart();
  TransitionScope scope{*this};
  m_actions.onStop();
  on_stop();

  // See note above
  this->m_requestLocalPlay = false;
}

void ExecutionController::trigger_reinitialize()
{
  if(deferIfInTransition([this] { trigger_reinitialize(); }))
    return;
  TransitionScope scope{*this};
  cancelSkipStart();
  m_actions.onStop();
  on_reinitialize();

  // See note above
  this->m_requestLocalPlay = false;
}

void ExecutionController::on_play_global(bool b)
{
  if(auto scenar = currentScenarioModel())
  {
    if(b)
    {
      play_from_marker(scenar->baseInterval(), TimeVal::zero());
    }
    else
    {
      on_pause();
    }
  }
}

void ExecutionController::on_play_local(bool b, ::TimeVal t)
{
  if(auto scenar = currentScenarioPresenter();
     scenar && scenar->displayedElements.initialized())
  {
    if(b)
    {
      play_from_marker(scenar->displayedInterval(), t);
    }
    else
    {
      on_pause();
    }
  }
  else if(auto scenar = currentScenarioModel(); scenar && b)
  {
    play_from_marker(scenar->baseInterval(), t);
  }
  else
  {
    on_play_global(b);
  }
}

void ExecutionController::play_from_marker(Scenario::IntervalModel& requested, TimeVal t)
{
  // A paused execution resumes what it played, whichever interval is displayed
  // now: the clock is that interval's, the requested one would only move it
  // to a date of another interval.
  const bool resuming = m_playing && m_clock && m_clock->paused() && m_playedInterval;
  auto& itv = resuming ? *m_playedInterval : requested;

  // The interval's start marker wins over the requested date, so that every way of
  // starting it (its button, Space, the global transport, OSC) starts at the same place
  std::optional<TimeVal> startTime;
  if(itv.startMarker() != TimeVal::zero())
    startTime = itv.startMarker();
  else if(t != TimeVal::zero())
    startTime = t;

  if(startTime && m_playing && m_clock && m_clock->paused())
    on_transport(*startTime);

  play_interval(itv, {}, startTime.value_or(t));
}

void ExecutionController::on_play_local(bool b)
{
  on_play_local(b, ::TimeVal::zero());
}

void ExecutionController::on_pause()
{
  ensure_audio_engine();

  if(m_clock)
  {
    m_clock->pause();
    m_paused = true;

    if(auto doc = currentDocument())
    {
      doc->context().execTimer.stop();

      if(auto transport_plug = doc->context().findPlugin<Transport::DocumentPlugin>())
        transport_plug->pause();
    }
  }
}

void ExecutionController::on_transport(TimeVal t)
{
  if(!m_clock)
    return;

  SCORE_ASSERT(m_clock->scenario);
  auto itv = m_clock->scenario->baseInterval().OSSIAInterval();
  if(!itv)
    return;

  auto& settings = context.settings<Execution::Settings::Model>();
  auto& ctx = m_clock->context;
  m_clock->scenario->baseInterval().aboutToSeek(ctx.time(t));
  if(settings.getTransportValueCompilation())
  {
    auto execState = m_clock->context.execState;
    ctx.executionQueue.enqueue([execState, itv, time = m_clock->context.time(t)] {
      itv->offset(time);
      execState->commit();
    });
  }
  else
  {
    ctx.executionQueue.enqueue(
        [itv, time = m_clock->context.time(t)] { itv->transport(time); });
  }

  if(auto doc = currentDocument())
    if(auto transport_plug = doc->context().findPlugin<Transport::DocumentPlugin>())
      transport_plug->transport(t);
}

void ExecutionController::on_begin_scrub(TimeVal t)
{
  on_transport(t);
}

void ExecutionController::on_scrub(TimeVal t)
{
  on_transport(t);
}

void ExecutionController::on_end_scrub(TimeVal t)
{
  on_transport(t);
}

void ExecutionController::request_play_from_localtree(bool val)
{
  if(!m_playing && val)
  {
    // not playing, play requested
    request_play_local(val);
  }
  else if(m_playing)
  {
    if(m_paused == val)
    {
      // paused, play requested
      // or playing, pause requested
      request_play_local(val);
    }
  }
}

void ExecutionController::request_play_global_from_localtree(bool val)
{
  if(!m_playing && val)
  {
    // not playing, play requested
    request_play_global(val);
  }
  else if(m_playing)
  {
    if(m_paused == val)
    {
      // paused, play requested
      // or playing, pause requested
      request_play_global(val);
    }
  }
}

void ExecutionController::request_transport_from_localtree(TimeVal t)
{
  m_transport->requestTransport(t);
}

void ExecutionController::request_stop_from_localtree()
{
  trigger_stop();
}

void ExecutionController::request_reinitialize_from_localtree()
{
  trigger_reinitialize();
}

//! An interval only tells its own processes that they execute. One held by
//! another process (a Nodal) runs with it.
static bool runsInInterval(const Process::ProcessModel& process) noexcept
{
  auto top = &process;
  while(auto host = qobject_cast<const Process::ProcessModel*>(top->parent()))
    top = host;
  return top->executing();
}

void ExecutionController::request_play_from_here(TimeVal t)
{
  if(closing())
    return;
  if(deferIfInTransition([this, t] { request_play_from_here(t); }))
    return;
  if(m_clock)
  {
    m_transport->requestTransport(t);
  }
  else
  {
    TransitionScope scope{*this};
    on_play_local(true, t);

    // Syncs the transport buttons; actions only exist with a GUI.
    // FIXME this ends up calling play_interval again...
    if(this->context.applicationSettings.gui)
    {
      auto act = this->context.actions.action<Actions::Play>().action();
      act->trigger();
    }
  }
}

void ExecutionController::request_play_from_here(
    Scenario::IntervalModel& itv, TimeVal t)
{
  if(closing())
    return;
  if(deferIfInTransition([this, itv = QPointer<Scenario::IntervalModel>{&itv}, t] {
       if(itv)
         request_play_from_here(*itv, t);
     }))
    return;

  auto model = currentScenarioModel();
  const Scenario::IntervalModel* root = model ? &model->baseInterval() : nullptr;
  // The interval the clock plays; transport dates are relative to it.
  const Scenario::IntervalModel* played
      = m_clock && m_clock->scenario ? &m_clock->scenario->baseInterval().scoreInterval()
                                     : root;
  if(&itv == root)
  {
    if(deferIfInTransition([this, itv = QPointer{&itv}, t] {
         if(itv)
           request_play_from_here(*itv, t);
       }))
      return;
    // Stopped, the date would be one of the interval that is shown
    const auto pres = currentScenarioPresenter();
    const bool shown = !pres || !pres->displayedElements.initialized()
                       || &pres->displayedInterval() == root;
    if(m_clock ? played == root : shown)
      return request_play_from_here(t);
    if(m_clock)
      request_stop();
    request_play_interval(itv, {}, t);
    return;
  }

  if(!m_clock)
  {
    request_play_interval(itv, {}, t);
    return;
  }
  if(!played)
    return;
  if(&itv == played)
  {
    m_transport->requestTransport(t);
    return;
  }

  // The parent interval is running: restart only this interval at t.
  if(auto scenar = qobject_cast<Scenario::ProcessModel*>(itv.parent()))
  {
    // A scenario hosted by a process (Nodal, Javascript) runs with it, or
    // when it is started: it has its own time, and is started if it does not
    // play.
    auto parent = Scenario::closestParentInterval(scenar);
    auto comp = score::findComponent<Execution::ScenarioComponentBase>(scenar->components());
    // The played interval is only told that it executes after its first buffer
    const bool running = parent && (parent == played || parent->executing());
    const bool hosted = Process::asHost(scenar->parent()) != nullptr;
    if(running && (hosted || runsInInterval(*scenar)) && comp)
    {
      comp->playIntervalFrom(itv, t);
      return;
    }
  }

  // Otherwise transport the played interval to t, expressed in its time base.
  // What a process hosts has none: there is nowhere to move it to.
  if(const auto date = Scenario::dateInParent(itv, t, *played))
    m_transport->requestTransport(*date);
}

void ExecutionController::request_jump(
    Scenario::IntervalModel& itv, TimeVal t, double rate, double late)
{
  // One that is over starts again in the scenario that plays
  const auto scenar = qobject_cast<Scenario::ProcessModel*>(itv.parent());
  // An external transport decides when it moves
  const bool over = Scenario::coming(itv) == Scenario::Coming::Over;
  if(!(rate > 0. || over) || closing() || m_transition != 0 || !m_clock || m_clock->paused()
     || !m_clock->scenario || !(itv.executing() || over)
     || !m_transport->isLocal())
    return request_play_from_here(itv, t);

  auto& base = m_clock->scenario->baseInterval();
  if(&base.scoreInterval() == &itv)
  {
    const auto& ctx = m_clock->context;
    base.aboutToSeek(ctx.time(t));
    ctx.executionQueue.enqueue(
        [itv = base.OSSIAInterval(), time = ctx.time(t), rate, late] {
      if(itv && !itv->transport_late(time, rate, late))
        itv->request_transport(time, rate);
    });
    return;
  }
  if(scenar)
    if(auto comp
       = score::findComponent<Execution::ScenarioComponentBase>(scenar->components()))
      return comp->playIntervalFrom(itv, t, rate, late);
  request_play_from_here(itv, t);
}

void ExecutionController::request_begin_scrub(TimeVal t)
{
  if(closing())
    return;
  if(deferIfInTransition([this, t] { request_begin_scrub(t); }))
    return;
  if(m_clock)
  {
    m_transport->requestBeginScrub(t);
  }
  else
  {
    TransitionScope scope{*this};
    on_play_local(true, t);

    // FIXME this ends up calling play_interval again...
    if(this->context.applicationSettings.gui)
    {
      auto act = this->context.actions.action<Actions::Play>().action();
      act->trigger();
    }
  }
}

void ExecutionController::request_scrub(TimeVal t)
{
  if(m_clock)
  {
    m_transport->requestScrub(t);
  }
}

void ExecutionController::request_end_scrub(TimeVal t)
{
  if(m_clock)
  {
    m_transport->requestEndScrub(t);
  }
}

void ExecutionController::ensure_audio_engine()
{
  auto& audio_engine = this->context.guiApplicationPlugin<Audio::ApplicationPlugin>();
  if(!audio_engine.audio)
  {
    if(this->context.mainWindow)
    {
      audio_engine.notifyEngineError(
          tr("Cannot play"),
          tr("The audio engine is not running. Check that a sound card is chosen "
             "in the audio settings."));
      return;
    }
    else
    {
      qFatal("Cannot playback without an audio engine set up");
    }
  }
}

void ExecutionController::play_interval(
    Scenario::IntervalModel& cst, exec_setup_fun setup_fun, TimeVal t, bool skipStart)
{
  auto doc = currentDocument();
  if(!doc || score::IDocument::documentContext(cst).document.closing())
    return;

  auto& ctx = doc->context();

  auto exec_plug = ctx.findPlugin<Execution::DocumentPlugin>();
  if(!exec_plug)
    return;

  ensure_audio_engine();

  if(m_playing)
  {
    SCORE_ASSERT(bool(m_clock));
    if(m_clock->paused())
    {
      m_clock->resume();
      m_paused = false;
    }
    else
    {
      // We are playing an interval while we are already executing.
      if(auto scenar = qobject_cast<Scenario::ProcessModel*>(cst.parent()))
      {
        auto exec_comp = score::findComponent<Execution::ScenarioComponentBase>(
            scenar->components());
        if(exec_comp)
        {
          exec_comp->playInterval(cst, t);
        }
        return;
      }
    }
  }
  else
  {
    finish_reset();

    // Here we stop the listening when we start playing the scenario.
    // Get all the selected nodes
    if(auto explorer = Explorer::try_deviceExplorerFromObject(*doc))
    {
      // Disable listening for everything
      if(explorer && !exec_plug->settings.getExecutionListening())
      {
        explorer->deviceModel().listening().stop();
      }

      if(this->context.applicationSettings.gui)
      {
        if(auto w = Explorer::findDeviceExplorerWidgetInstance(this->context))
        {
          w->setEditable(false);
        }
      }
    }

    auto triggers = TriggerPolicy::Follow;
    if(skipStart)
      triggers = TriggerPolicy::SkipStart;
    else if(context.applicationSettings.gui
            && (qApp->keyboardModifiers() & Qt::ControlModifier))
      triggers = TriggerPolicy::ForcePlay;
    exec_plug->reload(triggers, cst);

    auto& c = exec_plug->context();
    m_clock = makeClock(c);

    if(setup_fun)
    {
      exec_plug->runAllCommands();
      SCORE_ASSERT(exec_plug->baseScenario());
      setup_fun(c, *exec_plug->baseScenario());
      exec_plug->runAllCommands();
    }

    m_playedInterval = &cst;
    aboutToPlay(cst, t);
    if(t != TimeVal::zero())
      m_clock->scenario->baseInterval().aboutToSeek(m_clock->context.time(t));
    m_clock->play(t);
    m_paused = false;
  }

  m_playing = true;
  m_playingDocument = &ctx.document;
  context.guiApplicationPlugin<Audio::ApplicationPlugin>().setPlayingDocument(&ctx.document);
  ctx.execTimer.start();

  if(auto transport_plug = ctx.findPlugin<Transport::DocumentPlugin>())
    transport_plug->play();

  playStarted();
}

void ExecutionController::stop_interval(Scenario::IntervalModel& cst)
{
  auto doc = currentDocument();
  if(!doc)
    return;

  auto& ctx = doc->context();

  auto exec_plug = ctx.findPlugin<Execution::DocumentPlugin>();
  if(!exec_plug)
    return;

  ensure_audio_engine();

  if(m_playing)
  {
    // We are stopping an interval while we are already executing.
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(cst.parent()))
    {
      auto exec_comp
          = score::findComponent<Execution::ScenarioComponentBase>(scenar->components());
      if(exec_comp)
      {
        exec_comp->stopInterval(cst);
      }
    }
  }
}

TimeVal ExecutionController::execution_time() const
{
  if(m_clock)
  {
    SCORE_ASSERT(m_clock->scenario);
    auto& itv = m_clock->scenario->baseInterval().scoreInterval().duration;
    return TimeVal(itv.defaultDuration() * itv.playPercentage());
  }
  return TimeVal::zero();
}

bool ExecutionController::can_play_interval(
    const Scenario::IntervalModel& itv) const noexcept
{
  return !m_playing || (m_clock && m_clock->paused())
         || qobject_cast<Scenario::ProcessModel*>(itv.parent())
         || !Scenario::closestParentInterval(itv.parent());
}

bool ExecutionController::has_execution() const noexcept
{
  return bool(m_clock);
}

const Scenario::IntervalModel* ExecutionController::execution_interval() const
{
  if(m_clock && m_clock->scenario)
    return &m_clock->scenario->baseInterval().scoreInterval();

  // A document stays the current one while it closes, and events are
  // processed in between: nothing is to be played in it by then.
  if(auto doc = currentDocument())
    if(auto scenar
       = score::IDocument::try_modelDelegate<Scenario::ScenarioDocumentModel>(*doc);
       scenar && !scenar->closing())
      return &scenar->baseInterval();
  return nullptr;
}

void ExecutionController::on_record(::TimeVal t)
{
  if(deferIfInTransition([this, t] { on_record(t); }))
    return;
  // Playback can start while a recording waits for its first message.
  if(m_playing)
    return;
  TransitionScope scope{*this};

  // TODO have a on_exit handler to properly stop the scenario.
  if(auto scenar = currentScenarioModel(); scenar && !scenar->closing())
  {
    if(auto exec_plug = scenar->context().findPlugin<Execution::DocumentPlugin>())
    {
      finish_reset();
      // Listening isn't stopped here.
      exec_plug->reload(false, scenar->baseInterval());
      m_clock = makeClock(exec_plug->context());
      m_playedInterval = &scenar->baseInterval();
      aboutToPlay(scenar->baseInterval(), t);
      if(t != TimeVal::zero())
        m_clock->scenario->baseInterval().aboutToSeek(m_clock->context.time(t));
      m_clock->play(t);

      scenar->context().execTimer.start();
      m_playing = true;
      m_playingDocument = &scenar->context().document;
      context.guiApplicationPlugin<Audio::ApplicationPlugin>().setPlayingDocument(
          &scenar->context().document);
      m_paused = false;

      if(auto transport_plug = scenar->context().findPlugin<Transport::DocumentPlugin>())
        transport_plug->play();
      playStarted();
    }
  }
}

void ExecutionController::on_stop()
{
  LocalTree::DocumentPlugin* tree{};
  if(auto doc = currentDocument())
    tree = doc->context().findPlugin<LocalTree::DocumentPlugin>();
  if(tree)
    tree->beginRecall(LocalTree::Recall::Stop);

  bool wasplaying = m_playing;
  m_playing = false;
  m_paused = false;
  m_playedInterval = nullptr;

  stop_clock();

  if(wasplaying)
    send_end_state();

  reset_after_stop();

  if(tree)
    tree->endRecall(LocalTree::Recall::Stop);

  m_playingDocument = nullptr;
  context.guiApplicationPlugin<Audio::ApplicationPlugin>().setPlayingDocument(nullptr);

  if(wasplaying)
    playStopped();
}

void ExecutionController::stop_clock()
{
  if(m_clock)
  {
    auto clock = std::move(m_clock);
    m_clock.reset();
    if(auto scenar = currentScenarioModel())
      if(auto exec_plug = scenar->context().findPlugin<Execution::DocumentPlugin>();
         bool(exec_plug))
      {
        try
        {
          clock->stop();
        }
        catch(...)
        {
          qDebug() << "Error while stopping the clock. There is likely an audio "
                      "hardware issue.";
        }
      }
  }
}

void ExecutionController::send_end_state()
{
  if(auto doc = currentDocument())
  {
    auto& ctx = doc->context();
    if(auto exec_plug = ctx.findPlugin<Execution::DocumentPlugin>())
    {
      exec_plug->playStopState();
    }
  }
}
void ExecutionController::reset_after_stop()
{
  if(auto doc = currentDocument())
  {
    auto& ctx = doc->context();
    ctx.execTimer.stop();

    if(auto transport_plug = ctx.findPlugin<Transport::DocumentPlugin>())
      transport_plug->stop();

    if(auto exec_plug = ctx.findPlugin<Execution::DocumentPlugin>())
    {
      exec_plug->clear();
    }
    else
    {
      return;
    }

    // If we can we resume listening
    if(!context.docManager.preparingNewDocument())
    {
      auto explorer = Explorer::try_deviceExplorerFromObject(*doc);
      if(explorer)
        explorer->deviceModel().listening().restore();
    }
  }

  auto scenar = currentScenarioModel();
  if(!scenar || scenar->closing())
    return;
  if(m_stoppedInterval != &scenar->baseInterval())
    finish_reset();
  m_stoppedInterval = &scenar->baseInterval();
  m_resetTimer.start();
}

void ExecutionController::finish_reset()
{
  m_resetTimer.stop();
  const auto itv = std::exchange(m_stoppedInterval, nullptr);
  if(!itv)
    return;
  const auto exec_plug = score::IDocument::documentContext(*itv)
                             .findPlugin<Execution::DocumentPlugin>();
  if(!exec_plug || !exec_plug->isPlaying())
    reset_edition(*itv);
}

void ExecutionController::reset_edition(Scenario::IntervalModel& base)
{
  // Reset edition for the device explorer
  if(context.applicationSettings.gui)
  {
    if(auto w = Explorer::findDeviceExplorerWidgetInstance(context))
    {
      w->setEditable(true);
    }
  }

  // FIXME uuuugh have an event in scenario instead (or better, move this
  // in process)
  base.reset();
  base.executionEvent(Scenario::IntervalExecutionEvent::Finished);
}

void ExecutionController::on_reinitialize()
{
  // TODO to be more precise, we should stop the execution, but keep
  // the execution_state alive until the last message is sent
  if(auto scenar = currentScenarioModel(); scenar && !scenar->closing())
  {
    auto& ctx = scenar->context();
    auto& doc = ctx.document;
    auto exec_plug = ctx.findPlugin<Execution::DocumentPlugin>();
    if(!exec_plug)
      return;

    auto explorer = Explorer::try_deviceExplorerFromObject(doc);

    // Disable listening for everything
    if(explorer)
      if(!ctx.app.settings<Execution::Settings::Model>().getExecutionListening())
        explorer->deviceModel().listening().stop();

    // If we can we resume listening
    if(explorer)
      if(!context.docManager.preparingNewDocument())
        explorer->deviceModel().listening().restore();

    on_stop();

    LocalTree::StateRecall recall{ctx, *exec_plug};
    exec_plug->playStartState();
  }
}

void ExecutionController::init_transport()
{
  if(m_transport)
    m_transport->teardown();

  auto& s = context.settings<Execution::Settings::Model>();
  m_transport = s.getTransport();
  SCORE_ASSERT(m_transport);
  m_transport->setup();
  connect(
      m_transport, &Execution::TransportInterface::play, this,
      &ExecutionController::trigger_play);
  connect(
      m_transport, &Execution::TransportInterface::pause, this,
      &ExecutionController::trigger_pause);
  connect(
      m_transport, &Execution::TransportInterface::stop, this,
      &ExecutionController::trigger_stop);
  connect(
      m_transport, &Execution::TransportInterface::transport, this,
      &ExecutionController::on_transport);
  connect(
      m_transport, &Execution::TransportInterface::beginScrub, this,
      &ExecutionController::on_begin_scrub);
  connect(
      m_transport, &Execution::TransportInterface::scrub, this,
      &ExecutionController::on_scrub);
  connect(
      m_transport, &Execution::TransportInterface::endScrub, this,
      &ExecutionController::on_end_scrub);

  auto& audio_settings = this->context.settings<Audio::Settings::Model>();
  con(audio_settings, &Audio::Settings::Model::JackTransportChanged, this,
      &ExecutionController::init_transport, Qt::UniqueConnection);

  con(audio_settings, &Audio::Settings::Model::changed, this,
      &ExecutionController::on_audioSettingsChanged,
      Qt::ConnectionType(Qt::DirectConnection | Qt::UniqueConnection));

  // Restarting the engine from its action, rebinding it to another
  // document's audio device, the device failing: synchronous, so that the
  // execution is stopped before the engine changes.
  con(context.guiApplicationPlugin<Audio::ApplicationPlugin>(),
      &Audio::ApplicationPlugin::engineAboutToChange, this,
      &ExecutionController::on_audioSettingsChanged,
      Qt::ConnectionType(Qt::DirectConnection | Qt::UniqueConnection));
}

void ExecutionController::on_audioSettingsChanged()
{
  // The engine is about to be restarted, which tears the audio device tree
  // down under the graph. Stopping here is synchronous, hence done before the
  // audio plug-in's queued restart, also when asked during a transition.
  if(m_playing)
    stop_now();
}

Scenario::ScenarioDocumentModel* ExecutionController::currentScenarioModel()
{
  if(auto doc = currentDocument())
  {
    return score::IDocument::try_modelDelegate<Scenario::ScenarioDocumentModel>(*doc);
  }
  return nullptr;
}

Scenario::ScenarioDocumentPresenter* ExecutionController::currentScenarioPresenter() const
{
  if(auto doc = currentDocument())
  {
    return score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
  }
  return nullptr;
}

score::Document* ExecutionController::currentDocument() const
{
  if(m_playingDocument)
    return m_playingDocument;
  return context.documents.currentDocument();
}

bool ExecutionController::closing() const
{
  const auto doc = currentDocument();
  return doc && doc->closing();
}

std::unique_ptr<Execution::Clock>
ExecutionController::makeClock(const Execution::Context& ctx)
{
  auto& s = context.settings<Execution::Settings::Model>();
  auto clk = s.makeClock(ctx);
  SCORE_ASSERT(clk->scenario);
  auto& itv = clk->scenario->baseInterval().interval();
  con(itv, &IdentifiedObjectAbstract::identified_object_destroying, this,
      [this, &itv] {
    // Not the one of an earlier execution
    if(m_playedInterval.data() == &itv)
      stop_now();
  });
  return clk;
}

}
