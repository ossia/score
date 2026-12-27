#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Document/Components/ScenarioComponent.hpp>
#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Graph.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Tools/dataStructures.hpp>

#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/tools/std/Optional.hpp>

#include <ossia/editor/scenario/time_event.hpp>

#include <memory>
#include <verdigris>

namespace Execution
{
class ScenarioComponentBase;
}
Q_DECLARE_METATYPE(std::shared_ptr<Execution::EventComponent>)
W_REGISTER_ARGTYPE(std::shared_ptr<Execution::EventComponent>)
Q_DECLARE_METATYPE(std::weak_ptr<Execution::ScenarioComponentBase>)
W_REGISTER_ARGTYPE(std::weak_ptr<Execution::ScenarioComponentBase>)
Q_DECLARE_METATYPE(ossia::time_event::status)
W_REGISTER_ARGTYPE(ossia::time_event::status)
namespace Device
{
class DeviceList;
}
namespace Process
{
class ProcessModel;
}
class QObject;
namespace ossia::nodes
{
struct forward_ports;
}
namespace ossia
{
class time_process;
struct time_value;
} // namespace OSSIA

namespace Execution
{
class EventComponent;
class StateComponent;
class TimeSyncComponent;
struct HostChain;
}

namespace Scenario
{
class ProcessModel;
class EventModel;
class StateModel;
class TimeSyncModel;
class CSPCoherencyCheckerInterface;
} // namespace Scenario

namespace ossia
{
class scenario;
struct child_processes;
}

namespace Execution
{
class IntervalComponent;
class SCORE_PLUGIN_SCENARIO_EXPORT ScenarioComponentBase
    : public ProcessComponent_T<Scenario::ProcessModel, ossia::scenario>
{
  W_OBJECT(ScenarioComponentBase)
  COMPONENT_METADATA("4e4b1c1a-1a2a-4ae6-a1a1-38d0900e74e8")

public:
  ScenarioComponentBase(
      Scenario::ProcessModel& proc, const Context& ctx, QObject* parent);
  ~ScenarioComponentBase() override;

  const auto& states() const { return m_ossia_states; }
  const score::hash_map<Id<Scenario::IntervalModel>, std::shared_ptr<IntervalComponent>>&
  intervals() const
  {
    return m_ossia_intervals;
  }
  const auto& events() const { return m_ossia_timeevents; }
  const auto& timeSyncs() const { return m_ossia_timesyncs; }

  //! Starts `itv` at its quantization point, `from` into it.
  void playInterval(const Scenario::IntervalModel& itv, TimeVal from = TimeVal::zero());
  //! While the score plays: moves `itv` to `t`, starting it at once if it is
  //! not running.
  //! `rate`: at the next point of this musical grid. 0: at once
  //! `late`: or as if it had been at the last one, if that was less than this many
  //! seconds ago
  void playIntervalFrom(
      const Scenario::IntervalModel& itv, TimeVal t, double rate = 0., double late = 0.);
  void stopInterval(const Scenario::IntervalModel& itv);

  //! How a launch or a stop by hand or by script happens. A negative
  //! quantization takes the interval's own (launchQuantization).
  struct LaunchOptions
  {
    double quantization{-1.};
    //! A date of the scenario, used instead of the quantization.
    std::optional<TimeVal> at;
    TimeVal from{};
    //! Starts where this interval is, modulo the launched one's duration.
    const Scenario::IntervalModel* legatoFrom{};
    //! Starts when this interval of the same scenario reaches its end, instead
    //! of at a quantization point or a date. Not if it is stopped before.
    const Scenario::IntervalModel* after{};
    //! Fades in over this long.
    TimeVal fade{};
  };
  void launchInterval(const Scenario::IntervalModel& itv, const LaunchOptions& opt);

  void aboutToSeek(ossia::time_value date) override;
  void reserveRequests(std::size_t count) override;

  enum class StopMode
  {
    Stop,
    Finish,
    LoopEnd
  };
  struct StopOptions
  {
    double quantization{-1.};
    std::optional<TimeVal> at;
    StopMode mode{StopMode::Stop};
    //! With StopMode::Stop, fades out over this long, then stops.
    TimeVal fade{};
  };
  void stopInterval(const Scenario::IntervalModel& itv, const StopOptions& opt);
  //! Forgets the launches and stops of `itv` not carried out yet.
  void cancelInterval(const Scenario::IntervalModel& itv);

  void stop() override;

  template <typename Component_T, typename Element>
  Component_T* make(Element& elt);

  template <typename Component_T, typename Element, typename Fun>
  void removed(const Element& elt, const Component_T& comp, Fun f)
  {
    if(f)
      f();
  }

  std::function<void()> removing(const Scenario::IntervalModel& e, IntervalComponent& c);

  std::function<void()> removing(const Scenario::TimeSyncModel& e, TimeSyncComponent& c);

  std::function<void()> removing(const Scenario::EventModel& e, EventComponent& c);

  std::function<void()> removing(const Scenario::StateModel& e, StateComponent& c);

public:
  //! What the engine reports of an interval: its executing state and run
  //! count follow it, not the requests made to it. `itv` is only compared.
  //! `seq` orders the events of the scenario: those of its first tick, made
  //! on this thread, can arrive after later ones made on the execution
  //! thread, and then do not change what the interval shows.
  void intervalEvent(
      const ossia::time_interval* itv, int kind, int64_t runs, uint64_t seq);

  void sig_eventCallback(
      std::weak_ptr<ScenarioComponentBase> self, std::shared_ptr<EventComponent> arg_1,
      ossia::time_event::status st)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sig_eventCallback, self, arg_1, st)

protected:
  void startIntervalExecution(const Id<Scenario::IntervalModel>&);
  void stopIntervalExecution(const Id<Scenario::IntervalModel>&);
  void disableIntervalExecution(const Id<Scenario::IntervalModel>& id);
  //! For a scenario hosted by a process (Nodal, Javascript), at any depth:
  //! the hosts above it, so that a launch also starts those that do not
  //! play. Null otherwise.
  std::shared_ptr<const HostChain> hostChildren() const;

