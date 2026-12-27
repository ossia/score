#pragma once
#include <Process/ExecutionContext.hpp>
#include <Process/Process.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <algorithm>
#include <memory>

namespace Execution
{
//! A node gets one more token each time its process loops: one that loops
//! several times in a buffer gets the room for them here, not in the tick.
inline std::size_t loopRequests(const Process::ProcessModel& model, const Context& context)
{
  const auto loop = context.time(model.loopDuration());
  if(!model.loops() || loop <= ossia::time_value{})
    return 0;
  const auto& st = *context.execState;
  // At up to twice the speed
  const double buffer = 2. * st.setupBufferSize() * st.samplesToModelRatio;
  const double passes = buffer / double(loop.impl);
  return passes < 2. ? 0 : std::size_t(std::min(passes, 1024.)) + 3;
}

inline void reserveLoopRequests(
    const Process::ProcessModel& model, const ossia::time_process& process,
    const Context& context)
{
  const auto count = process.node ? loopRequests(model, context) : 0;
  if(count == 0)
    return;
  auto room = std::make_unique<ossia::token_request_vec>();
  room->reserve(count);
  context.executionQueue.enqueue([node = process.node, room = std::move(room)] {
    node->swap_requests_room(*room);
  });
}

inline void setupLoopUpdates(
    Process::ProcessModel& model, const std::shared_ptr<ossia::time_process>& process,
    const Context& context, QObject* receiver)
{
  // Sound publishes its bounds together with the corresponding PCM: the audio
  // thread may have some to write already.
  if(model.flags() & Process::ProcessFlags::OwnsLoopUpdates)
    return;

  process->set_loops(model.loops());
  process->set_loop_duration(context.time(model.loopDuration()));
  process->set_start_offset(context.time(model.startOffset()));

  reserveLoopRequests(model, *process, context);
  const auto weak = context.weakSelf();
  con(model, &Process::ProcessModel::loopsChanged, receiver,
      [weak, process, &model](bool b) {
    if(auto ctx = weak.lock())
    {
      reserveLoopRequests(model, *process, *ctx);
      ctx->executionQueue.enqueue([process, b] { process->set_loops(b); });
    }
  });
  con(model, &Process::ProcessModel::loopDurationChanged, receiver,
      [weak, process, &model](TimeVal t) {
    if(auto ctx = weak.lock())
    {
      reserveLoopRequests(model, *process, *ctx);
      ctx->executionQueue.enqueue(
          [process, t = ctx->time(t)] { process->set_loop_duration(t); });
    }
  });
  con(model, &Process::ProcessModel::startOffsetChanged, receiver,
      [weak, process](TimeVal t) {
    if(auto ctx = weak.lock())
      ctx->executionQueue.enqueue(
          [process, t = ctx->time(t)] { process->set_start_offset(t); });
  });
}
}
