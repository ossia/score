#pragma once
#include <Process/ExecutionSetup.hpp>
#include <Scenario/Execution/WaitedStart.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Execution/TriggerMonitor.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QObject>
#include <QPointer>

#include <memory>

namespace ossia
{
class scene_clock;
class time_interval;
}
namespace Scenario
{
class IntervalModel;
}

namespace Execution
{
struct Context;
class StateSender;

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
  ossia::flat_map<int32_t, SceneTrigger> m_triggers;
  uint64_t m_seq{};
  //! The clock has told that it waits to be moved
  bool m_moveSeen{};
  uint32_t m_refused{};
  WaitedStart m_start;
};
}
