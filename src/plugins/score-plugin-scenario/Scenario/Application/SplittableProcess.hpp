#pragma once
#include <score_plugin_scenario_export.h>

namespace Scenario
{
//! A focused process that the Split tool cuts parts of.
class SCORE_PLUGIN_SCENARIO_EXPORT SplittableProcess
{
public:
  virtual ~SplittableProcess();
};
}
