#pragma once
#include <Process/Drop/FileDrop.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>

#include <score_plugin_dataset_export.h>

namespace Dataset
{
/**
 * @brief A data file dropped on the timeline becomes a Dataset.
 *
 * Claims the extensions of every Dataset::Reader. The file is probed on the
 * spot; the import dialog is shown when the settings ask for it, when the
 * probe could not decide the time unit or the header, or when the file holds
 * several tables to choose from. Cancelling it drops nothing.
 */
class SCORE_PLUGIN_DATASET_EXPORT DropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("0b9a3f55-7c2e-4f0a-9b8e-6f2d1c4a7e13")

public:
  QSet<QString> fileExtensions() const noexcept override;
  UuidKey<Process::ProcessModel> processKey() const noexcept override;
  bool onlyDropsPaths() const noexcept override { return true; }

private:
  void dropPath(
      std::vector<ProcessDrop>& vec, const score::FilePath& filename,
      const score::DocumentContext& ctx) const noexcept override;
};

/**
 * @brief A data file dropped on the node of a Dataset: its new source.
 *
 * Probed and asked about as a drop on the timeline is; one undo step with
 * the recipe the probe or the dialog gives.
 */
class SCORE_PLUGIN_DATASET_EXPORT NodeDropHandler final
    : public Process::FileDropOnProcessHandler
{
  SCORE_CONCRETE("a8e18a9d-5835-4282-a78e-e012d7b8d19a")

public:
  bool accepts(const Process::ProcessModel& proc, const QString& path) const noexcept override;
  void drop(
      const Process::ProcessModel& proc, const score::FilePath& path,
      const score::DocumentContext& ctx) const override;
};
}
