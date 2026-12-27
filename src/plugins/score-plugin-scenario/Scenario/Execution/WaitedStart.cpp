#include "WaitedStart.hpp"

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/ComponentUtils.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Execution
{
//! Those that ask. In the interface only.
static std::vector<const WaitedStart*>& asking()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  static std::vector<const WaitedStart*> all;
  return all;
}

WaitedStart::~WaitedStart()
{
  forget();
}

void WaitedStart::forget()
{
  if(std::exchange(m_asked, nullptr))
    std::erase(asking(), this);
}

void WaitedStart::ask(Scenario::IntervalModel& interval, double rate, double late)
{
  forget();
  m_asked = &interval;
  asking().push_back(this);
  m_lost.invalidate();
  if(const auto plug = score::GUIAppContext()
                           .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
    plug->execution().jumpInInterval(&interval, TimeVal::zero(), rate, late);
}

void WaitedStart::cancel(const Scenario::IntervalModel& interval)
{
  if(!m_asked)
    return;
  forget();
  if(ossia::any_of(asking(), [&](const auto* s) { return s->m_asked == &interval; }))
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
    forget();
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
