#include "StateSender.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Execution/score2OSSIA.hpp>

#include <Process/ExecutionFunctions.hpp>


#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/editor/state/state.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/value/value_conversion.hpp>

namespace Execution
{
struct StateSender::Content
{
  ossia::state data;
  std::vector<ossia::nodes::inlet_message> inlets;
  std::vector<ossia::nodes::scene_message> scenes;
  std::vector<ossia::nodes::direct_message> others;
  ossia::nodes::state_seek seek;
  smallfun::function<void(), 64> written;
};

void StateSender::Written::show(const Context& ctx) const
{
  for(const auto& [inlet, value, event] : values)
    if(inlet)
      showExecuted(ctx, *inlet, value, event);
}

StateSender::StateSender(const Context& ctx, Messages messages)
    : m_ctx{ctx}
    , m_messages{std::move(messages)}
    , m_node{ossia::make_node<ossia::nodes::state_writer>(*ctx.execState)}
    , m_process{std::make_shared<ossia::nodes::state_process>(m_node)}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_node->execution = ctx.execState;

  auto c = prepare();
  m_node->data = std::move(c.data);
  m_node->inlets = std::move(c.inlets);
  m_node->scenes = std::move(c.scenes);
  m_node->others = std::move(c.others);
  m_node->seek = std::move(c.seek);
  m_node->written = std::move(c.written);

  connect(
      &ctx.doc.document.commandStack(), &score::CommandStack::stackChanged, this,
      [this] { flush(); });
}

StateSender::~StateSender()
{
  if(m_node)
    m_ctx.setup.unwatch(*this);
}

void StateSender::registerNode(Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_ctx.setup.register_node({}, {}, m_node, commands);
}

void StateSender::cleanup(Transaction& commands)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_node)
    return;
  m_ctx.setup.unwatch(*this);
  m_ctx.setup.unregister_node({}, {}, m_node, commands);
  m_written.reset();
  m_process.reset();
  m_node.reset();
  disconnect();
}

void StateSender::changed()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_node || std::exchange(m_pending, true))
    return;
  QMetaObject::invokeMethod(this, [this] { flush(); }, Qt::QueuedConnection);
}

void StateSender::flush()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!std::exchange(m_pending, false) || !m_node || m_ctx.retired)
    return;

  // Swapped: what was sent before goes with the command, freed off the audio
  // thread.
  m_ctx.executionQueue.enqueue(
      [n = m_node, c = std::make_unique<Content>(prepare())]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    using std::swap;
    swap(n->data, c->data);
    swap(n->inlets, c->inlets);
    swap(n->scenes, c->scenes);
    swap(n->others, c->others);
    swap(n->seek, c->seek);
    swap(n->written, c->written);
  });
}

StateSender::Content StateSender::prepare()
{
  m_ctx.setup.unwatch(*this);

  Content c;
  auto written = std::make_shared<Written>();
  m_written = written;
  for(const auto& m : m_messages())
  {
    if(!m.value.valid())
      continue;
    const auto route = m_ctx.setup.directRoute(m.address, *this);
    if(route.inlet)
    {
      const auto& sent = c.inlets.emplace_back(route.target, route.convert(m.value));
      written->values.push_back(
          {route.inlet, sent.value, sent.target.inlet->data.is_event});
      continue;
    }
    if(route.other)
    {
      c.others.push_back({route.other, m.value});
      continue;
    }
    if(route.scenes)
    {
      ossia::scene_request r;
      r.kind = route.request;
      r.source = ossia::scene_source::state;
      if(r.kind == ossia::scene_request::launch)
      {
        const auto scene = route.convert(m.value);
        if(!scene.valid())
          continue;
        r.scene = ossia::convert<int>(scene);
      }
      c.scenes.push_back({route.scenes->clock, r});
      continue;
    }
    Engine::score_to_ossia::addMessage(c.data, m, *m_ctx.execState, &m_ctx.doc);
  }

  if(!c.inlets.empty())
    c.written = [&ctx = m_ctx, edit = m_ctx.weakEditionQueue(),
                 w = std::weak_ptr{m_written}] {
      if(auto queue = edit.lock())
        queue->try_enqueue([&ctx, w] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          if(auto written = w.lock())
            written->show(ctx);
        });
    };
  c.seek = {c.data, c.inlets, c.scenes};
  return c;
}
}
