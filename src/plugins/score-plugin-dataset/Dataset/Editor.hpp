#pragma once
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <QAbstractTableModel>
#include <QPointer>
#include <QWidget>

#include <Dataset/Reader.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class QLabel;
class QLineEdit;
class QTableView;
class QToolButton;
class QTreeWidget;
namespace score
{
struct DocumentContext;
}
namespace Dataset
{
class ProcessModel;
class PlotWidget;

//! The time of a row as the file wrote it: a date for absolute units, else a
//! number in the unit. Without a time column, seconds at the rate.
SCORE_PLUGIN_DATASET_EXPORT
QString timeText(const Table& t, int64_t row, TimeUnit unit);

/**
 * @brief The cells of a table for a view, read where they are.
 *
 * Column 0 is the time of the row, then the columns of the table. The rows
 * shown are all of them, or those of a filter: a list of row indices.
 */
class SCORE_PLUGIN_DATASET_EXPORT TableModel final : public QAbstractTableModel
{
public:
  using RowList = std::shared_ptr<const std::vector<int64_t>>;

  explicit TableModel(QObject* parent = nullptr);
  ~TableModel() override;

  //! A table of the same shape keeps the view where it is.
  void setTable(TablePtr t, TimeUnit unit);
  //! nullptr: every row.
  void setRows(RowList rows);

  const TablePtr& table() const noexcept { return m_table; }
  const RowList& rows() const noexcept { return m_rows; }
  //! The row of the table shown at `row`.
  int64_t tableRow(int row) const noexcept;

  //! Called with the row and column of the table for a cell edited in a
  //! view; true when the edit is made. Unset: nothing can be edited.
  std::function<bool(int64_t row, int column, const QString& text)> onEdit;

  int rowCount(const QModelIndex& parent = {}) const override;
  int columnCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role) override;

private:
  TablePtr m_table;
  TimeUnit m_unit{};
  RowList m_rows;
};

/**
 * @brief The editor of a Dataset: its columns with their statistics, its
 * rows in a grid that can be filtered, a plot where dragging chooses the rows
 * played. Opens as the process's UI, in a window or docked.
 *
 * Cells of an embedded table can be edited, one command per edit. A
 * referenced table is embedded first, as a command of its own, once the user
 * agrees.
 *
 * Children have object names for the tests: "columns", "filter", "status",
 * "plot", "clearRange", "table".
 */
class SCORE_PLUGIN_DATASET_EXPORT Editor final : public QWidget
{
public:
  //! Above this many rows a filter runs on a worker thread.
  static constexpr int64_t asyncFilterRows = 100'000;

  Editor(ProcessModel& model, const score::DocumentContext& ctx, QWidget* parent);
  ~Editor() override;

  //! Asked before a referenced table is embedded to edit it. By default a
  //! question to the user.
  void setEmbedConfirmation(std::function<bool()> f);

  //! Text typed in a cell: false, with the reason in the status, when it
  //! does not fit the column or the table is not embedded.
  bool editCell(int64_t row, int column, const QString& text);

  //! Shows the rows the filter keeps; empty text: all of them.
  void setFilter(const QString& text);
  //! A filter is running on a worker thread.
  bool filtering() const noexcept { return m_filtering; }

  TableModel& tableModel() const noexcept { return *m_tableModel; }

private:
  void updateTable();
  void updateColumns();
  void updatePlot();
  void submitColumns();
  void applyFilter();
  void showRows(TableModel::RowList rows);

  QPointer<ProcessModel> m_model;
  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;
  std::function<bool()> m_confirmEmbed;

  QTreeWidget* m_columns{};
  QLineEdit* m_filter{};
  QLabel* m_status{};
  PlotWidget* m_plot{};
  QToolButton* m_clearRange{};
  QTableView* m_view{};
  TableModel* m_tableModel{};

  uint64_t m_filterToken{};
  std::shared_ptr<std::atomic_bool> m_filterCancel;
  bool m_filtering{};
};
}
