// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "AddMessagesToState.hpp"

#include <Process/Process.hpp>
#include <Process/State/ProcessStateDataInterface.hpp>

#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModelAlgorithms.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Automation/AutomationModel.hpp>
#include <LocalTree/ScriptableReference.hpp>

#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/MapSerialization.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QSignalBlocker>

namespace Scenario
{
namespace Command
{

RenameAddressInState::RenameAddressInState(
    const Scenario::StateModel& state, const State::AddressAccessor& old,
    const State::AddressAccessor& replacement)
    : m_state{state}
    , m_oldName{old}
    , m_newName{replacement}
{
  makeAnchors(state);
}

RenameAddressInState::RenameAddressInState(
    const Scenario::StateModel& state, const State::AddressAccessor& old,
    const State::AddressAccessorHead& name)
    : m_state{state}
    , m_oldName{old}
    , m_newName{old}
{
  if(!m_newName.address.path.isEmpty())
    m_newName.address.path.back() = name.name;
  else
    m_newName.address.device = name.name;

  m_newName.qualifiers = name.qualifiers;
  makeAnchors(state);
}

namespace
{
std::vector<State::AddressAccessor>
messagesUnder(Process::MessageNode& root, const State::AddressAccessor& at)
{
  std::vector<State::AddressAccessor> res;
  auto visit = [&](auto& self, const Process::MessageNode& n) -> void {
    if(n.hasValue())
      res.push_back(Process::address(n));
    for(auto& child : n)
      self(self, child);
  };
  if(auto node = Process::try_getNodeFromAddress(root, at))
    visit(visit, *node);
  return res;
}
}

// Renamed messages are anchored to what their new name publishes
void RenameAddressInState::makeAnchors(const Scenario::StateModel& state)
{
  auto tree = state.messages().rootNode();
  m_oldAnchors = messagesUnder(tree, m_oldName);
  Scenario::renameAddress(tree, m_oldName, m_newName);
  m_newAnchors = messagesUnder(tree, m_newName);
  for(auto& a : m_newAnchors)
    LocalTree::settle(a, state.context());
}

void RenameAddressInState::apply(
    const score::DocumentContext& ctx, const State::AddressAccessor& from,
    const State::AddressAccessor& to, const std::vector<State::AddressAccessor>& anchors) const
{
  auto& state = m_state.find(ctx);
  auto tree = state.messages().rootNode();
  Scenario::renameAddress(tree, from, to);
  for(auto& a : anchors)
    if(auto node = Process::try_getNodeFromAddress(tree, a))
      node->anchor = a.address.anchor;
  state.messages() = std::move(tree);
}

void RenameAddressInState::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_newName, m_oldName, m_oldAnchors);
}

void RenameAddressInState::redo(const score::DocumentContext& ctx) const
{
  // FIXME! This does not take into account the process messages
  apply(ctx, m_oldName, m_newName, m_newAnchors);
}

void RenameAddressInState::serializeImpl(DataStreamInput& s) const
{
  s << m_state << m_oldName << m_newName << m_oldAnchors << m_newAnchors;
}

void RenameAddressInState::deserializeImpl(DataStreamOutput& s)
{
  s >> m_state >> m_oldName >> m_newName >> m_oldAnchors >> m_newAnchors;
}

RenameAddressesInState::RenameAddressesInState(
    const Scenario::StateModel& state, const State::Address& find,
    const State::Address& replace)
{
  m_path = state;
  m_oldState = state.messages().rootNode();
  Process::MessageNode newState = m_oldState;

  Scenario::findAndReplaceAddresses(newState, find, replace);

  auto list = flatten(newState);
  updateProcessMessages(state, list);
}

ReplaceState::ReplaceState(
    const StateModel& state, const Process::MessageNode& oldnode,
    const Process::MessageNode& newnode, const State::MessageList& messages)
{
  m_path = state;
  m_oldState = oldnode;
  m_newState = newnode;

  updateProcessMessages(state, messages);
}

ReplaceState::ReplaceState(
    const Scenario::StateModel& state, const State::MessageList& messages)
    : ReplaceState{state, state.messages().rootNode(), Process::MessageNode{}, messages}
{
}

