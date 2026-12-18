#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <Dataset/Model.hpp>

#include <QDateTime>

#include <score_plugin_dataset_export.h>

#include <string>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace Dataset
{
class Segmented;

/**
 * @brief The settings of a Dataset in sections, each edit one undo step.
 *
 * - Source: the file as a chip with a menu (browse, reload, reveal), linked
 *   or embedded.
 * - Time: the time column, its unit, and the rate only where it applies
 *   (sample indices, no time column).
 * - Playback: following the box or its own clock, interpolation, missing
 *   values; the row, time and index outlets and the events per tick under
 *   Advanced.
 * - Columns: the columns with an outlet, with a search when they are many;
 *   columns selected there grouped as one vector outlet (with a unit:
 *   position, colour, orientation), ungrouped, or grouped as their names
 *   suggest.
 * - GPU (with the gfx plug-in): the GPU outputs, buffers and geometries
 *   made of columns (GpuOutputsEditor).
 * - Convert: the conversion to automations. The editor opens from the
 *   process's own button above the sections.
 *
 * Every section's labels are as wide, so that the fields start at one x.
 *
 * The widgets have object names ("source", "fileMenu", "browse", "reload",
 * "reveal", "storage", "timing", "timeColumn", "timeUnit", "rate",
 * "interpolation", "missing", "advanced", "rowOutput", "timeOutput",
 * "rowIndexOutput", "maxEvents",
 * "columnSearch", "allColumns", "noColumns", "columns", "group", "ungroup",
 * "suggestGroups", "convertSection", "convert", "gpu") for the tests that
 * drive them.
 */
class SCORE_PLUGIN_DATASET_EXPORT InspectorWidget final
    : public Process::InspectorWidgetDelegate_T<ProcessModel>
{
public:
  //! The list of columns is as tall as this many rows, then scrolls; past
  //! searchColumns a search shows: as many as it holds without one
  static constexpr int maxColumnRows = 12;
  //! More columns than this: a search above them
  static constexpr int searchColumns = 12;

  InspectorWidget(
      const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent);
  ~InspectorWidget() override;

  //! The referenced file is being probed, on a worker, for its columns.
  bool busy() const noexcept { return m_probing; }

  //! Points the process at another file, read with what its probe suggests.
  void setFile(const QString& path);

private:
  void updateSource();
  void updateStorage();
  void updateRecipe();
  void updateColumns();
  void fitColumns();
  //! The labels of every section as wide as the widest
  void alignLabels();
  void probeFileColumns();
  void submitRecipe(Recipe r);
  void submitColumns();
  void updateGroupButtons();
  //! The columns selected in the list, by index in the table
  std::vector<int> selectedRows() const;

  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;

  //! The columns of the file, time column included, for the time column
  //! choice: from a probe of the referenced file.
  std::vector<std::string> m_fileColumns;
  std::vector<std::vector<std::string>> m_preview;
  //! What the probe was asked of: a file, as it was, read with these settings
  struct ProbeKey
  {
    QString path;
    Recipe recipe;
    qint64 size{-1};
    QDateTime modified;
    bool operator==(const ProbeKey&) const noexcept = default;
  };
  ProbeKey m_probeKey;
  uint64_t m_probeToken{};
  bool m_probing{};

  QToolButton* m_source{};
  QAction* m_browse{};
  QAction* m_reload{};
  QAction* m_reveal{};
  QWidget* m_storage{};
  QLabel* m_storageState{};
  QPushButton* m_embed{};
  Segmented* m_timing{};
  QFormLayout* m_timeForm{};
  QComboBox* m_timeColumn{};
  QComboBox* m_timeUnit{};
  QDoubleSpinBox* m_rate{};
  QComboBox* m_interpolation{};
  QComboBox* m_missing{};
  QComboBox* m_rowOutput{};
  QComboBox* m_timeOutput{};
  QCheckBox* m_rowIndexOutput{};
  QSpinBox* m_maxEvents{};
  QLineEdit* m_columnSearch{};
  QListWidget* m_columns{};
  QPushButton* m_group{};
  QPushButton* m_allColumns{};
  QPushButton* m_noColumns{};
  QPushButton* m_ungroup{};
  QPushButton* m_suggestGroups{};
  QPushButton* m_convert{};
  QFormLayout* m_sourceForm{};
  QLabel* m_streamInfo{};
  QLabel* m_malformed{};
  QWidget* m_tooLarge{};
  QLabel* m_tooLargeText{};
  QPushButton* m_loadWhole{};
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<ProcessModel, InspectorWidget>
{
  SCORE_CONCRETE("4c2a7d1e-93b5-4e8f-a6d0-2f5b8c71e9a4")
};
}
