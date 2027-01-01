#pragma once
#include <Process/Execution/TelemetryInterface.hpp>

#include <QPointer>

#include <Process/Execution/ProcessComponent.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Document/Components/IntervalComponent.hpp>

#include <score/model/ComponentHierarchy.hpp>
#include <score/model/Identifier.hpp>

#include <ossia-qt/time_value.hpp>

#include <QObject>

#include <memory>
#include <verdigris>

namespace Process
{
class ProcessModel;
}
namespace score
{
struct DocumentContext;
}
namespace ossia
{
class scenario;
class time_interval;
namespace nodes
{
struct graphics_opacity;
}
}
namespace Scenario
{
class IntervalModel;
}

namespace Execution
{
class IntervalComponentBase;
class IntervalComponent;
class IntervalScenes;
}

namespace score
{
#if defined(SCORE_SERIALIZABLE_COMPONENTS)
template <>
struct is_component_serializable<Execution::IntervalComponentBase>
{
  using type = score::not_serializable_tag;
};

template <>
struct is_component_serializable<Execution::IntervalComponent>
{
  using type = score::not_serializable_tag;
};
#endif
}

namespace Execution
{
struct Context;

struct interval_duration_data
{
  ossia::time_value defaultDuration;
  ossia::time_value minDuration;
  ossia::time_value maxDuration;
  double speed;
};

//! Whether what is in this object, whatever the depth, is started again while it
//! plays: see ProcessComponent::setRestartable.
SCORE_PLUGIN_SCENARIO_EXPORT bool isRestartable(const QObject& object);
//! The room its nodes need, with the loops of the processes around: see
//! ProcessComponent::reserveRequests. Zero when nothing particular was asked.
SCORE_PLUGIN_SCENARIO_EXPORT std::size_t requestsRoom(const QObject& object);

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalComponentBase
    : public Scenario::GenericIntervalComponent<const Context>
{
  COMMON_COMPONENT_METADATA("4d644678-1924-49bf-8c82-89841581d23f")
public:
  using parent_t = Execution::Component;
  using model_t = Process::ProcessModel;
  using component_t = ProcessComponent;
  using component_factory_list_t = ProcessComponentFactoryList;

  static const constexpr bool is_unique = true;
  IntervalComponentBase(
      Scenario::IntervalModel& score_cst, const std::shared_ptr<ossia::scenario>& scenar,
      const Context& ctx, QObject* parent);
  ~IntervalComponentBase();
  IntervalComponentBase() = delete;
  IntervalComponentBase(const IntervalComponentBase&) = delete;
  IntervalComponentBase(IntervalComponentBase&&) = delete;
  IntervalComponentBase& operator=(const IntervalComponentBase&) = delete;
  IntervalComponentBase& operator=(IntervalComponentBase&&) = delete;

  //! To be called from the GUI thread
  interval_duration_data makeDurations() const;

  const std::shared_ptr<ossia::time_interval>& OSSIAInterval() const;
  Scenario::IntervalModel& scoreInterval() const;

  const auto& processes() const { return m_processes; }

  void pause();
  void resume();
  void stop();

  //! For an interval that will be started again while it plays, with all that
  //! it holds, from this date of it. To be called before onSetup().
  void setRestartable(ossia::time_value from = {}) noexcept
  {
    m_restartable = true;
    m_restartsFrom = from;
  }
  bool restartable() const noexcept { return m_restartable; }

  //! See ProcessComponent::reserveRequests. Can come before onSetup().
  void reserveRequests(std::size_t count);
  std::size_t requestsRoom() const noexcept { return m_requestsRoom; }

  //! See ProcessComponent::aboutToSeek.
  void aboutToSeek(ossia::time_value date);
  [[nodiscard]] bool isLoaded(ossia::time_value date) const;

  //! It is about to be given a fade: the textures that leave it follow it too.
  void prepareFade();

  void executionStarted();
  void executionStopped();

  ProcessComponent*
  make(ProcessComponentFactory& factory, Process::ProcessModel& process);
  ProcessComponent* make(Process::ProcessModel& process) { return nullptr; }
  std::function<void()> removing(const Process::ProcessModel& e, ProcessComponent& c);

  template <typename... Args>
  void added(Args&&...)
  {
  }
  template <typename Component_T, typename Element, typename Fun>
  void removed(const Element& elt, const Component_T& comp, Fun f)
  {
    if(f)
      f();
  }

  const Context& context() const { return system(); }

protected:
  //! The clock of its own scenes, and the one its nested intervals see
  void updateScenes();
  void updateParentScenes();
  void setOpacity(std::shared_ptr<ossia::nodes::graphics_opacity> opacity);
  void on_processAdded(Process::ProcessModel& score_proc);
  void
  recomputePropagate(const Process::ProcessModel& process, const Process::Port& port);

  std::shared_ptr<ossia::time_interval> m_ossia_interval;
  score::hash_map<Id<Process::ProcessModel>, std::shared_ptr<ProcessComponent>>
      m_processes;
  std::unique_ptr<IntervalScenes> m_scenes;
  std::shared_ptr<ossia::nodes::graphics_opacity> m_opacity;
  ossia::time_value m_restartsFrom{};
  std::size_t m_requestsRoom{};
  bool m_restartable{};
  bool m_endsSceneSearch{};
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalComponent final
    : public score::PolymorphicComponentHierarchy<IntervalComponentBase, false>
{
  W_OBJECT(IntervalComponent)

public:
  IntervalComponent() = delete;
  template <typename... Args>
  IntervalComponent(Args&&... args)
      : PolymorphicComponentHierarchyManager{
          score::lazy_init_t{}, std::forward<Args>(args)...}
  {
  }

  IntervalComponent(const IntervalComponent&) = delete;
  IntervalComponent(IntervalComponent&&) = delete;
  IntervalComponent& operator=(const IntervalComponent&) = delete;
  IntervalComponent& operator=(IntervalComponent&&) = delete;
  ~IntervalComponent();

  // only here to help autocompletion
  const std::shared_ptr<ossia::time_interval>& OSSIAInterval() const
  {
    return IntervalComponentBase::OSSIAInterval();
  }

  void init();
  void cleanup(const std::shared_ptr<IntervalComponent>&);

  //! To be called from the API edition thread
  void onSetup(
      std::shared_ptr<IntervalComponent>,
      std::shared_ptr<ossia::time_interval> ossia_cst, interval_duration_data dur,
      bool executionRoot = false);

  //! The textures and geometries of its processes are stacked in their order.
  void processesReordered();

public:
  void slot_callback(bool running, ossia::time_value date);
  W_SLOT(slot_callback);
  void graph_slot_callback(bool running, ossia::time_value date);
  W_SLOT(graph_slot_callback);

private:
  // Shared with the execution thread's callback.
  struct CallbackState;
  void updatePosition(ossia::time_value date);
  void releasePlayhead();

  std::shared_ptr<CallbackState> m_callbackState;
  QPointer<Execution::TelemetryInterface> m_telemetry;
  Execution::TelemetryInterface::Playhead m_playhead;
};
}
