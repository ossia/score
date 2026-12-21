#include "GpuOutputsEditor.hpp"

#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <QComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>

#include <algorithm>

namespace Dataset
{
namespace
{
//! The column of the table a source reads, as resolveOutput finds it
int columnOf(const GpuSource& s, std::span<const ColumnInfo> cols) noexcept
{
  const int n = std::ssize(cols);
  if(s.column.empty())
    return s.index >= 0 && s.index < n ? s.index : -1;
  if(s.index >= 0 && s.index < n && cols[s.index].name == s.column)
    return s.index;
  for(int c = 0; c < n; c++)
    if(cols[c].name == s.column)
      return c;
  return -1;
}

//! "Buffer (16 B)", "points (geometry, 12 B)": the kind only when the name
//! does not say it
QString outputSummary(const GpuOutput& o, const ResolvedOutput& r)
{
  const QString name = QString::fromStdString(o.name);
  const QString kind
      = o.kind == GpuOutputKind::Buffer ? QObject::tr("buffer") : QObject::tr("geometry");
  QStringList details;
  if(!name.contains(kind, Qt::CaseInsensitive))
    details.push_back(kind);
  if(!r.strides.empty())
    details.push_back(QObject::tr("%1 B").arg(r.strides[0]));
  return details.isEmpty() ? name
                           : QStringLiteral("%1 (%2)").arg(name, details.join(QStringLiteral(", ")));
}

//! Why fields of @p r are left out, one per line
QString droppedText(const ResolvedOutput& r)
{
  QStringList lines;
  for(const auto& d : r.dropped)
    lines.push_back(d.reason);
  return lines.join('\n');
}

const char* const packingNames[]{"std430", "std140", "Tight", "Custom stride"};
}

GpuOutputsEditor::GpuOutputsEditor(
    const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_process{proc}
    , m_ctx{ctx}
    , m_disp{ctx.commandStack}
{
  setObjectName(QStringLiteral("gpuOutputsEditor"));
  auto* lay = new QVBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(4);

  // The outputs
  {
    auto* row = new QHBoxLayout;
    row->setSpacing(2);
    m_addBuffer = new QPushButton{tr("Add buffer"), this};
    m_addBuffer->setObjectName(QStringLiteral("gpuAddBuffer"));
    score::setHelp(
        m_addBuffer, tr("A GPU buffer of columns, for a Buffer view or a compute shader"));
    m_addGeometry = new QPushButton{tr("Add geometry"), this};
    m_addGeometry->setObjectName(QStringLiteral("gpuAddGeometry"));
    score::setHelp(
        m_addGeometry,
        tr("Vertices made of columns, for a scene or a render pipeline. "
           "A row missing a value has no vertex: points skip it, a line strip breaks "
           "there, lines and triangles lose the primitive it is in"));
    m_duplicate = new QPushButton{tr("Duplicate"), this};
    m_duplicate->setObjectName(QStringLiteral("gpuDuplicate"));
    m_remove = new QPushButton{tr("Remove"), this};
    m_remove->setObjectName(QStringLiteral("gpuRemove"));
    row->addWidget(m_addBuffer);
    row->addWidget(m_addGeometry);
    row->addWidget(m_duplicate);
    row->addWidget(m_remove);
    row->addStretch(1);
    lay->addLayout(row);

    const auto add = [this](GpuOutputKind kind) {
      auto outs = m_process.gpuOutputs();
      if(std::ssize(outs) >= maxGpuOutputs)
        return;
      auto o = newGpuOutput(kind, outs);
      m_currentKey = o.key;
      outs.push_back(std::move(o));
      submit(std::move(outs));
    };
    connect(m_addBuffer, &QPushButton::clicked, this, [add] { add(GpuOutputKind::Buffer); });
    connect(m_addGeometry, &QPushButton::clicked, this, [add] {
      add(GpuOutputKind::Geometry);
    });
    connect(m_duplicate, &QPushButton::clicked, this, [this] {
      auto outs = m_process.gpuOutputs();
      const auto* cur = current();
      if(!cur || std::ssize(outs) >= maxGpuOutputs)
        return;
      auto copy = *cur;
      copy.key = newGpuOutput(copy.kind, outs).key;
      copy.name += "_2";
      m_currentKey = copy.key;
      outs.push_back(std::move(copy));
      submit(std::move(outs));
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
      auto outs = m_process.gpuOutputs();
      const auto it = std::ranges::find_if(
          outs, [this](const GpuOutput& o) { return o.key == m_currentKey; });
      if(it == outs.end())
        return;
      const auto at = it - outs.begin();
      outs.erase(it);
      // The one after it, or before it, is shown
      m_currentKey = outs.empty() ? -1 : outs[std::min<std::size_t>(at, outs.size() - 1)].key;
      submit(std::move(outs));
    });

    m_list = new QListWidget{this};
    m_list->setObjectName(QStringLiteral("gpuOutputList"));
    // About three rows: one output is edited at a time
    m_list->setMaximumHeight(3 * (fontMetrics().height() + 6) + 2 * m_list->frameWidth());
    lay->addWidget(m_list);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
      if(m_updating)
        return;
      const auto& outs = m_process.gpuOutputs();
      m_currentKey = row >= 0 && row < std::ssize(outs) ? outs[row].key : -1;
      updateOutput();
    });
  }

