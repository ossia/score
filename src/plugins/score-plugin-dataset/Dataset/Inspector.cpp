#include "Inspector.hpp"

#include <Process/OfflineAction/OfflineAction.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/ThreadPool.hpp>
#include <score/widgets/CollapsibleSection.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <Dataset/TableEdit.hpp>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Units.hpp>
#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/GpuOutputsEditor.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Segmented.hpp>

#include <algorithm>

namespace Dataset
{
namespace
{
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
  auto* lay = new Inspector::VBoxLayout{this};
  const auto section = [&](const QString& name) {
    auto* sec = new score::CollapsibleSection{name, this};
    auto* form = new Inspector::Layout;
    sec->setContentLayout(form, score::CollapsibleSection::Margins::Column);
    lay->addWidget(sec);
    return std::pair{sec, form};
  };

  // Source
  {
    auto [sec, form] = section(tr("Source"));
    auto* row = new QHBoxLayout;
    row->setSpacing(2);
    m_source = new ChipButton{QString{}, this};
    m_source->setObjectName(QStringLiteral("source"));
    // A name read from its start, its middle elided when long
    static_cast<ChipButton*>(m_source)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_source->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row->addWidget(m_source, 1);
    auto* more = new ChipButton{QStringLiteral("⋯"), this};
    more->setObjectName(QStringLiteral("fileMenu"));
    more->setToolTip(tr("Choose another file, read it again, or show its folder"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu{more};
    m_browse = menu->addAction(tr("Browse…"));
    m_browse->setObjectName(QStringLiteral("browse"));
    m_reload = menu->addAction(tr("Reload"));
    m_reload->setObjectName(QStringLiteral("reload"));
    m_reload->setToolTip(tr("Read the file again"));
    m_reveal = menu->addAction(tr("Reveal in file manager"));
    m_reveal->setObjectName(QStringLiteral("reveal"));
    more->setMenu(menu);
    row->addWidget(more);
    form->addRow(tr("File"), row);

    const auto browse = [this] {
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
    };
    connect(m_source, &QToolButton::clicked, this, browse);
    connect(m_browse, &QAction::triggered, this, browse);
    connect(m_reload, &QAction::triggered, this, [this] {
      const_cast<ProcessModel&>(process()).reload();
    });
    connect(m_reveal, &QAction::triggered, this, [this] {
      const QString path = score::locateFilePath(process().source(), m_ctx);
      QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{path}.absolutePath()));
    });

    // Embedding is one way: undo is the only way back to the file
    m_storage = new QWidget{this};
    m_storage->setObjectName(QStringLiteral("storage"));
    auto* storageRow = new QHBoxLayout{m_storage};
    storageRow->setContentsMargins(0, 0, 0, 0);
    storageRow->setSpacing(4);
    m_storageState = new QLabel{m_storage};
    m_storageState->setObjectName(QStringLiteral("storageState"));
    storageRow->addWidget(m_storageState, 1);
    m_embed = new QPushButton{tr("Embed"), m_storage};
    m_embed->setObjectName(QStringLiteral("embed"));
    m_embed->setToolTip(
        tr("Keep a copy of the data in the document, which then no longer needs the "
           "file. Undo is the only way back."));
    storageRow->addWidget(m_embed);
    form->addRow(tr("Storage"), m_storage);
    connect(m_embed, &QPushButton::clicked, this, [this] {
      const auto& p = process();
      if(p.storage() != StorageMode::Embedded && p.table() && !p.stream())
        m_disp.submit(new SetStorage{p, StorageMode::Embedded});
    });

    m_streamInfo = new QLabel{this};
    m_streamInfo->setObjectName(QStringLiteral("streamInfo"));
    m_streamInfo->setWordWrap(true);
    m_streamInfo->setToolTip(
        tr("Larger than the memory budget (Settings > Data): played from the file, a "
           "part at a time. Rows that were not read in time when they played are "
           "missed: their outlets keep their last value."));
    form->addRow(m_streamInfo);

    m_malformed = new QLabel{this};
    m_malformed->setObjectName(QStringLiteral("malformed"));
    m_malformed->setWordWrap(true);
    m_malformed->setToolTip(tr("Records of the file that were not as they should be, read anyway"));
    form->addRow(m_malformed);

    // Too large to be played from the file: the user decides, knowing the size
    m_tooLarge = new QWidget{this};
    m_tooLarge->setObjectName(QStringLiteral("tooLarge"));
    auto* tooLarge = new QVBoxLayout{m_tooLarge};
    tooLarge->setContentsMargins(0, 0, 0, 0);
    m_tooLargeText = new QLabel{m_tooLarge};
    m_tooLargeText->setObjectName(QStringLiteral("tooLargeText"));
    m_tooLargeText->setWordWrap(true);
    tooLarge->addWidget(m_tooLargeText);
    m_loadWhole = new QPushButton{m_tooLarge};
    m_loadWhole->setObjectName(QStringLiteral("loadWhole"));
    m_loadWhole->setToolTip(
        tr("Read the whole file into memory, over the memory budget. It stays read "
           "whole until another file is chosen."));
    tooLarge->addWidget(m_loadWhole);
    form->addRow(m_tooLarge);
    connect(m_loadWhole, &QPushButton::clicked, this, [this] {
      const_cast<ProcessModel&>(process()).loadWholeFile();
    });
    m_sourceForm = form;
    con(proc, &ProcessModel::streamMissesChanged, this, [this] { updateStorage(); });
    (void)sec;
  }

