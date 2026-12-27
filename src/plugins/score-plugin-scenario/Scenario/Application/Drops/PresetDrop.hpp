#pragma once
#include <score_plugin_scenario_export.h>

#include <functional>
#include <initializer_list>
#include <optional>
#include <vector>

namespace Process
{
class ProcessModel;
}

namespace Scenario
{
enum class PresetDrop
{
  Controls,
  ControlsAndState,
  Copy
};

struct PresetDropChoices
{
  bool controls{};
  bool controlsAndState{};
  bool copy{};
};

//! withState serializes the processes to find whether they have a state.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT PresetDropChoices presetDropChoices(
    const std::vector<const Process::ProcessModel*>& processes, bool copy,
    bool withState = true);

//! With Ctrl held, a menu at the cursor lists the choices; empty if dismissed.
SCORE_PLUGIN_SCENARIO_EXPORT std::optional<PresetDrop> choosePresetDrop(
    const std::vector<const Process::ProcessModel*>& processes, bool copy);

//! Replaces choosePresetDrop when set
SCORE_PLUGIN_SCENARIO_EXPORT extern std::function<std::optional<PresetDrop>(
    const PresetDropChoices&)>
    presetDropChooser;

//! What the preset of a process that holds others does when it is dropped in one
//! of the same kind.
enum class SameKindDrop
{
  AddInside,
  NewBox,
  AddContent,
  ReplaceContent
};

//! The first choice, or with Ctrl held the one picked in a menu at the cursor;
//! empty if dismissed. The menu runs its own event loop.
SCORE_PLUGIN_SCENARIO_EXPORT std::optional<SameKindDrop>
chooseSameKindDrop(std::initializer_list<SameKindDrop> choices);
}
