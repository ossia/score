#include <Process/Process.hpp>

#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

namespace Scenario
{
TakeHost::~TakeHost() = default;

void TakeHost::arm(
    const Process::ProcessModel&, bool, const score::DocumentContext&) const
{
}
void TakeHost::filled(Command::Macro&, const IntervalModel&) const { }
TakeHostList::~TakeHostList() = default;
TakeHostMenu::~TakeHostMenu() = default;
TakeHostMenuList::~TakeHostMenuList() = default;

const TakeHost* TakeHostList::of(const Process::ProcessModel& proc) const noexcept
{
  for(auto& host : *this)
    if(host.matches(proc))
      return &host;
  return nullptr;
}

TakeHostList::Found
TakeHostList::find(const IntervalModel& interval, Process::PortType type) const noexcept
{
  for(auto& proc : interval.processes)
    for(auto& host : *this)
      if(host.accepts(proc, type))
        return {&host, &proc};
  return {};
}
}