  // Time
  {
    auto [sec, form] = section(tr("Time"));
    m_timeForm = form;
    m_timeColumn = new QComboBox{this};
    m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
    form->addRow(tr("Column"), m_timeColumn);
    connect(m_timeColumn, &QComboBox::currentIndexChanged, this, [this] {
      const int tc = m_timeColumn->currentData().toInt();
      Recipe r = process().recipe();
      if(tc == r.timeColumn)
        return;
      // The only column read cannot become the time: no column would be
      // left, and an empty selection reads all the others
      if(!r.columns.empty() && std::erase(r.columns, tc) > 0 && r.columns.empty())
      {
        updateRecipe();
        return;
      }
      r.timeColumn = tc;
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
    form->addRow(tr("Unit"), m_timeUnit);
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
    form->addRow(tr("Rate"), m_rate);
    connect(m_rate, &QDoubleSpinBox::editingFinished, this, [this] {
      Recipe r = process().recipe();
      if(m_rate->value() == r.rate)
        return;
      r.rate = m_rate->value();
      submitRecipe(std::move(r));
    });
    (void)sec;
  }

  // Playback
  {
    auto [sec, form] = section(tr("Playback"));
    m_timing = new Segmented{{tr("Follow box"), tr("Own clock")}, this};
    m_timing->setObjectName(QStringLiteral("timing"));
    m_timing->button(0)->setToolTip(tr("The rows are stretched over the box"));
    m_timing->button(1)->setToolTip(
        tr("The rows play at the times of the data, scaled by Speed"));
    form->addRow(tr("Timing"), m_timing);
    m_timing->onChanged = [this](int i) {
      if(Timing(i) != process().timing())
        m_disp.submit(new SetTiming{process(), Timing(i)});
    };

    m_interpolation = new QComboBox{this};
    m_interpolation->setObjectName(QStringLiteral("interpolation"));
    m_interpolation->addItems({tr("Step"), tr("Linear"), tr("Cubic")});
    form->addRow(tr("Interpolation"), m_interpolation);
    connect(m_interpolation, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(Interpolation(i) != process().interpolation())
        m_disp.submit(new SetInterpolation{process(), Interpolation(i)});
    });

    m_missing = new QComboBox{this};
    m_missing->setObjectName(QStringLiteral("missing"));
    m_missing->addItems(
        {tr("Hold the last value"), tr("Interpolate"), tr("Skip"), tr("Skip and flag")});
    m_missing->setToolTip(tr("What a missing cell plays. Flag adds a Flags outlet."));
    form->addRow(tr("Missing values"), m_missing);
    connect(m_missing, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(MissingPolicy(i) != process().missing())
        m_disp.submit(new SetMissing{process(), MissingPolicy(i), m_ctx});
    });

    auto* advanced = new score::CollapsibleSection{tr("Advanced"), this};
    advanced->setObjectName(QStringLiteral("advanced"));
    // As far from the row above as a section is from the one before it
    advanced->setContentsMargins(0, 6, 0, 0);
    auto* advForm = new Inspector::Layout;
    advanced->setContentLayout(advForm, score::CollapsibleSection::Margins::Column);
    form->addRow(advanced);

    m_rowOutput = new QComboBox{this};
    m_rowOutput->setObjectName(QStringLiteral("rowOutput"));
    m_rowOutput->addItems({tr("None"), tr("List"), tr("Map")});
    m_rowOutput->setToolTip(tr("An outlet with the whole row"));
    advForm->addRow(tr("Row outlet"), m_rowOutput);
    connect(m_rowOutput, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(RowOutput(i) != process().rowOutput())
        m_disp.submit(new SetRowOutput{process(), RowOutput(i), m_ctx});
    });

