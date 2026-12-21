#include "ImportDialog.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>
#include <QToolButton>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QApplication>
#include <QDebug>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/TimeScaleEdit.hpp>
#include <Dataset/Units.hpp>

#include <cmath>
#include <limits>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::ImportDialog)

namespace Dataset
{
std::optional<bool> askEmbedNewFile(const QString& file, QWidget* parent)
{
  if(!qobject_cast<QApplication*>(qApp))
    return false;
  QMessageBox box{parent};
  box.setIcon(QMessageBox::Question);
  box.setWindowTitle(QObject::tr("Embed file"));
  box.setText(QObject::tr("Embed %1 or link it?").arg(QFileInfo{file}.fileName()));
  box.setInformativeText(QObject::tr(
      "Embedded: copied into the document. Linked: read from its path when the "
      "document opens."));
  auto* embed = box.addButton(QObject::tr("Embed"), QMessageBox::AcceptRole);
  embed->setObjectName(QStringLiteral("embedNewFile"));
  auto* link = box.addButton(QObject::tr("Link"), QMessageBox::AcceptRole);
  link->setObjectName(QStringLiteral("linkNewFile"));
  auto* cancel = box.addButton(QMessageBox::Cancel);
  box.setDefaultButton(embed);
  box.setEscapeButton(cancel);
  box.exec();
  if(box.clickedButton() == embed)
    return true;
  if(box.clickedButton() == link)
    return false;
  return std::nullopt;
}

void warnLinkedNotEmbedded(const QString& file, int64_t size, int64_t budget)
{
  const QLocale loc;
  qWarning().noquote() << QObject::tr(
                              "Dataset: %1 (%2) exceeds the memory budget (%3), linked "
                              "instead of embedded")
                              .arg(
                                  QFileInfo{file}.fileName(), loc.formattedDataSize(size),
                                  loc.formattedDataSize(budget));
}

QString partLabel(const Probe& p, std::size_t i)
{
  if(i >= p.parts.size())
    return {};
  if(i >= p.partDetails.size() || p.partDetails[i].isEmpty())
    return p.parts[i];
  return QObject::tr("%1 (%2)").arg(p.parts[i], p.partDetails[i]);
}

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
    case TimeUnit::CompactDate:
      return QObject::tr("Date as digits, YYYYMMDD[HH[MM[SS]]]");
  }
  return {};
}

void addRowOrders(QComboBox& c)
{
  const auto add = [&](const QString& name, RowOrder o, const QString& tip) {
    c.addItem(name, int(o));
    c.setItemData(c.count() - 1, tip, Qt::ToolTipRole);
  };
  add(QObject::tr("By time"), RowOrder::Sorted,
      QObject::tr("Earliest time first, rows at one time in file order; each row at its "
                  "time. Reads the whole file to sort it."));
  add(QObject::tr("File order, late rows at once"), RowOrder::AsStored,
      QObject::tr("In file order, each row at its time. A row earlier than one before it "
                  "plays at once, at the latest time so far."));
  add(QObject::tr("File order, late rows skipped"), RowOrder::SkipLate,
      QObject::tr("In file order, each row at its time. A row earlier than one before it "
                  "is left out."));
  add(QObject::tr("File order, at the rate"), RowOrder::RowNumber,
      QObject::tr("In file order, one row after the other at the rate. Times are not "
                  "read: the time column is a column like the others, with an outlet."));
}

void addInterpolations(QComboBox& c)
{
  const auto add = [&](const QString& name, Interpolation i, const QString& tip) {
    c.addItem(name, int(i));
    c.setItemData(c.count() - 1, tip, Qt::ToolTipRole);
  };
  add(QObject::tr("Step"), Interpolation::Step,
      QObject::tr("Each row's values until the next row: sent when a row is due, nothing "
                  "between rows"));
  add(QObject::tr("Linear"), Interpolation::Linear,
      QObject::tr("A straight line from row to row: a value in every buffer"));
  add(QObject::tr("Cubic"), Interpolation::Cubic,
      QObject::tr("A smooth curve through the rows, never past them: a value in every "
                  "buffer"));
}

void setupReverseRows(QCheckBox& c)
{
  c.setObjectName(QStringLiteral("reverseRows"));
  c.setText(QObject::tr("Last row first"));
  c.setToolTip(QObject::tr(
      "The file's last row plays first, for files written newest first. Not for By "
      "time."));
}

RowOrder chosenRowOrder(const QComboBox& order, const QCheckBox& reverse)
{
  return withReversed(RowOrder(order.currentData().toInt()), reverse.isChecked());
}

void showRowOrder(RowOrder o, QComboBox& order, QCheckBox& reverse)
{
  const QSignalBlocker b1{order}, b2{reverse};
  order.setCurrentIndex(order.findData(int(forwardOrder(o))));
  reverse.setChecked(isReversed(o));
  reverse.setEnabled(o != RowOrder::Sorted);
}