  // The output shown
  m_details = new QWidget{this};
  auto* dl = new QVBoxLayout{m_details};
  dl->setContentsMargins(0, 0, 0, 0);
  dl->setSpacing(4);
  lay->addWidget(m_details, 1);
  {
    m_form = new QFormLayout;
    m_form->setContentsMargins(0, 0, 0, 0);
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    dl->addLayout(m_form);

    m_name = new QLineEdit{m_details};
    m_name->setObjectName(QStringLiteral("gpuName"));
    m_name->setToolTip(tr("Outlet name, no spaces"));
    m_form->addRow(tr("Name"), m_name);
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
      const auto name = m_name->text().trimmed().toStdString();
      edit([&](GpuOutput& o) {
        if(!name.empty())
          o.name = name;
      });
    });

    auto* packRow = new QHBoxLayout;
    packRow->setSpacing(2);
    m_packing = new QComboBox{m_details};
    m_packing->setObjectName(QStringLiteral("gpuPacking"));
    for(int i = 0; i < 4; i++)
      m_packing->addItem(QString::fromLatin1(packingNames[i]), i);
    score::setHelp(
        m_packing, QString{},
        tr("<b>Packing</b> of the fields in an element. <i>std430</i>, <i>std140</i>: as a "
           "GLSL struct in a storage or uniform block reads them; halves and bytes go in "
           "32-bit words (unpackHalf2x16, unpackUnorm4x8). <i>Tight</i>: one after the "
           "other, aligned to 4 bytes: what vertex attributes read. <i>Custom stride</i>: "
           "tight, with the bytes per element given."));
    packRow->addWidget(m_packing, 1);
    m_stride = new QSpinBox{m_details};
    m_stride->setObjectName(QStringLiteral("gpuStride"));
    m_stride->setRange(4, 1 << 16);
    m_stride->setSingleStep(4);
    m_stride->setSuffix(tr(" B"));
    m_stride->setToolTip(tr("Bytes per element, at least what its fields take"));
    packRow->addWidget(m_stride);
    m_form->addRow(tr("Packing"), packRow);
    connect(m_packing, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(m_updating)
        return;
      edit([&](GpuOutput& o) {
        o.packing = GpuPacking(i);
        if(o.packing == GpuPacking::Custom && o.stride <= 0)
        {
          const auto r = resolveOutput(o, m_process.table() ? PackRows::of(*m_process.table()) : PackRows{});
          o.stride = r.strides.empty() ? 16 : int32_t(r.strides[0]);
        }
      });
    });
    connect(m_stride, &QSpinBox::editingFinished, this, [this] {
      edit([&](GpuOutput& o) { o.stride = m_stride->value(); });
    });

    m_primitive = new QComboBox{m_details};
    m_primitive->setObjectName(QStringLiteral("gpuPrimitive"));
    m_primitive->addItems({tr("Points"), tr("Lines"), tr("Line strip"), tr("Triangles")});
    m_form->addRow(tr("Primitive"), m_primitive);
    connect(m_primitive, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(m_updating)
        return;
      edit([&](GpuOutput& o) { o.primitive = GpuPrimitive(i); });
    });

    auto* rowsRow = new QHBoxLayout;
    rowsRow->setSpacing(2);
    m_extent = new QComboBox{m_details};
    m_extent->setObjectName(QStringLiteral("gpuExtent"));
    m_extent->addItem(tr("All"), int(GpuExtent::All));
    m_extent->addItem(tr("Up to current row"), int(GpuExtent::Trail));
    m_extent->addItem(tr("Around current row"), int(GpuExtent::Window));
    m_extent->addItem(tr("Starting from current row"), int(GpuExtent::From));
    m_extent->setItemData(
        3,
        tr("The rows from the one playing on: the first element is the row "
           "playing. Past the last row of the table, a buffer's elements are "
           "missing (NaN as a float, 0 otherwise)."),
        Qt::ToolTipRole);
    rowsRow->addWidget(m_extent, 1);
    m_window = new QSpinBox{m_details};
    m_window->setObjectName(QStringLiteral("gpuWindow"));
    m_window->setRange(0, 1 << 30);
    m_window->setSuffix(tr(" rows"));
    rowsRow->addWidget(m_window);
    m_form->addRow(tr("Rows"), rowsRow);
    connect(m_extent, &QComboBox::currentIndexChanged, this, [this] {
      if(m_updating)
        return;
      edit([&](GpuOutput& o) { o.extent = GpuExtent(m_extent->currentData().toInt()); });
    });
    connect(m_window, &QSpinBox::editingFinished, this, [this] {
      edit([&](GpuOutput& o) { o.windowRows = m_window->value(); });
    });

    auto* fieldRow = new QHBoxLayout;
    fieldRow->setSpacing(2);
    m_addField = new QPushButton{tr("Add field"), m_details};
    m_addField->setObjectName(QStringLiteral("gpuAddField"));
    m_removeField = new QPushButton{tr("Remove field"), m_details};
    m_removeField->setObjectName(QStringLiteral("gpuRemoveField"));
    fieldRow->addWidget(m_addField);
    fieldRow->addWidget(m_removeField);
    fieldRow->addStretch(1);
    dl->addLayout(fieldRow);
    connect(m_addField, &QPushButton::clicked, this, [this] {
      edit([&](GpuOutput& o) {
        if(std::ssize(o.fields) >= maxGpuFields)
          return;
        GpuField f;
        f.name = "field" + std::to_string(o.fields.size());
        if(o.kind == GpuOutputKind::Geometry)
          f.semantic = o.fields.empty() ? GpuSemantic::Position : GpuSemantic::Custom;
        o.fields.push_back(std::move(f));
      });
    });
    connect(m_removeField, &QPushButton::clicked, this, [this] {
      const int row = m_grid->currentRow();
      edit([&](GpuOutput& o) {
        if(row >= 0 && row < std::ssize(o.fields))
          o.fields.erase(o.fields.begin() + row);
      });
    });

    m_grid = new QTableWidget{m_details};
    m_grid->setObjectName(QStringLiteral("gpuFields"));
    m_grid->setSelectionMode(QAbstractItemView::SingleSelection);
    // A click on a cell of a column puts it in the field or takes it out; a
    // number typed there moves it
    m_grid->setEditTriggers(
        QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    m_grid->verticalHeader()->setVisible(false);
    m_grid->horizontalHeader()->setMinimumSectionSize(28);
    m_grid->horizontalHeader()->setDefaultSectionSize(44);
    score::setHelp(
        m_grid, tr("Click a cell to add or remove the column"),
        tr("<b>Fields</b>. A cell holds the position of the column in the field. Click "
           "it to add the column last or take it out, type a number in it to move it "
           "there. A buffer field "
           "takes any number of columns (more than 4 is an array); a geometry "
           "attribute 1 to 4. Fields of one binding are interleaved; each binding is a "
           "plane of its own."));
    dl->addWidget(m_grid, 1);
    connect(m_grid, &QTableWidget::cellClicked, this, [this](int row, int column) {
      if(column >= FirstSourceColumn)
        toggle(row, column);
    });
    connect(m_grid, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
      if(column == NameColumn)
        if(auto* item = m_grid->item(row, column))
          m_grid->editItem(item);
    });
    connect(m_grid, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
      if(m_updating)
        return;
      const int row = item->row();
      const int column = item->column();
      if(column == NameColumn)
      {
        const auto name = item->text().trimmed().toStdString();
        edit([&](GpuOutput& o) {
          if(row < std::ssize(o.fields))
            o.fields[row].name = name;
        });
      }
      else if(column >= FirstSourceColumn)
      {
        bool ok = false;
        const int position = item->text().trimmed().toInt(&ok);
        if(ok || item->text().trimmed().isEmpty())
          moveTo(row, column, ok ? position : 0);
        else
          updateGrid();
      }
    });

    m_layout = new QPlainTextEdit{m_details};
    m_layout->setObjectName(QStringLiteral("gpuLayout"));
    m_layout->setReadOnly(true);
    m_layout->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_layout->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    // The field lines of layoutText start with a tab: two characters in
    m_layout->setTabStopDistance(2 * m_layout->fontMetrics().horizontalAdvance(QChar(' ')));
    m_layout->setMaximumHeight(8 * m_layout->fontMetrics().lineSpacing());
    m_layout->setToolTip(tr("Select and copy the struct into a compute shader"));
    dl->addWidget(m_layout);
  }

  con(proc, &ProcessModel::gpuOutputsChanged, this, [this] { updateList(); });
  con(proc, &ProcessModel::tableChanged, this, [this] {
    updateSources();
    updateList();
  });
  updateSources();
  updateList();
}

