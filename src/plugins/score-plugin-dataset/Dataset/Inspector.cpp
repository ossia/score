#include "Inspector.hpp"

#include <Process/OfflineAction/OfflineAction.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/FilePath.hpp>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/ImportDialog.hpp>

#include <algorithm>

namespace Dataset
{
namespace
{
void setItemEnabled(QComboBox& c, int index, bool enabled)
{
  if(auto* m = qobject_cast<QStandardItemModel*>(c.model()))
    if(auto* item = m->item(index))
      item->setEnabled(enabled);
}

const Reader* readerFor(const ProcessModel& p, const QString& path)
{
  const auto& readers = score::AppContext().interfaces<ReaderList>();
  const Reader* r
      = p.recipe().format.isEmpty() ? nullptr : readers.forFormat(p.recipe().format);
  return r ? r : readers.forPath(path);
}
}

InspectorWidget::InspectorWidget(
    const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent)
    : InspectorWidgetDelegate_T{proc, parent}
    , m_ctx{ctx}
    , m_disp{ctx.commandStack}
{
  auto* lay = new QFormLayout{this};

  // File
  {
    auto* row = new QHBoxLayout;
    m_source = new QLineEdit{this};
    m_source->setObjectName(QStringLiteral("source"));
    m_browse = new QPushButton{tr("Browse…"), this};
    m_browse->setObjectName(QStringLiteral("browse"));
    m_reload = new QPushButton{tr("Reload"), this};
    m_reload->setObjectName(QStringLiteral("reload"));
    m_reload->setToolTip(tr("Read the file again"));
    row->addWidget(m_source, 1);
    row->addWidget(m_browse);
    row->addWidget(m_reload);
    lay->addRow(tr("File"), row);

    connect(m_source, &QLineEdit::editingFinished, this, [this] {
      const QString s = m_source->text().trimmed();
      if(s != process().source())
        m_disp.submit(new SetSource{process(), s});
    });
    connect(m_browse, &QPushButton::clicked, this, [this] {
      QStringList patterns;
      for(const auto& r : m_ctx.app.interfaces<ReaderList>())
        for(const auto& ext : r.extensions())
          patterns.push_back(QStringLiteral("*.") + ext);
      patterns.sort();
      const QString file = QFileDialog::getOpenFileName(
          this, tr("Data file"), score::pickerStartFolder(process().source(), m_ctx),
          tr("Data files (%1)").arg(patterns.join(' ')));
      if(!file.isEmpty())
        setFile(file);
    });
    connect(m_reload, &QPushButton::clicked, this, [this] {
      const_cast<ProcessModel&>(process()).reload();
    });
  }

  m_storage = new QComboBox{this};
  m_storage->setObjectName(QStringLiteral("storage"));
  m_storage->addItem(tr("Reference the file"));
  m_storage->addItem(tr("Embedded in the document"));
  lay->addRow(tr("Storage"), m_storage);
  connect(m_storage, &QComboBox::currentIndexChanged, this, [this](int i) {
    const auto s = i == 1 ? StorageMode::Embedded : StorageMode::Reference;
    if(s != process().storage())
      m_disp.submit(new SetStorage{process(), s});
  });

  m_timing = new QComboBox{this};
  m_timing->setObjectName(QStringLiteral("timing"));
  m_timing->addItem(tr("Stretched over the process"));
  m_timing->addItem(tr("At the times of the data"));
  lay->addRow(tr("Timing"), m_timing);
  connect(m_timing, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(Timing(i) != process().timing())
      m_disp.submit(new SetTiming{process(), Timing(i)});
  });

  m_timeColumn = new QComboBox{this};
  m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
  lay->addRow(tr("Time column"), m_timeColumn);
  connect(m_timeColumn, &QComboBox::currentIndexChanged, this, [this] {
    const int tc = m_timeColumn->currentData().toInt();
    Recipe r = process().recipe();
    if(tc == r.timeColumn)
      return;
    r.timeColumn = tc;
    std::erase(r.columns, tc);
    if(tc >= 0 && tc < std::ssize(m_fileColumns))
    {
      std::vector<std::string> cells;
      cells.reserve(m_preview.size());
      for(const auto& row : m_preview)
        if(tc < std::ssize(row))
          cells.push_back(row[tc]);
      r.timeUnit = suggestTimeUnit(m_fileColumns[tc], cells);
    }
    submitRecipe(std::move(r));
  });

