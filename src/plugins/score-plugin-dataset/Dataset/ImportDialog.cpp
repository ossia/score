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
#include <QGroupBox>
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
#include <QScreen>
#include <QStyle>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QVBoxLayout>

#include <Dataset/Model.hpp>
#include <Dataset/Playback.hpp>
#include <Dataset/RowRangeEdit.hpp>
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

namespace
{
QString cubicTip()
{
  return QObject::tr(
      "A smooth curve through the rows, never past them: a value in every buffer");
}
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
  add(QObject::tr("Cubic"), Interpolation::Cubic, cubicTip());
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
//! The most the dialog reads of a file, the time column and one other, to
//! count its rows and know its times: at most the memory budget, too
constexpr int64_t maxMeasuredBytes = int64_t(256) << 20;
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
  // does not freeze the window. As small as a message until the file is
  // there, and as a message box if it cannot be read.
  m_reading = new QWidget{this};
  m_reading->setObjectName(QStringLiteral("reading"));
  auto* rl = new QVBoxLayout{m_reading};
  auto* message = new QHBoxLayout;
  auto* icon = new QLabel{m_reading};
  icon->setObjectName(QStringLiteral("readingIcon"));
  icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(32, 32));
  icon->setAlignment(Qt::AlignTop);
  icon->hide();
  message->addWidget(icon);
  m_readingText = new QLabel{tr("Reading %1...").arg(QFileInfo{path}.fileName()), m_reading};
  m_readingText->setObjectName(QStringLiteral("readingText"));
  m_readingText->setWordWrap(true);
  message->addWidget(m_readingText, 1);
  rl->addLayout(message);
  auto* bar = new QProgressBar{m_reading};
  bar->setRange(0, 0);
  rl->addWidget(bar);
  auto* buttons = new QDialogButtonBox{QDialogButtonBox::Cancel, m_reading};
  buttons->setObjectName(QStringLiteral("readingButtons"));
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  rl->addWidget(buttons);
  m_top->addWidget(m_reading);
  resize(420, sizeHint().height());

  struct Job
  {
    QPointer<ImportDialog> self;
    const Reader* reader{};
    QString path;
    bool embed{};
  };
  auto job = std::make_shared<Job>(Job{this, &reader, path, embed});
  m_probing = true;
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    std::optional<Probe> probe;
    readerJob.run(error, [&] { probe = job->reader->probe(job->path, error); });
    reply.post([job, probe = std::move(probe), error]() mutable {
      auto* self = job->self.data();
      if(!self)
        return;
      self->m_probing = false;
      if(!probe)
      {
        // A message box: what failed, why, and Close
        self->m_readingText->setText(
            tr("Could not import %1.\n\n%2").arg(QFileInfo{job->path}.fileName(), error));
        self->m_readError = error;
        self->m_reading->findChild<QProgressBar*>()->hide();
        self->m_reading->findChild<QLabel*>(QStringLiteral("readingIcon"))->show();
        self->m_reading->findChild<QDialogButtonBox*>(QStringLiteral("readingButtons"))
            ->setStandardButtons(QDialogButtonBox::Close);
        self->resize(420, self->heightForWidth(420) > 0 ? self->heightForWidth(420)
                                                        : self->sizeHint().height());
        return;
      }
      // Not from one of its own signals: it goes now
      const QPoint center = self->frameGeometry().center();
      delete std::exchange(self->m_reading, nullptr);
      self->build(std::move(*probe), job->embed);
      // Grown from the size of a message: around where it was, on the screen
      if(self->isVisible())
        if(auto* screen = self->screen())
        {
          const QRect area = screen->availableGeometry();
          QRect g = self->frameGeometry();
          g.moveCenter(center);
          g.moveLeft(std::clamp(g.left(), area.left(), std::max(area.left(), area.right() - g.width())));
          g.moveTop(std::clamp(g.top(), area.top(), std::max(area.top(), area.bottom() - g.height())));
          self->move(g.topLeft());
        }
    });
  });
}

