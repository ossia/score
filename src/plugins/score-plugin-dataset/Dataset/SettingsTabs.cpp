#include "SettingsTabs.hpp"

#include <Process/OfflineAction/OfflineAction.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/FilePath.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/ThreadPool.hpp>
#include <score/widgets/CollapsibleSection.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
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
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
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
#include <Dataset/RowRangeEdit.hpp>
#include <Dataset/TimeScaleEdit.hpp>
#include <Dataset/Settings/Model.hpp>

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

//! Whether the columns read with @p a and @p b are the same: they differ
//! only in how the times are read and the rows ordered
bool sameColumnsRead(Recipe a, Recipe b)
{
  a = readRecipe(a);
  b = readRecipe(b);
  a.timeUnit = b.timeUnit;
  a.rate = b.rate;
  a.maxRows = b.maxRows;
  a.order = b.order;
  return a == b;
}

//! Embedding needs the table of the file named, not that of the one before;
//! a streamed one is too large for the document.
bool canEmbed(const ProcessModel& p) noexcept
{
  return p.table() && !p.stream() && p.status() == ProcessModel::Status::Ready;
}
}

SettingsTabs::SettingsTabs(
    const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent)
    : QTabWidget{parent}
    , m_process{proc}
    , m_ctx{ctx}
    , m_disp{ctx.commandStack}
{
  setObjectName(QStringLiteral("tabs"));
  setDocumentMode(true);
  // A page: a column of rows, as wide as a form reads well, that scrolls
  const auto page = [&](const QString& name, const QString& objectName) {
    auto* scroll = new QScrollArea{this};
    scroll->setObjectName(objectName);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget{scroll};
    auto* outer = new QHBoxLayout{content};
    outer->setContentsMargins(8, 8, 8, 8);
    auto* column = new QWidget{content};
    column->setMaximumWidth(pageWidth);
    auto* v = new QVBoxLayout{column};
    v->setContentsMargins(0, 0, 0, 0);
    // As the rows of a form
    v->setSpacing(3);
    outer->addWidget(column, 1);
    outer->addStretch(0);
    scroll->setWidget(content);
    addTab(scroll, name);
    return v;
  };
  const auto pageForm = [](QVBoxLayout* v) {
    auto* f = new Inspector::Layout;
    v->addLayout(f);
    return f;
  };

  auto* sourcePage = page(tr("Source"), QStringLiteral("sourcePage"));
  auto* playbackPage = page(tr("Playback"), QStringLiteral("playbackPage"));
  auto* columnsPage = page(tr("Columns"), QStringLiteral("columnsPage"));

  // Source
  {
    auto* form = pageForm(sourcePage);
    auto* row = new QHBoxLayout;
    row->setSpacing(2);
    m_source = new ChipButton{QString{}, this};
    m_source->setObjectName(QStringLiteral("source"));
    // A name read from its start, its middle elided when long
    static_cast<ChipButton*>(m_source)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_source->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row->addWidget(m_source, 1);
    auto* more = new ChipButton{QStringLiteral("..."), this};
    more->setObjectName(QStringLiteral("fileMenu"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu{more};
    m_browse = menu->addAction(tr("Browse..."));
    m_browse->setObjectName(QStringLiteral("browse"));
    m_reload = menu->addAction(tr("Reload"));
    m_reload->setObjectName(QStringLiteral("reload"));
    m_reveal = menu->addAction(tr("Reveal in file manager"));
    m_reveal->setObjectName(QStringLiteral("reveal"));
    more->setMenu(menu);
    row->addWidget(more);
    form->addRow(tr("File"), row);

    // A file of several tables: which one is read, with what each holds
    m_part = new QComboBox{this};
    m_part->setObjectName(QStringLiteral("part"));
    m_part->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_part->setMinimumContentsLength(12);
    form->addRow(tr("Table"), m_part);
    connect(m_part, &QComboBox::currentIndexChanged, this, [this] {
      choosePart(m_part->currentData().toString());
    });
    // A file chosen is read on a worker: its name in the chip, busy below
    m_reading = new QProgressBar{this};
    m_reading->setObjectName(QStringLiteral("reading"));
    m_reading->setRange(0, 0);
    m_reading->setTextVisible(false);
    m_reading->setMaximumHeight(m_reading->fontMetrics().height() / 2 + 2);
    form->addRow(QString{}, m_reading);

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
    m_embed->setToolTip(tr("Copy the data into the document"));
    storageRow->addWidget(m_embed);
    form->addRow(tr("Storage"), m_storage);
    connect(m_embed, &QPushButton::clicked, this, [this] {
      const auto& p = process();
      if(p.storage() != StorageMode::Embedded && canEmbed(p))
        m_disp.submit(new SetStorage{p, StorageMode::Embedded});
    });

    m_streamInfo = new QLabel{this};
    m_streamInfo->setObjectName(QStringLiteral("streamInfo"));
    m_streamInfo->setWordWrap(true);
    m_streamInfo->setToolTip(
        tr("Over the memory budget, so played from disk. Rows read too late are skipped."));
    form->addRow(m_streamInfo);

    m_malformed = new QLabel{this};
    m_malformed->setObjectName(QStringLiteral("malformed"));
    m_malformed->setWordWrap(true);
    {
      QPalette pal = m_malformed->palette();
      pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
      m_malformed->setPalette(pal);
    }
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
    tooLarge->addWidget(m_loadWhole);
    form->addRow(m_tooLarge);
    connect(m_loadWhole, &QPushButton::clicked, this, [this] {
      const_cast<ProcessModel&>(process()).loadWholeFile();
    });

    // Read with other columns than its outlets: the user decides whether the
    // outlets follow, as one step
    m_columnChange = new QWidget{this};
    m_columnChange->setObjectName(QStringLiteral("columnChange"));
    auto* columnChange = new QVBoxLayout{m_columnChange};
    columnChange->setContentsMargins(0, 0, 0, 0);
    m_columnChangeText = new QLabel{m_columnChange};
    m_columnChangeText->setObjectName(QStringLiteral("columnChangeText"));
    m_columnChangeText->setWordWrap(true);
    {
      QPalette pal = m_columnChangeText->palette();
      pal.setColor(QPalette::WindowText, score::Skin::instance().Warn1.color());
      m_columnChangeText->setPalette(pal);
    }
    columnChange->addWidget(m_columnChangeText);
    m_updateColumns = new QPushButton{tr("Make the outlets of the file's columns"), m_columnChange};
    m_updateColumns->setObjectName(QStringLiteral("updateColumns"));
    m_updateColumns->setToolTip(
        tr("The outlets of the columns the file no longer has go, with their cables"));
    columnChange->addWidget(m_updateColumns);
    form->addRow(m_columnChange);
    connect(m_updateColumns, &QPushButton::clicked, this, [this] {
      const auto& p = process();
      if(auto cols = p.changedColumns())
        m_disp.submit(new UpdateColumns{p, *cols});
    });
    m_sourceForm = form;
    // The time rows are in this form too
    m_timeForm = form;
    con(proc, &ProcessModel::streamMissesChanged, this, [this] { updateStorage(); });

    // The time, in the same form: a few rows, nothing to fold
    m_timeColumn = new QComboBox{this};
    m_timeColumn->setObjectName(QStringLiteral("timeColumn"));
    form->addRow(tr("Time column"), m_timeColumn);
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
        const auto type
            = tc < std::ssize(m_fileTypes) ? m_fileTypes[tc] : ossia::val_type::NONE;
        std::vector<std::string> cells;
        cells.reserve(m_preview.size());
        for(const auto& row : m_preview)
          if(tc < std::ssize(row))
            cells.push_back(previewCell(row[tc], type));
        const bool text = type == ossia::val_type::STRING;
        r.timeUnit = suggestTimeUnit(m_fileColumns[tc], cells, nullptr, text);
      }
      submitRecipe(std::move(r));
    });

    m_timeUnit = new QComboBox{this};
    m_timeUnit->setObjectName(QStringLiteral("timeUnit"));
    for(int u = 0; u <= int(lastTimeUnit); u++)
      m_timeUnit->addItem(timeUnitName(TimeUnit(u)), u);
    form->addRow(tr("Time unit"), m_timeUnit);
    connect(m_timeUnit, &QComboBox::currentIndexChanged, this, [this] {
      Recipe r = process().recipe();
      const auto u = TimeUnit(m_timeUnit->currentData().toInt());
      if(u == r.timeUnit)
        return;
      r.timeUnit = u;
      submitRecipe(std::move(r));
    });

    // As in the import dialog: the order and the last row first in a row
    auto* orderRow = new QWidget{this};
    auto* orderLay = new QHBoxLayout{orderRow};
    orderLay->setContentsMargins(0, 0, 0, 0);
    m_rowOrder = new QComboBox{this};
    m_rowOrder->setObjectName(QStringLiteral("rowOrder"));
    m_rowOrder->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_rowOrder->setMinimumContentsLength(12);
    addRowOrders(*m_rowOrder);
    orderLay->addWidget(m_rowOrder, 1);
    m_reverseRows = new QCheckBox{this};
    setupReverseRows(*m_reverseRows);
    orderLay->addWidget(m_reverseRows);
    form->addRow(tr("Order"), orderRow);

    // Which rows play, as in the import dialog; the editor's time range is
    // the same range
    m_rowRange = new RowRangeEdit{this};
    m_rowRange->setObjectName(QStringLiteral("rows"));
    form->addRow(tr("Rows"), m_rowRange);
    m_rowRange->onCommitted = [this](RowRange r) {
      if(r != process().range())
        m_disp.submit(new SetRange{process(), r});
    };
    const auto orderChosen = [this] {
      const auto o = chosenRowOrder(*m_rowOrder, *m_reverseRows);
      const Recipe& r = process().recipe();
      if(o == r.order)
      {
        // By time chosen with the box checked: the box goes back
        showRowOrder(o, *m_rowOrder, *m_reverseRows);
        return;
      }
      const std::string name = r.timeColumn >= 0 && r.timeColumn < std::ssize(m_fileColumns)
                                   ? m_fileColumns[r.timeColumn]
                                   : std::string{};
      // The same columns: the outlets stay, without reading the file
      const auto& p = process();
      if(p.columnsKnown() && sameColumnsRead(withRowOrder(p, o), r))
      {
        changeRowOrder(p, m_ctx, o, name, columnsRead(p.expectedColumns()));
        return;
      }
      withColumns(
          withRowOrder(p, o), [this, o, name](const std::optional<ColumnList>& columns) {
        changeRowOrder(process(), m_ctx, o, name, columnsRead(columns));
      });
    };
    connect(m_rowOrder, &QComboBox::currentIndexChanged, this, orderChosen);
    connect(m_reverseRows, &QCheckBox::toggled, this, orderChosen);

    m_rate = new QDoubleSpinBox{this};
    m_rate->setObjectName(QStringLiteral("rate"));
    m_rate->setDecimals(3);
    m_rate->setRange(0.001, 1e9);
    m_rate->setSuffix(tr(" rows/s"));
    // How long the rows last, next to the control that says it: the rate at
    // a rate, the scale otherwise, as in the import dialog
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
    m_rateRow = withResult(m_rate, m_rateResult, QStringLiteral("rateResult"));
    form->addRow(tr("Rate"), m_rateRow);
    connect(m_rate, &QDoubleSpinBox::editingFinished, this, [this] {
      Recipe r = process().recipe();
      // Left as it was: the rate can have more digits than it shows
      if(m_rate->value() == QLocale::c().toString(r.rate, 'f', m_rate->decimals()).toDouble())
        return;
      r.rate = m_rate->value();
      submitRecipe(std::move(r));
    });

    // How long the data lasts in score: one step per change, the box left
    // as it is until asked
    m_scale = new TimeScaleEdit{this};
    m_scale->setObjectName(QStringLiteral("scale"));
    m_scaleRow = withResult(m_scale, m_scaleResult, QStringLiteral("scaleResult"));
    form->addRow(tr("Scale"), m_scaleRow);
    m_scale->onCommitted = [this](const TimeScale& s) {
      if(s != process().timeScale())
        m_disp.submit(new SetTimeScale{process(), s});
    };
    auto* result = new QHBoxLayout;
    result->setSpacing(4);
    // The box, when it lasts otherwise
    m_boxResult = new QLabel{this};
    m_boxResult->setObjectName(QStringLiteral("boxResult"));
    m_boxResult->setWordWrap(true);
    result->addWidget(m_boxResult, 1);
    m_resizeBox = new QPushButton{tr("Resize the box"), this};
    m_resizeBox->setObjectName(QStringLiteral("resizeBox"));
    m_resizeBox->setToolTip(tr("The box lasts what the rows last at this scale"));
    result->addWidget(m_resizeBox);
    m_boxRow = new QWidget{this};
    m_boxRow->setLayout(result);
    result->setContentsMargins(0, 0, 0, 0);
    form->addRow(QString{}, m_boxRow);
    connect(m_resizeBox, &QPushButton::clicked, this, [this] {
      auto* itv = qobject_cast<Scenario::IntervalModel*>(process().parent());
      const auto d = process().scaledDuration();
      if(!itv || !d || *d <= TimeVal::zero() || itv->duration.defaultDuration() == *d)
        return;
      if(auto* cmd = m_ctx.app.interfaces<Scenario::IntervalResizerList>().make(*itv, *d))
        m_disp.submit(cmd);
    });
  }

  // Playback
  {
    auto* form = pageForm(playbackPage);
    m_timing = new Segmented{{tr("Follow box"), tr("Own clock")}, this};
    m_timing->setObjectName(QStringLiteral("timing"));
    m_timing->button(0)->setToolTip(
        tr("The rows are stretched over the box. The time scale (Source) gives the "
           "box its length at import and with Resize the box"));
    m_timing->button(1)->setToolTip(
        tr("Plays at the data's times at the time scale (Source), times Speed"));
    form->addRow(tr("Timing"), m_timing);
    m_timing->onChanged = [this](int i) {
      if(Timing(i) != process().timing())
        m_disp.submit(new SetTiming{process(), Timing(i)});
    };

    m_interpolation = new QComboBox{this};
    m_interpolation->setObjectName(QStringLiteral("interpolation"));
    addInterpolations(*m_interpolation);
    form->addRow(tr("Interpolation"), m_interpolation);
    connect(m_interpolation, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(Interpolation(i) != process().interpolation())
        m_disp.submit(new SetInterpolation{process(), Interpolation(i)});
    });

    m_missing = new QComboBox{this};
    m_missing->setObjectName(QStringLiteral("missing"));
    m_missing->addItems(
        {tr("Hold"), tr("Interpolate"), tr("Skip"), tr("Skip and flag")});
    m_missing->setToolTip(tr("\"Skip and flag\" adds a Flags outlet"));
    form->addRow(tr("Missing values"), m_missing);
    connect(m_missing, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(MissingPolicy(i) != process().missing())
        m_disp.submit(new SetMissing{process(), MissingPolicy(i), m_ctx});
    });

    // The outlets beside the columns: in the same form, a few rows
    auto* advForm = form;

    m_rowOutput = new QComboBox{this};
    m_rowOutput->setObjectName(QStringLiteral("rowOutput"));
    m_rowOutput->addItems({tr("None"), tr("List"), tr("Map")});
    advForm->addRow(tr("Row outlet"), m_rowOutput);
    connect(m_rowOutput, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(RowOutput(i) != process().rowOutput())
        m_disp.submit(new SetRowOutput{process(), RowOutput(i), m_ctx});
    });

    m_timeOutput = new QComboBox{this};
    m_timeOutput->setObjectName(QStringLiteral("timeOutput"));
    // In TimeOutput order
    m_timeOutput->addItems(
        {tr("None"), tr("Milliseconds"), tr("Seconds"), tr("As in the file")});
    m_timeOutput->setItemData(
        1, tr("Converted to milliseconds, from the first row; the outlet declares ms"),
        Qt::ToolTipRole);
    m_timeOutput->setItemData(
        2, tr("Converted to seconds, from the first row; the outlet declares s"),
        Qt::ToolTipRole);
    m_timeOutput->setItemData(
        3,
        tr("The file's number in its time unit, as written, no unit declared. Dates "
           "written as text: seconds since 1970. Rows at the rate: seconds."),
        Qt::ToolTipRole);
    advForm->addRow(tr("Time outlet"), m_timeOutput);
    connect(m_timeOutput, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(TimeOutput(i) != process().timeOutput())
        m_disp.submit(new SetTimeOutput{process(), TimeOutput(i), m_ctx});
    });

    m_rowIndexOutput = new QCheckBox{this};
    m_rowIndexOutput->setObjectName(QStringLiteral("rowIndexOutput"));
    advForm->addRow(tr("Index outlet"), m_rowIndexOutput);
    connect(m_rowIndexOutput, &QCheckBox::toggled, this, [this](bool b) {
      if(b != process().rowIndexOutput())
        m_disp.submit(new SetRowIndexOutput{process(), b, m_ctx});
    });

    m_maxEvents = new QSpinBox{this};
    m_maxEvents->setObjectName(QStringLiteral("maxEvents"));
    m_maxEvents->setRange(0, 1 << 20);
    m_maxEvents->setSpecialValueText(tr("One per sample"));
    m_maxEvents->setToolTip(tr("Maximum rows per column in one audio buffer"));
    advForm->addRow(tr("Events per tick"), m_maxEvents);
    connect(m_maxEvents, &QSpinBox::editingFinished, this, [this] {
      if(m_maxEvents->value() != process().maxEventsPerTick())
        m_disp.submit(new SetMaxEventsPerTick{process(), m_maxEvents->value()});
    });
  }

  // Columns
  {
    auto* form = pageForm(columnsPage);
    m_columnSearch = new QLineEdit{this};
    m_columnSearch->setObjectName(QStringLiteral("columnListSearch"));
    m_columnSearch->setPlaceholderText(tr("Search"));
    m_columnSearch->setClearButtonEnabled(true);
    form->addRow(m_columnSearch);
    // The buttons on one row under the list
    auto* groupRow = new QHBoxLayout;
    groupRow->setSpacing(2);
    {
      // Of the columns shown: all of them, or none until one is checked
      m_allColumns = new QPushButton{tr("All"), this};
      m_allColumns->setObjectName(QStringLiteral("columnListAll"));
      m_noColumns = new QPushButton{tr("None"), this};
      m_noColumns->setObjectName(QStringLiteral("columnListNone"));
      m_noColumns->setToolTip(tr("Uncheck the listed columns"));
      groupRow->addWidget(m_allColumns);
      groupRow->addWidget(m_noColumns);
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
    m_columns->setObjectName(QStringLiteral("columnList"));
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
    m_group = new QPushButton{tr("Group as"), this};
    m_group->setObjectName(QStringLiteral("group"));
    m_group->setToolTip(tr("Combine the selected columns into one outlet"));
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
    m_ungroup->setToolTip(tr("Split the selected groups"));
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

    m_suggestGroups = new QPushButton{tr("Group by name"), this};
    m_suggestGroups->setObjectName(QStringLiteral("suggestGroups"));
    m_suggestGroups->setToolTip(tr("x y z, r g b, yaw pitch roll..."));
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

    // An action of its own, on the row under them: the page is too narrow
    // for one row of six
    auto* convertRow = new QHBoxLayout;
    m_convert = new QPushButton{tr("Convert to automations..."), this};
    m_convert->setObjectName(QStringLiteral("convert"));
    convertRow->addWidget(m_convert);
    convertRow->addStretch(1);
    form->addRow(convertRow);
    connect(m_convert, &QPushButton::clicked, this, [this] {
      // The action of the process's menu, as the plug-ins registered it
      auto& actions = m_ctx.app.interfaces<Process::OfflineActionList>();
      if(auto* act = actions.get(ConvertToAutomations::static_concreteKey()))
        act->apply(const_cast<ProcessModel&>(process()), m_ctx);
    });
    connect(m_columnSearch, &QLineEdit::textChanged, this, [this](const QString& text) {
      for(int i = 0; i < m_columns->count(); i++)
        m_columns->item(i)->setHidden(
            !text.isEmpty()
            && !m_columns->item(i)->text().contains(text, Qt::CaseInsensitive));
    });
  }

  // The rows at the top of their page
  for(auto* v : {sourcePage, playbackPage, columnsPage})
    v->addStretch(1);

  // The GPU outputs: with the gfx plug-in
  if constexpr(ProcessModel::gpuAvailable())
  {
    auto* gpuPage = new QWidget{this};
    gpuPage->setObjectName(QStringLiteral("gpuPage"));
    auto* gl = new QVBoxLayout{gpuPage};
    gl->setContentsMargins(8, 8, 8, 8);
    gl->addWidget(new GpuOutputsEditor{proc, ctx, gpuPage});
    addTab(gpuPage, tr("GPU outputs"));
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
    updateScale();
  });
  con(proc, &ProcessModel::timeScaleChanged, this, [this] { updateScale(); });
  con(proc, &ProcessModel::rangeChanged, this, [this] { updateScale(); });
  if(auto* itv = qobject_cast<Scenario::IntervalModel*>(proc.parent()))
    con(itv->duration, &Scenario::IntervalDurations::defaultDurationChanged, this,
        [this] { updateScale(); });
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

