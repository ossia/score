#pragma once
#include <Audio/AudioTick.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>

namespace Execution
{
class DocumentPlugin;
class BaseScenarioElement;
}
namespace Execution
{
using tick_fun = ossia::audio_engine::fun_type;

tick_fun makeExecutionTick(
    ossia::tick_setup_options opt, Execution::DocumentPlugin& plug,
    const std::shared_ptr<Execution::BaseScenarioElement>& scenar);

tick_fun makeBenchmarkTick(
    ossia::tick_setup_options opt, Execution::DocumentPlugin& plug,
    const std::shared_ptr<Execution::BaseScenarioElement>& scenar);

//! Before the ticks go on after a pause: the gains changed meanwhile apply at
//! once.
SCORE_PLUGIN_ENGINE_TEST_EXPORT
void resetGainRamps(const Execution::DocumentPlugin& plug);
}
