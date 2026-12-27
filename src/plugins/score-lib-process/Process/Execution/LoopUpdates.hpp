#pragma once
#include <Process/ExecutionContext.hpp>
#include <Process/Process.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/editor/scenario/time_process.hpp>

namespace Execution
{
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

  const auto weak = context.weakSelf();
  con(model, &Process::ProcessModel::loopsChanged, receiver, [weak, process](bool b) {
    if(auto ctx = weak.lock())
      ctx->executionQueue.enqueue([process, b] { process->set_loops(b); });
  });
  con(model, &Process::ProcessModel::loopDurationChanged, receiver,
      [weak, process](TimeVal t) {
    if(auto ctx = weak.lock())
      ctx->executionQueue.enqueue(
          [process, t = ctx->time(t)] { process->set_loop_duration(t); });
  });
  con(model, &Process::ProcessModel::startOffsetChanged, receiver,
      [weak, process](TimeVal t) {
    if(auto ctx = weak.lock())
      ctx->executionQueue.enqueue(
          [process, t = ctx->time(t)] { process->set_start_offset(t); });
  });
}
}
