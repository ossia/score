#include "ProcessClocks.hpp"

namespace Execution
{
ProcessClocks::ProcessClocks() = default;
ProcessClocks::~ProcessClocks() = default;

std::shared_ptr<ossia::sync::clock_endpoint>
ProcessClocks::clock(const Process::ProcessModel& p)
{
  auto& c = m_clocks[&p];
  if(!c)
    c = std::make_shared<ossia::sync::clock_endpoint>();
  return c;
}

void ProcessClocks::release(const Process::ProcessModel& p)
{
  m_clocks.erase(&p);
}
}
