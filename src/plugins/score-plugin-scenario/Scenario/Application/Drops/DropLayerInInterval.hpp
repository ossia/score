#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>

namespace Scenario
{
namespace Command
{
class Macro;
}

//! The copy carried by a drag from the processes' preset button, or nullptr
SCORE_PLUGIN_SCENARIO_EXPORT rapidjson::Value* draggedCopy(rapidjson::Value& json);
//! Such drags go to the layer handlers, not the preset ones
SCORE_PLUGIN_SCENARIO_EXPORT bool isProcessesDrag(const QMimeData& mime);
//! The process a slot or node drag of this document moves, or nullptr: from
//! another document, or a preset button's copy.
SCORE_PLUGIN_SCENARIO_EXPORT const Process::ProcessModel*
draggedFromHere(const rapidjson::Value& json, const score::DocumentContext& ctx);
//! What PasteChildProcesses takes, for the process a slot or node drag carries;
//! null if there is none.
SCORE_PLUGIN_SCENARIO_EXPORT rapidjson::Document
draggedAsCopy(const rapidjson::Value& json);
//! Removes @p itv, a box whose last process, @p moved, was dragged away, with
//! its end state, when nothing comes after it and nobody wrote anything in
//! what would go: a name, a comment, a trigger, a condition...
SCORE_PLUGIN_SCENARIO_EXPORT void removeEmptiedBox(
    Scenario::Command::Macro& m, const IntervalModel& itv,
    const Process::ProcessModel& moved);
//! The current processes of this document that such a drag refers to
SCORE_PLUGIN_SCENARIO_EXPORT std::vector<const Process::ProcessModel*>
draggedProcesses(const rapidjson::Value& json, const score::DocumentContext& ctx);

class DropLayerInInterval final : public IntervalDropHandler
{
  SCORE_CONCRETE("9df2eac6-6680-43cc-9634-60324416ba04")

  bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&, QPointF p,
      const QMimeData& mime) override;

public:
  //! False if there was nothing to drop, or the process could not move here.
  static bool perform(
      const IntervalModel& interval, const score::DocumentContext& doc,
      Scenario::Command::Macro& m, const rapidjson::Document& json);
};
}
