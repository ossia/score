#pragma once
#include <Process/ExecutionComponent.hpp>

#include <Scenario/Document/Event/EventModel.hpp>

#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/time_event.hpp>

#include <optional>
#include <verdigris>
namespace ossia
{
class time_event;
}

namespace Execution
{
class SCORE_PLUGIN_SCENARIO_EXPORT EventComponent final : public Execution::Component
{
  W_OBJECT(EventComponent)
  COMMON_COMPONENT_METADATA("02c41de0-3a8c-44da-ae03-68a0ca26a7d0")
public:
  static constexpr bool is_unique = true;
  EventComponent(
      const Scenario::EventModel& element, const Execution::Context& ctx,
      QObject* parent);

  void cleanup(const std::shared_ptr<EventComponent>& self);

  //! To be called from the GUI thread
  ossia::expression_ptr makeExpression() const;

  //! To be called from the API edition queue
  void onSetup(
      std::shared_ptr<ossia::time_event> event, ossia::expression_ptr expr,
      ossia::time_event::offset_behavior b);

  std::shared_ptr<ossia::time_event> OSSIAEvent() const;

  //! Rebuilds the condition and swaps it in through the execution queue,
  //! e.g. when a device it refers to appears or disappears.
  void updateCondition();
  const Scenario::EventModel* scoreEvent() const { return m_score_event; }

  //! The room to give to the event, on the audio thread, before things move to
  //! it, if what it has may not suffice
  std::optional<ossia::time_event::storage>
  storageFor(std::size_t processes, std::size_t intervals);

public:
  void happened() W_SIGNAL(happened);

private:
  QPointer<const Scenario::EventModel> m_score_event;
  std::shared_ptr<ossia::time_event> m_ossia_event;
  std::size_t m_processRoom{1};
  std::size_t m_intervalRoom{4};
};
}