void SettingsTabs::alignLabels()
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
    const int indent = depth * score::FlatHeaderButton::arrowX;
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

SettingsTabs::~SettingsTabs() = default;

void SettingsTabs::setFile(const QString& path)
{
  const QString source = score::relativizeFilePath(path, m_ctx);
  if(source == process().source())
    return;

  const auto& readers = m_ctx.app.interfaces<ReaderList>();
  const Reader* reader = readers.forPath(path);
  if(!reader)
  {
    m_choosing.clear();
    ++m_chooseToken;
    updateSource();
    applyFile(path, source, {}, 0, std::nullopt);
    return;
  }

  // Off the GUI: a probe reads the file. Meanwhile the chip says so; a newer
  // choice, or another file given to the process, makes this one stale.
  struct Job
  {
    QPointer<SettingsTabs> self;
    const Reader* reader{};
    QString path;
    QString source;
    //! The process's file when asked: if it changed, the answer is stale
    QString current;
    Recipe old;
    std::vector<std::string> columns;
    uint64_t token{};
  };
  m_choosing = path;
  auto job = std::make_shared<Job>(Job{
      this, reader, path, source, process().source(), process().recipe(), m_fileColumns,
      ++m_chooseToken});
  updateSource();
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    Recipe r;
    int64_t size{};
    std::optional<ColumnList> columns;
    readerJob.run(error, [&] {
      // The settings in place still hold for a file of the same columns, read
      // the same way; for any other, those its probe suggests
      std::optional<Probe> same;
      if(job->old.format == job->reader->format() && !job->columns.empty())
        same = job->reader->reprobe(job->path, job->old, error);
      if(same && same->names == job->columns)
        r = job->old;
      else if(auto p = job->reader->probe(job->path, error))
        r = p->suggested;
      else
        r.format = job->reader->format();
      // Over the memory budget, a file is not embedded
      size = job->reader->memoryEstimate(job->path, r);
      // Its outlets, made with the command
      columns = readColumns(*job->reader, job->path, r);
    });
    if(r.format.isEmpty())
      r.format = job->reader->format();
    reply.post([job, r = std::move(r), size, columns = std::move(columns)]() mutable {
      auto* self = job->self.data();
      if(!self || self->m_chooseToken != job->token)
        return;
      self->m_choosing.clear();
      self->updateSource();
      if(self->process().source() != job->current)
        return;
      self->applyFile(job->path, job->source, std::move(r), size, columns);
    });
  });
}

