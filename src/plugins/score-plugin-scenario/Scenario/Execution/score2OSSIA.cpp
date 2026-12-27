// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionFunctions.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/Process.hpp>
#include <Process/State/ProcessStateDataInterface.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <core/document/Document.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/std/HashMap.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/apply.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/expression/expression_atom.hpp>
#include <ossia/editor/expression/expression_composition.hpp>
#include <ossia/editor/expression/expression_not.hpp>
#include <ossia/editor/expression/expression_pulse.hpp>
#include <ossia/editor/state/message.hpp>
#include <ossia/editor/state/state.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/value/value.hpp>

#include <algorithm>

class NodeNotFoundException : public std::runtime_error
{
public:
  NodeNotFoundException(const State::Address& n)
      : std::runtime_error{
          "Address: '" + n.toString().toStdString() + "' not found in actual tree."}
  {
  }
};

namespace Engine
{
namespace score_to_ossia
{

ossia::net::parameter_base*
address(const State::Address& addr, const ossia::execution_state& deviceList)
{
  // OPTIMIZEME by sorting by device prior
  // to this.
  auto n = Execution::findNode(deviceList, addr);
  if(n)
    return n->get_parameter();
  return nullptr;
}

std::optional<ossia::message>
message(const State::Message& mess, const ossia::execution_state& deviceList)
{
  if(auto ossia_addr = address(mess.address.address, deviceList))
  {
    if(mess.value.valid())
      return ossia::message{
          {*ossia_addr, mess.address.qualifiers.get().accessors},
          mess.value,
          mess.address.qualifiers.get().unit};
  }

  return {};
}

//! What the processes of the interval the state starts take over: an empty
//! accessor takes the whole address over.
using TakenOver = score::hash_map<State::Address, std::vector<State::AccessorVector>>;

static TakenOver takenOver(const Scenario::StateModel& score_state)
{
  TakenOver res;
  const auto& next = score_state.nextInterval();
  auto scenario = dynamic_cast<Scenario::ScenarioInterface*>(score_state.parent());
  if(!next || !scenario)
    return res;
  auto itv = scenario->findInterval(*next);
  if(!itv)
    return res;
  for(const Process::ProcessModel& proc : itv->processes)
    if(auto st = proc.startStateData())
      for(auto& a : st->takenOverAddresses())
        res[a.address].push_back(a.qualifiers.get().accessors);
  return res;
}

static bool isTakenOver(const State::AddressAccessor& m, const TakenOver& to)
{
  auto it = to.find(m.address);
  if(it == to.end())
    return false;
  const auto& accessors = m.qualifiers.get().accessors;
  return ossia::any_of(
      it->second, [&](const auto& a) { return a.empty() || a == accessors; });
}

void processStatesFirst(
    std::vector<State::Message>& messages, const score::DocumentContext& doc)
{
  std::stable_partition(messages.begin(), messages.end(), [&](const State::Message& m) {
    return LocalTree::isProcessState(m.address.address, doc);
  });
}

std::vector<State::Message>
messages(const Scenario::StateModel& score_state, StatePlay play)
{
  std::vector<State::Message> res;
  const auto skipped
      = play == StatePlay::Execution ? takenOver(score_state) : TakenOver{};
  score_state.messages().rootNode().visit_post([&](const auto& n) {
    if(const auto& val = n.value())
    {
      State::Message m{Process::address(n), *val};
      if(skipped.empty() || !isTakenOver(m.address, skipped))
        res.push_back(std::move(m));
    }
  });
  if(auto doc = score::IDocument::try_documentFromObject(score_state))
    processStatesFirst(res, doc->context());
  return res;
}

void addMessage(
    ossia::state& state, const State::Message& m, const ossia::execution_state& dl,
    const score::DocumentContext* doc)
{
  // Resolves addresses of ports that processes with dynamic ports do not have yet
  auto tree = doc ? doc->findPlugin<LocalTree::ScriptableTreeBase>() : nullptr;
  if(auto dest = Execution::messageDestination(dl, tree, m.address, m.value))
    state.add(ossia::message{*dest, m.value});
}

void state(
    ossia::state& parent, const Scenario::StateModel& score_state,
    const ossia::execution_state& dl, StatePlay play)
{
  auto doc = score::IDocument::try_documentFromObject(score_state);
  for(const auto& m : messages(score_state, play))
    addMessage(parent, m, dl, doc ? &doc->context() : nullptr);
}

ossia::state state(
    const Scenario::StateModel& score_state, const ossia::execution_state& dl,
    StatePlay play)
{
  ossia::state s;
  Engine::score_to_ossia::state(s, score_state, dl, play);
  return s;
}

static void
launch(const std::vector<State::Message>& messages, const Execution::Context& ctx)
{
  const auto send = [&](const ossia::execution_state& devices) {
    ossia::state s;
    for(const auto& m : messages)
      addMessage(s, m, devices, &ctx.doc);
    s.launch();
  };
  if(ctx.execState)
  {
    // FIXME that does not look thread-safe at all !
    // what if devices are being added/removed in the exec thread !
    send(*ctx.execState);
  }
  else
  {
    // Create a temporary execution_state...
    auto execState = std::make_shared<ossia::execution_state>();

    // Fill its devices
    auto& devs = ctx.doc.plugin<Explorer::DeviceDocumentPlugin>();
    devs.list().apply([&execState](auto& dev) {
      if(auto d = dev.getDevice())
      {
        execState->register_device(d);
      }
    });

    send(*execState);
  }
}

void play_state_from_ui(
    const Scenario::StateModel& score_state, const Execution::Context& ctx)
{
  launch(messages(score_state), ctx);
}

void play_messages_from_ui(State::MessageList messages, const Execution::Context& ctx)
{
  std::vector<State::Message> all(
      std::make_move_iterator(messages.begin()), std::make_move_iterator(messages.end()));
  processStatesFirst(all, ctx.doc);
  launch(all, ctx);
}

static ossia::destination
expressionAddress(const State::Address& addr, const ossia::execution_state& devlist)
{
  auto n = Execution::findNode(devlist, addr);
  if(n)
  {
    auto ossia_addr = n->get_parameter();
    if(ossia_addr)
      return ossia::destination(*ossia_addr);
    else
      throw NodeNotFoundException(addr);
  }
  else
  {
    throw NodeNotFoundException(addr);
  }
}

static ossia::expressions::expression_atom::val_t
expressionOperand(const State::RelationMember& relm, const ossia::execution_state& list)
{
  const struct
  {
  public:
    const ossia::execution_state& devlist;
    using return_type = ossia::expressions::expression_atom::val_t;
    return_type operator()(const ossia::monostate&) const
    {
      SCORE_ASSERT(false);
      return {};
    }

    return_type operator()(const State::Address& addr) const
    {
      return expressionAddress(addr, devlist);
    }

    return_type operator()(const ossia::value& val) const { return val; }

    return_type operator()(const State::AddressAccessor& acc) const
    {
      auto dest = expressionAddress(acc.address, devlist);
      dest.index = acc.qualifiers.get().accessors;
      dest.unit = acc.qualifiers.get().unit;
      return dest;
    }
  } visitor{list};

  return ossia::visit(visitor, relm);
}

// State::Relation -> OSSIA::ExpressionAtom
static ossia::expression_ptr
expressionAtom(const State::Relation& rel, const ossia::execution_state& dev)
{
  return ossia::expressions::make_expression_atom(
      expressionOperand(rel.lhs, dev), rel.op, expressionOperand(rel.rhs, dev));
}

static ossia::expression_ptr
expressionPulse(const State::Pulse& rel, const ossia::execution_state& dev)
{
  return ossia::expressions::make_expression_pulse(expressionAddress(rel.address, dev));
}

template <typename T>
ossia::expression_ptr
expression(const State::Expression& e, const ossia::execution_state& list, const T&)
{
  const struct
  {
    const State::Expression& expr;
    const ossia::execution_state& devlist;

    ossia::expression_ptr operator()(const ossia::monostate&) const
    {
      return T::default_expression();
    }

    ossia::expression_ptr operator()(const State::Relation& rel) const
    {
      return expressionAtom(rel, devlist);
    }
    ossia::expression_ptr operator()(const State::Pulse& rel) const
    {
      return expressionPulse(rel, devlist);
    }

    ossia::expression_ptr operator()(const State::BinaryOperator& rel) const
    {
      const auto& lhs = expr.childAt(0);
      const auto& rhs = expr.childAt(1);
      return ossia::expressions::make_expression_composition(
          condition_expression(lhs, devlist), rel, condition_expression(rhs, devlist));
    }
    ossia::expression_ptr operator()(const State::UnaryOperator&) const
    {
      return ossia::expressions::make_expression_not(
          condition_expression(expr.childAt(0), devlist));
    }
    ossia::expression_ptr operator()(const InvisibleRootNode&) const
    {
      if(expr.childCount() == 0)
      {
        // By default no expression == true
        return T::default_expression();
      }
      else if(expr.childCount() == 1)
      {
        return condition_expression(expr.childAt(0), devlist);
      }
      else
      {
        SCORE_ABORT;
      }
    }
  } visitor{e, list};

  return ossia::apply(visitor, e.impl());
}

ossia::expression_ptr
condition_expression(const State::Expression& e, const ossia::execution_state& list)
{
  struct def_cond
  {
    static ossia::expression_ptr default_expression()
    {
      return ossia::expressions::make_expression_true();
    }
  };
  return expression(e, list, def_cond{});
}
ossia::expression_ptr
trigger_expression(const State::Expression& e, const ossia::execution_state& list)
{
  struct def_trig
  {
    static ossia::expression_ptr default_expression()
    {
      return ossia::expressions::make_expression_false();
    }
  };

  return expression(e, list, def_trig{});
}

ossia::expression_ptr
optional_trigger(const State::Expression& e, const ossia::execution_state& list)
{
  if(!e.hasChildren())
    return {};
  try
  {
    return trigger_expression(e, list);
  }
  catch(const std::exception& err)
  {
    ossia::logger().error("{}", err.what());
    return {};
  }
}
}
}
