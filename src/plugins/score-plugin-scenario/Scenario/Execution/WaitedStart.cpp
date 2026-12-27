#include "WaitedStart.hpp"

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/ComponentUtils.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

namespace Execution
{
void WaitedStart::ask(Scenario::IntervalModel& interval, double rate, double late)
{
  m_asked = true;
  m_lost.invalidate();
  if(const auto plug = score::GUIAppContext()
                           .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
    plug->execution().jumpInInterval(&interval, TimeVal::zero(), rate, late);
}

void WaitedStart::cancel(const Scenario::IntervalModel& interval)
{
  if(!std::exchange(m_asked, false))
    return;
  if(const auto scenario = qobject_cast<const Scenario::ProcessModel*>(interval.parent()))
    if(const auto comp
       = score::findComponent<ScenarioComponentBase>(scenario->components()))
      comp->cancelInterval(interval);
}

bool WaitedStart::isLost(const Scenario::IntervalModel& interval)
{
  using enum Scenario::Coming;
  const auto when = Scenario::coming(interval);
  if(when == Playing)
    m_asked = false;
  if(when == Playing || when == Later || (when == Over && m_asked && interval.startWaits()))
  {
    m_lost.invalidate();
    return false;
  }
  // What the execution tells comes one thing after the other
  constexpr int settled = 500;
  if(!m_lost.isValid())
    m_lost.start();
  return m_lost.elapsed() > settled;
}
}