    m_timeOutput = new QComboBox{this};
    m_timeOutput->setObjectName(QStringLiteral("timeOutput"));
    m_timeOutput->addItems({tr("None"), tr("Milliseconds"), tr("Seconds")});
    m_timeOutput->setToolTip(
        tr("An outlet with the time of the row playing, in this unit: from the start "
           "of the recording, or from the first row when the times are dates"));
    advForm->addRow(tr("Time outlet"), m_timeOutput);
    connect(m_timeOutput, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(TimeOutput(i) != process().timeOutput())
        m_disp.submit(new SetTimeOutput{process(), TimeOutput(i), m_ctx});
    });

    m_rowIndexOutput = new QCheckBox{tr("Index outlet"), this};
    m_rowIndexOutput->setObjectName(QStringLiteral("rowIndexOutput"));
    m_rowIndexOutput->setToolTip(tr("An outlet with the index of the row playing"));
    advForm->addRow(m_rowIndexOutput);
    connect(m_rowIndexOutput, &QCheckBox::toggled, this, [this](bool b) {
      if(b != process().rowIndexOutput())
        m_disp.submit(new SetRowIndexOutput{process(), b, m_ctx});
    });

    m_maxEvents = new QSpinBox{this};
    m_maxEvents->setObjectName(QStringLiteral("maxEvents"));
    m_maxEvents->setRange(0, 1 << 20);
    m_maxEvents->setSpecialValueText(tr("One per sample"));
    m_maxEvents->setToolTip(tr("At most this many rows per column in a buffer"));
    advForm->addRow(tr("Events per tick"), m_maxEvents);
    connect(m_maxEvents, &QSpinBox::editingFinished, this, [this] {
      if(m_maxEvents->value() != process().maxEventsPerTick())
        m_disp.submit(new SetMaxEventsPerTick{process(), m_maxEvents->value()});
    });
    advanced->setExpanded(false);
    (void)sec;
  }

  // Columns
  {
    auto [sec, form] = section(tr("Columns"));
    {
      auto* row = new QHBoxLayout;
      row->setSpacing(2);
      m_columnSearch = new QLineEdit{this};
      m_columnSearch->setObjectName(QStringLiteral("columnSearch"));
      m_columnSearch->setPlaceholderText(tr("Search"));
      m_columnSearch->setClearButtonEnabled(true);
      row->addWidget(m_columnSearch, 1);
      row->addStretch(0);
      // Of the columns shown: all of them, or none until one is checked
      m_allColumns = new QPushButton{tr("All"), this};
      m_allColumns->setObjectName(QStringLiteral("allColumns"));
      m_allColumns->setToolTip(tr("An outlet for each column shown"));
      m_noColumns = new QPushButton{tr("None"), this};
      m_noColumns->setObjectName(QStringLiteral("noColumns"));
      m_noColumns->setToolTip(tr("Uncheck the columns shown, then check the ones to keep"));
      row->addWidget(m_allColumns);
      row->addWidget(m_noColumns);
      form->addRow(row);
      const auto checkShown = [this](Qt::CheckState state) {
        {
          const QSignalBlocker b{m_columns};
          for(int i = 0; i < m_columns->count(); i++)
            if(!m_columns->item(i)->isHidden())
              m_columns->item(i)->setCheckState(state);
        }
        // None leaves nothing to submit until a column is checked again
        bool any = false;
        for(int i = 0; i < m_columns->count() && !any; i++)
          any = m_columns->item(i)->checkState() == Qt::Checked;
        if(any)
          submitColumns();
      };
      connect(m_allColumns, &QPushButton::clicked, this, [checkShown] {
        checkShown(Qt::Checked);
      });
      connect(m_noColumns, &QPushButton::clicked, this, [checkShown] {
        checkShown(Qt::Unchecked);
      });
    }
    m_columns = new QListWidget{this};
    m_columns->setObjectName(QStringLiteral("columns"));
    m_columns->setToolTip(tr("Checked: the column has an outlet"));
    m_columns->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // Elided in their middle rather than scrolled sideways
    m_columns->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_columns->setTextElideMode(Qt::ElideMiddle);
    form->addRow(m_columns);
    m_columns->setSelectionMode(QAbstractItemView::ExtendedSelection);
    connect(m_columns, &QListWidget::itemChanged, this, [this] { submitColumns(); });
    connect(m_columns, &QListWidget::itemSelectionChanged, this, [this] {
      updateGroupButtons();
    });

    // Columns of one number each, as one vector outlet
    auto* groupRow = new QHBoxLayout;
    groupRow->setSpacing(2);
    m_group = new QPushButton{tr("Group as"), this};
    m_group->setObjectName(QStringLiteral("group"));
    m_group->setToolTip(
        tr("The columns selected (2 numbers or more) as one outlet: a vector with a "
           "unit up to 4, a list beyond"));
    m_group->setMenu(new QMenu{m_group});
    connect(m_group->menu(), &QMenu::aboutToShow, this, [this] {
      auto* menu = m_group->menu();
      menu->clear();
      const auto rows = selectedRows();
      const auto& t = process().table();
      if(!t)
        return;
      std::vector<std::string> names;
      names.reserve(rows.size());
      for(int c : rows)
        names.push_back(t->columns[c].name);
      for(const auto& unit : groupUnits(int(rows.size())))
      {
        auto* act = menu->addAction(groupUnitName(unit, int(rows.size())));
        act->setObjectName(QString::fromStdString(unit.empty() ? "vec" : unit));
        connect(act, &QAction::triggered, this, [this, names, unit] {
          auto groups = process().groups();
          groups.push_back({groupName(names, unit), names, unit});
          m_disp.submit(new SetGroups{process(), std::move(groups), m_ctx});
        });
      }
    });
    groupRow->addWidget(m_group);

    m_ungroup = new QPushButton{tr("Ungroup"), this};
    m_ungroup->setObjectName(QStringLiteral("ungroup"));
    m_ungroup->setToolTip(tr("The groups of the columns selected: an outlet per column again"));
    connect(m_ungroup, &QPushButton::clicked, this, [this] {
      const auto& t = process().table();
      if(!t)
        return;
      auto groups = process().groups();
      for(int c : selectedRows())
        std::erase_if(groups, [&](const ColumnGroup& g) {
          return std::ranges::find(g.members, t->columns[c].name) != g.members.end();
        });
      if(groups != process().groups())
        m_disp.submit(new SetGroups{process(), std::move(groups), m_ctx});
    });
    groupRow->addWidget(m_ungroup);

    m_suggestGroups = new QPushButton{tr("Suggest"), this};
    m_suggestGroups->setObjectName(QStringLiteral("suggestGroups"));
    m_suggestGroups->setToolTip(
        tr("Groups the columns that the names suggest: x y z, r g b, yaw pitch roll, "
           "lat lon…"));
    connect(m_suggestGroups, &QPushButton::clicked, this, [this] {
      const auto& t = process().table();
      if(!t)
        return;
      // Added to the groups there, for the columns in none
      auto groups = process().groups();
      for(auto& g : suggestGroups(t->columns))
      {
        const bool free = std::ranges::none_of(g.members, [&](const std::string& m) {
          return std::ranges::any_of(groups, [&](const ColumnGroup& h) {
            return std::ranges::find(h.members, m) != h.members.end();
          });
        });
        if(free)
          groups.push_back(std::move(g));
      }
      if(groups != process().groups())
        m_disp.submit(new SetGroups{process(), std::move(groups), m_ctx});
    });
    groupRow->addWidget(m_suggestGroups);
    groupRow->addStretch(1);
    form->addRow(groupRow);
    connect(m_columnSearch, &QLineEdit::textChanged, this, [this](const QString& text) {
      for(int i = 0; i < m_columns->count(); i++)
        m_columns->item(i)->setHidden(
            !text.isEmpty()
            && !m_columns->item(i)->text().contains(text, Qt::CaseInsensitive));
    });
    (void)sec;
  }

  // Conversion: an action of its own, not a setting of a section
  {
    auto [sec, form] = section(tr("Convert"));
    sec->setObjectName(QStringLiteral("convertSection"));
    m_convert = new QPushButton{tr("To automations…"), this};
    m_convert->setObjectName(QStringLiteral("convert"));
    form->addRow(m_convert);
    connect(m_convert, &QPushButton::clicked, this, [this] {
      // The action of the process's menu, as the plug-ins registered it
      auto& actions = m_ctx.app.interfaces<Process::OfflineActionList>();
      if(auto* act = actions.get(ConvertToAutomations::static_concreteKey()))
        act->apply(const_cast<ProcessModel&>(process()), m_ctx);
    });
  }

  // GPU: with the gfx plug-in
  if constexpr(ProcessModel::gpuAvailable())
  {
    auto [sec, form] = section(tr("GPU"));
    sec->setObjectName(QStringLiteral("gpu"));
    form->addRow(new GpuOutputsEditor{proc, ctx, this});
  }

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
  con(proc, &ProcessModel::groupsChanged, this, [this] { updateColumns(); });
  con(proc, &ProcessModel::timingChanged, this, [this] {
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
  con(proc, &ProcessModel::timeOutputChanged, this, [this] {
    const QSignalBlocker b{m_timeOutput};
    m_timeOutput->setCurrentIndex(int(process().timeOutput()));
  });
  con(proc, &ProcessModel::rowIndexOutputChanged, this, [this] {
    const QSignalBlocker b{m_rowIndexOutput};
    m_rowIndexOutput->setChecked(process().rowIndexOutput());
  });
  con(proc, &ProcessModel::maxEventsPerTickChanged, this, [this] {
    const QSignalBlocker b{m_maxEvents};
    m_maxEvents->setValue(process().maxEventsPerTick());
  });

  {
    const QSignalBlocker b2{m_interpolation}, b3{m_missing}, b4{m_rowOutput},
        b5{m_maxEvents}, b6{m_timeOutput}, b7{m_rowIndexOutput};
    m_timeOutput->setCurrentIndex(int(proc.timeOutput()));
    m_rowIndexOutput->setChecked(proc.rowIndexOutput());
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
  alignLabels();
}

void InspectorWidget::alignLabels()
{
  // One column of labels for every section: the fields start at one x. A
  // section in a section is indented by the triangle of its header.
  struct Label
  {
    QWidget* label;
    int indent;
  };
  std::vector<Label> labels;
  int widest = 0;
  for(auto* form : findChildren<QFormLayout*>())
  {
    int depth = 0;
    for(auto* w = form->parentWidget(); w && w != this; w = w->parentWidget())
      depth += qobject_cast<score::CollapsibleSection*>(w) != nullptr;
    const int indent = std::max(0, depth - 1) * score::FlatHeaderButton::arrowX;
    for(int r = 0; r < form->rowCount(); r++)
    {
      auto* item = form->itemAt(r, QFormLayout::LabelRole);
      auto* label = item ? item->widget() : nullptr;
      if(!label)
        continue;
      label->setMinimumWidth(0);
      widest = std::max(widest, label->sizeHint().width() + indent);
      labels.push_back({label, indent});
    }
  }
  for(const auto& l : labels)
    l.label->setMinimumWidth(widest - l.indent);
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
  const QString& src = process().source();
  const QString name = src.isEmpty() ? tr("No file: choose one…") : QFileInfo{src}.fileName();
  m_source->setText(name);
  m_source->setToolTip(src.isEmpty() ? tr("Choose a data file") : src);
}

void InspectorWidget::updateStorage()
{
  const auto& p = process();
  const bool embedded = p.storage() == StorageMode::Embedded;
  m_storageState->setText(embedded ? tr("Embedded in the document") : tr("Linked to the file"));
  m_storageState->setToolTip(
      embedded ? tr("The document keeps a copy of the data")
               : tr("The document keeps the path of the file and reads it when loaded"));
  m_embed->setVisible(!embedded);
  // Embedding needs a table to keep; a streamed one is too large for the
  // document
  m_embed->setEnabled(bool(p.table()) && !p.stream());
  m_reload->setEnabled(!embedded && !p.source().isEmpty());
  m_reveal->setEnabled(!p.source().isEmpty());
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
    m_sourceForm->setRowVisible(m_streamInfo, true);
  }
  else
  {
    m_streamInfo->clear();
    // The row, not only its label: no gap where it is not
    m_sourceForm->setRowVisible(m_streamInfo, false);
  }

  {
    const QString bad
        = p.table() ? malformedText(p.table()->malformed) : QString{};
    m_malformed->setText(bad.isEmpty() ? bad : QStringLiteral("⚠ ") + bad);
    m_sourceForm->setRowVisible(m_malformed, !bad.isEmpty());
  }

  if(const int64_t whole = p.wholeFileSize(); whole > 0 && p.status() == ProcessModel::Status::Error)
  {
    m_tooLargeText->setText(p.loadError());
    m_loadWhole->setText(
        tr("Load the whole file anyway (%1)").arg(QLocale{}.formattedDataSize(whole)));
    m_sourceForm->setRowVisible(m_tooLarge, true);
  }
  else
  {
    m_sourceForm->setRowVisible(m_tooLarge, false);
  }
}

void InspectorWidget::probeFileColumns()
{
  const auto& p = process();
  const auto clear = [this] {
    m_probeKey = {};
    ++m_probeToken;
    m_probing = false;
    m_fileColumns.clear();
    m_preview.clear();
  };
  if(p.storage() != StorageMode::Reference || p.source().isEmpty())
    return clear();
  const QString path = score::locateFilePath(p.source(), m_ctx);
  const Reader* reader = readerFor(p, path);
  if(!reader)
    return clear();

  // What the probe reads of the recipe: the same file read the same way
  // gives the same columns, not asked again for each change of the process
  ProbeKey key{.path = path, .recipe = {}};
  key.recipe.format = p.recipe().format;
  key.recipe.delimiter = p.recipe().delimiter;
  key.recipe.header = p.recipe().header;
  key.recipe.skipRows = p.recipe().skipRows;
  key.recipe.sheetOrDataset = p.recipe().sheetOrDataset;
  const QFileInfo info{path};
  key.size = info.size();
  key.modified = info.lastModified();
  if(key == m_probeKey)
    return;
  if(key.path != m_probeKey.path)
  {
    m_fileColumns.clear();
    m_preview.clear();
  }
  m_probeKey = key;
  m_probing = true;

  // Off the GUI: a sheet read whole, a file another read holds
  struct Job
  {
    QPointer<InspectorWidget> self;
    const Reader* reader{};
    QString path;
    Recipe recipe;
    uint64_t token{};
  };
  auto job = std::make_shared<Job>(Job{this, reader, path, p.recipe(), ++m_probeToken});
  score::TaskPool::instance().post([job] {
    QString error;
    auto probe = job->reader->reprobe(job->path, job->recipe, error);
    ossia::qt::run_async(qApp, [job, probe = std::move(probe)]() mutable {
      auto* self = job->self.data();
      if(!self || self->m_probeToken != job->token)
        return;
      self->m_probing = false;
      self->m_fileColumns.clear();
      self->m_preview.clear();
      if(probe)
      {
        self->m_fileColumns = std::move(probe->names);
        self->m_preview = std::move(probe->preview);
      }
      self->updateRecipe();
    });
  });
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
    if(auto* items = qobject_cast<QStandardItemModel*>(m_timeColumn->model()))
      for(int i = 0; i < m_timeColumn->count(); i++)
      {
        const int c = m_timeColumn->itemData(i).toInt();
        const bool only = c >= 0 && !r.columns.empty()
                          && std::ranges::all_of(r.columns, [c](int x) { return x == c; });
        auto* item = items->item(i);
        item->setEnabled(!only);
        item->setToolTip(
            only ? tr("The only column read from the file: it cannot be the time")
                 : QString{});
      }
  }
  {
    const QSignalBlocker b{m_timeUnit};
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(r.timeUnit)));
    m_timeUnit->setEnabled(editable);
    // Without a time column there is no unit
    m_timeForm->setRowVisible(m_timeUnit, r.timeColumn >= 0);
  }
  {
    const QSignalBlocker b{m_rate};
    // Without a time column, the rows; with sample indices, the samples.
    // Otherwise the times say it all: no rate.
    const bool samples = r.timeColumn >= 0 && r.timeUnit == TimeUnit::SampleIndex;
    m_rate->setValue(r.rate);
    m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
    m_rate->setEnabled(editable);
    m_timeForm->setRowVisible(m_rate, r.timeColumn < 0 || samples);
  }
}