GpuOutputsEditor::~GpuOutputsEditor() = default;

void GpuOutputsEditor::setCurrentKey(int key)
{
  m_currentKey = key;
  updateList();
}

const GpuOutput* GpuOutputsEditor::current() const
{
  for(const auto& o : m_process.gpuOutputs())
    if(o.key == m_currentKey)
      return &o;
  return nullptr;
}

void GpuOutputsEditor::submit(GpuOutputs outs)
{
  normalizeGpuOutputs(outs);
  if(outs == m_process.gpuOutputs())
  {
    // Nothing to do: show what is there again (a refused edit)
    updateList();
    return;
  }
  m_disp.submit(new SetGpuOutputs{m_process, std::move(outs), m_ctx});
}

template <typename F>
void GpuOutputsEditor::edit(F&& f)
{
  auto outs = m_process.gpuOutputs();
  for(auto& o : outs)
    if(o.key == m_currentKey)
    {
      f(o);
      submit(std::move(outs));
      return;
    }
}

void GpuOutputsEditor::updateSources()
{
  // A grid column each: a table of thousands of numbers a row shows the first
  // ones, and those its outputs use
  static constexpr std::size_t maxGridSources = 256;
  static constexpr uint32_t maxGridComponents = 64;
  m_sources.clear();
  if(const auto& t = m_process.table())
  {
    for(int c = 0; c < std::ssize(t->columns); c++)
    {
      const auto& info = t->columns[c];
      if(info.storage != Storage::Numeric)
        continue;
      for(uint32_t k = 0; k < std::min(info.width, maxGridComponents); k++)
        if(m_sources.size() < maxGridSources)
          m_sources.push_back({GpuSource::Column, info.name, c, int32_t(k), 0.f});
    }
    for(const auto& o : m_process.gpuOutputs())
      for(const auto& f : o.fields)
        for(const auto& s : f.sources)
          if(const int c = s.kind == GpuSource::Column ? columnOf(s, t->columns) : -1;
             c >= 0 && std::ranges::none_of(m_sources, [&](const GpuSource& x) {
               return x.index == c && x.component == s.component;
             }))
            m_sources.push_back({GpuSource::Column, t->columns[c].name, c, s.component, 0.f});
  }
  m_sources.push_back({GpuSource::Time, {}, -1, 0, 0.f});
  m_sources.push_back({GpuSource::Index, {}, -1, 0, 0.f});
}

