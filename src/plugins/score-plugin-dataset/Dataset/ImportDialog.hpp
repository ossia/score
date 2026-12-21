#pragma once
#include <QDialog>

#include <Dataset/WorkerReplies.hpp>
#include <Dataset/Groups.hpp>
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Reader.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

#include <optional>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QListWidget;
class QSpinBox;
class QTableWidget;
class QVBoxLayout;

namespace Dataset
{
class Segmented;
class TimeScaleEdit;

/**
 * @brief How a dropped data file is read, asked before the drop.
 *
 * Starts from the reader's probe; a change of part, delimiter, header or
 * skipped rows probes the file again with them. The preview's headers give
 * each column's name, unit and type, the time column marked; a line sums up
 * the rows, columns and times that will be read; a second line warns when the
 * duration in score is unlikely (under a second, over an hour) or rows are
 * malformed.
 * The settings are one form: the table, how the file is parsed, the time
 * (the rate only where it applies), the time scale and what the box will
 * last with it, the order of the rows (By time to start with, whatever the
 * size of the file) and the storage.
 *
 * The widgets have object names ("part", "preview", "summary",
 * "summaryWarning", "delimiter", "header", "skipRows", "timeColumn", "timeUnit",
 * "timeUnitHint", "scale" (a TimeScaleEdit), "scaleResult", "interpolation",
 * "rate", "order",
 * "reverseRows", "columns", "groups",
 * "storage", "remember") for the tests that answer it.
 *
 * Ok is enabled only when the settings shown can be imported; otherwise the
 * warning line says why (whyNotAccepted()).
 */
class SCORE_PLUGIN_DATASET_EXPORT ImportDialog final : public QDialog
{
  W_OBJECT(ImportDialog)
public:
  ImportDialog(
      const Reader& reader, const QString& path, Probe probe, bool embed,
      QWidget* parent = nullptr);
  //! Opens at once, "Reading…", and probes the file on a worker: the rest
  //! appears when the probe is back, or why it could not be read.
  ImportDialog(
      const Reader& reader, const QString& path, bool embed, QWidget* parent = nullptr);
  ~ImportDialog() override;

  //! The probe is there and the widgets with it. Until then, only Cancel.
  bool ready() const noexcept { return m_ready; }
  //! Why the file could not be read, when it could not.
  const QString& readError() const noexcept { return m_readError; }
  //! The probe the dialog started from, or the last one asked.
  const Probe& probe() const noexcept { return m_probe; }

  //! The recipe the widgets describe.
  Recipe recipe() const;
  //! How long the data lasts in score: the box's length, and the process's
  //! time scale.
  TimeScale timeScale() const;
  //! How the rows play between them: the process's interpolation, for all
  //! its columns.
  Interpolation interpolation() const;
  //! A file for a process that has them: its scale and interpolation shown
  //! to start with, rather than those of a new process.
  void presetProcess(const TimeScale& s, Interpolation i);
  //! Embed the table in the document rather than reference the file.
  bool embed() const;
  //! The columns to play as one vector: those the names suggest, among the
  //! columns read, when the user takes the suggestion.
  ColumnGroups groups() const;
  //! The storage chosen becomes the default of the next drops.
  bool rememberStorage() const;
  //! For a file that replaces the one of a linked Dataset: it is linked too,
  //! so the storage is not asked.
  void hideStorage();
  //! For a file that replaces the one of an embedded Dataset: the storage is
  //! asked for this file only, not as the default of the next drops.
  void hideRemember();

  //! What the recipe reads, as far as the file tells without reading it all
  struct Summary
  {
    //! -1: not known; estimated: from the size of the file
    int64_t rows{-1};
    bool estimated{};
    int columns{};
    //! Seconds; nullopt: not known
    std::optional<double> first, last;
    //! The duration is unlikely: under a second or over an hour
    bool warning{};
    QString text;
    //! What to check, when warning
    QString warningText;
    //! What the box created lasts, at timeScale(); nullopt: the default
    //! length, the drop not knowing the span (no time column, rows at the
    //! rate, a file read whole to know it)
    std::optional<double> boxSeconds;
    //! boxSeconds comes from the preview, the span not read yet
    bool boxEstimated{};
    //! What the data lasts at timeScale(), when the box does not say it
    std::optional<double> scaledSeconds;
    //! "The box will last 31 d 0 h", under the scale
    QString scaleText;
  };
  Summary summary() const;
  //! The earliest time of the preview, in nanoseconds: where the data starts,
  //! for a scale on the calendar; nullopt without times
  std::optional<int64_t> firstTime() const;

  //! A probe or the time span of the file is being read, on a worker.
  bool busy() const noexcept { return m_probing || m_spanning; }

