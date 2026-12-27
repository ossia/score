#pragma once
#include <Process/ExecutionSetup.hpp>
#include <Scenario/Execution/WaitedStart.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Execution/TriggerMonitor.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QObject>
#include <QPointer>

#include <memory>

#include <functional>
#include <vector>

namespace ossia
{
class scene_clock;
class time_interval;
class time_process;
}
namespace Scenario
{
class IntervalModel;
class SceneModel;
}

namespace Execution
{
struct Context;
class ProcessComponent;
class StateSender;
class Transaction;

//! The scenes of a running interval: keeps its clock up to date with the
//! document, sends it what the interface, the scripts and the remotes ask, and
//! tells the document what plays.
class IntervalScenes final
    : public QObject
    , public DirectUser
{
public:
  IntervalScenes(
      Scenario::IntervalModel& interval, const Context& ctx,
      std::shared_ptr<ossia::time_interval> exec);
  ~IntervalScenes() override;

  const std::shared_ptr<ossia::scene_clock>& clock() const noexcept { return m_clock; }

  void update();
  void cleanup();

private:
  void followMarkers();
  void cancelMove();
  void showWaiting(const Process::SceneRequest& r);
  //! The interval is over: it starts again with the scene.
  void startWith(Process::SceneRequest r);

  struct SceneState
  {
    std::unique_ptr<StateSender> sender;
    State::MessageList messages;
  };
  using Processes
      = ossia::flat_map<Id<Process::ProcessModel>, std::shared_ptr<ProcessComponent>>;
  //! Makes those which are new, and gives all of them
  std::vector<std::shared_ptr<ossia::time_process>>
  processesOf(const Scenario::SceneModel& scene, Transaction& commands);
  //! To keep until the clock does not run them any more
  void removeProcesses(
      const std::function<bool(int32_t, const Id<Process::ProcessModel>&)>& gone,
      std::vector<std::shared_ptr<ProcessComponent>>& removed);
  struct SceneTrigger
  {
    std::shared_ptr<ossia::launch_trigger> trigger;
    State::Expression expression;
    TriggerMonitor monitor;
  };
  void targetChanged() override;
  void applyChanges() override { }

  std::vector<State::Message> messages(const Id<Process::Scene>& id) const;
  //! Null if the scene has no trigger
  std::shared_ptr<ossia::launch_trigger> trigger(const Process::Scene& scene);
  void listen(SceneTrigger& t, bool again);
  void pollTriggers();
  void request(const Process::SceneRequest& r);
  void poll();

  QPointer<Scenario::IntervalModel> m_interval;
  const Context& m_ctx;
  std::shared_ptr<ossia::time_interval> m_exec;
  std::shared_ptr<ossia::scene_clock> m_clock;
  ossia::flat_map<int32_t, SceneState> m_states;
  ossia::flat_map<int32_t, Processes> m_processes;
  ossia::flat_map<int32_t, SceneTrigger> m_triggers;
  uint64_t m_seq{};
  //! The clock has told that it waits to be moved
  bool m_moveSeen{};
  uint32_t m_refused{};
  WaitedStart m_start;
};
}