namespace
{
QString typeName(ossia::val_type t)
{
  switch(t)
  {
    case ossia::val_type::FLOAT:
      return QObject::tr("float");
    case ossia::val_type::INT:
      return QObject::tr("int");
    case ossia::val_type::BOOL:
      return QObject::tr("bool");
    case ossia::val_type::STRING:
      return QObject::tr("string");
    case ossia::val_type::VEC2F:
      return QObject::tr("vec2");
    case ossia::val_type::VEC3F:
      return QObject::tr("vec3");
    case ossia::val_type::VEC4F:
      return QObject::tr("vec4");
    case ossia::val_type::LIST:
      return QObject::tr("list");
    case ossia::val_type::MAP:
      return QObject::tr("map");
    default:
      return {};
  }
}

QString summarySeconds(double s)
{
  return QString::number(s, 'g', std::abs(s) >= 100. ? 6 : 4);
}

//! What the probes of the readers read at most: a preview shorter than both
//! is the whole file
constexpr int probeRows = 64;
constexpr qint64 probeBytes = 64 * 1024;

//! The settings a probe reads the file with
bool sameParse(const Recipe& a, const Recipe& b) noexcept
{
  return a.sheetOrDataset == b.sheetOrDataset && a.delimiter == b.delimiter
         && a.header == b.header && a.skipRows == b.skipRows;
}
}

ImportDialog::ImportDialog(
    const Reader& reader, const QString& path, Probe probe, bool embed, QWidget* parent)
    : QDialog{parent}
    , m_reader{reader}
    , m_path{path}
{
  setWindowTitle(tr("Import %1").arg(QFileInfo{path}.fileName()));
  m_top = new QVBoxLayout{this};
  build(std::move(probe), embed);
}

ImportDialog::ImportDialog(
    const Reader& reader, const QString& path, bool embed, QWidget* parent)
    : QDialog{parent}
    , m_reader{reader}
    , m_path{path}
{
  setWindowTitle(tr("Import %1").arg(QFileInfo{path}.fileName()));
  m_top = new QVBoxLayout{this};

  // Open at once, the file read on a worker: a slow disk or a large file
  // does not freeze the window
  m_reading = new QWidget{this};
  m_reading->setObjectName(QStringLiteral("reading"));
  auto* rl = new QVBoxLayout{m_reading};
  m_readingText = new QLabel{tr("Reading %1...").arg(QFileInfo{path}.fileName()), m_reading};
  m_readingText->setObjectName(QStringLiteral("readingText"));
  m_readingText->setWordWrap(true);
  rl->addWidget(m_readingText);
  auto* bar = new QProgressBar{m_reading};
  bar->setRange(0, 0);
  rl->addWidget(bar);
  rl->addStretch(1);
  auto* buttons = new QDialogButtonBox{QDialogButtonBox::Cancel, m_reading};
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  rl->addWidget(buttons);
  m_top->addWidget(m_reading);
  resize(900, 640);

  struct Job
  {
    QPointer<ImportDialog> self;
    const Reader* reader{};
    QString path;
    bool embed{};
  };
  auto job = std::make_shared<Job>(Job{this, &reader, path, embed});
  m_probing = true;
  score::TaskPool::instance().post([job, reply = m_replies.handle()] {
    QString error;
    auto probe = job->reader->probe(job->path, error);
    reply.post([job, probe = std::move(probe), error]() mutable {
      auto* self = job->self.data();
      if(!self)
        return;
      self->m_probing = false;
      if(!probe)
      {
        self->m_readingText->setText(
            tr("Could not import %1.\n\n%2").arg(QFileInfo{job->path}.fileName(), error));
        self->m_readError = error;
        self->m_reading->findChild<QProgressBar*>()->hide();
        return;
      }
      // Not from one of its own signals: it goes now
      delete std::exchange(self->m_reading, nullptr);
      self->build(std::move(*probe), job->embed);
    });
  });
}