void GpuOutputsEditor::updateList()
{
  const auto& outs = m_process.gpuOutputs();
  if(!current())
    m_currentKey = outs.empty() ? -1 : outs.front().key;
  const PackRows rows
      = m_process.table() ? PackRows::of(*m_process.table()) : PackRows{};
  {
    m_updating = true;
    const QSignalBlocker b{m_list};
    m_list->clear();
    int row = -1;
    for(int i = 0; i < std::ssize(outs); i++)
    {
      const auto resolved = resolveOutput(outs[i], rows);
      auto* item = new QListWidgetItem{outputSummary(outs[i], resolved), m_list};
      item->setData(Qt::UserRole, outs[i].key);
      if(!resolved.dropped.empty())
      {
        item->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
        item->setToolTip(droppedText(resolved));
      }
      if(outs[i].key == m_currentKey)
        row = i;
    }
    m_list->setCurrentRow(row);
    m_updating = false;
  }
  const bool full = std::ssize(outs) >= maxGpuOutputs;
  const QString fullText = tr("At most %1 GPU outputs").arg(maxGpuOutputs);
  m_addBuffer->setEnabled(!full);
  m_addBuffer->setToolTip(full ? fullText : QString{});
  m_addGeometry->setEnabled(!full);
  m_addGeometry->setToolTip(full ? fullText : QString{});
  m_duplicate->setToolTip(full ? fullText : QString{});
  m_duplicate->setEnabled(!full && current());
  m_remove->setEnabled(current());
  updateOutput();
}