namespace
{
//! The automations that a value of one of the addresses can change from a state
std::vector<Automation::ProcessModel*>
automationsAround(
    const Scenario::StateModel& state, const ossia::hash_set<State::Address>& addresses)
{
  std::vector<Automation::ProcessModel*> res;
  ossia::hash_set<const void*> seen{&state};
  std::vector<const Scenario::StateModel*> states{&state};
  while(!states.empty())
  {
    const auto& current = *states.back();
    states.pop_back();
    for(const auto* processes : {&current.previousProcesses(), &current.followingProcesses()})
    {
      for(const ProcessStateWrapper& wrapper : *processes)
      {
        auto autom = qobject_cast<Automation::ProcessModel*>(&wrapper.process().process());
        if(!autom || !addresses.contains(autom->address().address)
           || !seen.insert(autom).second)
          continue;
        res.push_back(autom);

        const auto& itv = *safe_cast<Scenario::IntervalModel*>(autom->parent());
        const auto& scenar = *dynamic_cast<Scenario::ScenarioInterface*>(itv.parent());
        for(const auto* other : {&startState(itv, scenar), &endState(itv, scenar)})
          if(seen.insert(other).second)
            states.push_back(other);
      }
    }
  }
  return res;
}

void updateStatesOf(const Process::ProcessModel& proc)
{
  const auto& itv = *safe_cast<Scenario::IntervalModel*>(proc.parent());
  const auto& scenar = *dynamic_cast<Scenario::ScenarioInterface*>(itv.parent());
  auto& start = startState(itv, scenar);
  auto& end = endState(itv, scenar);
  updateModelWithMessageList(
      start.messages(), proc.startStateData()->messages(), proc.id(),
      ProcessPosition::Following);
  updateModelWithMessageList(
      end.messages(), proc.endStateData()->messages(), proc.id(),
      ProcessPosition::Previous);
  start.sig_statesUpdated();
  end.sig_statesUpdated();
}
}

ReplaceStateBase::AutomationShape
ReplaceStateBase::AutomationShape::of(const Automation::ProcessModel& autom)
{
  AutomationShape s{.min = autom.min(), .max = autom.max()};
  if(const auto& segments = autom.curve().sortedSegments(); !segments.empty())
  {
    s.start = segments.front()->start().y();
    s.end = segments.back()->end().y();
  }
  return s;
}

void ReplaceStateBase::AutomationShape::applyTo(Automation::ProcessModel& autom) const
{
  autom.setMin(min);
  autom.setMax(max);
  if(const auto& segments = autom.curve().sortedSegments(); !segments.empty())
  {
    auto& first = *segments.front();
    first.setStart({first.start().x(), start});
    auto& last = *segments.back();
    last.setEnd({last.end().x(), end});
    autom.curve().changed();
  }
}

void ReplaceStateBase::restoreAutomations(
    const score::DocumentContext& ctx, AutomationShape AutomationChange::*shape) const
{
  // The automations that meet at a state send each other their values, also those
  // of a half restored one, which can make their ranges larger. Once each one was
  // set and announced, what this changed is set again, without a signal.
  for(const bool silent : {false, true})
  {
    for(const auto& change : m_automations)
    {
      auto& autom = change.path.find(ctx);
      if(AutomationShape::of(autom) == change.*shape)
        continue;

      const Process::ProcessModel& proc = autom;
      const QSignalBlocker start{silent ? proc.startStateData() : nullptr};
      const QSignalBlocker end{silent ? proc.endStateData() : nullptr};
      (change.*shape).applyTo(autom);
      if(silent)
        updateStatesOf(proc);
    }
  }
}

void ReplaceStateBase::undo(const score::DocumentContext& ctx) const
{
  auto& sm = m_path.find(ctx);

  // Restore the state of the processes.
  const auto restore = [this](const auto& processes, const auto& backup) {
    for(const ProcessStateWrapper& proc : processes)
      if(auto it = backup.find(proc.process().process().id()); it != backup.end())
        proc.process().setMessages(it->second, m_oldState);
  };
  restore(sm.previousProcesses(), m_previousBackup);
  restore(sm.followingProcesses(), m_followingBackup);
  restoreAutomations(ctx, &AutomationChange::before);

  // TODO we should reset the model
  sm.messages() = m_oldState;
}