void ImportDialog::build(Probe probe, bool embed)
{
  m_probe = std::move(probe);
  const Reader& reader = m_reader;
  const QString& path = m_path;
  (void)path;
  auto* content = new QWidget{this};
  content->setObjectName(QStringLiteral("content"));
  auto* lay = new QVBoxLayout{content};
  lay->setContentsMargins(0, 0, 0, 0);
  m_top->addWidget(content);

  m_preview = new QTableWidget{this};
  m_preview->setObjectName(QStringLiteral("preview"));
  m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_preview->setSelectionMode(QAbstractItemView::NoSelection);
  m_preview->verticalHeader()->setDefaultSectionSize(
      m_preview->fontMetrics().height() + 4);
  lay->addWidget(m_preview, 1);

  m_summary = new QLabel{this};
  m_summary->setObjectName(QStringLiteral("summary"));
  m_summary->setWordWrap(true);
  lay->addWidget(m_summary);
  // What may be wrong, apart: shown only then
  m_warning = new QLabel{this};
  m_warning->setObjectName(QStringLiteral("summaryWarning"));
  m_warning->setWordWrap(true);
  {
    QPalette pal = m_warning->palette();
    pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
    m_warning->setPalette(pal);
  }
  m_warning->hide();
  lay->addWidget(m_warning);

  auto* settings = new QHBoxLayout;
  lay->addLayout(settings);
  m_form = new QFormLayout;
  settings->addLayout(m_form, 3);

  // Only for files of several tables: first, as the rest is of that table
  if(m_probe.parts.size() > 1)
  {
    m_part = new QComboBox{this};
    m_part->setObjectName(QStringLiteral("part"));
    // As wide as the dialog lets it, whatever the names of the tables
    m_part->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_part->setMinimumContentsLength(12);
    // What each holds: which of many datasets is the data is seldom in its
    // name alone
    for(std::size_t i = 0; i < m_probe.parts.size(); i++)
      m_part->addItem(partLabel(m_probe, i), m_probe.parts[i]);
    const int idx = m_part->findData(m_probe.suggested.sheetOrDataset);
    m_part->setCurrentIndex(idx < 0 ? 0 : idx);
    m_form->addRow(tr("Table"), m_part);
  }

  // Only what the reader reads files with: the others are not offered, and
  // the recipe keeps the probe's
  const ParseSettings offered = reader.parseSettings();
  // Only for formats that have one: the probe of the others leaves it at 0
  if(offered.delimiter && m_probe.suggested.delimiter != 0)
  {
    m_delimiter = new QComboBox{this};
    m_delimiter->setObjectName(QStringLiteral("delimiter"));
    const std::pair<QString, char> delimiters[]{
        {tr("Comma"), ','}, {tr("Semicolon"), ';'}, {tr("Tab"), '\t'}, {tr("Pipe"), '|'},
        {tr("Spaces"), ' '}};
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
    m_form->addRow(tr("Delimiter"), m_delimiter);
  }
  m_header = new QCheckBox{this};
  m_header->setObjectName(QStringLiteral("header"));
  m_header->setChecked(m_probe.suggested.header);
  m_form->addRow(tr("Header row"), m_header);
  m_form->setRowVisible(m_header, offered.header);
  m_skip = new QSpinBox{this};
  m_skip->setObjectName(QStringLiteral("skipRows"));
  m_skip->setRange(0, 100000);
  m_skip->setValue(m_probe.suggested.skipRows);
  m_form->addRow(tr("Skip rows"), m_skip);
  m_form->setRowVisible(m_skip, offered.skipRows);

  m_timeColumn = new QComboBox{this};
  m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
  // As wide as the dialog lets it, whatever the names of the columns
  m_timeColumn->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_timeColumn->setMinimumContentsLength(12);
  m_form->addRow(tr("Time column"), m_timeColumn);

  m_timeUnit = new QComboBox{this};
  m_timeUnit->setObjectName(QStringLiteral("timeUnit"));
  for(int u = 0; u <= int(lastTimeUnit); u++)
    m_timeUnit->addItem(timeUnitName(TimeUnit(u)), u);
  m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(m_probe.suggested.timeUnit)));
  m_form->addRow(tr("Time unit"), m_timeUnit);

  // What else ambiguous whole numbers may be
  m_timeUnitHint = new QLabel{this};
  m_timeUnitHint->setObjectName(QStringLiteral("timeUnitHint"));
  m_timeUnitHint->setWordWrap(true);
  {
    QPalette pal = m_timeUnitHint->palette();
    pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
    m_timeUnitHint->setPalette(pal);
  }
  m_form->addRow(QString{}, m_timeUnitHint);

  // How long the data lasts in score, and so the box
  m_scale = new TimeScaleEdit{this};
  m_scale->setObjectName(QStringLiteral("scale"));
  m_form->addRow(tr("Scale"), m_scale);
  m_scaleResult = new QLabel{this};
  m_scaleResult->setObjectName(QStringLiteral("scaleResult"));
  m_scaleResult->setWordWrap(true);
  m_form->addRow(QString{}, m_scaleResult);

  // For every column of the process: slow data in Step sends a value only
  // when a row is due
  m_interpolation = new QComboBox{this};
  m_interpolation->setObjectName(QStringLiteral("interpolation"));
  addInterpolations(*m_interpolation);
  m_interpolation->setToolTip(
      tr("How every column plays between rows; changed later in the editor's Playback tab"));
  m_form->addRow(tr("Interpolation"), m_interpolation);
  if(m_presetScale)
  {
    m_scale->setValue(*m_presetScale);
    m_scaleChosen = true;
  }
  m_interpolation->setCurrentIndex(
      m_interpolation->findData(int(m_presetInterpolation)));

  m_rate = new QDoubleSpinBox{this};
  m_rate->setObjectName(QStringLiteral("rate"));
  m_rate->setDecimals(3);
  m_rate->setRange(0.001, 1e9);
  m_rate->setValue(m_probe.suggested.rate > 0. ? m_probe.suggested.rate : 1.);
  m_form->addRow(tr("Rate"), m_rate);

  // Always asked here, By time to start with: sorting reads the whole file,
  // File order is one choice away
  m_order = new QComboBox{this};
  m_order->setObjectName(QStringLiteral("order"));
  addRowOrders(*m_order);
  m_reverse = new QCheckBox{this};
  setupReverseRows(*m_reverse);
  showRowOrder(m_probe.suggested.order, *m_order, *m_reverse);
  m_form->addRow(tr("Order"), m_order);
  m_form->addRow(QString{}, m_reverse);
  m_orderNote = new QLabel{this};
  m_orderNote->setObjectName(QStringLiteral("orderNote"));
  m_orderNote->setWordWrap(true);
  {
    QPalette pal = m_orderNote->palette();
    pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
    m_orderNote->setPalette(pal);
  }
  m_form->addRow(QString{}, m_orderNote);
  m_form->setRowVisible(m_orderNote, false);

  m_storage = new Segmented{{tr("Linked"), tr("Embedded")}, this};
  m_storage->setObjectName(QStringLiteral("storage"));
  m_storage->setCurrentIndex(embed ? 1 : 0);
  m_form->addRow(tr("Storage"), m_storage);
  m_remember = new QCheckBox{tr("Make default"), this};
  m_remember->setObjectName(QStringLiteral("remember"));
  m_form->addRow(QString{}, m_remember);

  auto* cols = new QVBoxLayout;
  settings->addLayout(cols, 2);
  cols->addWidget(new QLabel{tr("Columns"), this});
  m_columns = new QListWidget{this};
  m_columns->setObjectName(QStringLiteral("columns"));
  cols->addWidget(m_columns);
  m_groups = new QCheckBox{this};
  m_groups->setObjectName(QStringLiteral("groups"));
  m_groups->setChecked(false);
  m_groups->setToolTip(tr("Combine x y z, r g b... into one outlet"));
  cols->addWidget(m_groups);

  m_buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this};
  lay->addWidget(m_buttons);
  connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  m_shown = recipe();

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
  connect(m_rate, &QDoubleSpinBox::valueChanged, this, [this] { updateSummary(); });
  connect(m_order, &QComboBox::currentIndexChanged, this, [this] {
    // By time is never reversed
    showRowOrder(chosenRowOrder(*m_order, *m_reverse), *m_order, *m_reverse);
    updateRate();
  });
  connect(m_reverse, &QCheckBox::toggled, this, [this] { updateRate(); });
  m_scale->onEdited = [this](const TimeScale&) {
    m_scaleChosen = true;
    showSummary();
  };
  updateRate();
  connect(m_columns, &QListWidget::itemChanged, this, [this] {
    updateAccept();
    updateSummary();
  });
  updateAccept();
  if(m_hideStorage)
    hideStorage();
  if(m_hideRemember)
    hideRemember();
  // Built while the dialog shows: shown now, not at the next turn of the loop
  content->show();
  resize(900, 640);
  m_ready = true;
}