void GpuOutputsEditor::updateOutput()
{
  const auto* o = current();
  m_details->setEnabled(o);
  m_updating = true;
  {
    const QSignalBlocker b1{m_name}, b2{m_packing}, b3{m_stride}, b4{m_primitive},
        b5{m_extent}, b6{m_window};
    const bool geometry = o && o->kind == GpuOutputKind::Geometry;
    const bool streamed = bool(m_process.stream());
    m_name->setText(o ? QString::fromStdString(o->name) : QString{});
    m_packing->setCurrentIndex(o ? int(o->packing) : 0);
    m_stride->setValue(o ? std::max(4, o->stride) : 16);
    m_form->setRowVisible(m_primitive, geometry);
    m_primitive->setCurrentIndex(o ? int(o->primitive) : 0);
    if(auto* m = qobject_cast<QStandardItemModel*>(m_extent->model()))
    {
      // A trail is for vertices; all the rows of a streamed table are not in
      // memory
      m->item(1)->setEnabled(geometry);
      m->item(0)->setEnabled(!streamed);
      m->item(0)->setToolTip(streamed ? streamedExtentText() : QString{});
    }
    const auto extent = o ? o->extent : GpuExtent::All;
    m_extent->setCurrentIndex(m_extent->findData(int(extent)));
    m_window->setValue(o ? o->windowRows : 1024);
    m_window->setVisible(extent != GpuExtent::All);
    m_window->setMinimum(
        geometry && (extent == GpuExtent::Trail || extent == GpuExtent::From) && !streamed
            ? 0
            : 1);
    m_window->setSpecialValueText(m_window->minimum() == 0 ? tr("All") : QString{});
    m_stride->setVisible(o && o->packing == GpuPacking::Custom);
  }
  m_updating = false;
  updateGrid();
}

int GpuOutputsEditor::sourceAt(const GpuField& f, int column) const
{
  const int j = column - FirstSourceColumn;
  if(j < 0 || j >= std::ssize(m_sources))
    return -1;
  const auto& want = m_sources[j];
  const auto& t = m_process.table();
  for(int k = 0; k < std::ssize(f.sources); k++)
  {
    const auto& s = f.sources[k];
    if(s.kind != want.kind)
      continue;
    if(s.kind != GpuSource::Column)
      return k;
    if(t && s.component == want.component && columnOf(s, t->columns) == want.index)
      return k;
  }
  return -1;
}

void GpuOutputsEditor::toggle(int row, int column)
{
  const int j = column - FirstSourceColumn;
  if(j < 0 || j >= std::ssize(m_sources))
    return;
  edit([&](GpuOutput& o) {
    if(row < 0 || row >= std::ssize(o.fields))
      return;
    auto& f = o.fields[row];
    if(const int k = sourceAt(f, column); k >= 0)
      f.sources.erase(f.sources.begin() + k);
    else if(o.kind == GpuOutputKind::Buffer || std::ssize(f.sources) < maxAttributeComponents)
      f.sources.push_back(m_sources[j]);
  });
}

