#pragma once
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/selection/Selection.hpp>

namespace Scenario
{
inline bool selectionHasScenarioElements(const Selection& sel)
{
  if(sel.empty())
    return false;
  if(qobject_cast<const Scenario::ProcessModel*>(sel.begin()->data()))
    return false;

  return true;
}

SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<QObject*>
findByAddress(const score::DocumentContext& ctx, const State::Address& root);

//! Whether an object itself, without its children, uses an address below `root`
SCORE_PLUGIN_SCENARIO_EXPORT
bool usesAddresses(const QObject& object, const State::Address& root);
//! Same, for anything in the document
SCORE_PLUGIN_SCENARIO_EXPORT
bool usesAddresses(const score::DocumentContext& ctx, const State::Address& root);
}