  //! Why Ok is disabled, shown under the preview; empty when it is enabled.
  QString whyNotAccepted() const;

private:
  void build(Probe probe, bool embed);
  //! @p partChanged: another table, whose columns and time column are its own.
  //! On a worker; one at a time, the last settings read when it returns.
  void reprobe(bool partChanged = false);
  void applyProbe(
      std::optional<Probe> p, const Recipe& hint, bool partChanged, const QString& error);
  //! The time span of the recipe, read once per file settings, on a worker.
  void requestSpan(const Recipe& r);
  void fillPreview();
  void fillTimeColumns(int current);
  void fillColumns(const std::vector<int>& checked);
  void onTimeColumnChanged();
  //! The rate is asked without a time column, or for sample indices.
  void updateRate();
  void updateAccept();
  //! The time span asked for the settings, then showSummary()
  void updateSummary();
  //! The summary line and the warning line, Ok's reason first
  void updateOrderNote();
  void showSummary();
  void markTimeColumn();
  void updateGroups();
  //! The units of the scale follow the span of the file, until chosen
  void presetScaleUnits(const Summary& s);

  const Reader& m_reader;
  QString m_path;
  Probe m_probe;
  QVBoxLayout* m_top{};
  QWidget* m_reading{};
  QLabel* m_readingText{};
  QString m_readError;
  bool m_ready{};
  bool m_hideStorage{};
  bool m_hideRemember{};

  bool m_probing{};
  bool m_probeAgain{};
  bool m_probeAgainPart{};
  //! The part, delimiter, header and skipped rows of the preview shown: the
  //! file is imported only with those
  Recipe m_shown;
  //! Why the last settings asked could not be read; empty once read
  QString m_probeError;
  //! What the span was read for (its columns cleared) and what it is
  std::optional<Recipe> m_spanFor;
  std::optional<int64_t> m_span;
  //! The bytes the file would hold in memory, read with the span
  std::optional<int64_t> m_estimate;
  bool m_spanning{};

  QTableWidget* m_preview{};
  QLabel* m_summary{};
  QLabel* m_warning{};
  QFormLayout* m_form{};
  QComboBox* m_part{};
  QComboBox* m_delimiter{};
  QCheckBox* m_header{};
  QSpinBox* m_skip{};
  QComboBox* m_timeColumn{};
  QComboBox* m_timeUnit{};
  QLabel* m_timeUnitHint{};
  //! By time, a file over the memory budget: what it means for playing it
  QLabel* m_orderNote{};
  QDoubleSpinBox* m_rate{};
  TimeScaleEdit* m_scale{};
  QLabel* m_scaleResult{};
  //! The user chose the scale: the span no longer presets its units
  bool m_scaleChosen{};
  QComboBox* m_interpolation{};
  //! Shown once the widgets are there (presetProcess())
  std::optional<TimeScale> m_presetScale;
  Interpolation m_presetInterpolation{};
  QComboBox* m_order{};
  QCheckBox* m_reverse{};
  QListWidget* m_columns{};
  QCheckBox* m_groups{};
  ColumnGroups m_suggestedGroups;
  Segmented* m_storage{};
  QCheckBox* m_remember{};
  QDialogButtonBox* m_buttons{};
  WorkerReplies m_replies{this};
};

//! The groups the names of the columns of a probe suggest, among the
//! columns @p r reads: what the import dialog offers.
SCORE_PLUGIN_DATASET_EXPORT
ColumnGroups suggestGroups(const Probe& p, const Recipe& r);

//! The orders of the rows (RowOrder), first row first, as items of @p c, its
//! data the order, its tooltip what it does: the import dialog's and the
//! editor's. Reversed with a "Last row first" box (setupReverseRows).
SCORE_PLUGIN_DATASET_EXPORT
void addRowOrders(QComboBox& c);

//! The interpolations (Interpolation), as items of @p c in their order, each
//! with what it sends in its tooltip: the import dialog's and the editor's.
SCORE_PLUGIN_DATASET_EXPORT
void addInterpolations(QComboBox& c);

//! The "Last row first" box beside the orders: named "reverseRows".
SCORE_PLUGIN_DATASET_EXPORT
void setupReverseRows(QCheckBox& c);

//! The order of the combo box of addRowOrders() and the box of
//! setupReverseRows().
SCORE_PLUGIN_DATASET_EXPORT
RowOrder chosenRowOrder(const QComboBox& order, const QCheckBox& reverse);
//! Shows @p o in them; the box is disabled for By time, which is never
//! reversed.
SCORE_PLUGIN_DATASET_EXPORT
void showRowOrder(RowOrder o, QComboBox& order, QCheckBox& reverse);

//! Part @p i of @p p as a user chooses it: its name, then what it holds when
//! the reader says ("/strain/Strain (131,072 rows, float64)").
SCORE_PLUGIN_DATASET_EXPORT
QString partLabel(const Probe& p, std::size_t i);

//! The names of the time units, in TimeUnit order.
SCORE_PLUGIN_DATASET_EXPORT
QString timeUnitName(TimeUnit u);

//! Another file chosen for a process that embeds its table: embed the new
//! file too, or link it. Asked each time. True: embed; false: link; nullopt:
//! cancelled. Without a window to ask in: linked.
//! The buttons are named "embedNewFile" and "linkNewFile".
SCORE_PLUGIN_DATASET_EXPORT
std::optional<bool> askEmbedNewFile(const QString& file, QWidget* parent = nullptr);

//! A file to embed is larger than the memory budget: it is linked, and the
//! message log says so.
SCORE_PLUGIN_DATASET_EXPORT
void warnLinkedNotEmbedded(const QString& file, int64_t size, int64_t budget);
}