void GpuOutputsEditor::moveTo(int row, int column, int position)
{
  const int j = column - FirstSourceColumn;
  if(j < 0 || j >= std::ssize(m_sources))
    return;
  edit([&](GpuOutput& o) {
    if(row < 0 || row >= std::ssize(o.fields))
      return;
    auto& f = o.fields[row];
    const int k = sourceAt(f, column);
    if(k < 0 && o.kind == GpuOutputKind::Geometry
       && std::ssize(f.sources) >= maxAttributeComponents)
      return;
    GpuSource s = k >= 0 ? f.sources[k] : m_sources[j];
    if(k >= 0)
      f.sources.erase(f.sources.begin() + k);
    if(position <= 0)
      return;
    const auto at = std::min<std::size_t>(std::size_t(position - 1), f.sources.size());
    f.sources.insert(f.sources.begin() + at, std::move(s));
  });
}

void GpuOutputsEditor::updateGrid()
{
  m_updating = true;
  const QSignalBlocker block{m_grid};
  const auto* o = current();
  const bool geometry = o && o->kind == GpuOutputKind::Geometry;
  const int columns = FirstSourceColumn + int(m_sources.size());
  if(m_grid->columnCount() != columns)
    m_grid->setColumnCount(columns);
  {
    QStringList headers{tr("Field"), tr("Semantic"), tr("Type"), tr("Binding")};
    const auto& t = m_process.table();
    for(int j = 0; j < std::ssize(m_sources); j++)
    {
      const auto& s = m_sources[j];
      QString h;
      if(s.kind == GpuSource::Time)
        h = tr("time");
      else if(s.kind == GpuSource::Index)
        h = tr("index");
      else
      {
        h = QString::fromStdString(s.column);
        if(t && s.index >= 0 && t->columns[s.index].width > 1)
          h += QStringLiteral("[%1]").arg(s.component);
      }
      headers.push_back(h);
    }
    m_grid->setHorizontalHeaderLabels(headers);
    for(int j = 0; j < std::ssize(m_sources); j++)
      if(auto* h = m_grid->horizontalHeaderItem(FirstSourceColumn + j))
        h->setToolTip(
            m_sources[j].kind == GpuSource::Time
                ? tr("The time of the row, in seconds from the first row")
            : m_sources[j].kind == GpuSource::Index ? tr("The index of the row, from 0")
                                                    : h->text());
  }
  m_grid->setColumnHidden(SemanticColumn, !geometry);

  const int rows = o ? int(o->fields.size()) : 0;
  if(m_grid->rowCount() != rows)
    m_grid->setRowCount(rows);
  const ResolvedOutput resolved
      = o ? resolveOutput(*o, m_process.table() ? PackRows::of(*m_process.table()) : PackRows{})
          : ResolvedOutput{};
  const auto pal = palette();
  for(int i = 0; i < rows; i++)
  {
    const auto& f = o->fields[i];
    // The name, with what is wrong when the field is left out
    auto* name = m_grid->item(i, NameColumn);
    if(!name)
    {
      name = new QTableWidgetItem;
      m_grid->setItem(i, NameColumn, name);
    }
    // A geometry attribute of a known semantic is named by it: greyed, not
    // edited
    const bool named = geometry && f.semantic != GpuSemantic::Custom;
    name->setText(named ? semanticName(f.semantic) : QString::fromStdString(f.name));
    name->setForeground(named ? pal.brush(QPalette::Disabled, QPalette::Text) : QBrush{});
    name->setFlags(
        named ? Qt::ItemIsSelectable | Qt::ItemIsEnabled
              : Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    const auto dropped = std::ranges::find_if(
        resolved.dropped, [i](const DroppedField& d) { return d.field == i; });
    if(dropped != resolved.dropped.end())
    {
      name->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
      name->setToolTip(tr("Ignored: %1").arg(dropped->reason));
    }
    else
    {
      name->setIcon({});
      name->setToolTip({});
    }

    auto* semantic = qobject_cast<QComboBox*>(m_grid->cellWidget(i, SemanticColumn));
    if(!semantic)
    {
      semantic = new QComboBox;
      semantic->addItems(
          {tr("Position"), tr("Color"), tr("Normal"), tr("UV"), tr("Size"), tr("Custom")});
      connect(semantic, &QComboBox::currentIndexChanged, this, [this, i](int s) {
        if(m_updating)
          return;
        edit([&](GpuOutput& o) {
          if(i < std::ssize(o.fields))
            o.fields[i].semantic = GpuSemantic(s);
        });
      });
      m_grid->setCellWidget(i, SemanticColumn, semantic);
    }
    semantic->setObjectName(QStringLiteral("gpuSemantic%1").arg(i));
    semantic->setCurrentIndex(int(f.semantic));

    auto* type = qobject_cast<QComboBox*>(m_grid->cellWidget(i, TypeColumn));
    if(!type)
    {
      type = new QComboBox;
      for(int k = 0; k <= int(GpuScalar::I32); k++)
        type->addItem(scalarName(GpuScalar(k)), k);
      type->setToolTip(tr("unorm8 maps the column's min..max to 0..1"));
      connect(type, &QComboBox::currentIndexChanged, this, [this, i](int k) {
        if(m_updating)
          return;
        edit([&](GpuOutput& o) {
          if(i < std::ssize(o.fields))
            o.fields[i].type = GpuScalar(k);
        });
      });
      m_grid->setCellWidget(i, TypeColumn, type);
    }
    type->setObjectName(QStringLiteral("gpuType%1").arg(i));
    type->setCurrentIndex(int(f.type));

    auto* binding = qobject_cast<QSpinBox*>(m_grid->cellWidget(i, BindingColumn));
    if(!binding)
    {
      binding = new QSpinBox;
      binding->setRange(0, maxGpuBindings - 1);
      binding->setToolTip(
          tr("Fields of one binding are interleaved; each binding is a plane of its own"));
      connect(binding, &QSpinBox::editingFinished, this, [this, i, binding] {
        if(m_updating)
          return;
        const int v = binding->value();
        edit([&](GpuOutput& o) {
          if(i < std::ssize(o.fields))
            o.fields[i].binding = v;
        });
      });
      m_grid->setCellWidget(i, BindingColumn, binding);
    }
    binding->setObjectName(QStringLiteral("gpuBinding%1").arg(i));
    binding->setValue(f.binding);

    const bool fullAttribute
        = geometry && std::ssize(f.sources) >= maxAttributeComponents;
    for(int j = 0; j < std::ssize(m_sources); j++)
    {
      const int column = FirstSourceColumn + j;
      auto* cell = m_grid->item(i, column);
      if(!cell)
      {
        cell = new QTableWidgetItem;
        cell->setTextAlignment(Qt::AlignCenter);
        m_grid->setItem(i, column, cell);
      }
      const int k = sourceAt(f, column);
      cell->setText(k >= 0 ? QString::number(k + 1) : QString{});
      cell->setBackground(k >= 0 ? pal.highlight() : QBrush{});
      cell->setForeground(k >= 0 ? pal.highlightedText() : QBrush{});
      Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEditable;
      if(k >= 0 || !fullAttribute)
        flags |= Qt::ItemIsEnabled;
      cell->setFlags(flags);
      cell->setToolTip(
          k >= 0          ? QString{}
          : fullAttribute ? tr("A vertex attribute has 1 to 4 components")
                          : tr("Click to add this column to the field"));
    }
  }
  m_grid->resizeColumnToContents(NameColumn);
  // The headers whole: "time", "index", long column names
  for(int c = FirstSourceColumn; c < columns; c++)
    m_grid->resizeColumnToContents(c);
  // The widgets of a row whole, and their header
  for(int c : {int(SemanticColumn), int(TypeColumn), int(BindingColumn)})
  {
    int w = m_grid->horizontalHeader()->sectionSizeHint(c);
    for(int i = 0; i < rows; i++)
      if(auto* cw = m_grid->cellWidget(i, c))
        w = std::max(w, cw->sizeHint().width());
    m_grid->setColumnWidth(c, w);
  }
  m_layout->setPlainText(o ? layoutText(resolved) : tr("No GPU output"));
  m_removeField->setEnabled(rows > 0);
  m_updating = false;
}
}