void SettingsTabs::applyFile(
    const QString& path, const QString& source, Recipe r, int64_t size,
    const std::optional<ColumnList>& columns)
{
  if(source == process().source())
    return;
  // Embedded: the new file embedded too, or linked, as asked each time
  bool embed = false;
  if(process().storage() == StorageMode::Embedded)
  {
    const QPointer<SettingsTabs> self{this};
    const auto answer = askEmbedNewFile(path, this);
    if(!self || !answer || source == process().source())
      return;
    embed = *answer;
    const int64_t budget = m_ctx.app.settings<Settings::Model>().memoryBudgetBytes();
    if(embed && size > budget)
    {
      embed = false;
      warnLinkedNotEmbedded(path, size, budget);
    }
  }
  changeFile(
      process(), m_ctx, source, r, embed, nullptr, nullptr, nullptr, nullptr,
      columnsRead(columns));
}

void SettingsTabs::updateSource()
{
  m_sourceForm->setRowVisible(m_reading, !m_choosing.isEmpty());
  if(!m_choosing.isEmpty())
  {
    m_source->setText(QFileInfo{m_choosing}.fileName());
    m_source->setToolTip(m_choosing);
    return;
  }
  const QString& src = process().source();
  const QString name = src.isEmpty() ? tr("No file") : QFileInfo{src}.fileName();
  m_source->setText(name);
  m_source->setToolTip(src);
}