ImportDialog::~ImportDialog() = default;

Recipe ImportDialog::recipe() const
{
  Recipe r = m_probe.suggested;
  if(m_part)
    r.sheetOrDataset = m_part->currentData().toString();
  if(m_delimiter)
    r.delimiter = char(m_delimiter->currentData().toInt());
  r.header = m_header->isChecked();
  r.skipRows = m_skip->value();
  r.timeColumn = m_timeColumn->currentData().toInt();
  r.timeUnit = TimeUnit(m_timeUnit->currentData().toInt());
  r.rate = m_rate->value();
  r.order = chosenRowOrder(*m_order, *m_reverse);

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

TimeScale ImportDialog::timeScale() const
{
  return m_scale ? m_scale->value() : m_presetScale.value_or(TimeScale{});
}

Interpolation ImportDialog::interpolation() const
{
  return m_interpolation ? Interpolation(m_interpolation->currentData().toInt())
                         : m_presetInterpolation;
}

void ImportDialog::presetProcess(const TimeScale& s, Interpolation i)
{
  m_presetScale = s;
  m_presetInterpolation = i;
  if(!m_scale)
    return;
  m_scale->setValue(s);
  m_scaleChosen = true;
  m_interpolation->setCurrentIndex(m_interpolation->findData(int(i)));
  showSummary();
}

bool ImportDialog::embed() const
{
  return m_storage->currentIndex() == 1;
}

ImportDialog::Summary ImportDialog::summary() const
{
  Summary s;
  const Recipe r = recipe();
  for(int i = 0; i < m_columns->count(); i++)
  {
    auto* item = m_columns->item(i);
    s.columns += item->flags().testFlag(Qt::ItemIsEnabled) && item->checkState() == Qt::Checked;
  }

  // The rows: all of them in the preview of a small file; else, for text,
  // from the bytes of the rows of the preview
  const qint64 bytes = QFileInfo{m_path}.size();
  const int64_t n = std::ssize(m_probe.preview);
  if(n < probeRows && bytes < probeBytes)
  {
    s.rows = n;
  }
  else if(n > 0 && m_probe.bytesPerRow > 0.)
  {
    s.rows = std::max<int64_t>(n, int64_t(double(bytes) / m_probe.bytesPerRow));
    s.estimated = true;
  }
  else if(n > 0 && (m_reader.format() == QLatin1String("csv")))
  {
    double perRow = 0.;
    for(const auto& row : m_probe.preview)
      for(const auto& cell : row)
        perRow += double(cell.size()) + 1.;
    perRow /= double(n);
    if(perRow > 0.)
    {
      s.rows = std::max<int64_t>(n, int64_t(double(bytes) / perRow));
      s.estimated = true;
    }
  }

  // The times
  const TimeFormat fmt = TimeFormat::of(r);
  // By row number, the time column is a column: the rows play at the rate
  const bool timed = r.timeColumn >= 0 && !atRate(r.order);
  // Times extrapolated from the preview rather than read from the file
  bool timesEstimated = false;
  if(timed)
  {
    std::optional<double> p0, p1, lo, hi;
    for(const auto& row : m_probe.preview)
      if(r.timeColumn < std::ssize(row))
        if(auto t = parseTime(row[r.timeColumn], fmt))
        {
          const double v = double(*t) * 1e-9;
          if(!p0)
            p0 = v;
          p1 = v;
          lo = lo ? std::min(*lo, v) : v;
          hi = hi ? std::max(*hi, v) : v;
        }
    if(lo)
    {
      // From the earliest time: the rows may be written newest first
      s.first = *lo;
      Recipe key = r;
      key.columns.clear();
      if(m_spanFor == key && m_span && *m_span >= 0)
        s.last = *lo + double(*m_span) * 1e-9;
      else if(s.rows > n && n > 1)
      {
        s.last = *lo + std::abs(*p1 - *p0) / double(n - 1) * double(s.rows - 1);
        timesEstimated = s.estimated;
      }
      else
        s.last = *hi;
    }
  }
  else if(s.rows > 0 && r.rate > 0.)
  {
    s.first = 0.;
    s.last = double(s.rows - 1) / r.rate;
    timesEstimated = s.estimated;
  }

  QStringList parts;
  if(s.rows >= 0)
    parts << (s.estimated ? tr("about %1 rows") : tr("%1 rows")).arg(s.rows);
  parts << (s.columns == 1 ? tr("1 column") : tr("%1 columns").arg(s.columns));
  if(s.first && s.last)
  {
    const double d = *s.last - *s.first;
    QString t;
    // Without a time column the unit is not used: times from 0 at the rate
    if(timed && isAbsolute(r.timeUnit))
      t = tr("%1 from %2")
              .arg(durationText(d))
              .arg(QDateTime::fromMSecsSinceEpoch(qint64(*s.first * 1e3), QTimeZone::utc())
                       .toString(Qt::ISODate));
    else if(*s.first == 0.)
      t = durationText(d);
    else
      t = tr("%1 to %2 s").arg(summarySeconds(*s.first), summarySeconds(*s.last));
    if(timed && r.timeUnit == TimeUnit::SampleIndex)
      t += QChar(' ') + tr("at %1 samples/s").arg(r.rate);
    else if(!timed)
      t += QChar(' ') + tr("at %1 rows/s").arg(r.rate);
    if(timesEstimated)
      t = tr("about %1").arg(t);
    parts << t;
    // In score: a year of data may well last a minute there
    const TimeScale scale = timeScale();
    // On the calendar: from the first date, each month or year of it
    const Calendar cal = calendarOf(scale, timed && isAbsolute(r.timeUnit));
    const int64_t firstNs = std::llround(*s.first * 1e9);
    const double inScore
        = cal == Calendar::None
              ? d * scale.ratio()
              : scoreDuration(firstNs, int64_t(d * 1e9), cal, scale).impl
                    / ossia::flicks_per_second<double>;
    s.warning = (s.rows > 1 || n > 1) && (inScore < 1. || inScore > 3600.);
    if(s.warning)
    {
      const bool unit = timed && r.timeUnit != TimeUnit::SampleIndex;
      if(scale.identity())
        s.warningText = unit ? tr("Lasts %1, check the time unit").arg(durationText(d))
                             : tr("Lasts %1, check the rate").arg(durationText(d));
      else
        s.warningText = unit ? tr("Lasts %1 in score, check the time unit or the scale")
                                   .arg(durationText(inScore))
                             : tr("Lasts %1 in score, check the rate or the scale")
                                   .arg(durationText(inScore));
    }

    // The box: the span the drop reads (Reader::timeSpan), when it knows it
    Recipe key = r;
    key.columns.clear();
    const bool spanRead = timed && m_spanFor == key && !m_spanning;
    if(spanRead && m_span && *m_span > 0)
      s.boxSeconds = scoreDuration(firstNs, *m_span, cal, scale).impl
                     / ossia::flicks_per_second<double>;
    else if(timed && !spanRead && d > 0.)
    {
      s.boxSeconds = scoreDuration(firstNs, int64_t(d * 1e9), cal, scale).impl
                     / ossia::flicks_per_second<double>;
      s.boxEstimated = true;
    }
    else if(d > 0.)
      s.scaledSeconds = inScore;
  }
  if(s.boxSeconds)
    s.scaleText = (s.boxEstimated ? tr("The box will last about %1")
                                  : tr("The box will last %1"))
                      .arg(durationText(*s.boxSeconds));
  else if(s.scaledSeconds)
    s.scaleText = tr("Plays about %1 at this scale; the box gets the default length")
                      .arg(durationText(*s.scaledSeconds));
  else
    s.scaleText = tr("The box gets the default length");
  s.text = parts.join(QStringLiteral(", "));
  return s;
}

std::optional<int64_t> ImportDialog::firstTime() const
{
  const auto s = summary();
  if(!s.first)
    return std::nullopt;
  return std::llround(*s.first * 1e9);
}

void ImportDialog::requestSpan(const Recipe& r)
{
  Recipe key = r;
  key.columns.clear();
  if(key.timeColumn < 0 || atRate(key.order) || m_spanFor == key)
    return;
  m_spanFor = key;
  m_span.reset();
  m_estimate.reset();
  // One read at a time: the settings asked meanwhile are read when it returns
  if(m_spanning)
    return;
  m_spanning = true;
  struct Job
  {
    QPointer<ImportDialog> self;
    const Reader* reader{};
    QString path;
    Recipe recipe;
  };
  auto job = std::make_shared<Job>(Job{this, &m_reader, m_path, std::move(key)});
  score::TaskPool::instance().post([job, reply = m_replies.handle()] {
    auto span = job->reader->timeSpan(job->path, job->recipe);
    const int64_t estimate = job->reader->memoryEstimate(job->path, job->recipe);
    reply.post([job, span, estimate] {
      auto* self = job->self.data();
      if(!self)
        return;
      self->m_spanning = false;
      if(self->m_spanFor != job->recipe)
      {
        auto wanted = *std::exchange(self->m_spanFor, std::nullopt);
        self->requestSpan(wanted);
        return;
      }
      self->m_span = span;
      self->m_estimate = estimate;
      self->updateSummary();
    });
  });
}

void ImportDialog::updateSummary()
{
  requestSpan(recipe());
  showSummary();
}

void ImportDialog::showSummary()
{
  const auto s = summary();
  presetScaleUnits(s);
  m_summary->setText(s.text);
  m_scaleResult->setText(s.scaleText);
  QStringList warnings;
  // Ok disabled: always said
  if(const QString why = whyNotAccepted(); !why.isEmpty())
    warnings << why;
  else if(s.warning)
    warnings << s.warningText;
  // Read anyway, and said: in the rows of the preview
  if(const QString bad = malformedText(m_probe.malformed); !bad.isEmpty())
    warnings << bad;
  m_warning->setText(warnings.join(QChar('\n')));
  m_warning->setToolTip(
      m_probeError.isEmpty() ? QString{} : tr("Preview shows the previous settings"));
  m_warning->setVisible(!warnings.isEmpty());
  updateOrderNote();
}

void ImportDialog::updateOrderNote()
{
  // Only a file played from disk when over the budget; By time streams it
  // only if its rows are already in time order, which is not known before
  // it is indexed. Nothing is changed for the user: said, next to Order.
  if(!m_orderNote)
    return;
  const int tc = m_timeColumn->currentData().toInt();
  int64_t budget = std::numeric_limits<int64_t>::max();
  if(auto set = score::AppContext().findSettings<Settings::Model>())
    budget = set->memoryBudgetBytes();
  const bool show = tc >= 0 && m_reader.canStream()
                    && chosenRowOrder(*m_order, *m_reverse) == RowOrder::Sorted
                    && m_estimate && *m_estimate > budget;
  if(show)
    m_orderNote->setText(
        tr("Larger than the memory budget (%1): By time plays it from disk only if its "
           "rows are already in time order; else it is refused, to be played in File order "
           "or loaded whole from the editor. File order plays it from disk.")
            .arg(QLocale{}.formattedDataSize(budget)));
  m_form->setRowVisible(m_orderNote, show);
}

void ImportDialog::presetScaleUnits(const Summary& s)
{
  if(m_scaleChosen || !s.first || !s.last)
    return;
  // 1:1 in the unit the data is counted in: "1 day of data in 1 day", one
  // choice away from "in 1 minute"
  const auto u = naturalScaleUnit(int64_t((*s.last - *s.first) * 1e9));
  m_scale->setValue({1, u, 1, u});
}

bool ImportDialog::rememberStorage() const
{
  return m_remember->isChecked();
}

void ImportDialog::hideStorage()
{
  m_hideStorage = true;
  if(!m_storage)
    return;
  m_storage->setCurrentIndex(0);
  m_remember->setChecked(false);
  m_form->setRowVisible(m_storage, false);
  m_form->setRowVisible(m_remember, false);
}

void ImportDialog::hideRemember()
{
  m_hideRemember = true;
  if(!m_remember)
    return;
  m_remember->setChecked(false);
  m_form->setRowVisible(m_remember, false);
}

void ImportDialog::reprobe(bool partChanged)
{
  if(m_probing)
  {
    m_probeAgain = true;
    m_probeAgainPart = m_probeAgainPart || partChanged;
    return;
  }
  m_probing = true;
  updateAccept();
  struct Job
  {
    QPointer<ImportDialog> self;
    const Reader* reader{};
    QString path;
    Recipe hint;
    bool partChanged{};
  };
  auto job = std::make_shared<Job>(Job{this, &m_reader, m_path, recipe(), partChanged});
  score::TaskPool::instance().post([job, reply = m_replies.handle()] {
    QString error;
    auto p = job->reader->reprobe(job->path, job->hint, error);
    reply.post([job, p = std::move(p), error]() mutable {
      auto* self = job->self.data();
      if(!self)
        return;
      self->m_probing = false;
      if(std::exchange(self->m_probeAgain, false))
      {
        // Settings changed meanwhile: only the last ones are shown
        self->reprobe(job->partChanged || std::exchange(self->m_probeAgainPart, false));
        return;
      }
      self->applyProbe(std::move(p), job->hint, job->partChanged, error);
    });
  });
}

void ImportDialog::applyProbe(
    std::optional<Probe> p, const Recipe& hint, bool partChanged, const QString& error)
{
  if(!p)
  {
    // Back to the table the rest of the dialog shows
    if(partChanged && m_part)
    {
      const QSignalBlocker b{m_part};
      m_part->setCurrentIndex(m_part->findData(m_probe.suggested.sheetOrDataset));
    }
    // The preview is still that of the settings before: not imported with
    // these ones
    m_probeError = error.isEmpty() ? tr("The file cannot be read with these settings") : error;
    updateAccept();
    updateSummary();
    return;
  }
  m_probeError.clear();
  m_shown = hint;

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

void ImportDialog::markTimeColumn()
{
  const int tc = m_timeColumn->currentData().toInt();
  QColor mark = score::Skin::instance().Emphasis2.color();
  mark.setAlpha(60);
  for(int c = 0; c < m_preview->columnCount(); c++)
  {
    const bool time = c == tc;
    if(auto* h = m_preview->horizontalHeaderItem(c))
    {
      QFont f = h->font();
      f.setBold(time);
      h->setFont(f);
    }
    for(int r = 0; r < m_preview->rowCount(); r++)
      if(auto* item = m_preview->item(r, c))
        item->setBackground(time ? QBrush{mark} : QBrush{});
  }
}

void ImportDialog::fillPreview()
{
  const int cols = int(m_probe.names.size());
  const int rows = int(m_probe.preview.size());
  m_preview->clear();
  m_preview->setColumnCount(cols);
  m_preview->setRowCount(rows);
  // "name (unit)", the type in its tooltip
  for(int c = 0; c < cols; c++)
  {
    std::string name, unit;
    splitNameAndUnit(m_probe.names[c], name, unit);
    if(c < std::ssize(m_probe.units) && !m_probe.units[c].empty())
      unit = m_probe.units[c];
    QString h = QString::fromStdString(name.empty() ? m_probe.names[c] : name);
    if(!unit.empty())
      h += QStringLiteral(" (%1)").arg(unitLabel(unit));
    auto* item = new QTableWidgetItem{h};
    if(c < std::ssize(m_probe.types))
      item->setToolTip(typeName(m_probe.types[c]));
    m_preview->setHorizontalHeaderItem(c, item);
  }
  for(int r = 0; r < rows; r++)
  {
    const auto& row = m_probe.preview[r];
    for(int c = 0; c < cols && c < std::ssize(row); c++)
      m_preview->setItem(r, c, new QTableWidgetItem{QString::fromStdString(row[c])});
  }
  m_preview->resizeColumnsToContents();
  for(int c = 0; c < cols; c++)
    m_preview->setColumnWidth(c, std::clamp(m_preview->columnWidth(c), 60, 220));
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
    // Cells the file wrote as text: "1749" there is a year
    const bool text
        = tc < std::ssize(m_probe.types) && m_probe.types[tc] == ossia::val_type::STRING;
    const auto unit = suggestTimeUnit(m_probe.names[tc], cells, nullptr, text);
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(unit)));
    const bool ambiguous
        = unit != TimeUnit::Iso8601 && detail::timeUnitAmbiguous(m_probe.names[tc], cells);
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
  markTimeColumn();
  updateRate();
  updateAccept();
}