  //! Shows on the model whether a start or a stop asked of the interval still
  //! waits, for as long as it does.
  void followRequests(const Id<Scenario::IntervalModel>& id);
  void askRequests(const Id<Scenario::IntervalModel>& id);
  void forgetRequests();
  void requestsWait(const Id<Scenario::IntervalModel>& id, bool start, bool stop);

  //! Starts the intervals made since the content is being replaced where they
  //! would be: where the one they replace was, or from the current date.
  void playReplaced();

  //! A state has gone to another event (an event is split, or merged): what it
  //! runs and the intervals around it follow
  void moveState(const Scenario::StateModel& st, const Id<Scenario::EventModel>& to);

  void eventCallback(
      std::weak_ptr<ScenarioComponentBase> self, std::shared_ptr<EventComponent> ev,
      ossia::time_event::status newStatus);

  score::hash_map<Id<Scenario::IntervalModel>, std::shared_ptr<IntervalComponent>>
      m_ossia_intervals;
  score::hash_map<Id<Scenario::StateModel>, std::shared_ptr<StateComponent>>
      m_ossia_states;
  score::hash_map<Id<Scenario::TimeSyncModel>, std::shared_ptr<TimeSyncComponent>>
      m_ossia_timesyncs;
  score::hash_map<Id<Scenario::EventModel>, std::shared_ptr<EventComponent>>
      m_ossia_timeevents;

  score::hash_map<Id<Scenario::IntervalModel>, Scenario::IntervalModel*>
      m_executingIntervals;
  //! The `seq` of the last event applied to each interval.
  struct IntervalRuns
  {
    uint64_t lastEvent{};
    //! The engine counts from 1 again each time the scenario starts.
    int64_t engine{};
    int64_t before{};
  };
  score::hash_map<Id<Scenario::IntervalModel>, IntervalRuns> m_intervalRuns;

  //! The intervals whose requests are followed, and whether others were made
  //! since they were last looked at.
  score::hash_map<Id<Scenario::IntervalModel>, bool> m_followed;

  //! Where an interval that is replaced was. On the execution thread.
  struct Place
  {
    ossia::time_value date{};
    //! Of the scenario then
    ossia::time_value seen{ossia::Infinite};
    bool playing{};
  };
  score::hash_map<Id<Scenario::IntervalModel>, std::shared_ptr<Place>> m_places;
  std::vector<Id<Scenario::IntervalModel>> m_replaced;
  bool m_replacing{};

  const Context& m_ctx;

  Scenario::CSPCoherencyCheckerInterface* m_checker{};
  QVector<Id<Scenario::TimeSyncModel>> m_pastTn{};
  Scenario::ElementsProperties m_properties{};

  Scenario::TimenodeGraph m_graph;
};

using ScenarioComponentHierarchy = HierarchicalScenarioComponent<
    ScenarioComponentBase, Scenario::ProcessModel, IntervalComponent, EventComponent,
    TimeSyncComponent, StateComponent, false>;

struct SCORE_PLUGIN_SCENARIO_EXPORT ScenarioComponent final
    : public ScenarioComponentHierarchy
{
  ScenarioComponent(Scenario::ProcessModel& proc, const Context& ctx, QObject* parent);

  void lazy_init() override;

  void cleanup() override;
};

using ScenarioComponentFactory = Execution::ProcessComponentFactory_T<ScenarioComponent>;
}