void SettingsTabs::updateStorage()
{
  const auto& p = process();
  const bool embedded = p.storage() == StorageMode::Embedded;
  m_storageState->setText(embedded ? tr("Embedded") : tr("Linked"));
  m_embed->setVisible(!embedded);
  m_embed->setEnabled(canEmbed(p));
  m_reload->setEnabled(!embedded && !p.source().isEmpty());
  m_reveal->setEnabled(!p.source().isEmpty());
  const QString refused = cannotConvert(p);
  m_convert->setEnabled(bool(p.table()) && refused.isEmpty());
  m_convert->setToolTip(
      refused.isEmpty() ? tr("One automation per numeric outlet") : refused);

  if(const auto& s = p.stream())
  {
    QString text = tr("Streaming %1 rows from disk").arg(QLocale{}.toString(s->schema.rows));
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
    QStringList bad;
    if(const auto& t = p.table())
    {
      if(QString m = malformedText(t->malformed); !m.isEmpty())
        bad << m;
      // Said where the order is chosen
      if(t->lateRows > 0)
        bad << tr("%n late row(s) left out: earlier than a row before", nullptr,
                  int(std::min<int64_t>(t->lateRows, INT32_MAX)));
    }
    m_malformed->setText(bad.join(QChar('\n')));
    m_sourceForm->setRowVisible(m_malformed, !bad.isEmpty());
  }

  if(p.changedColumns() && !p.columnChange().empty())
  {
    m_columnChangeText->setText(
        tr("The file's columns changed.") + QChar('\n') + p.columnChangeText());
    m_sourceForm->setRowVisible(m_columnChange, true);
  }
  else
  {
    m_sourceForm->setRowVisible(m_columnChange, false);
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

void SettingsTabs::probeFileColumns()
{
  const auto& p = process();
  const auto clear = [this] {
    m_probeKey = {};
    ++m_probeToken;
    m_probing = false;
    m_fileColumns.clear();
    m_fileTypes.clear();
    m_preview.clear();
    m_parts.clear();
    m_partLabels.clear();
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
    m_fileTypes.clear();
    m_preview.clear();
    m_parts.clear();
    m_partLabels.clear();
  }
  m_probeKey = key;
  m_probing = true;

  // Off the GUI: a sheet read whole, a file another read holds
  struct Job
  {
    QPointer<SettingsTabs> self;
    const Reader* reader{};
    QString path;
    Recipe recipe;
    uint64_t token{};
  };
  auto job = std::make_shared<Job>(Job{this, reader, path, p.recipe(), ++m_probeToken});
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    std::optional<Probe> probe;
    readerJob.run(error, [&] { probe = job->reader->reprobe(job->path, job->recipe, error); });
    reply.post([job, probe = std::move(probe)]() mutable {
      auto* self = job->self.data();
      if(!self || self->m_probeToken != job->token)
        return;
      self->m_probing = false;
      self->m_fileColumns.clear();
      self->m_fileTypes.clear();
      self->m_preview.clear();
      self->m_parts.clear();
      self->m_partLabels.clear();
      if(probe)
      {
        self->m_partLabels.reserve(probe->parts.size());
        for(std::size_t i = 0; i < probe->parts.size(); i++)
          self->m_partLabels.push_back(partLabel(*probe, i));
        self->m_parts = std::move(probe->parts);
        self->m_fileColumns = std::move(probe->names);
        self->m_fileTypes = std::move(probe->types);
        self->m_preview = std::move(probe->preview);
      }
      self->updateRecipe();
    });
  });
}

