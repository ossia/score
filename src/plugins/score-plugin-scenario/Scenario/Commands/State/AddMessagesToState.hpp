#pragma once
#include <State/Message.hpp>

#include <Process/State/MessageNode.hpp>

#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>

#include <ossia/detail/flat_map.hpp>

#include <score_plugin_scenario_export.h>

#include <span>
#include <vector>
namespace Automation
{
class ProcessModel;
}
namespace Process
{
class ProcessModel;
}

namespace Scenario
{
class StateModel;
namespace Command
{
class SCORE_PLUGIN_SCENARIO_EXPORT ReplaceStateBase : public score::Command
{
public:
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

protected:
  void updateProcessMessages(
      const Scenario::StateModel& state, const State::MessageList& messages);
  Path<StateModel> m_path;

  Process::MessageNode m_oldState, m_newState;

  //! The processes that are not automations
  ossia::flat_map<Id<Process::ProcessModel>, State::MessageList> m_previousBackup;
  ossia::flat_map<Id<Process::ProcessModel>, State::MessageList> m_followingBackup;

private:
  //! What a message changes in an automation
  struct AutomationShape
  {
    double min{}, max{};
    //! The values of the curve at its two ends
    double start{}, end{};

    static AutomationShape of(const Automation::ProcessModel& autom);
    void applyTo(Automation::ProcessModel& autom) const;
    bool operator==(const AutomationShape&) const noexcept = default;
  };
  struct AutomationChange
  {
    Path<Automation::ProcessModel> path;
    AutomationShape before, after;
  };
  friend class KeepStateValues;
  void restoreAutomations(
      const score::DocumentContext& ctx, AutomationShape AutomationChange::*shape) const;

  //! Those of the addresses of the messages at the state, and at the states that
  //! they join it to: a new range changes the value at the other end too.
  std::vector<AutomationChange> m_automations;
};

class SCORE_PLUGIN_SCENARIO_EXPORT ReplaceState : public ReplaceStateBase
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ReplaceState, "Replace state")
public:
  ReplaceState(
      const Scenario::StateModel& state, const Process::MessageNode& oldnode,
      const Process::MessageNode& newnode, const State::MessageList& messages);
  ReplaceState(const Scenario::StateModel& state, const State::MessageList& messages);
};

class SCORE_PLUGIN_SCENARIO_EXPORT AddMessagesToState final : public ReplaceState
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddMessagesToState, "Add messages to state")
public:
  AddMessagesToState(
      const Scenario::StateModel& state, const State::MessageList& messages);
};

/**
 * Changes nothing: before commands of the same macro that make or change
 * automations next to a state. They send their values to the state and to the
 * automations of the addresses around it, which are given back when it is undone.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT KeepStateValues final : public ReplaceStateBase
{
  SCORE_COMMAND_DECL(CommandFactoryName(), KeepStateValues, "Keep the values of a state")
public:
  KeepStateValues(
      const Scenario::StateModel& state, std::span<const State::Address> addresses);
  void redo(const score::DocumentContext& ctx) const override;
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT RenameAddressInState final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), RenameAddressInState, "Rename address in a state")

public:
  RenameAddressInState(
      const Scenario::StateModel& state, const State::AddressAccessor& old,
      const State::AddressAccessorHead& name);
  RenameAddressInState(
      const Scenario::StateModel& state, const State::AddressAccessor& old,
      const State::AddressAccessor& replacement);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  void makeAnchors(const Scenario::StateModel& state);
  void apply(
      const score::DocumentContext& ctx, const State::AddressAccessor& from,
      const State::AddressAccessor& to, const std::vector<State::AddressAccessor>& anchors)
      const;

  Path<StateModel> m_state;
  State::AddressAccessor m_oldName, m_newName;
  //! The messages under the node before and after the rename, with their anchors
  std::vector<State::AddressAccessor> m_oldAnchors, m_newAnchors;
};

//! Several names of one address
class RenameMessagesMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RenameMessagesMacro, "Rename messages")
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT RenameAddressesInState final : public ReplaceStateBase
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), RenameAddressesInState, "Rename address in a state")

public:
  RenameAddressesInState(
      const Scenario::StateModel& state, const State::Address& find,
      const State::Address& replace);
};
}
}
