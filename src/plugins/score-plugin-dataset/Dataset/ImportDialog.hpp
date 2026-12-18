#pragma once
#include <QDialog>

#include <Dataset/Reader.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QSpinBox;
class QTableWidget;

namespace Dataset
{
/**
 * @brief How a dropped data file is read, asked before the drop.
 *
 * Starts from the reader's probe; a change of part, delimiter, header or
 * skipped rows probes the file again with them. The widgets have object names
 * ("part", "delimiter", "header", "skipRows", "timeColumn", "timeUnit",
 * "timeUnitHint", "rate", "columns", "storage", "remember") for the tests
 * that answer it.
 */
class SCORE_PLUGIN_DATASET_EXPORT ImportDialog final : public QDialog
{
  W_OBJECT(ImportDialog)
public:
  ImportDialog(
      const Reader& reader, const QString& path, Probe probe, bool embed,
      QWidget* parent = nullptr);
  ~ImportDialog() override;

  //! The recipe the widgets describe.
  Recipe recipe() const;
  //! Embed the table in the document rather than reference the file.
  bool embed() const;
  //! The storage chosen becomes the default of the next drops.
  bool rememberStorage() const;
  //! For a file that replaces the one of a linked Dataset: it is linked too,
  //! so the storage is not asked.
  void hideStorage();

private:
  //! @p partChanged: another table, whose columns and time column are its own
  void reprobe(bool partChanged = false);
  void fillPreview();
  void fillTimeColumns(int current);
  void fillColumns(const std::vector<int>& checked);
  void onTimeColumnChanged();
  //! The rate is asked without a time column, or for sample indices.
  void updateRate();
  void updateAccept();

  const Reader& m_reader;
  QString m_path;
  Probe m_probe;

  QTableWidget* m_preview{};
  QComboBox* m_part{};
  QComboBox* m_delimiter{};
  QCheckBox* m_header{};
  QSpinBox* m_skip{};
  QComboBox* m_timeColumn{};
  QComboBox* m_timeUnit{};
  QLabel* m_timeUnitHint{};
  QDoubleSpinBox* m_rate{};
  QListWidget* m_columns{};
  QComboBox* m_storage{};
  QCheckBox* m_remember{};
  QDialogButtonBox* m_buttons{};
};

//! The names of the time units, in TimeUnit order.
SCORE_PLUGIN_DATASET_EXPORT
QString timeUnitName(TimeUnit u);
}