void SettingsTabs::updateRecipe()
{
  const auto& p = process();
  const auto& r = p.recipe();
  // The recipe reads the file: an embedded table is not read again
  const bool editable = p.storage() == StorageMode::Reference && !p.source().isEmpty();

  {
    const QSignalBlocker b{m_part};
    m_part->clear();
    for(std::size_t i = 0; i < m_parts.size(); i++)
      m_part->addItem(m_partLabels[i], m_parts[i]);
    // No part in the recipe: the reader reads its first one
    int idx = r.sheetOrDataset.isEmpty() ? 0 : m_part->findData(r.sheetOrDataset);
    if(idx < 0 && !m_parts.empty())
    {
      m_part->addItem(r.sheetOrDataset, r.sheetOrDataset);
      idx = m_part->count() - 1;
    }
    m_part->setCurrentIndex(idx);
    m_part->setEnabled(editable && !m_choosingPart);
    m_sourceForm->setRowVisible(m_part, m_parts.size() > 1);
  }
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
            only ? tr("Only column read, cannot be the time")
                 : QString{});
      }
  }
  const bool byRow = r.timeColumn >= 0 && atRate(r.order);
  {
    const QSignalBlocker b{m_timeUnit};
    m_timeUnit->setCurrentIndex(m_timeUnit->findData(int(r.timeUnit)));
    m_timeUnit->setEnabled(editable);
    // Without a time column there is no unit, nor by row number
    m_timeForm->setRowVisible(m_timeUnit, r.timeColumn >= 0 && !byRow);
  }
  {
    showRowOrder(r.order, *m_rowOrder, *m_reverseRows);
    // How the file is read: an embedded table stays as it was read
    m_rowOrder->setEnabled(editable);
    m_reverseRows->setEnabled(editable && r.order != RowOrder::Sorted);
    m_timeForm->setRowVisible(m_rowOrder->parentWidget(), r.timeColumn >= 0);
  }
  {
    const QSignalBlocker b{m_rate};
    // Without a time column or by row number, the rows; with sample indices,
    // the samples. Otherwise the times say it all: no rate.
    const bool samples
        = r.timeColumn >= 0 && !byRow && r.timeUnit == TimeUnit::SampleIndex;
    m_rate->setValue(r.rate);
    m_rate->setSuffix(samples ? tr(" samples/s") : tr(" rows/s"));
    m_rate->setEnabled(editable);
    m_rate->setToolTip(
        samples ? tr("Samples per second of the time column")
                : tr("Rows per second in score: how long the rows last"));
    m_timeForm->setRowVisible(m_rateRow, r.timeColumn < 0 || samples || byRow);
  }
  updateScale();
}