  m_timeUnit = new QComboBox{this};
  m_timeUnit->setObjectName(QStringLiteral("timeUnit"));
  for(int u = 0; u <= int(lastTimeUnit); u++)
    m_timeUnit->addItem(timeUnitName(TimeUnit(u)), u);
  lay->addRow(tr("Time unit"), m_timeUnit);
  connect(m_timeUnit, &QComboBox::currentIndexChanged, this, [this] {
    Recipe r = process().recipe();
    const auto u = TimeUnit(m_timeUnit->currentData().toInt());
    if(u == r.timeUnit)
      return;
    r.timeUnit = u;
    submitRecipe(std::move(r));
  });

  m_rate = new QDoubleSpinBox{this};
  m_rate->setObjectName(QStringLiteral("rate"));
  m_rate->setDecimals(3);
  m_rate->setRange(0.001, 1e9);
  m_rate->setSuffix(tr(" rows/s"));
  lay->addRow(tr("Rate"), m_rate);
  connect(m_rate, &QDoubleSpinBox::editingFinished, this, [this] {
    Recipe r = process().recipe();
    if(m_rate->value() == r.rate)
      return;
    r.rate = m_rate->value();
    submitRecipe(std::move(r));
  });

  m_interpolation = new QComboBox{this};
  m_interpolation->setObjectName(QStringLiteral("interpolation"));
  m_interpolation->addItems({tr("Step"), tr("Linear"), tr("Cubic")});
  lay->addRow(tr("Interpolation"), m_interpolation);
  connect(m_interpolation, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(Interpolation(i) != process().interpolation())
      m_disp.submit(new SetInterpolation{process(), Interpolation(i)});
  });

  m_missing = new QComboBox{this};
  m_missing->setObjectName(QStringLiteral("missing"));
  m_missing->addItems(
      {tr("Hold the last value"), tr("Interpolate"), tr("Skip"), tr("Skip and flag")});
  m_missing->setToolTip(tr("What a missing cell plays. Flag adds a Flags outlet."));
  lay->addRow(tr("Missing values"), m_missing);
  connect(m_missing, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(MissingPolicy(i) != process().missing())
      m_disp.submit(new SetMissing{process(), MissingPolicy(i), m_ctx});
  });

  m_rowOutput = new QComboBox{this};
  m_rowOutput->setObjectName(QStringLiteral("rowOutput"));
  m_rowOutput->addItems({tr("None"), tr("List"), tr("Map")});
  m_rowOutput->setToolTip(tr("An outlet with the whole row"));
  lay->addRow(tr("Row outlet"), m_rowOutput);
  connect(m_rowOutput, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(RowOutput(i) != process().rowOutput())
      m_disp.submit(new SetRowOutput{process(), RowOutput(i), m_ctx});
  });

  m_maxEvents = new QSpinBox{this};
  m_maxEvents->setObjectName(QStringLiteral("maxEvents"));
  m_maxEvents->setRange(0, 1 << 20);
  m_maxEvents->setSpecialValueText(tr("One per sample"));
  m_maxEvents->setToolTip(tr("At most this many rows per column in a buffer"));
  lay->addRow(tr("Max events per tick"), m_maxEvents);
  connect(m_maxEvents, &QSpinBox::editingFinished, this, [this] {
    if(m_maxEvents->value() != process().maxEventsPerTick())
      m_disp.submit(new SetMaxEventsPerTick{process(), m_maxEvents->value()});
  });

  m_streamInfo = new QLabel{this};
  m_streamInfo->setObjectName(QStringLiteral("streamInfo"));
  m_streamInfo->setWordWrap(true);
  m_streamInfo->setToolTip(
      tr("Larger than the memory budget (Settings > Data): played from the file, a "
         "part at a time. Rows that were not read in time when they played are "
         "missed: their outlets keep their last value."));
  lay->addRow(m_streamInfo);
  con(proc, &ProcessModel::streamMissesChanged, this, [this] { updateStorage(); });

  m_columns = new QListWidget{this};
  m_columns->setObjectName(QStringLiteral("columns"));
  lay->addRow(tr("Columns"), m_columns);
  connect(m_columns, &QListWidget::itemChanged, this, [this] { submitColumns(); });

  m_editor = new QPushButton{tr("Open editor"), this};
  m_editor->setObjectName(QStringLiteral("editor"));
  m_editor->setToolTip(tr("The rows and their statistics, a filter, the rows played"));
  lay->addRow(m_editor);
  connect(m_editor, &QPushButton::clicked, this, [this] {
    Process::setupExternalUI(const_cast<ProcessModel&>(process()), m_ctx, true);
  });

  m_convert = new QPushButton{tr("Convert to automations"), this};
  m_convert->setObjectName(QStringLiteral("convert"));
  m_convert->setToolTip(
      tr("An automation per numeric column with an outlet, one per float of a vector"));
  lay->addRow(m_convert);
  connect(m_convert, &QPushButton::clicked, this, [this] {
    // The action of the process's menu, as the plug-ins registered it
    auto& actions = m_ctx.app.interfaces<Process::OfflineActionList>();
    if(auto* act = actions.get(ConvertToAutomations::static_concreteKey()))
      act->apply(const_cast<ProcessModel&>(process()), m_ctx);
  });

  con(proc, &ProcessModel::sourceChanged, this, [this] {
    updateSource();
    probeFileColumns();
    updateRecipe();
  });
  con(proc, &ProcessModel::storageChanged, this, [this] {
    updateStorage();
    updateRecipe();
  });
  con(proc, &ProcessModel::statusChanged, this, [this] { updateStorage(); });
  con(proc, &ProcessModel::recipeChanged, this, [this] {
    probeFileColumns();
    updateRecipe();
  });
  con(proc, &ProcessModel::tableChanged, this, [this] {
    // The file may have changed under the same recipe
    probeFileColumns();
    updateRecipe();
    updateStorage();
    updateColumns();
  });
  con(proc, &ProcessModel::selectedColumnsChanged, this, [this] { updateColumns(); });
  con(proc, &ProcessModel::timingChanged, this, [this] {
    const QSignalBlocker b{m_timing};
    m_timing->setCurrentIndex(int(process().timing()));
  });
  con(proc, &ProcessModel::interpolationChanged, this, [this] {
    const QSignalBlocker b{m_interpolation};
    m_interpolation->setCurrentIndex(int(process().interpolation()));
  });
  con(proc, &ProcessModel::missingChanged, this, [this] {
    const QSignalBlocker b{m_missing};
    m_missing->setCurrentIndex(int(process().missing()));
  });
  con(proc, &ProcessModel::rowOutputChanged, this, [this] {
    const QSignalBlocker b{m_rowOutput};
    m_rowOutput->setCurrentIndex(int(process().rowOutput()));
  });
  con(proc, &ProcessModel::maxEventsPerTickChanged, this, [this] {
    const QSignalBlocker b{m_maxEvents};
    m_maxEvents->setValue(process().maxEventsPerTick());
  });

  {
    const QSignalBlocker b1{m_timing}, b2{m_interpolation}, b3{m_missing},
        b4{m_rowOutput}, b5{m_maxEvents};
    m_timing->setCurrentIndex(int(proc.timing()));
    m_interpolation->setCurrentIndex(int(proc.interpolation()));
    m_missing->setCurrentIndex(int(proc.missing()));
    m_rowOutput->setCurrentIndex(int(proc.rowOutput()));
    m_maxEvents->setValue(proc.maxEventsPerTick());
  }
  updateSource();
  probeFileColumns();
  updateStorage();
  updateRecipe();
  updateColumns();
}

