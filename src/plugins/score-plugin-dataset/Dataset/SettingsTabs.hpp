#pragma once
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <Dataset/WorkerReplies.hpp>
#include <Dataset/Model.hpp>

#include <QDateTime>
#include <QTabWidget>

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
class QProgressBar;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace Dataset
{
class RowRangeEdit;
class Segmented;
class TimeScaleEdit;

/**
 * @brief The settings of a Dataset as tabs of its editor, each edit one undo
 * step. The process's inspector shows its ports only.
 *
 * - Source: the file as a chip with a menu (browse, reload, reveal), linked
 *   or embedded (Embed, one way); the table of a file of several (sheets,
 *   datasets, variables), each with what it holds; the time column, its
 *   unit, the order of the rows (RowOrder), the rows played (the range, a
 *   RowRangeEdit, as the editor's time range sets it), and how long they last as
 *   the import dialog asks it: the rate for rows at a rate, the time scale
 *   otherwise (the rate too for sample indices), what they last written
 *   next to it, and the box when it lasts otherwise, with "Resize the box".
 * - Playback: following the box or its own clock, interpolation, missing
 *   values, the row, time and index outlets and the events per tick.
 * - Columns: the columns with an outlet, with a search when they are many;
 *   under the list, columns selected there grouped as one outlet (a vector
 *   with a unit: position, color, orientation; a list beyond four),
 *   ungrouped, or grouped by name, and the conversion to automations.
 * - GPU outputs (with the gfx plug-in): GpuOutputsEditor.
 *
 * The labels of every page are as wide, so that the fields start at one x.
 *
 * The widgets have object names ("source", "fileMenu", "browse", "reload",
 * "reveal", "reading", "storage", "embed", "part", "timing", "timeColumn",
 * "timeUnit", "rowOrder", "reverseRows", "rows", "rate", "rateResult", "scale" (a
 * TimeScaleEdit), "scaleResult", "boxResult", "resizeBox", "interpolation", "missing",
 * "rowOutput", "timeOutput",
 * "rowIndexOutput", "maxEvents", "columnList", "columnListSearch",
 * "columnListAll", "columnListNone", "group", "ungroup", "suggestGroups",
 * "convert"; the pages "sourcePage", "playbackPage",
 * "columnsPage", "gpuPage") for the tests that drive them.
 */
class SCORE_PLUGIN_DATASET_EXPORT SettingsTabs final : public QTabWidget
{
public:
  //! The list of columns is as tall as this many rows, then scrolls; past
  //! searchColumns a search shows: as many as it holds without one
  static constexpr int maxColumnRows = 20;
  //! More columns than this: a search above them
  static constexpr int searchColumns = 12;

  //! The widest a page's column of rows gets
  static constexpr int pageWidth = 640;

  SettingsTabs(
      const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent);
  ~SettingsTabs() override;

  const ProcessModel& process() const noexcept { return m_process; }

  //! The referenced file is being probed, on a worker, for its columns, or
  //! a file chosen is.
  bool busy() const noexcept
  {
    return m_probing || m_choosingPart || !m_choosing.isEmpty();
  }
  //! A file chosen is being probed, on a worker: a busy bar under the chip.
  bool choosingFile() const noexcept { return !m_choosing.isEmpty(); }

  //! Points the process at another file, read with what its probe suggests.
  //! The file is probed on a worker; the change is one undo step once the
  //! probe is back, and none when the process got another file meanwhile.
  void setFile(const QString& path);

private:
  void updateSource();
  void updateStorage();
  void updateRecipe();
  void updateColumns();
  //! What the rows last at the time scale, against the box
  void updateScale();
  void fitColumns();
  //! The labels of every section as wide as the widest
  void alignLabels();
  void probeFileColumns();
  void submitRecipe(Recipe r);
  //! The columns of the process's file read with @p r, read on a worker;
  //! then @p then, if the process still reads that file as when asked and
  //! nothing was asked since. Embedded, nothing is read: at once, nullopt.
  void withColumns(
      const Recipe& r, std::function<void(const std::optional<ColumnList>&)> then);
  //! Reads @p part of the file, with the settings its probe suggests, as
  //! one step once the probe is back on a worker.
  void choosePart(const QString& part);
  //! The process reads @p path (@p source in the document) with @p r, as
  //! one step. Embedded, it asks whether to embed the new file too; @p size:
  //! its memory estimate, over the budget it is linked.
  //! @p columns: those of the file read with @p r (readColumns()).
  void applyFile(
      const QString& path, const QString& source, Recipe r, int64_t size,
      const std::optional<ColumnList>& columns);
  void submitColumns();
  void updateGroupButtons();
  //! The columns selected in the list, by index in the table
  std::vector<int> selectedRows() const;

  const ProcessModel& m_process;
  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;

  //! The columns of the file, time column included, for the time column
  //! choice: from a probe of the referenced file.
  std::vector<std::string> m_fileColumns;
  std::vector<std::vector<std::string>> m_preview;
  //! The types of the columns of the file, as probed
  std::vector<ossia::val_type> m_fileTypes;
  //! The parts of the file and their labels (partLabel), when it has several
  std::vector<QString> m_parts;
  std::vector<QString> m_partLabels;
  //! The probe of a part chosen in flight: a newer choice makes it stale
  uint64_t m_partToken{};
  bool m_choosingPart{};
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
  //! The file chosen whose probe is in flight; empty: none
  QString m_choosing;
  uint64_t m_chooseToken{};
  //! The columns read for a recipe or an order chosen: a newer one makes
  //! them stale
  uint64_t m_columnsToken{};

  QToolButton* m_source{};
  QAction* m_browse{};
  QAction* m_reload{};
  QAction* m_reveal{};
  QWidget* m_storage{};
  QLabel* m_storageState{};
  QPushButton* m_embed{};
  QComboBox* m_part{};
  Segmented* m_timing{};
  QFormLayout* m_timeForm{};
  QComboBox* m_timeColumn{};
  QComboBox* m_timeUnit{};
  QComboBox* m_rowOrder{};
  QCheckBox* m_reverseRows{};
  RowRangeEdit* m_rowRange{};
  QDoubleSpinBox* m_rate{};
  QWidget* m_rateRow{};
  QLabel* m_rateResult{};
  TimeScaleEdit* m_scale{};
  QWidget* m_scaleRow{};
  QLabel* m_scaleResult{};
  QWidget* m_boxRow{};
  QLabel* m_boxResult{};
  QPushButton* m_resizeBox{};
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
  QProgressBar* m_reading{};
  QLabel* m_malformed{};
  QWidget* m_tooLarge{};
  QLabel* m_tooLargeText{};
  QPushButton* m_loadWhole{};
  //! The file read has other columns than the outlets are made of
  QWidget* m_columnChange{};
  QLabel* m_columnChangeText{};
  QPushButton* m_updateColumns{};
  WorkerReplies m_replies{this};
};

}