void InspectorWidget::updateColumns()
{
  const QSignalBlocker b{m_columns};
  m_columns->clear();
  const auto& t = process().table();
  if(!t)
  {
    fitColumns();
    return;
  }
  const auto out = process().outputColumns();
  // The group each column is played in
  std::vector<int> groupOf(t->columns.size(), -1);
  for(const auto& o : process().columnOutputs())
    if(o.group >= 0)
      for(int c : o.columns)
        groupOf[c] = o.group;
  for(std::size_t i = 0; i < t->columns.size(); i++)
  {
    const auto& c = t->columns[i];
    QString label = QString::fromStdString(c.name);
    // Its unit and type, as the editor's card says them
    QString detail = c.unit.empty() ? QString{} : unitLabel(c.unit) + QStringLiteral(", ");
    detail += columnTypeText(c);
    label += QStringLiteral(" (%1)").arg(detail);
    if(groupOf[i] >= 0)
      label += QStringLiteral("  → %1").arg(
          QString::fromStdString(process().groups()[groupOf[i]].name));
    auto* item = new QListWidgetItem{label, m_columns};
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    item->setCheckState(
        std::find(out.begin(), out.end(), int(i)) != out.end() ? Qt::Checked
                                                               : Qt::Unchecked);
    const QString search = m_columnSearch->text();
    item->setHidden(!search.isEmpty() && !label.contains(search, Qt::CaseInsensitive));
  }
  fitColumns();
}

