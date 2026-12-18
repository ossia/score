#pragma once
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <QAbstractTableModel>
#include <QPointer>
#include <QWidget>

#include <Dataset/Reader.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class QBoxLayout;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSplitter;
class QTableView;
class QToolButton;
namespace score
{
struct DocumentContext;
}
namespace Dataset
{
class ProcessModel;

//! The time of a row as the file wrote it: a date for absolute units, else a
//! number in the unit. Without a time column, seconds at the rate.
SCORE_PLUGIN_DATASET_EXPORT
QString timeText(const Table& t, int64_t row, TimeUnit unit);

/**
 * @brief The cells of a table for a view, read where they are.
 *
 * Column 0 is the time of the row, then the columns of the table. The rows
 * shown are all of them, or those of a filter: a list of row indices.
 *
 * The rows of a streamed table are read by pages on a worker thread when
 * they are shown; a cell reads as "…" until its page is there. The last
 * pages read are kept. At most maxReads pages are read at once; the pages
 * asked for meanwhile wait, the last asked read first, the oldest dropped
 * past maxPages: a page scrolled away is not read. Nothing of a streamed
 * table can be edited.
 */
class SCORE_PLUGIN_DATASET_EXPORT TableModel final : public QAbstractTableModel
{
public:
  using RowList = std::shared_ptr<const std::vector<int64_t>>;

  explicit TableModel(QObject* parent = nullptr);
  ~TableModel() override;

  static constexpr int64_t pageRows = 256;
  static constexpr std::size_t maxPages = 32;
  static constexpr std::size_t maxReads = 2;

  //! A table of the same shape keeps the view where it is.
  void setTable(TablePtr t, TimeUnit unit);
  //! The rows of a streamed table.
  void setStream(StreamPtr s, TimeUnit unit);
  const StreamPtr& stream() const noexcept { return m_stream; }
  //! Pages being read or waiting to be.
  std::size_t pendingPages() const noexcept { return m_pending.size() + m_wanted.size(); }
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
  struct Page
  {
    int64_t index{-1};
    std::shared_ptr<const Table> rows;
  };
  //! The page of `row`, nullptr while it is read.
  const Page* page(int64_t row) const;
  //! Reads the pages wanted, the last asked first, up to maxReads at once.
  void readPages() const;
  void received(uint64_t generation, int64_t index, std::shared_ptr<const Table> rows);
  //! The pages asked for are no longer those of the current stream
  void retire();
  //! The table whose columns are shown: the table, or the stream's schema.
  const Table* shown() const noexcept;

  TablePtr m_table;
  StreamPtr m_stream;
  TimeUnit m_unit{};
  RowList m_rows;

  mutable std::vector<Page> m_pages;
  //! Being read
  mutable std::vector<int64_t> m_pending;
  //! Asked for, not read yet; the last asked last
  mutable std::vector<int64_t> m_wanted;
  uint64_t m_generation{};
  //! The generation of the current stream, for the reads not started yet
  std::shared_ptr<std::atomic<uint64_t>> m_current{
      std::make_shared<std::atomic<uint64_t>>(0)};
};

class DataViewWidget;
class ColumnChart;

/**
 * @brief The editor of a Dataset: a toolbar, the data in a DataView above
 * its rows in a grid, and a card with the statistics of one column.
 * Opens as the process's UI, in a window or docked; narrow, it stacks
 * everything vertically.
 *
 * - Toolbar: the filter, the range of rows played as a chip that clears it,
 *   the reading of the view (Curves, Strip, Rows, the layer's own), the
 *   columns with an outlet in a menu with a search.
 * - A drag on the view chooses the rows played; a click picks the column of
 *   the card.
 *
 * Cells of an embedded table can be edited, one command per edit. A
 * referenced table is embedded first, as a command of its own, once the user
 * agrees.
 *
 * Children have object names for the tests: "filter", "status", "rangeChip",
 * "modeCurves", "modeStrip", "modeRows", "delta", "columnsButton", "columns",
 * "columnSearch", "allColumns", "noColumns", "split", "plot", "table",
 * "cardToggle", "card", "cardColumn", "cardUnit", "cardType", "cardMin",
 * "cardMax", "cardMean", "cardMissing", "cardChart".
 */
class SCORE_PLUGIN_DATASET_EXPORT Editor final : public QWidget
{
public:
  //! Above this many rows a filter runs on a worker thread.
  static constexpr int64_t asyncFilterRows = 100'000;
  //! Narrower than this, the editor stacks its parts vertically.
  static constexpr int narrowWidth = 720;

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

  //! The column of the table the card describes; -1: none.
  int cardColumn() const noexcept { return m_cardColumn; }
  void setCardColumn(int column);

  TableModel& tableModel() const noexcept { return *m_tableModel; }

private:
  bool event(QEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void updateOrientation();

  void updateTable();
  void updateColumns();
  void updatePlot();
  void updateCard();
  void updateRangeChip();
  void updateMode();
  void submitColumns();
  void applyFilter();
  void showRows(TableModel::RowList rows);

  QPointer<ProcessModel> m_model;
  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;
  std::function<bool()> m_confirmEmbed;

  QBoxLayout* m_bar{};
  QLineEdit* m_filter{};
  QLabel* m_status{};
  QToolButton* m_rangeChip{};
  QToolButton* m_modes[3]{};
  QToolButton* m_delta{};
  QListWidget* m_columns{};
  QLineEdit* m_columnSearch{};
  QSplitter* m_split{};
  DataViewWidget* m_plot{};
  QTableView* m_view{};
  TableModel* m_tableModel{};

  QToolButton* m_cardToggle{};
  QWidget* m_card{};
  QComboBox* m_cardColumnBox{};
  QLabel* m_cardUnit{};
  QLabel* m_cardType{};
  QLabel* m_cardMin{};
  QLabel* m_cardMax{};
  QLabel* m_cardMean{};
  QLabel* m_cardMissing{};
  ColumnChart* m_cardChart{};
  int m_cardColumn{-1};

  uint64_t m_filterToken{};
  std::shared_ptr<std::atomic_bool> m_filterCancel;
  bool m_filtering{};
};
}