InspectorWidget::~InspectorWidget() = default;

void InspectorWidget::setFile(const QString& path)
{
  const QString source = score::relativizeFilePath(path, m_ctx);
  if(source == process().source())
    return;

  const auto& readers = m_ctx.app.interfaces<ReaderList>();
  Recipe r;
  if(auto* reader = readers.forPath(path))
  {
    QString error;
    // The settings in place still hold for a file of the same columns, read
    // the same way; for any other, those its probe suggests
    const Recipe& old = process().recipe();
    std::optional<Probe> same;
    if(old.format == reader->format() && !m_fileColumns.empty())
      same = reader->reprobe(path, old, error);
    if(same && same->names == m_fileColumns)
      r = old;
    else if(auto p = reader->probe(path, error))
      r = p->suggested;
    else
      r.format = reader->format();
  }

  MacroCommandDispatcher<ChangeFile> disp{m_ctx.commandStack};
  disp.submit(new SetRecipe{process(), r});
  // Already embedded: the file is the one to reference
  if(process().storage() == StorageMode::Embedded)
    disp.submit(new SetStorage{process(), StorageMode::Reference});
  disp.submit(new SetSource{process(), source});
  disp.commit();
}

void InspectorWidget::updateSource()
{
  m_source->setText(process().source());
}

