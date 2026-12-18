#include "ImportDialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::ImportDialog)

namespace Dataset
{
QString timeUnitName(TimeUnit u)
{
  switch(u)
  {
    case TimeUnit::Seconds:
      return QObject::tr("Seconds");
    case TimeUnit::Milliseconds:
      return QObject::tr("Milliseconds");
    case TimeUnit::Microseconds:
      return QObject::tr("Microseconds");
    case TimeUnit::Nanoseconds:
      return QObject::tr("Nanoseconds");
    case TimeUnit::EpochSeconds:
      return QObject::tr("Unix time, seconds");
    case TimeUnit::EpochMilliseconds:
      return QObject::tr("Unix time, milliseconds");
    case TimeUnit::EpochMicroseconds:
      return QObject::tr("Unix time, microseconds");
    case TimeUnit::EpochNanoseconds:
      return QObject::tr("Unix time, nanoseconds");
    case TimeUnit::Iso8601:
      return QObject::tr("ISO 8601 date");
    case TimeUnit::SampleIndex:
      return QObject::tr("Sample index");
  }
  return {};
}

ImportDialog::ImportDialog(
    const Reader& reader, const QString& path, Probe probe, bool embed, QWidget* parent)
    : QDialog{parent}
    , m_reader{reader}
    , m_path{path}
    , m_probe{std::move(probe)}
{
  setWindowTitle(tr("Import %1").arg(QFileInfo{path}.fileName()));

  auto* lay = new QVBoxLayout{this};

  m_preview = new QTableWidget{this};
  m_preview->setObjectName(QStringLiteral("preview"));
  m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_preview->setSelectionMode(QAbstractItemView::NoSelection);
  m_preview->verticalHeader()->setDefaultSectionSize(
      m_preview->fontMetrics().height() + 4);
  lay->addWidget(m_preview, 1);

  auto* settings = new QHBoxLayout;
  lay->addLayout(settings);
  auto* form = new QFormLayout;
  settings->addLayout(form, 1);

  // Only for files of several tables
  if(m_probe.parts.size() > 1)
  {
    m_part = new QComboBox{this};
    m_part->setObjectName(QStringLiteral("part"));
    // As wide as the dialog lets it, whatever the names of the tables
    m_part->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_part->setMinimumContentsLength(12);
    for(const auto& part : m_probe.parts)
      m_part->addItem(part);
    const int idx = m_part->findText(m_probe.suggested.sheetOrDataset);
    m_part->setCurrentIndex(idx < 0 ? 0 : idx);
    m_part->setToolTip(tr("The sheet or dataset of the file to read"));
    form->addRow(tr("Table"), m_part);
  }

  // Only for formats that have one: the probe of the others leaves it at 0
  if(m_probe.suggested.delimiter != 0)
  {
    m_delimiter = new QComboBox{this};
    m_delimiter->setObjectName(QStringLiteral("delimiter"));
    const std::pair<QString, char> delimiters[]{
        {tr("Comma"), ','}, {tr("Semicolon"), ';'}, {tr("Tab"), '\t'}, {tr("Pipe"), '|'}};
    for(const auto& [name, c] : delimiters)
      m_delimiter->addItem(name, int(c));
    int idx = m_delimiter->findData(int(m_probe.suggested.delimiter));
    if(idx < 0)
    {
      m_delimiter->addItem(
          QString{QChar(m_probe.suggested.delimiter)}, int(m_probe.suggested.delimiter));
      idx = m_delimiter->count() - 1;
    }
    m_delimiter->setCurrentIndex(idx);
    form->addRow(tr("Delimiter"), m_delimiter);
  }

  m_header = new QCheckBox{tr("The first row names the columns"), this};
  m_header->setObjectName(QStringLiteral("header"));
  m_header->setChecked(m_probe.suggested.header);
  form->addRow(tr("Header"), m_header);

  m_skip = new QSpinBox{this};
  m_skip->setObjectName(QStringLiteral("skipRows"));
  m_skip->setRange(0, 100000);
  m_skip->setValue(m_probe.suggested.skipRows);
  form->addRow(tr("Skip rows"), m_skip);

  m_timeColumn = new QComboBox{this};
  m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
  // As wide as the dialog lets it, whatever the names of the columns
  m_timeColumn->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_timeColumn->setMinimumContentsLength(12);
  form->addRow(tr("Time column"), m_timeColumn);

  m_timeUnit = new QComboBox{this};
  m_timeUnit->setObjectName(QStringLiteral("timeUnit"));
  for(int u = 0; u <= int(lastTimeUnit); u++)
    m_timeUnit->addItem(timeUnitName(TimeUnit(u)), u);
  m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(m_probe.suggested.timeUnit)));
  form->addRow(tr("Time unit"), m_timeUnit);

  // What else ambiguous whole numbers may be
  m_timeUnitHint = new QLabel{this};
  m_timeUnitHint->setObjectName(QStringLiteral("timeUnitHint"));
  m_timeUnitHint->setWordWrap(true);
  form->addRow(QString{}, m_timeUnitHint);

  m_rate = new QDoubleSpinBox{this};
  m_rate->setObjectName(QStringLiteral("rate"));
  m_rate->setDecimals(3);
  m_rate->setRange(0.001, 1e9);
  m_rate->setValue(m_probe.suggested.rate > 0. ? m_probe.suggested.rate : 1.);
  form->addRow(tr("Rate"), m_rate);

  m_storage = new QComboBox{this};
  m_storage->setObjectName(QStringLiteral("storage"));
  m_storage->addItem(tr("Reference the file"));
  m_storage->addItem(tr("Embed the data in the document"));
  m_storage->setCurrentIndex(embed ? 1 : 0);
  m_storage->setToolTip(
      tr("Reference: the document keeps the path of the file and reads it when "
         "loaded.\nEmbed: the document keeps a copy of the data."));
  form->addRow(tr("Storage"), m_storage);

  m_remember = new QCheckBox{tr("Remember as default"), this};
  m_remember->setObjectName(QStringLiteral("remember"));
  form->addRow(QString{}, m_remember);

  auto* cols = new QVBoxLayout;
  settings->addLayout(cols, 1);
  cols->addWidget(new QLabel{tr("Columns"), this});
  m_columns = new QListWidget{this};
  m_columns->setObjectName(QStringLiteral("columns"));
  cols->addWidget(m_columns);

  m_buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this};
  lay->addWidget(m_buttons);
  connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  fillPreview();
  fillTimeColumns(m_probe.suggested.timeColumn);
  fillColumns(m_probe.suggested.columns);
  {
    // Keeps the suggested unit: onTimeColumnChanged would suggest it again
    const QSignalBlocker b{m_timeUnit};
    onTimeColumnChanged();
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(m_probe.suggested.timeUnit)));
    // A column typed as time by the file is not in doubt
    if(!m_probe.timeUnitAmbiguous)
    {
      m_timeUnitHint->clear();
      m_timeUnitHint->hide();
    }
  }

  if(m_part)
    connect(m_part, &QComboBox::currentIndexChanged, this, [this] { reprobe(true); });
  if(m_delimiter)
    connect(m_delimiter, &QComboBox::currentIndexChanged, this, [this] { reprobe(); });
  connect(m_header, &QCheckBox::toggled, this, [this] { reprobe(); });
  connect(m_skip, &QSpinBox::valueChanged, this, [this] { reprobe(); });
  connect(m_timeColumn, &QComboBox::currentIndexChanged, this, [this] {
    onTimeColumnChanged();
  });
  connect(m_timeUnit, &QComboBox::currentIndexChanged, this, [this] { updateRate(); });
  updateRate();
  connect(m_columns, &QListWidget::itemChanged, this, [this] { updateAccept(); });
  updateAccept();
  resize(900, 600);
}