void ImportDialog::build(Probe probe, bool embed)
{
  m_probe = std::move(probe);
  const Reader& reader = m_reader;
  auto* content = new QWidget{this};
  content->setObjectName(QStringLiteral("content"));
  auto* lay = new QVBoxLayout{content};
  lay->setContentsMargins(0, 0, 0, 0);
  m_top->addWidget(content);

  // What the file holds: how it is read, its first rows, its facts
  auto* data = new QGroupBox{tr("Data"), this};
  data->setObjectName(QStringLiteral("data"));
  auto* dataLay = new QVBoxLayout{data};
  lay->addWidget(data, 1);
  m_dataForm = new QFormLayout;
  m_dataForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  dataLay->addLayout(m_dataForm);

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
    {
      m_part->addItem(partLabel(m_probe, i), m_probe.parts[i]);
      m_part->setItemData(i, partLabel(m_probe, i), Qt::ToolTipRole);
    }
    const int idx = m_part->findData(m_probe.suggested.sheetOrDataset);
    m_part->setCurrentIndex(idx < 0 ? 0 : idx);
    m_dataForm->addRow(tr("Table"), m_part);
  }

  // Only what the reader reads files with: the others are not offered, and
  // the recipe keeps the probe's. One row: they say how a text file reads.
  const ParseSettings offered = reader.parseSettings();
  auto* parse = new QWidget{this};
  auto* parseLay = new QHBoxLayout{parse};
  parseLay->setContentsMargins(0, 0, 0, 0);
  // Only for formats that have one: the probe of the others leaves it at 0
  if(offered.delimiter && m_probe.suggested.delimiter != 0)
  {
    m_delimiter = new QComboBox{this};
    m_delimiter->setObjectName(QStringLiteral("delimiter"));
    m_delimiter->setToolTip(tr("Delimiter"));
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
    parseLay->addWidget(m_delimiter);
  }
  m_header = new QCheckBox{tr("Header row"), this};
  m_header->setObjectName(QStringLiteral("header"));
  m_header->setChecked(m_probe.suggested.header);
  m_header->setToolTip(tr("The first line names the columns"));
  m_header->setVisible(offered.header);
  parseLay->addWidget(m_header);
  m_skip = new QSpinBox{this};
  m_skip->setObjectName(QStringLiteral("skipRows"));
  m_skip->setRange(0, 100000);
  m_skip->setValue(m_probe.suggested.skipRows);
  m_skip->setPrefix(tr("Skip "));
  m_skip->setSuffix(tr(" lines"));
  m_skip->setToolTip(tr("Lines before the header: titles, comments"));
  m_skip->setVisible(offered.skipRows);
  parseLay->addWidget(m_skip);
  parseLay->addStretch(1);
  m_dataForm->addRow(m_delimiter ? tr("Delimiter") : QString{}, parse);
  m_dataForm->setRowVisible(parse, m_delimiter || offered.header || offered.skipRows);

  // The time: the column, its unit, and what may be wrong with the unit
  auto* time = new QWidget{this};
  auto* timeLay = new QHBoxLayout{time};
  timeLay->setContentsMargins(0, 0, 0, 0);
  m_timeColumn = new QComboBox{this};
  m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
  // As wide as the dialog lets it, whatever the names of the columns
  m_timeColumn->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_timeColumn->setMinimumContentsLength(12);
  m_timeColumn->setToolTip(tr("The column of the rows' times; None: rows at a rate"));
  timeLay->addWidget(m_timeColumn, 1);
  m_timeUnit = new QComboBox{this};
  m_timeUnit->setObjectName(QStringLiteral("timeUnit"));
  m_timeUnit->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_timeUnit->setMinimumContentsLength(12);
  m_timeUnit->setToolTip(tr("Time unit"));
  for(int u = 0; u <= int(lastTimeUnit); u++)
    m_timeUnit->addItem(timeUnitName(TimeUnit(u)), u);
  m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(m_probe.suggested.timeUnit)));
  timeLay->addWidget(m_timeUnit, 1);
  m_dataForm->addRow(tr("Time column"), time);

  // What else ambiguous whole numbers may be: a real doubt, in the skin's
  // warning colour
  m_timeUnitHint = new QLabel{this};
  m_timeUnitHint->setObjectName(QStringLiteral("timeUnitHint"));
  m_timeUnitHint->setWordWrap(true);
  {
    QPalette pal = m_timeUnitHint->palette();
    pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
    m_timeUnitHint->setPalette(pal);
  }
  m_dataForm->addRow(QString{}, m_timeUnitHint);

  m_preview = new QTableWidget{this};
  m_preview->setObjectName(QStringLiteral("preview"));
  m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_preview->setSelectionMode(QAbstractItemView::NoSelection);
  m_preview->verticalHeader()->setDefaultSectionSize(
      m_preview->fontMetrics().height() + 4);
  dataLay->addWidget(m_preview, 1);

  m_summary = new QLabel{this};
  m_summary->setObjectName(QStringLiteral("summary"));
  m_summary->setWordWrap(true);
  dataLay->addWidget(m_summary);

  // What the drop makes of it: the settings, the columns, the result
  auto* import = new QGroupBox{tr("Import"), this};
  import->setObjectName(QStringLiteral("import"));
  auto* settings = new QHBoxLayout{import};
  lay->addWidget(import);
  m_form = new QFormLayout;
  m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  settings->addLayout(m_form, 3);

  // Always asked here, By time to start with: sorting reads the whole file,
  // File order is one choice away
  auto* order = new QWidget{this};
  auto* orderLay = new QHBoxLayout{order};
  orderLay->setContentsMargins(0, 0, 0, 0);
  m_order = new QComboBox{this};
  m_order->setObjectName(QStringLiteral("order"));
  m_order->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_order->setMinimumContentsLength(12);
  addRowOrders(*m_order);
  orderLay->addWidget(m_order, 1);
  m_reverse = new QCheckBox{this};
  setupReverseRows(*m_reverse);
  orderLay->addWidget(m_reverse);
  showRowOrder(m_probe.suggested.order, *m_order, *m_reverse);
  m_form->addRow(tr("Order"), order);
  // Over the memory budget: what By time means for playing it
  m_orderNote = new QLabel{this};
  m_orderNote->setObjectName(QStringLiteral("orderNote"));
  m_orderNote->setWordWrap(true);
  m_form->addRow(QString{}, m_orderNote);
  m_form->setRowVisible(m_orderNote, false);

  // Which rows: from a row to a row, all of them to start with
  m_rows = new RowRangeEdit{this};
  m_rows->setObjectName(QStringLiteral("rows"));
  m_form->addRow(tr("Rows"), m_rows);

  const auto withResult = [this](QWidget* field, QLabel*& result, const QString& name) {
    auto* row = new QWidget{this};
    auto* rowLay = new QHBoxLayout{row};
    rowLay->setContentsMargins(0, 0, 0, 0);
    rowLay->addWidget(field);
    result = new QLabel{this};
    result->setObjectName(name);
    result->setToolTip(tr("Duration in score"));
    rowLay->addWidget(result);
    rowLay->addStretch(1);
    return row;
  };

  // How long the rows last at a rate: rows per second of score; or, with
  // sample indices, the samples per second of the time column
  m_rate = new QDoubleSpinBox{this};
  m_rate->setObjectName(QStringLiteral("rate"));
  m_rate->setDecimals(3);
  m_rate->setRange(0.001, 1e9);
  m_rate->setValue(m_probe.suggested.rate > 0. ? m_probe.suggested.rate : 1.);
  m_rateRow = withResult(m_rate, m_rateResult, QStringLiteral("rateResult"));
  m_form->addRow(tr("Rate"), m_rateRow);

  // How long times last in score
  m_scale = new TimeScaleEdit{this};
  m_scale->setObjectName(QStringLiteral("scale"));
  m_scaleRow = withResult(m_scale, m_scaleResult, QStringLiteral("scaleResult"));
  m_form->addRow(tr("Scale"), m_scaleRow);

  // For every column of the process: slow data in Step sends a value only
  // when a row is due
  m_interpolation = new QComboBox{this};
  m_interpolation->setObjectName(QStringLiteral("interpolation"));
  addInterpolations(*m_interpolation);
  m_interpolation->setToolTip(tr("Every column, between rows. Also in the editor's Playback tab"));
  m_form->addRow(tr("Interpolation"), m_interpolation);
  if(m_presetScale)
  {
    m_scale->setValue(*m_presetScale);
    m_scaleChosen = true;
  }
  m_interpolation->setCurrentIndex(
      m_interpolation->findData(int(m_presetInterpolation)));

  auto* storage = new QWidget{this};
  auto* storageLay = new QHBoxLayout{storage};
  storageLay->setContentsMargins(0, 0, 0, 0);
  m_storage = new Segmented{{tr("Linked"), tr("Embedded")}, this};
  m_storage->setObjectName(QStringLiteral("storage"));
  m_storage->setCurrentIndex(embed ? 1 : 0);
  m_storage->button(0)->setToolTip(tr("Read from its file when the document opens"));
  m_storage->button(1)->setToolTip(tr("Copied into the document"));
  storageLay->addWidget(m_storage, 1);
  m_remember = new QCheckBox{tr("Make default"), this};
  m_remember->setObjectName(QStringLiteral("remember"));
  storageLay->addWidget(m_remember);
  m_form->addRow(tr("Storage"), storage);

  // A Dataset, or what Convert to automations makes of it, at once
  m_importAs = new Segmented{{tr("Dataset"), tr("Automations")}, this};
  m_importAs->setObjectName(QStringLiteral("importAs"));
  m_importAs->setCurrentIndex(0);
  m_importAs->button(0)->setToolTip(tr("A Dataset process that plays the file"));
  m_importAs->button(1)->setToolTip(
      tr("An automation per numeric column, as Convert to automations makes them"));
  m_importAs->onChanged = [this](int) { updateAccept(); };
  m_form->addRow(tr("Import as"), m_importAs);
  // Automations only: in a slot each, as Convert to automations and the
  // recorder put them, or drawn over each other in one
  m_slots = new Segmented{{tr("One each"), tr("All in one")}, this};
  m_slots->setObjectName(QStringLiteral("automationSlots"));
  m_slots->setCurrentIndex(0);
  m_slots->button(0)->setToolTip(tr("Each automation in a slot of its own"));
  m_slots->button(1)->setToolTip(tr("All the automations in one slot, over each other"));
  m_form->addRow(tr("Slots"), m_slots);
  m_form->setRowVisible(m_slots, false);

  // On the right: the result, its count of columns over the list of them
  auto* cols = new QVBoxLayout;
  settings->addLayout(cols, 2);
  {
    // What the drop makes: as the settings say it, live
    auto* result = new QWidget{this};
    result->setObjectName(QStringLiteral("result"));
    auto* resultForm = new QFormLayout{result};
    resultForm->setContentsMargins(0, 0, 0, 0);
    const auto value = [this](const QString& name) {
      auto* l = new QLabel{this};
      l->setObjectName(name);
      return l;
    };
    m_resultDuration = value(QStringLiteral("resultDuration"));
    m_resultBox = value(QStringLiteral("resultBox"));
    m_resultBox->setToolTip(tr("The longest box: the rows are stretched over it"));
    m_resultColumns = value(QStringLiteral("resultColumns"));
    m_resultRows = value(QStringLiteral("resultRows"));
    resultForm->addRow(tr("Duration"), m_resultDuration);
    resultForm->addRow(tr("Box"), m_resultBox);
    resultForm->setRowVisible(m_resultBox, false);
    m_resultForm = resultForm;
    resultForm->addRow(tr("Columns"), m_resultColumns);
    resultForm->addRow(tr("Rows"), m_resultRows);
    cols->addWidget(result);
  }
  m_columns = new QListWidget{this};
  m_columns->setObjectName(QStringLiteral("columns"));
  cols->addWidget(m_columns);
  m_groups = new QCheckBox{this};
  m_groups->setObjectName(QStringLiteral("groups"));
  m_groups->setChecked(false);
  m_groups->setToolTip(tr("Combine x y z, r g b... into one outlet"));
  cols->addWidget(m_groups);


  // What prevents Ok, and rows read anyway: real warnings only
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
      m_timeUnitHint->clear();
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
  m_rows->onEdited = [this](RowRange) { showSummary(); };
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
  if(m_hideImportAs)
    hideImportAs();
  // Built while the dialog shows: shown now, not at the next turn of the loop
  content->show();
  resize(900, 760);
  m_ready = true;
}

