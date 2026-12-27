#pragma once
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionSetup.hpp>

#include <ossia/dataflow/nodes/timed_messages.hpp>

#include <Messages/MessagesModel.hpp>

#include <score_plugin_automation_export.h>

#include <QPointer>

#include <memory>
#include <span>
#include <vector>

namespace Messages
{
namespace RecreateOnPlay
{
struct ShownControls final : ossia::shown_targets
{
  using shown_targets::shown_targets;
  struct control
  {
    QPointer<Process::ControlInlet> inlet;
    bool event{};
  };
  std::vector<control> controls;

  //! Of each target, and of each event
  std::vector<int32_t> lanes;
  std::vector<TimeVal> dates;
  //! Shared by all that replace each other during an execution
  std::shared_ptr<QPointer<ProcessModel>> process;
  void showSent();
};

//! What the process plays: the messages of the addresses which are not muted
//! and which can be sent to now. With a user, those for the controls and the
//! scenes of what is running go there without the device. `unmuted`: the lanes
//! that start with the value they hold.
SCORE_PLUGIN_AUTOMATION_EXPORT std::unique_ptr<ossia::timed_message_list>
makeMessageList(
    const ProcessModel& p, const Execution::Context& ctx,
    Execution::DirectUser* user = nullptr,
    std::shared_ptr<ShownControls>* shown = nullptr,
    std::span<const int32_t> unmuted = {});

class Component final
    : public ::Execution::ProcessComponent_T<
          Messages::ProcessModel, ossia::timed_messages_process>
    , private ::Execution::DirectUser
{
  COMPONENT_METADATA("6b8b2f1d-6c0e-4f0a-9d0a-3c1f66e5b7a4")
public:
  Component(
      Messages::ProcessModel& element, const ::Execution::Context& ctx, QObject* parent);
  ~Component() override;
  void cleanup() override;

private:
  void targetChanged() override { rebuild(); }
  void applyChanges() override { flushRebuild(); }
  std::unique_ptr<ossia::timed_message_list> makeList();
  void rebuild();
  void flushRebuild();

  std::shared_ptr<ossia::nodes::timed_messages> m_node;
  //! Only what is played now is shown: released when it is replaced
  std::shared_ptr<ShownControls> m_shown;
  //! Lanes, in what is played now
  std::vector<int32_t> m_muted;
  bool m_rebuildPending{};
};
using ComponentFactory = ::Execution::ProcessComponentFactory_T<Component>;
}
}

SCORE_CONCRETE_COMPONENT_FACTORY(
    Execution::ProcessComponentFactory, Messages::RecreateOnPlay::ComponentFactory)