void SettingsTabs::updateScale()
{
  const auto& p = process();
  const auto& r = p.recipe();
  {
    // The rows played, of those there are
    const Table* t = p.stream() ? &p.stream()->schema : p.table().get();
    m_rowRange->setRows(t ? t->rows : -1);
    m_rowRange->setValue(p.range());
    m_rowRange->setEnabled(t && t->rows > 0);
  }
  m_scale->setValue(p.timeScale());
  m_scale->setCalendarAvailable(timesAreDates(r));
  // At a rate the rate says how long the rows last: the scale only when it
  // is not 1:1, from a document made otherwise
  const bool rated = r.timeColumn < 0 || atRate(r.order);
  m_timeForm->setRowVisible(m_scaleRow, !rated || !p.timeScale().identity());
  m_rateResult->setVisible(rated);
  const auto d = p.scaledDuration();
  auto* itv = qobject_cast<Scenario::IntervalModel*>(p.parent());
  if(!d)
  {
    m_scaleResult->clear();
    m_rateResult->clear();
    m_timeForm->setRowVisible(m_boxRow, false);
    return;
  }
  const double seconds = d->impl / ossia::flicks_per_second<double>;
  m_scaleResult->setText(durationText(seconds));
  m_rateResult->setText(durationText(seconds));
  const bool other = itv && itv->duration.defaultDuration() != *d;
  if(other)
  {
    QString text = tr("Box %1").arg(durationText(
        itv->duration.defaultDuration().impl / ossia::flicks_per_second<double>));
    m_boxResult->setText(text);
    // Following the box, the box decides how fast the rows play
    m_boxResult->setToolTip(
        p.timing() == Timing::FollowsParent
            ? tr("The rows follow the box: they last what the box lasts")
            : tr("The rows play at their own clock, past the box or short of it"));
  }
  m_timeForm->setRowVisible(m_boxRow, other);
}