ImportDialog::~ImportDialog()
{
  // A read in flight stops: nobody wants its rows
  if(m_measuring)
    m_measuring->cancel.store(true, std::memory_order_relaxed);
}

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

bool ImportDialog::atRateMode() const
{
  return m_timeColumn->currentData().toInt() < 0
         || atRate(RowOrder(m_order->currentData().toInt()));
}

Recipe ImportDialog::spanKey(const Recipe& r)
{
  Recipe key = r;
  key.columns.clear();
  // Rows at a rate are counted, whatever the rate and the unit of a time
  // column that is not read as times
  const bool timed = key.timeColumn >= 0 && !atRate(key.order);
  if(!timed)
    key.timeUnit = TimeUnit::Seconds;
  if(key.timeColumn < 0)
    key.order = RowOrder::Sorted;
  if(!timed || key.timeUnit != TimeUnit::SampleIndex)
    key.rate = 1.;
  return key;
}

TimeScale ImportDialog::timeScale() const
{
  if(!m_scale)
    return m_presetScale.value_or(TimeScale{});
  // At a rate the rate says how long the rows last: the scale is 1:1
  if(atRateMode())
    return TimeScale{};
  return m_scale->value();
}

RowRange ImportDialog::rowRange() const
{
  return m_rows ? m_rows->value() : RowRange{};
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

namespace
{
//! "CSV", "Parquet": the format as the user knows it
QString formatName(const QString& format)
{
  if(format.size() <= 4)
    return format.toUpper();
  return format.left(1).toUpper() + format.mid(1);
}

//! Whether a date has seconds: then written to the second
bool hasSeconds(double seconds)
{
  return qint64(std::llround(seconds * 1e3)) % 60000 != 0;
}

//! A date, to the minute or to the second
QString dateText(double seconds, bool withSeconds)
{
  const auto d
      = QDateTime::fromMSecsSinceEpoch(qint64(std::llround(seconds * 1e3)), QTimeZone::utc());
  return d.toString(withSeconds ? QStringLiteral("yyyy-MM-dd hh:mm:ss")
                                : QStringLiteral("yyyy-MM-dd hh:mm"));
}

//! How often rows come: "1 row every 1 h", "16384 rows/s"
QString intervalText(double s)
{
  if(!(s > 0.))
    return {};
  if(s < 1.)
    return QObject::tr("%1 rows/s").arg(QString::number(1. / s, 'g', 6));
  const auto whole = [&](double unit, const QString& name) -> QString {
    const double n = s / unit;
    if(n >= 1. && std::abs(n - std::round(n)) < 1e-6 * n)
      return QStringLiteral("%1 %2").arg(QString::number(std::round(n), 'g', 10), name);
    return {};
  };
  QString t;
  for(auto [unit, name] :
      {std::pair{86400., QObject::tr("d")}, std::pair{3600., QObject::tr("h")},
       std::pair{60., QObject::tr("min")}, std::pair{1., QObject::tr("s")}})
    if(t = whole(unit, name); !t.isEmpty())
      break;
  if(t.isEmpty())
    t = durationText(s);
  return QObject::tr("1 row every %1").arg(t);
}

//! The median of the differences of sorted times, in seconds
std::optional<double> medianStep(std::vector<double> t)
{
  if(t.size() < 2)
    return std::nullopt;
  std::sort(t.begin(), t.end());
  std::vector<double> d;
  d.reserve(t.size() - 1);
  for(std::size_t i = 1; i < t.size(); i++)
    d.push_back(t[i] - t[i - 1]);
  auto mid = d.begin() + d.size() / 2;
  std::nth_element(d.begin(), mid, d.end());
  if(!(*mid > 0.))
    return std::nullopt;
  return *mid;
}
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
  // Read at a rate, the time column is one of the table
  s.columns += r.timeColumn >= 0 && atRate(r.order);
  const Recipe key = spanKey(r);
  // Read on a worker for these settings: the rows and times are exact
  const bool read = m_spanFor == key && !m_spanning;
  const Table* measured = read && m_measured ? m_measured.get() : nullptr;

  // The rows: all of them read, or in the preview of a small file; else,
  // for text, from the bytes of the rows of the preview
  const qint64 bytes = QFileInfo{m_path}.size();
  const int64_t n = std::ssize(m_probe.preview);
  if(measured)
  {
    s.rows = measured->rows;
  }
  else if(m_probe.rows >= n)
  {
    s.rows = m_probe.rows;
  }
  else if(n < probeRows && bytes < probeBytes)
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
  const bool timed = !atRateMode();
  // Times extrapolated from the preview rather than read from the file
  bool timesEstimated = false;
  if(timed)
  {
    if(measured && measured->rows > 0 && measured->time.size() > 0)
    {
      const auto t = measured->time.get();
      const auto [lo, hi] = std::minmax_element(t.begin(), t.end());
      s.first = double(*lo) * 1e-9;
      s.last = double(*hi) * 1e-9;
      if(const int64_t i = Playback::medianInterval(Rows{*measured}, 0, measured->rows - 1);
         i > 0)
        s.interval = double(i) * 1e-9;
    }
    else
    {
      std::optional<double> p0, p1, lo, hi;
      std::vector<double> times;
      times.reserve(m_probe.preview.size());
      const auto timeType = r.timeColumn >= 0 && r.timeColumn < std::ssize(m_probe.types)
                                ? m_probe.types[r.timeColumn]
                                : ossia::val_type::STRING;
      for(const auto& row : m_probe.preview)
        if(r.timeColumn < std::ssize(row))
          if(auto t = parseTime(previewCell(row[r.timeColumn], timeType), fmt))
          {
            const double v = double(*t) * 1e-9;
            times.push_back(v);
            if(!p0)
              p0 = v;
            p1 = v;
            lo = lo ? std::min(*lo, v) : v;
            hi = hi ? std::max(*hi, v) : v;
          }
      s.interval = medianStep(std::move(times));
      if(lo)
      {
        // From the earliest time of the preview: the rows may be written
        // newest first, or in no order, and a longer file not read here has
        // others: an estimate
        // unless the file says how long it lasts and how many rows it has
        const bool known = m_probe.rows >= 0 && read && m_span && *m_span >= 0;
        timesEstimated = !known && (s.rows > n || s.estimated);
        s.first = *lo;
        if(read && m_span && *m_span >= 0)
          s.last = *lo + double(*m_span) * 1e-9;
        else if(s.rows > n && n > 1)
          s.last = *lo + std::abs(*p1 - *p0) / double(n - 1) * double(s.rows - 1);
        else
          s.last = *hi;
      }
    }
  }
  else if(s.rows > 0 && r.rate > 0.)
  {
    s.first = 0.;
    s.last = double(s.rows - 1) / r.rate;
    timesEstimated = s.estimated;
  }

  // The facts of the data
  QStringList facts;
  facts << formatName(m_reader.format());
  const int fileColumns = int(m_probe.names.size());
  facts << (fileColumns == 1 ? tr("1 column") : tr("%1 columns").arg(fileColumns));
  if(s.rows >= 0)
  {
    const QString rows = QLocale{}.toString(qint64(s.rows));
    facts << (s.estimated ? tr("about %1 rows").arg(rows)
                          : s.rows == 1 ? tr("1 row") : tr("%1 rows").arg(rows));
  }
  if(timed && s.first && s.last)
  {
    const double d = *s.last - *s.first;
    const bool secs = hasSeconds(*s.first) || hasSeconds(*s.last);
    QString t = isAbsolute(r.timeUnit)
                    ? tr("%1 to %2").arg(dateText(*s.first, secs), dateText(*s.last, secs))
                    : tr("%1 to %2 s").arg(summarySeconds(*s.first), summarySeconds(*s.last));
    t += QStringLiteral(" (%1)").arg(durationText(d));
    if(timesEstimated)
      t = tr("about %1").arg(t);
    facts << t;
    if(r.timeUnit == TimeUnit::SampleIndex)
      facts << tr("%1 samples/s").arg(r.rate);
    else if(s.interval)
      facts << intervalText(*s.interval);
  }
  s.text = facts.join(QStringLiteral(" · "));

  // The rows imported: those of the range
  const RowRange range = rowRange();
  bool spanEstimated = timesEstimated;
  if(measured)
  {
    Rows rows{*measured};
    rows.rate = r.rate;
    const auto span = Playback::computeSpan(rows, range);
    s.importedRows = span.empty() ? 0 : span.last - span.first + 1;
    if(!span.empty() && (timed ? !rows.time.empty() : true))
    {
      s.spanNs = span.dataNs;
      s.firstNs = timed ? rows.time[span.first] : 0;
    }
  }
  else if(s.rows >= 0)
  {
    const int64_t first = std::clamp<int64_t>(range.first, 0, std::max<int64_t>(0, s.rows - 1));
    const int64_t last = (range.last < 0 || range.last >= s.rows) ? s.rows - 1 : range.last;
    s.importedRows = std::max<int64_t>(0, last - first + 1);
    // Rows up to the end of an estimated count are estimated
    s.importedEstimated = s.estimated && last >= n;
    if(s.first && s.last)
    {
      const double whole = *s.last - *s.first;
      if(range == RowRange{})
      {
        s.spanNs = std::llround(whole * 1e9);
        s.firstNs = std::llround(*s.first * 1e9);
      }
      else if(!timed)
      {
        s.spanNs = std::llround(double(std::max<int64_t>(0, s.importedRows - 1)) / r.rate * 1e9);
        s.firstNs = 0;
        spanEstimated = s.importedEstimated;
      }
      else if(s.rows > 1)
      {
        // The times of the rows of the range are not read: in proportion
        s.spanNs = std::llround(
            whole * double(std::max<int64_t>(0, s.importedRows - 1)) / double(s.rows - 1)
            * 1e9);
        s.firstNs = std::llround(
            (*s.first + whole * double(first) / double(s.rows - 1)) * 1e9);
        spanEstimated = true;
      }
    }
  }
  else if(timed && range == RowRange{} && read && m_span && *m_span >= 0 && s.first)
  {
    // Rows not counted, as in a large Parquet file, but the times known: all
    // the rows, over the span the reader gives, which the drop's box lasts
    s.spanNs = *m_span;
    s.firstNs = std::llround(*s.first * 1e9);
  }

  // What they last in score: at the scale, or at the rate
  // One row lasts no time: the box gets its default length
  if(s.spanNs && *s.spanNs > 0)
  {
    s.secondsEstimated = spanEstimated;
    // The span the drop reads (Reader::timeSpan), when it is not read yet
    if(timed && !read && !s.estimated)
      s.secondsEstimated = true;
    const TimeScale scale = timeScale();
    // On the calendar: from the first date, each month or year of it
    const Calendar cal = calendarOf(scale, timed && isAbsolute(r.timeUnit));
    s.seconds = (cal == Calendar::None)
                    ? double(*s.spanNs) * 1e-9 * scale.ratio()
                    : scoreDuration(s.firstNs.value_or(0), *s.spanNs, cal, scale).impl
                          / ossia::flicks_per_second<double>;
    s.warning = s.importedRows > 1 && (*s.seconds < 1. || *s.seconds > 3600.);
    if(s.warning)
      s.warningText = timed && r.timeUnit != TimeUnit::SampleIndex
                          ? tr("Under a second or over an hour: check the time unit "
                               "and the scale")
                          : tr("Under a second or over an hour: check the rate");
  }
  if(s.seconds)
  {
    s.durationText = s.secondsEstimated ? tr("about %1").arg(durationText(*s.seconds))
                                        : durationText(*s.seconds);
    // Past the longest box (about 13 years) the box stops there, the rows
    // stretched over it: said
    const double longest = scoreDuration(int64_t(1) << 62, TimeScale{}).impl
                           / ossia::flicks_per_second<double>;
    if(*s.seconds > longest)
    {
      s.boxCapped = true;
      s.boxText = durationText(longest);
    }
  }
  else
    s.durationText = tr("Default length");
  return s;
}

std::optional<int64_t> ImportDialog::firstTime() const
{
  const auto s = summary();
  if(atRateMode())
    return std::nullopt;
  return s.firstNs;
}

std::optional<int64_t> ImportDialog::importedSpan() const
{
  return summary().spanNs;
}

void ImportDialog::requestSpan(const Recipe& r)
{
  const Recipe key = spanKey(r);
  if(m_spanFor == key)
    return;
  m_spanFor = key;
  m_span.reset();
  m_spanError.clear();
  m_estimate.reset();
  m_measured.reset();
  // The rows of other settings are not wanted any more
  if(m_measuring)
    m_measuring->cancel.store(true, std::memory_order_relaxed);
  // One read at a time: the settings asked meanwhile are read when it returns
  if(m_spanning)
    return;
  m_spanning = true;
  // The rows and times are read when the memory budget holds the file
  int64_t limit = maxMeasuredBytes;
  if(auto set = score::AppContext().findSettings<Settings::Model>())
    limit = std::min(limit, set->memoryBudgetBytes());
  struct Job
  {
    QPointer<ImportDialog> self;
    const Reader* reader{};
    QString path;
    Recipe recipe;
    int columns{};
    int64_t limit{};
    std::shared_ptr<Progress> progress;
  };
  m_measuring = std::make_shared<Progress>();
  auto job = std::make_shared<Job>(Job{
      this, &m_reader, m_path, key, int(m_probe.names.size()), limit, m_measuring});
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    const Recipe& k = job->recipe;
    const bool timed = k.timeColumn >= 0 && !atRate(k.order);
    std::optional<int64_t> span;
    int64_t estimate{};
    TablePtr table;
    QString error;
    readerJob.run(error, [&] {
      span = timed ? job->reader->timeSpan(job->path, k) : std::nullopt;
      estimate = job->reader->memoryEstimate(job->path, readRecipe(k));
      if(estimate <= job->limit && !job->progress->cancelled())
      {
        // The time column and one other: the rows and their times
        Recipe one = k;
        for(int c = 0; c < job->columns; c++)
          if(c != one.timeColumn)
          {
            one.columns = {c};
            break;
          }
        table = job->reader->read(job->path, readRecipe(one), *job->progress, error);
      }
    });
    reply.post([job, span, estimate, error, table = std::move(table)]() mutable {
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
      self->m_spanError = table ? QString{} : error;
      self->m_measured = std::move(table);
      self->updateSummary();
      self->updateAccept();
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

  m_resultDuration->setText(s.durationText);
  // Past the longest box, its length under it
  m_resultBox->setText(s.boxText);
  m_resultForm->setRowVisible(m_resultBox, s.boxCapped);
  m_resultColumns->setText(QString::number(s.columns));
  // The rows to choose from: those of the file
  m_rows->setRows(s.rows, s.estimated);
  if(s.importedRows < 0)
    m_resultRows->setText(tr("Not known"));
  else
  {
    const QString rows = QLocale{}.toString(qint64(s.importedRows));
    m_resultRows->setText(s.importedEstimated ? tr("about %1").arg(rows) : rows);
  }
  // An unlikely duration in the skin's warning colour, what to check in its
  // tooltip
  for(auto* l : {m_resultDuration, m_scaleResult, m_rateResult})
  {
    QPalette pal = palette();
    if(s.warning)
      pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
    l->setPalette(pal);
  }
  for(auto* l : {m_scaleResult, m_rateResult})
  {
    l->setText(s.durationText);
    l->setToolTip(
        (s.warning ? s.warningText : tr("Duration in score"))
        + (s.boxCapped ? QStringLiteral("; ") + tr("box %1").arg(s.boxText) : QString{}));
  }
  m_resultDuration->setToolTip(
      s.warning ? s.warningText
      : s.seconds
          ? QString{}
          : tr("The rows are not known before the import: the box gets the default "
               "length"));

  QStringList warnings;
  // Ok disabled: always said
  if(const QString why = whyNotAccepted(); !why.isEmpty())
    warnings << why;
  // Read anyway, and said: in the rows of the preview
  if(const QString bad = malformedText(m_probe.malformed); !bad.isEmpty())
    warnings << bad;
  m_warning->setText(warnings.join(QChar('\n')));
  m_warning->setToolTip(
      m_probeError.isEmpty() ? QString{} : tr("Preview shows the previous settings"));
  m_warning->setVisible(!warnings.isEmpty());
  updateOrderNote();
  updateImportAs();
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
  {
    m_orderNote->setText(tr("Over the memory budget (%1): played from disk if already "
                            "in time order")
                             .arg(QLocale{}.formattedDataSize(budget)));
    m_orderNote->setToolTip(
        tr("By time refuses a file whose rows are not in time order: play it in File "
           "order, or load it whole from the editor. File order always plays from disk."));
  }
  m_form->setRowVisible(m_orderNote, show);
}

void ImportDialog::presetScaleUnits(const Summary& s)
{
  if(m_scaleChosen || atRateMode() || !s.first || !s.last)
    return;
  // 1:1 in the unit the data is counted in: "1 day of data in 1 day", one
  // choice away from "in 1 minute"
  const auto u = naturalScaleUnit(int64_t((*s.last - *s.first) * 1e9));
  m_scale->setValue({1, u, 1, u});
}

bool ImportDialog::importAsAutomations() const
{
  return m_importAs && m_importAs->currentIndex() == 1;
}

void ImportDialog::hideImportAs()
{
  m_hideImportAs = true;
  if(!m_importAs)
    return;
  m_importAs->setCurrentIndex(0);
  m_form->setRowVisible(m_importAs, false);
  updateImportAs();
}

AutomationSlots ImportDialog::automationSlots() const
{
  return m_slots && m_slots->currentIndex() == 1 ? AutomationSlots::One
                                                 : AutomationSlots::Each;
}

void ImportDialog::updateImportAs()
{
  // Automations are made of the table read at the drop: within the memory
  // budget only
  int64_t budget = std::numeric_limits<int64_t>::max();
  if(auto set = score::AppContext().findSettings<Settings::Model>())
    budget = set->memoryBudgetBytes();
  const bool tooLarge = m_estimate && *m_estimate > budget;
  m_importAs->setItemEnabled(1, !tooLarge);
  m_importAs->button(1)->setToolTip(
      tooLarge ? tr("Over the memory budget: played from disk, not converted")
               : tr("An automation per numeric column, as Convert to automations makes "
                    "them"));
  if(tooLarge && m_importAs->currentIndex() == 1)
    m_importAs->setCurrentIndex(0);
  // A Dataset's settings only for a Dataset
  const bool automations = importAsAutomations();
  m_form->setRowVisible(m_storage->parentWidget(), !automations && !m_hideStorage);
  m_form->setRowVisible(m_slots, automations);
  m_groups->setEnabled(!automations);
  // An automation has no cubic segment: lines from row to row
  if(auto* items = qobject_cast<QStandardItemModel*>(m_interpolation->model()))
    if(auto* cubic = items->item(m_interpolation->findData(int(Interpolation::Cubic))))
    {
      cubic->setEnabled(!automations);
      cubic->setToolTip(
          automations ? tr("Automations go in straight lines from row to row") : cubicTip());
    }
  if(automations && interpolation() == Interpolation::Cubic)
    m_interpolation->setCurrentIndex(m_interpolation->findData(int(Interpolation::Linear)));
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
  m_form->setRowVisible(m_storage->parentWidget(), false);
}

void ImportDialog::hideRemember()
{
  m_hideRemember = true;
  if(!m_remember)
    return;
  m_remember->setChecked(false);
  m_remember->hide();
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
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    std::optional<Probe> p;
    readerJob.run(error, [&] { p = job->reader->reprobe(job->path, job->hint, error); });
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
    const auto type
        = tc < std::ssize(m_probe.types) ? m_probe.types[tc] : ossia::val_type::NONE;
    std::vector<std::string> cells;
    cells.reserve(m_probe.preview.size());
    for(const auto& row : m_probe.preview)
      if(tc < std::ssize(row))
        cells.push_back(previewCell(row[tc], type));
    // Cells the file wrote as text: "1749" there is a year
    const bool text = type == ossia::val_type::STRING;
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
  const bool rated = tc < 0 || byRow;
  m_timeUnit->setVisible(tc >= 0 && !byRow);
  m_dataForm->setRowVisible(
      m_timeUnitHint, tc >= 0 && !byRow && !m_timeUnitHint->text().isEmpty());
  m_form->setRowVisible(m_order->parentWidget(), tc >= 0);
  // One control for how long the rows last: the rate at a rate, else the
  // scale; sample indices also need their rate
  m_form->setRowVisible(m_rateRow, rated || samples);
  m_rateResult->setVisible(rated);
  m_form->setRowVisible(m_scaleRow, !rated);
  m_scale->setCalendarAvailable(timesAreDates(recipe()));
  m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
  m_rate->setToolTip(
      samples ? tr("Samples per second of the time column")
              : tr("Rows per second in score: how long the rows last"));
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
      if(c < std::ssize(row) && parseNumber(previewCell(row[c], type), v, integral))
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
  // As the Source tab says it; what it groups in the tooltip, whatever its
  // length: the dialog stays as wide
  m_groups->setText(tr("Group by name"));
  m_groups->setToolTip(tr("Group %1").arg(text.join(QStringLiteral(", "))));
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
  // Read at a rate, the time column is one of the table: numbers or dates
  bool any = false, numeric = r.timeColumn >= 0 && atRate(r.order)
                              && r.timeUnit != TimeUnit::Iso8601;
  for(int i = 0; i < m_columns->count(); i++)
  {
    auto* item = m_columns->item(i);
    if(item->flags().testFlag(Qt::ItemIsEnabled) && item->checkState() == Qt::Checked)
    {
      any = true;
      const auto type = i < std::ssize(m_probe.types) ? m_probe.types[i] : ossia::val_type::NONE;
      numeric = numeric || type != ossia::val_type::STRING;
    }
  }
  if(any)
  {
    // Read on a worker with these settings: what the import would say
    if(!m_spanning && !m_spanError.isEmpty() && m_spanFor == spanKey(r))
      return m_spanError;
    if(importAsAutomations() && !numeric)
      return tr("No column of numbers checked: automations are made of numbers");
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
