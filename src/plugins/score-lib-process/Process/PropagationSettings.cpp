#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/PropagationSettings.hpp>

namespace Process
{
static bool g_propagateNewProcesses = true;

bool propagateNewProcesses() noexcept
{
  return g_propagateNewProcesses;
}

void setPropagateNewProcesses(bool b) noexcept
{
  g_propagateNewProcesses = b;
}

void initNewProcessPropagation(ProcessModel& proc)
{
  if(g_propagateNewProcesses)
    return;
  for(auto* outlet : proc.outlets())
    if(auto* audio = qobject_cast<AudioOutlet*>(outlet))
      audio->setPropagate(false);
}
}
