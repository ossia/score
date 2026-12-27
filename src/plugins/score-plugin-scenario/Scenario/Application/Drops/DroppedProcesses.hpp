#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Preset.hpp>
#include <Process/TimeValue.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <score_plugin_scenario_export.h>

#include <memory>
#include <optional>
#include <vector>

class QMimeData;

namespace Scenario
{
//! What one of the things that are dropped together gives.
struct SCORE_PLUGIN_SCENARIO_EXPORT DroppedProcesses
{
  QString name;
  //! When it is one.
  QString file;
  std::optional<TimeVal> duration;
  std::vector<Process::ProcessDropHandler::ProcessDrop> processes;
  std::optional<Process::Preset> preset;
  std::shared_ptr<rapidjson::Document> layer;

  [[nodiscard]] TimeVal length() const noexcept;
  //! In a clip
  [[nodiscard]] TimeVal clipLength() const noexcept;
};

//! Files, processes, presets
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT bool
canDropProcesses(const QMimeData& mime, const score::DocumentContext& ctx);
//! One for each file, process or preset. `choose` is asked once per extension
//! that several kinds of processes take, and empties the drop if it cancels.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT std::vector<DroppedProcesses>
droppedProcesses(
    const QMimeData& mime, const score::DocumentContext& ctx,
    const Process::DropChooser& choose);
}