void InspectorWidget::updateStorage()
{
  const auto& p = process();
  const bool embedded = p.storage() == StorageMode::Embedded;
  const QSignalBlocker b{m_storage};
  m_storage->setCurrentIndex(embedded ? 1 : 0);
  // Referencing needs a file; embedding, a table to keep
  setItemEnabled(*m_storage, 0, embedded ? !p.source().isEmpty() : true);
  // A streamed table is too large to be kept in the document
  setItemEnabled(*m_storage, 1, embedded ? true : bool(p.table()) && !p.stream());
  m_reload->setEnabled(!embedded && !p.source().isEmpty());
  const QString refused = cannotConvert(p);
  m_convert->setEnabled(bool(p.table()) && refused.isEmpty());
  m_convert->setToolTip(
      refused.isEmpty()
          ? tr("An automation per numeric column with an outlet, one per float of a "
               "vector")
          : refused);

  if(const auto& s = p.stream())
  {
    QString text = tr("Streamed: %n row(s) played from the file", nullptr,
                      int(std::min<int64_t>(s->schema.rows, INT32_MAX)));
    if(p.streamMisses() > 0)
      text += tr(", %1 missed").arg(p.streamMisses());
    m_streamInfo->setText(text);
    m_streamInfo->setVisible(true);
  }
  else
  {
    m_streamInfo->clear();
    m_streamInfo->setVisible(false);
  }
}

void InspectorWidget::probeFileColumns()
{
  m_fileColumns.clear();
  m_preview.clear();
  const auto& p = process();
  if(p.storage() != StorageMode::Reference || p.source().isEmpty())
    return;
  const QString path = score::locateFilePath(p.source(), m_ctx);
  if(auto* reader = readerFor(p, path))
  {
    QString error;
    if(auto probe = reader->reprobe(path, p.recipe(), error))
    {
      m_fileColumns = std::move(probe->names);
      m_preview = std::move(probe->preview);
    }
  }
}

void InspectorWidget::updateRecipe()
{
  const auto& p = process();
  const auto& r = p.recipe();
  // The recipe reads the file: an embedded table is not read again
  const bool editable = p.storage() == StorageMode::Reference && !p.source().isEmpty();

  {
    const QSignalBlocker b{m_timeColumn};
    m_timeColumn->clear();
    m_timeColumn->addItem(tr("None"), -1);
    for(std::size_t i = 0; i < m_fileColumns.size(); i++)
      m_timeColumn->addItem(QString::fromStdString(m_fileColumns[i]), int(i));
    int idx = m_timeColumn->findData(r.timeColumn);
    if(idx < 0)
    {
      m_timeColumn->addItem(tr("Column %1").arg(r.timeColumn + 1), r.timeColumn);
      idx = m_timeColumn->count() - 1;
    }
    m_timeColumn->setCurrentIndex(idx);
    m_timeColumn->setEnabled(editable && !m_fileColumns.empty());
  }
  {
    const QSignalBlocker b{m_timeUnit};
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(r.timeUnit)));
    m_timeUnit->setEnabled(editable && r.timeColumn >= 0);
  }
  {
    const QSignalBlocker b{m_rate};
    // Without a time column, the rows; with sample indices, the samples
    const bool samples = r.timeColumn >= 0 && r.timeUnit == TimeUnit::SampleIndex;
    m_rate->setValue(r.rate);
    m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
    m_rate->setEnabled(editable && (r.timeColumn < 0 || samples));
  }
}

void InspectorWidget::updateColumns()
{
  const QSignalBlocker b{m_columns};
  m_columns->clear();
  const auto& t = process().table();
  if(!t)
    return;
  const auto out = process().outputColumns();
  for(std::size_t i = 0; i < t->columns.size(); i++)
  {
    const auto& c = t->columns[i];
    QString label = QString::fromStdString(c.name);
    if(!c.unit.empty())
      label += QStringLiteral(" (%1)").arg(QString::fromStdString(c.unit));
    auto* item = new QListWidgetItem{label, m_columns};
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    item->setCheckState(
        std::find(out.begin(), out.end(), int(i)) != out.end() ? Qt::Checked
                                                               : Qt::Unchecked);
  }
}

void InspectorWidget::submitRecipe(Recipe r)
{
  if(r == process().recipe())
    return;
  m_disp.submit(new SetRecipe{process(), std::move(r)});
}

void InspectorWidget::submitColumns()
{
  std::vector<int> cols;
  cols.reserve(m_columns->count());
  for(int i = 0; i < m_columns->count(); i++)
    if(m_columns->item(i)->checkState() == Qt::Checked)
      cols.push_back(i);

  // Empty means all: at least one has to stay
  if(cols.empty())
  {
    updateColumns();
    return;
  }
  if(std::ssize(cols) == m_columns->count())
    cols.clear();
  if(cols == process().selectedColumns())
    return;
  m_disp.submit(new SetSelectedColumns{process(), std::move(cols), m_ctx});
}
}