void ReplaceStateBase::redo(const score::DocumentContext& ctx) const
{
  restoreAutomations(ctx, &AutomationChange::after);
  auto& model = m_path.find(ctx).messages();
  model = m_newState;
}

void ReplaceStateBase::serializeImpl(DataStreamInput& d) const
{
  d << m_path << m_oldState << m_newState << m_previousBackup << m_followingBackup;
  d << int32_t(m_automations.size());
  for(const auto& [path, before, after] : m_automations)
  {
    d << path;
    for(const auto& s : {before, after})
      d << s.min << s.max << s.start << s.end;
  }
}

void ReplaceStateBase::deserializeImpl(DataStreamOutput& d)
{
  d >> m_path >> m_oldState >> m_newState >> m_previousBackup >> m_followingBackup;
  int32_t count{};
  d >> count;
  m_automations.resize(count);
  for(auto& [path, before, after] : m_automations)
  {
    d >> path;
    for(auto* s : {&before, &after})
      d >> s->min >> s->max >> s->start >> s->end;
  }
}

void ReplaceStateBase::updateProcessMessages(
    const Scenario::StateModel& state, const State::MessageList& input)
{
  // Anchor the addresses that name objects of this document
  State::MessageList messages = input;
  for(auto& m : messages)
    LocalTree::settle(m.address, state.context());

  // FIXME only difference with the one below is the lack of "newstate", this can be refactored

  ossia::hash_set<State::Address> addresses;
  addresses.reserve(messages.size());
  for(const auto& m : messages)
    addresses.insert(m.address.address);
  const auto automations = automationsAround(state, addresses);
  m_automations.reserve(automations.size());
  for(auto* autom : automations)
    m_automations.push_back({*autom, AutomationShape::of(*autom), {}});

  // For all the nodes in m_newState :
  // - if there is a new message in lst, add it as "process" node in the tree
  // - if there is a message both in lst and in the tree, update it in the
  // tree
  // - if there is a message in the tree with the process, but not in lst it
  // means
  // that the process stopped using this address. Hence we remove the
  // "process" part
  // of this node, and if there is no "user" or message from another process,
  // we remove
  // the node altogether

  // TODO this won't work in network editing ???
  for(const ProcessStateWrapper& prevProc : state.previousProcesses())
  {
    const auto& processModel = prevProc.process().process();
    if(!qobject_cast<const Automation::ProcessModel*>(&processModel))
      m_previousBackup.insert({processModel.id(), prevProc.process().messages()});

    auto lst = prevProc.process().setMessages(messages, m_oldState);

    updateTreeWithMessageList(
        m_newState, lst, processModel.id(), ProcessPosition::Previous);
  }

  for(const ProcessStateWrapper& nextProc : state.followingProcesses())
  {
    const auto& processModel = nextProc.process().process();
    if(!qobject_cast<const Automation::ProcessModel*>(&processModel))
      m_followingBackup.insert({processModel.id(), nextProc.process().messages()});

    auto lst = nextProc.process().setMessages(messages, m_oldState);

    updateTreeWithMessageList(
        m_newState, lst, processModel.id(), ProcessPosition::Following);
  }

  for(std::size_t i = 0; i < automations.size(); i++)
    m_automations[i].after = AutomationShape::of(*automations[i]);

  // TODO one day there will also be State functions that will perform
  // some local computation.
  // TODO this day has come
  // WARNING we are in the future

  updateTreeWithMessageList(m_newState, messages);
}

KeepStateValues::KeepStateValues(
    const Scenario::StateModel& state, std::span<const State::Address> addresses)
{
  m_path = state;
  m_oldState = state.messages().rootNode();
  ossia::hash_set<State::Address> set;
  set.reserve(addresses.size());
  for(const auto& address : addresses)
    set.insert(address);
  const auto automations = automationsAround(state, set);
  m_automations.reserve(automations.size());
  for(auto* autom : automations)
    m_automations.push_back({*autom, AutomationShape::of(*autom), {}});
}

void KeepStateValues::redo(const score::DocumentContext&) const { }

AddMessagesToState::AddMessagesToState(
    const Scenario::StateModel& state, const State::MessageList& messages)
    : ReplaceState{
        state, state.messages().rootNode(), state.messages().rootNode(), messages}
{
}
}
}