std::vector<int> InspectorWidget::selectedRows() const
{
  std::vector<int> rows;
  for(int i = 0; i < m_columns->count(); i++)
    if(m_columns->item(i)->isSelected())
      rows.push_back(i);
  return rows;
}

void InspectorWidget::updateGroupButtons()
{
  const auto& t = process().table();
  const auto rows = selectedRows();
  bool groupable = t && rows.size() >= 2 && std::ssize(rows) <= maxGroupMembers;
  bool grouped = false;
  for(int c : rows)
  {
    if(!t || c >= std::ssize(t->columns))
      continue;
    const auto& name = t->columns[c].name;
    const bool inGroup = std::ranges::any_of(process().groups(), [&](const ColumnGroup& g) {
      return std::ranges::find(g.members, name) != g.members.end();
    });
    grouped = grouped || inGroup;
    groupable = groupable && !inGroup && Dataset::groupable(t->columns[c]);
  }
  m_group->setEnabled(groupable);
  m_ungroup->setEnabled(grouped);
  m_suggestGroups->setEnabled(bool(t));
}

void InspectorWidget::fitColumns()
{
  // As tall as its rows up to maxColumnRows, then scrolled: a list is not one
  // row tall
  const int n = m_columns->count();
  const int shown = std::clamp(n, 1, maxColumnRows);
  int height = 0;
  for(int i = 0; i < shown; i++)
    height += i < n ? m_columns->sizeHintForRow(i) : m_columns->fontMetrics().height() + 4;
  const QMargins m = m_columns->contentsMargins();
  m_columns->setFixedHeight(
      height + 2 * m_columns->frameWidth() + m.top() + m.bottom() + 2 * m_columns->spacing());
  m_columnSearch->setVisible(n > searchColumns);
  updateGroupButtons();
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
