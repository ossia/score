#pragma once
#include <score_plugin_scenario_export.h>

#include <vector>

namespace score
{
struct DocumentContext;
class Command;
}

// As the undo of a CreationMetaCommand: without what is only about the created elements
struct ScenarioRollbackStrategy
{
  static void
  rollback(const score::DocumentContext& ctx, const std::vector<score::Command*>& cmds);
};