ImportDialog::~ImportDialog() = default;

Recipe ImportDialog::recipe() const
{
  Recipe r = m_probe.suggested;
  if(m_part)
    r.sheetOrDataset = m_part->currentText();
  if(m_delimiter)
    r.delimiter = char(m_delimiter->currentData().toInt());
  r.header = m_header->isChecked();
  r.skipRows = m_skip->value();
  r.timeColumn = m_timeColumn->currentData().toInt();
  r.timeUnit = TimeUnit(m_timeUnit->currentData().toInt());
  r.rate = m_rate->value();

  r.columns.clear();
  int available = 0;
  for(int i = 0; i < m_columns->count(); i++)
  {
    if(i == r.timeColumn)
      continue;
    available++;
    if(m_columns->item(i)->checkState() == Qt::Checked)
      r.columns.push_back(i);
  }
  // All of them: also the columns a longer file has after the probed ones
  if(std::ssize(r.columns) == available)
    r.columns.clear();
  return r;
}

bool ImportDialog::embed() const
{
  return m_storage->currentIndex() == 1;
}

bool ImportDialog::rememberStorage() const
{
  return m_remember->isChecked();
}

void ImportDialog::hideStorage()
{
  m_storage->setCurrentIndex(0);
  m_remember->setChecked(false);
  for(auto* form : findChildren<QFormLayout*>())
  {
    form->setRowVisible(m_storage, false);
    form->setRowVisible(m_remember, false);
  }
}

