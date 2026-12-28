#pragma once
#include <QPointer>
#include <QTimer>
#include <Process/TimeValue.hpp>

#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <score_plugin_engine_export.h>

#include <verdigris>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
namespace Scenario
{
class IntervalModel;
class ScenarioDocumentModel;
class ScenarioDocumentPresenter;
class ScenarioApplicationPlugin;
class TransportActions;
}
namespace Transport
{
class TransportInterface;
}
namespace Execution
{
using TransportInterface = Transport::TransportInterface;
struct Context;
class Clock;
class BaseScenarioElement;
using exec_setup_fun
    = std::function<void(const Execution::Context&, Execution::BaseScenarioElement&)>;
class SCORE_PLUGIN_ENGINE_EXPORT ExecutionController : public QObject
{
  W_OBJECT(ExecutionController)
public:
  explicit ExecutionController(const score::GUIApplicationContext& ctx);
  ~ExecutionController();

  void playStarted() E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, playStarted)
  //! An execution of `root` from `date` is about to start: its tick is not
  //! running yet
  void aboutToPlay(const Scenario::IntervalModel& root, TimeVal date)
      E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, aboutToPlay, root, date)
  void playStopped() E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, playStopped)

  TransportInterface& transport() const noexcept;
  void init_transport();

  TimeVal execution_time() const;

  //! Whether an execution exists, playing or paused.
  bool has_execution() const noexcept;
  //! While something plays, only the intervals of a scenario can be started and
  //! stopped alone: those of a clip or of a loop follow what holds them.
  bool can_play_interval(const Scenario::IntervalModel&) const noexcept;

  //! The interval execution_time() is a date in: the root of what plays, or
  //! of the current document when nothing does.
  const Scenario::IntervalModel* execution_interval() const;

  // Transport interface requests actual change to the execution.
  // Source can be either a GUI interaction, or a control from elsewhere,
  // e.g. JACK transport
  void on_record(::TimeVal t);
  void on_transport(TimeVal t);
  void on_begin_scrub(TimeVal t);
  void on_scrub(TimeVal t);
  void on_end_scrub(TimeVal t);

  // User requests playback to the transport interface from the local tree
  void request_play_from_localtree(bool);
  void request_play_global_from_localtree(bool);
  void request_transport_from_localtree(TimeVal);
  void request_stop_from_localtree();
  void request_reinitialize_from_localtree();

  // User requests playback to the transport interface from the GUI
  void request_play_from_here(TimeVal t);
  //! `t` is relative to `itv`. While the score plays, only `itv` jumps to `t`.
  void request_play_from_here(Scenario::IntervalModel& itv, TimeVal t);
  //! Same, at the next point of the grid if it plays
  void request_jump(Scenario::IntervalModel& itv, TimeVal t, double rate, double late);
  void request_play_global(bool);
  void request_play_local(bool);
  //! `needed`: what `setup` works on, the request is dropped if it is deleted
  //! before the playback starts.
  void request_play_interval(
      Scenario::IntervalModel&, exec_setup_fun setup = {},
      ::TimeVal t = ::TimeVal::zero(), const QObject* needed = nullptr);
  void request_stop_interval(Scenario::IntervalModel&);
  void request_stop();
  //! As request_stop(), stopped now when the transport only asks for it
  //! (JACK's answers later, through the event loop)
  void request_stop_now();

  void request_begin_scrub(TimeVal t);
  void request_scrub(TimeVal t);
  void request_end_scrub(TimeVal t);

private:
  // If the transport interface answers: these functions will "press" the Play, etc...
  // buttons programmatically to put them in the right state, and start the playback
  void trigger_play();
  void trigger_pause();
  void trigger_stop();
  void trigger_reinitialize();

  void on_audioSettingsChanged();
  void on_play_global(bool b);
  void on_play_local(bool b);

  //! Plays the interval from its start marker, else `t`; resumes the paused
  //! interval instead, if any
  void play_from_marker(Scenario::IntervalModel& itv, TimeVal t);
  void play_interval(
      Scenario::IntervalModel&, exec_setup_fun setup = {},
      ::TimeVal t = ::TimeVal::zero(), bool skipStart = false);
  bool canSkipStart(const Scenario::IntervalModel&, uint64_t request) const;
  void cancelSkipStart();

  void stop_interval(Scenario::IntervalModel&);
  void ensure_audio_engine();

  void on_play_local(bool, ::TimeVal t);
  void on_pause();
  void on_stop();

  /**
   * @brief Stop execution and resend the start state
   */
  void on_reinitialize();

  void stop_clock();
  void send_end_state();
  void reset_after_stop();
  //! What reset_after_stop() left to do on the interval that was stopped: by
  //! the time the timer fires, the current document may be another one, or be
  //! closing. Done before anything else plays, as it resets what does.
  void finish_reset();
  void reset_edition(Scenario::IntervalModel& base);

private:
  Scenario::ScenarioDocumentModel* currentScenarioModel();
  Scenario::ScenarioDocumentPresenter* currentScenarioPresenter() const;
  score::Document* currentDocument() const;
  //! The current document is being closed: nothing is to be started in it, nor
  //! in the one that becomes current next.
  bool closing() const;
  std::unique_ptr<Execution::Clock> makeClock(const Execution::Context&);

  const score::GUIApplicationContext& context;
  Scenario::ScenarioApplicationPlugin& m_scenario;
  Scenario::TransportActions& m_actions;
  std::unique_ptr<Execution::Clock> m_clock;
  Transport::TransportInterface* m_transport{};

  struct IntervalToPlay
  {
    QPointer<Scenario::IntervalModel> interval;
    exec_setup_fun setup;
    ::TimeVal t;
    //! What the setup works on; the interval itself when it needs nothing else
    QPointer<const QObject> needed;
    //! Zero for ordinary requests; otherwise the click that asked to skip the start.
    uint64_t skipStart{};
  };
  std::vector<IntervalToPlay> m_intervalsToPlay;
  uint64_t m_skipStartRequest{};

  bool m_playing{false};
  bool m_paused{false};
  //! What plays: the current document may be another one by the time it
  //! stops (stopping because the documents are being switched).
  QPointer<score::Document> m_playingDocument;
  //! The interval the clock plays, from its start until it is stopped
  QPointer<Scenario::IntervalModel> m_playedInterval;
  //! The interval that was stopped, until it is reset
  QPointer<Scenario::IntervalModel> m_stoppedInterval;
  QTimer m_resetTimer;
  bool m_requestLocalPlay{};
  int m_transition{};

  //! Counts the transport transitions in progress.
  struct TransitionScope;
  friend struct TransitionScope;
  //! Keeps `fun` when called from inside a transport transition: it runs
  //! once, after the transition is over, if its document is still the current
  //! one and is not being closed.
  bool deferIfInTransition(std::function<void()> fun);
  void runDeferred();
  //! Stops at once, even from inside a transition.
  void stop_now();
  struct DeferredRequest
  {
    QPointer<score::Document> document;
    std::function<void()> fun;
  };
  std::vector<DeferredRequest> m_deferred;
  bool m_deferredPosted{};
};
}
