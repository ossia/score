#pragma once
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

private:
  void dropPath(
      std::vector<ProcessDrop>& vec, const score::FilePath& filename,
      const score::DocumentContext& ctx) const noexcept override;
};
}