void SettingsTabs::updateColumns()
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
    // Its unit, and its type when it is not a number
    QStringList detail;
    if(!c.unit.empty())
      detail << unitLabel(c.unit);
    const bool number = c.storage == Storage::Numeric
                        && (c.type == ossia::val_type::FLOAT || c.type == ossia::val_type::INT);
    if(!number)
      detail << columnTypeText(c);
    if(!detail.isEmpty())
      label += QStringLiteral(" (%1)").arg(detail.join(QStringLiteral(", ")));
    if(groupOf[i] >= 0)
      label += tr(" in %1").arg(QString::fromStdString(process().groups()[groupOf[i]].name));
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

std::vector<int> SettingsTabs::selectedRows() const
{
  std::vector<int> rows;
  for(int i = 0; i < m_columns->count(); i++)
    if(m_columns->item(i)->isSelected())
      rows.push_back(i);
  return rows;
}

void SettingsTabs::updateGroupButtons()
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

void SettingsTabs::fitColumns()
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

void SettingsTabs::submitRecipe(Recipe r)
{
  const auto& p = process();
  if(r == p.recipe())
    return;
  // The same columns: the outlets stay, without reading the file
  if(p.columnsKnown() && sameColumnsRead(r, p.recipe()))
  {
    m_disp.submit(new SetRecipe{p, std::move(r), std::optional{p.expectedColumns()}});
    return;
  }
  withColumns(r, [this, r](const std::optional<ColumnList>& columns) {
    if(r != process().recipe())
      m_disp.submit(new SetRecipe{process(), r, columns});
  });
}