void ImportDialog::updateRate()
{
  const int tc = m_timeColumn->currentData().toInt();
  // By row number the time column is a column: no unit, the rows at the rate
  const bool byRow = tc >= 0 && atRate(RowOrder(m_order->currentData().toInt()));
  const bool samples = tc >= 0 && !byRow
                       && TimeUnit(m_timeUnit->currentData().toInt()) == TimeUnit::SampleIndex;
  m_form->setRowVisible(m_timeUnit, tc >= 0 && !byRow);
  m_form->setRowVisible(m_timeUnitHint, tc >= 0 && !byRow && !m_timeUnitHint->text().isEmpty());
  m_form->setRowVisible(m_order, tc >= 0);
  m_form->setRowVisible(m_reverse, tc >= 0);
  // Times in a unit need no rate: not even shown
  m_form->setRowVisible(m_rate, tc < 0 || samples || byRow);
  m_scale->setCalendarAvailable(timesAreDates(recipe()));
  m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
  updateSummary();
}

ColumnGroups suggestGroups(const Probe& p, const Recipe& r)
{
  // The columns as the table will have them: name and unit apart, numbers
  // with the range of the preview
  const int n = int(p.names.size());
  std::vector<ColumnInfo> cols(n);
  const auto read = detail::selectedColumns(r, n);
  for(int c = 0; c < n; c++)
  {
    auto& info = cols[c];
    splitNameAndUnit(p.names[c], info.name, info.unit);
    if(info.name.empty())
      info.name = p.names[c];
    if(c < std::ssize(p.units) && !p.units[c].empty())
      info.unit = p.units[c];
    const auto type = c < std::ssize(p.types) ? p.types[c] : ossia::val_type::STRING;
    const bool number = type == ossia::val_type::FLOAT || type == ossia::val_type::INT;
    if(!number || std::find(read.begin(), read.end(), c) == read.end())
    {
      info.storage = Storage::Generic;
      info.type = ossia::val_type::STRING;
      continue;
    }
    info.type = type;
    info.min = std::numeric_limits<float>::max();
    info.max = std::numeric_limits<float>::lowest();
    for(const auto& row : p.preview)
    {
      double v{};
      bool integral{};
      if(c < std::ssize(row) && parseNumber(row[c], v, integral))
      {
        info.min = std::min(info.min, float(v));
        info.max = std::max(info.max, float(v));
      }
    }
    if(info.min > info.max)
      info.min = info.max = 0.f;
  }
  return suggestGroups(cols);
}

