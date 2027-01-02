// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "DefaultClock.hpp"

#include <Process/ExecutionContext.hpp>

#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/Settings/ExecutorModel.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/editor/scenario/execution_log.hpp>
#include <ossia/editor/scenario/scenario.hpp>

namespace Execution
{
DefaultClock::~DefaultClock() = default;
DefaultClock::DefaultClock(const Context& ctx)
    : context{ctx}
{
}

void DefaultClock::prepareExecution(const TimeVal& t, BaseScenarioElement& bs)
{
  using namespace ossia;
  auto& settings = context.doc.app.settings<Execution::Settings::Model>();
  IntervalComponentBase& comp = bs.baseInterval();
  ossia::scenario& scenar = bs.baseScenario();

  if(settings.getValueCompilation())
  {
    comp.interval().duration.setPlayPercentage(0);

#if defined(OSSIA_EXECUTION_LOG)
    auto log = ossia::g_exec_log.init();
#endif
    context.executionQueue.enqueue(
        [time = context.time(t), &scenar, g = context.execGraph, s = context.execState] {
      if(time != 0_tv)
      {
        using namespace ossia;

        // Because the offset algorithm of the scenario will assume that the interval is finished
        // if we play-from-here after the end of its trigger, we adjust it beforehand.
        const auto& root_itv = scenar.get_time_intervals()[0];
        if(root_itv->get_nominal_duration() < time)
        {
          root_itv->set_nominal_duration(time + 1_tv);
        }
        scenar.offset(time);
      }

      s->commit();
    });
  }
  else
  {
    context.executionQueue.enqueue([time = context.time(t), &scenar] {
      if(time != 0_tv)
        scenar.transport(time);
    });
  }
}

void DefaultClock::play(const TimeVal& t, BaseScenarioElement& bs)
{
  prepareExecution(t, bs);
  try
  {
#if defined(OSSIA_EXECUTION_LOG)
    auto log = ossia::g_exec_log.init();
#endif
    bs.baseInterval().OSSIAInterval()->start_and_tick();
    bs.baseInterval().executionStarted();
    // No scenario plays it, to count its runs.
    auto& itv = bs.baseInterval().scoreInterval();
    itv.setRunCount(itv.runCount() + 1);
  }
  catch(const std::exception& e)
  {
    qDebug() << e.what();
  }
}

// The graph is not run while the score is paused, nor once it has stopped:
// the MIDI devices it sent notes to would play them until it runs again, or
// for good.
static void release_held_notes(const Context& context)
{
  context.executionQueue.enqueue([g = context.execGraph, s = context.execState] {
    if(g && s)
      ossia::release_held_notes(*g, *s);
  });
}

void DefaultClock::pause(BaseScenarioElement& bs)
{
  release_held_notes(context);
  bs.baseInterval().pause();
}

void DefaultClock::resume(BaseScenarioElement& bs)
{
  bs.baseInterval().resume();
}

void DefaultClock::stop(BaseScenarioElement& bs)
{
  release_held_notes(context);
  bs.baseInterval().stop();
}

}
