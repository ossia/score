#include "MessagesExecution.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionFunctions.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <algorithm>

namespace Messages
{
namespace RecreateOnPlay
{
void ShownControls::showSent()
{
  if(!process || !*process)
    return;
  auto now = (*process)->lastSent();
  for(std::size_t i = 0; i < sent.size(); i++)
    if(const auto event = sent[i].load(std::memory_order_acquire);
       event > 0 && ossia::valid_index(event - 1, dates))
      now[lanes[i]] = dates[event - 1];
  (*process)->setLastSent(std::move(now));
}

std::unique_ptr<ossia::timed_message_list>
makeMessageList(
    const ProcessModel& p, const Execution::Context& ctx, Execution::DirectUser* user,
    std::shared_ptr<ShownControls>* shown, std::span<const int32_t> unmuted)
{
  auto* tree = ctx.doc.findPlugin<LocalTree::ScriptableTreeBase>();
  const auto& all = p.messages();

  // The first value of each lane, for addresses that are not there yet
  std::vector<const ossia::value*> samples(p.lanes().size());
  std::size_t missing = samples.size();
  std::vector<int32_t> laneOf;
  laneOf.reserve(all.size());
  for(const auto& m : all)
  {
    const int l = p.laneIndex(m.lane);
    laneOf.push_back(l);
    if(missing > 0 && l >= 0 && !samples[l] && m.value.valid())
    {
      samples[l] = &m.value;
      missing--;
    }
  }

  constexpr uint32_t none = UINT32_MAX;
  std::vector<uint32_t> target(p.lanes().size(), none);
  std::vector<uint8_t> isProcessState(p.lanes().size(), false);
  std::vector<ossia::timed_message_list::target> targets;
  std::vector<Execution::DirectRoute> routes;
  routes.reserve(p.lanes().size());
  targets.reserve(p.lanes().size());
  for(std::size_t i = 0; i < p.lanes().size(); i++)
  {
    const auto& lane = p.lanes()[i];
    if(lane.muted || !samples[i])
      continue;
    // First: it is told too when an address that is missing comes
    const auto route
        = user ? ctx.setup.directRoute(lane.address, *user) : Execution::DirectRoute{};
    auto dest
        = Execution::messageDestination(*ctx.execState, tree, lane.address, *samples[i]);
    if(!dest)
      continue;
    target[i] = uint32_t(targets.size());
    isProcessState[i] = LocalTree::isProcessState(lane.address.address, ctx.doc);
    auto& t = targets.emplace_back(
        std::move(*dest), lane.kind == Kind::Event ? ossia::message_kind::event
                                                   : ossia::message_kind::state);
    t.unmuted = ossia::contains(unmuted, lane.id);
    routes.push_back(route);
    t.inlet = route.target;
    t.other = route.other;
    if(route.scenes)
    {
      t.scenes = route.scenes->clock;
      t.request = route.request;
    }
  }

  std::shared_ptr<ShownControls> controls;
  if(shown)
  {
    controls = std::make_shared<ShownControls>(targets.size());
    controls->process = *shown ? (*shown)->process
                               : std::make_shared<QPointer<ProcessModel>>(
                                     const_cast<ProcessModel*>(&p));
    controls->dates.reserve(all.size());
    controls->lanes.resize(targets.size());
    for(std::size_t i = 0; i < target.size(); i++)
      if(target[i] != none)
        controls->lanes[target[i]] = p.lanes()[i].id;
  }

  std::vector<ossia::timed_message_list::event> events;
  events.reserve(all.size());
  // As in a State, the states of processes go first at a date: the controls
  // of that date apply over them
  for(std::size_t i = 0; i < all.size();)
  {
    std::size_t end = i;
    while(end < all.size() && all[end].date == all[i].date)
      end++;
    for(const bool processStates : {true, false})
      for(std::size_t k = i; k < end; k++)
        if(const int l = laneOf[k];
           l >= 0 && target[l] != none && bool(isProcessState[l]) == processStates)
        {
          const auto& route = routes[target[l]];
          auto value = route ? route.convert(all[k].value) : all[k].value;
          if(!value.valid())
            continue;
          events.push_back(
              {ossia::time_value{all[k].date.impl}, target[l], std::move(value)});
          if(controls)
            controls->dates.push_back(all[k].date);
        }
    i = end;
  }

  if(controls)
  {
    for(const auto& route : routes)
      controls->controls.push_back(
          {route.inlet, route.inlet && route.target.inlet->data.is_event});
    controls->notify
        = [&ctx, edit = ctx.weakEditionQueue(), w = std::weak_ptr{controls}] {
      auto queue = edit.lock();
      const bool sent = queue && queue->try_enqueue([&ctx, w] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          auto c = w.lock();
          if(!c)
            return;
          c->waiting.store(false, std::memory_order_release);
          for(std::size_t i = 0; i < c->controls.size(); i++)
            if(c->targets[i].exchange(false, std::memory_order_acq_rel))
              if(const auto& [inlet, event] = c->controls[i]; inlet)
                Execution::showExecuted(ctx, *inlet, inlet->value(), event);
          c->showSent();
        });
      if(!sent)
        if(auto c = w.lock())
          c->waiting.store(false, std::memory_order_release);
    };
  }
  if(shown)
    *shown = controls;
  return std::make_unique<ossia::timed_message_list>(
      std::move(targets), std::move(events), ctx.execState, std::move(controls));
}

std::unique_ptr<ossia::timed_message_list> Component::makeList()
{
  system().setup.unwatch(*this);
  auto unmuted = std::exchange(m_muted, {});
  for(const auto& lane : process().lanes())
    if(lane.muted)
      m_muted.push_back(lane.id);
  ossia::remove_erase_if(
      unmuted, [this](int32_t id) { return ossia::contains(m_muted, id); });
  return makeMessageList(process(), system(), this, &m_shown, unmuted);
}

Component::Component(
    ::Messages::ProcessModel& element, const ::Execution::Context& ctx, QObject* parent)
    : ::Execution::ProcessComponent_T<
          Messages::ProcessModel, ossia::timed_messages_process>{
        element, ctx, "Executor::MessagesComponent", parent}
    , m_node{ossia::make_node<ossia::nodes::timed_messages>(*ctx.execState)}
{
  auto list = makeList();
  m_node->swap_messages(list);
  this->node = m_node;
  m_ossia_process = std::make_shared<ossia::timed_messages_process>(m_node);

  con(element, &ProcessModel::lanesChanged, this, &Component::rebuild);
  con(element, &ProcessModel::messagesChanged, this, &Component::rebuild);
  connect(
      &ctx.doc.document.commandStack(), &score::CommandStack::stackChanged, this,
      &Component::flushRebuild);
  // Addresses that start or stop resolving
  if(auto* tree = ctx.doc.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(
        tree, &LocalTree::ScriptableTreeBase::referencesChanged, this,
        [this](QObject* referrer) {
      if(!referrer || referrer == &process())
        rebuild();
    });
}

Component::~Component()
{
  if(this->node)
    system().setup.unwatch(*this);
}

void Component::cleanup()
{
  system().setup.unwatch(*this);
  // What was replaced may still have something to show
  if(m_shown)
    if(const auto shown = std::exchange(*m_shown->process, nullptr))
      shown->setLastSent({});
  m_shown.reset();
  m_rebuildPending = false;
  ProcessComponent_T::cleanup();
}

void Component::rebuild()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!this->node || std::exchange(m_rebuildPending, true))
    return;
  QMetaObject::invokeMethod(this, [this] { flushRebuild(); }, Qt::QueuedConnection);
}

void Component::flushRebuild()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!std::exchange(m_rebuildPending, false) || system().retired)
    return;
  in_exec([node = m_node, list = makeList()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    // The list before goes with this command, freed off the audio thread
    node->swap_messages(list);
  });
}
}
}