void SettingsTabs::withColumns(
    const Recipe& r, std::function<void(const std::optional<ColumnList>&)> then)
{
  const auto& p = process();
  ++m_columnsToken;
  const QString path = score::locateFilePath(p.source(), m_ctx);
  const auto& readers = m_ctx.app.interfaces<ReaderList>();
  const Reader* reader = r.format.isEmpty() ? nullptr : readers.forFormat(r.format);
  if(!reader)
    reader = readers.forPath(path);
  if(p.storage() == StorageMode::Embedded || p.source().isEmpty() || !reader)
  {
    then(std::nullopt);
    return;
  }
  struct Job
  {
    QPointer<SettingsTabs> self;
    const Reader* reader{};
    QString path;
    QString source;
    Recipe recipe, current;
    uint64_t token{};
    std::function<void(const std::optional<ColumnList>&)> then;
  };
  auto job = std::make_shared<Job>(
      Job{this, reader, path, p.source(), r, p.recipe(), m_columnsToken, std::move(then)});
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    std::optional<ColumnList> columns;
    QString error;
    readerJob.run(error, [&] { columns = readColumns(*job->reader, job->path, job->recipe); });
    reply.post([job, columns = std::move(columns)] {
      auto* self = job->self.data();
      if(!self || self->m_columnsToken != job->token)
        return;
      const auto& p = self->process();
      // Another file, or read otherwise, meanwhile: these columns are not its
      if(p.source() != job->source || p.recipe() != job->current
         || p.storage() == StorageMode::Embedded)
      {
        self->updateRecipe();
        return;
      }
      job->then(columns);
    });
  });
}

void SettingsTabs::choosePart(const QString& part)
{
  const auto& p = process();
  if(part == p.recipe().sheetOrDataset
     || (p.recipe().sheetOrDataset.isEmpty() && !m_parts.empty() && part == m_parts.front()))
    return;
  const QString path = score::locateFilePath(p.source(), m_ctx);
  const Reader* reader = readerFor(p, path);
  if(!reader)
    return;

  // Its own columns and time column: those its probe suggests, read with the
  // file's settings (header, skipped rows) as they are
  struct Job
  {
    QPointer<SettingsTabs> self;
    const Reader* reader{};
    QString path;
    QString source;
    Recipe hint;
    uint64_t token{};
  };
  Recipe hint = p.recipe();
  hint.sheetOrDataset = part;
  auto job = std::make_shared<Job>(
      Job{this, reader, path, p.source(), std::move(hint), ++m_partToken});
  m_choosingPart = true;
  m_part->setEnabled(false);
  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    std::optional<Probe> probe;
    // The recipe of the part, and its columns: its outlets, with the command
    Recipe r;
    std::optional<ColumnList> columns;
    const bool read = readerJob.run(error, [&] {
      probe = job->reader->reprobe(job->path, job->hint, error);
      if(probe)
      {
        r = probe->suggested;
        r.header = job->hint.header;
        r.skipRows = job->hint.skipRows;
        r.delimiter = job->hint.delimiter;
        // Another table of the same file: in the order chosen for it
        r.order = job->hint.order;
        columns = readColumns(*job->reader, job->path, r);
      }
    });
    // Thrown: as a part that cannot be read
    if(!read)
      probe.reset();
    reply.post([job, probe = std::move(probe), error, r = std::move(r),
                columns = std::move(columns)]() mutable {
      auto* self = job->self.data();
      if(!self || self->m_partToken != job->token)
        return;
      self->m_choosingPart = false;
      const auto& p = self->process();
      if(!probe || probe->suggested.sheetOrDataset != job->hint.sheetOrDataset
         || p.source() != job->source)
      {
        if(!probe)
          qWarning() << "Dataset:" << error;
        // Back to the part the process reads
        self->updateRecipe();
        return;
      }
      // Embedded, the file is not read: the outlets stay
      if(self->process().storage() == StorageMode::Embedded)
        columns.reset();
      changeTable(self->process(), self->m_ctx, r, columnsRead(columns));
      self->updateRecipe();
    });
  });
}

void SettingsTabs::submitColumns()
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
