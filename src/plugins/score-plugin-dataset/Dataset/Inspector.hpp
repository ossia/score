#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <Dataset/Model.hpp>

#include <score_plugin_dataset_export.h>

#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QDoubleSpinBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace Dataset
{
/**
 * @brief The settings of a Dataset, each edit one undo step.
 *
 * The widgets have object names ("source", "browse", "reload", "storage",
 * "timing", "timeColumn", "timeUnit", "rate", "interpolation", "missing",
 * "rowOutput", "maxEvents", "columns", "editor", "convert") for the tests that drive them.
 */
class SCORE_PLUGIN_DATASET_EXPORT InspectorWidget final
    : public Process::InspectorWidgetDelegate_T<ProcessModel>
{
public:
  InspectorWidget(
      const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent);
  ~InspectorWidget() override;

  //! Points the process at another file, read with what its probe suggests.
  void setFile(const QString& path);

private:
  void updateSource();
  void updateStorage();
  void updateRecipe();
  void updateColumns();
  void probeFileColumns();
  void submitRecipe(Recipe r);
  void submitColumns();

  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;

  //! The columns of the file, time column included, for the time column
  //! choice: from a probe of the referenced file.
  std::vector<std::string> m_fileColumns;
  std::vector<std::vector<std::string>> m_preview;

  QLineEdit* m_source{};
  QPushButton* m_browse{};
  QPushButton* m_reload{};
  QComboBox* m_storage{};
  QComboBox* m_timing{};
  QComboBox* m_timeColumn{};
  QComboBox* m_timeUnit{};
  QDoubleSpinBox* m_rate{};
  QComboBox* m_interpolation{};
  QComboBox* m_missing{};
  QComboBox* m_rowOutput{};
  QSpinBox* m_maxEvents{};
  QListWidget* m_columns{};
  QPushButton* m_editor{};
  QPushButton* m_convert{};
  QLabel* m_streamInfo{};
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<ProcessModel, InspectorWidget>
{
  SCORE_CONCRETE("4c2a7d1e-93b5-4e8f-a6d0-2f5b8c71e9a4")
};
}