void ImportDialog::reprobe(bool partChanged)
{
  const Recipe hint = recipe();
  QString error;
  auto p = m_reader.reprobe(m_path, hint, error);
  if(!p)
  {
    // Back to the table the rest of the dialog shows
    if(partChanged && m_part)
    {
      const QSignalBlocker b{m_part};
      m_part->setCurrentIndex(m_part->findText(m_probe.suggested.sheetOrDataset));
    }
    return;
  }

  const bool sameColumns = !partChanged && p->names.size() == m_probe.names.size();
  const int tc = !partChanged && hint.timeColumn < std::ssize(p->names)
                     ? hint.timeColumn
                     : p->suggested.timeColumn;
  const TimeUnit unit = partChanged ? p->suggested.timeUnit : hint.timeUnit;
  m_probe = std::move(*p);
  // The settings stay as chosen
  m_probe.suggested.sheetOrDataset = hint.sheetOrDataset;
  m_probe.suggested.delimiter = hint.delimiter;
  m_probe.suggested.header = hint.header;
  m_probe.suggested.skipRows = hint.skipRows;

  fillPreview();
  {
    const QSignalBlocker b{m_timeColumn};
    fillTimeColumns(tc);
  }
  fillColumns(sameColumns ? hint.columns : std::vector<int>{});
  {
    const QSignalBlocker b{m_timeUnit};
    onTimeColumnChanged();
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(unit)));
  }
  updateRate();
  updateAccept();
}

void ImportDialog::fillPreview()
{
  const int cols = int(m_probe.names.size());
  const int rows = int(m_probe.preview.size());
  m_preview->clear();
  m_preview->setColumnCount(cols);
  m_preview->setRowCount(rows);
  QStringList labels;
  labels.reserve(cols);
  for(const auto& n : m_probe.names)
    labels.push_back(QString::fromStdString(n));
  m_preview->setHorizontalHeaderLabels(labels);
  for(int r = 0; r < rows; r++)
  {
    const auto& row = m_probe.preview[r];
    for(int c = 0; c < cols && c < std::ssize(row); c++)
      m_preview->setItem(r, c, new QTableWidgetItem{QString::fromStdString(row[c])});
  }
}

void ImportDialog::fillTimeColumns(int current)
{
  m_timeColumn->clear();
  m_timeColumn->addItem(tr("None"), -1);
  for(std::size_t i = 0; i < m_probe.names.size(); i++)
    m_timeColumn->addItem(QString::fromStdString(m_probe.names[i]), int(i));
  const int idx = m_timeColumn->findData(current);
  m_timeColumn->setCurrentIndex(idx < 0 ? 0 : idx);
}

void ImportDialog::fillColumns(const std::vector<int>& checked)
{
  const QSignalBlocker b{m_columns};
  m_columns->clear();
  for(std::size_t i = 0; i < m_probe.names.size(); i++)
  {
    auto* item = new QListWidgetItem{QString::fromStdString(m_probe.names[i]), m_columns};
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    const bool on
        = checked.empty() || std::find(checked.begin(), checked.end(), int(i)) != checked.end();
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
  }
}

void ImportDialog::onTimeColumnChanged()
{
  const int tc = m_timeColumn->currentData().toInt();
  m_timeUnit->setEnabled(tc >= 0);

  {
    // The time column is not a column of the table
    const QSignalBlocker b{m_columns};
    for(int i = 0; i < m_columns->count(); i++)
    {
      auto* item = m_columns->item(i);
      const bool enabled = item->flags().testFlag(Qt::ItemIsEnabled);
      if(i == tc)
      {
        item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        item->setCheckState(Qt::Unchecked);
      }
      else if(!enabled)
      {
        item->setFlags(item->flags() | Qt::ItemIsEnabled);
        item->setCheckState(Qt::Checked);
      }
    }
  }

  if(tc >= 0 && tc < std::ssize(m_probe.names))
  {
    std::vector<std::string> cells;
    cells.reserve(m_probe.preview.size());
    for(const auto& row : m_probe.preview)
      if(tc < std::ssize(row))
        cells.push_back(row[tc]);
    const auto unit = suggestTimeUnit(m_probe.names[tc], cells);
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(unit)));
    const bool ambiguous = detail::timeUnitAmbiguous(m_probe.names[tc], cells);
    if(ambiguous && looksLikeSampleIndex(cells))
      m_timeUnitHint->setText(tr("Whole numbers: seconds, milliseconds or sample indices?"));
    else if(ambiguous)
      m_timeUnitHint->setText(tr("Unit not detected, check it"));
    else
      m_timeUnitHint->clear();
  }
  else
  {
    m_timeUnitHint->clear();
  }
  m_timeUnitHint->setVisible(!m_timeUnitHint->text().isEmpty());
  updateRate();
  updateAccept();
}

void ImportDialog::updateRate()
{
  const int tc = m_timeColumn->currentData().toInt();
  const bool samples
      = tc >= 0 && TimeUnit(m_timeUnit->currentData().toInt()) == TimeUnit::SampleIndex;
  m_rate->setEnabled(tc < 0 || samples);
  m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
}

void ImportDialog::updateAccept()
{
  bool any = false;
  for(int i = 0; i < m_columns->count() && !any; i++)
  {
    auto* item = m_columns->item(i);
    any = item->flags().testFlag(Qt::ItemIsEnabled) && item->checkState() == Qt::Checked;
  }
  if(auto* ok = m_buttons->button(QDialogButtonBox::Ok))
    ok->setEnabled(any);
}
}
