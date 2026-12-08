#include "ExecutionAction.hpp"

namespace Execution
{

ExecutionAction::~ExecutionAction() { }

void ExecutionAction::startTick(const ossia::audio_tick_state& st) { }

void ExecutionAction::endTick(const ossia::audio_tick_state& st) { }

bool ExecutionAction::holds() const noexcept
{
  return false;
}

void ExecutionAction::beforeTick(const ossia::audio_tick_state& st, ossia::time_interval&)
{
  startTick(st);
}

void ExecutionAction::afterTick(const ossia::audio_tick_state& st, ossia::time_interval&)
{
  endTick(st);
}
Execution::ExecutionActionList::~ExecutionActionList() { }

}