ColumnGroups ImportDialog::groups() const
{
  return m_groups->isChecked() ? m_suggestedGroups : ColumnGroups{};
}

void ImportDialog::updateGroups()
{
  m_suggestedGroups = suggestGroups(m_probe, recipe());
  QStringList text;
  for(const auto& g : m_suggestedGroups)
  {
    QStringList members;
    for(const auto& m : g.members)
      members.push_back(QString::fromStdString(m));
    text.push_back(QStringLiteral("%1 (%2)").arg(
        QString::fromStdString(g.name), members.join(QStringLiteral(", "))));
  }
  // A long offer is elided, whole in the tooltip: the dialog stays as wide
  const QString offer = tr("Group %1").arg(text.join(QStringLiteral(", ")));
  const QFontMetrics fm = m_groups->fontMetrics();
  const QString shown = fm.elidedText(offer, Qt::ElideRight, 40 * fm.averageCharWidth());
  m_groups->setText(shown);
  m_groups->setToolTip(
      shown == offer ? tr("Combine x y z, r g b... into one outlet") : offer);
  m_groups->setVisible(!m_suggestedGroups.empty());
}

QString ImportDialog::whyNotAccepted() const
{
  if(!m_columns)
    return {};
  // The columns shown are those of the settings once probed, and only
  // those settings are imported
  if(m_probing)
    return tr("Reading the file with these settings...");
  const Recipe r = recipe();
  if(!sameParse(r, m_shown))
    return m_probeError.isEmpty() ? tr("The file cannot be read with these settings")
                                  : m_probeError;
  if(m_probe.preview.empty())
    return r.skipRows > 0 ? tr("No rows left after skipping %n row(s)", nullptr, r.skipRows)
                          : tr("The file has no rows to import");
  for(int i = 0; i < m_columns->count(); i++)
  {
    auto* item = m_columns->item(i);
    if(item->flags().testFlag(Qt::ItemIsEnabled) && item->checkState() == Qt::Checked)
      return {};
  }
  if(r.timeColumn >= 0 && m_columns->count() == 1)
    return tr("The time column is the only column: set Time column to None to play "
              "its values");
  if(r.timeColumn >= 0)
    return tr("No column checked besides the time column");
  return tr("No column checked");
}

void ImportDialog::updateAccept()
{
  updateGroups();
  if(auto* ok = m_buttons->button(QDialogButtonBox::Ok))
    ok->setEnabled(whyNotAccepted().isEmpty());
  // The reason shown at once; the span is read for the settings once shown
  showSummary();
}
}
