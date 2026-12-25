#include "Commands.hpp"

#include <score/document/DocumentContext.hpp>
#include <State/ValueSerialization.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <QPointer>

#include <algorithm>
#include <cstring>

namespace Dataset
{
std::optional<ColumnList>
columnsToRead(const ProcessModel& p, const QString& source, const Recipe& r)
{
  // Embedded, the file is not read: the table stays
  if(p.storage() == StorageMode::Embedded)
    return std::nullopt;
  return p.columnsOf(source, r);
}

UpdateColumns::UpdateColumns(const ProcessModel& p, const ColumnList& columns)
    : m_path{p}
    , m_old{p.saveOutlets()}
    , m_new{p.planOutlets(columns)}
{
}

UpdateColumns::~UpdateColumns() = default;

void UpdateColumns::undo(const score::DocumentContext& ctx) const
{
  restoreOutletsAndCables(m_path.find(ctx), m_old, ctx, [] { });
}

void UpdateColumns::redo(const score::DocumentContext& ctx) const
{
  restoreOutletsAndCables(m_path.find(ctx), m_new, ctx, [] { });
}

void UpdateColumns::serializeImpl(DataStreamInput& s) const
{
  s << m_path;
  writeOutlets(s, m_old);
  writeOutlets(s, m_new);
}

void UpdateColumns::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path;
  readOutlets(s, m_old);
  readOutlets(s, m_new);
}

SetStorage::SetStorage(const ProcessModel& p, StorageMode s)
    : m_path{p}
    , m_old{p.storage()}
    , m_new{s}
    , m_outlets{p.saveOutlets()}
{
  // The table embedded on one side: kept by the other. None yet when a file
  // being read is embedded (a drop): the table read is.
  if(m_new != m_old && !p.stream())
    m_embedded = p.tableAsRead();
}

SetStorage::SetStorage(const ProcessModel& p, TableBeingRead)
    : m_path{p}
    // Made before the commands it follows in ChangeFile are run: the first of
    // them references the file
    , m_old{StorageMode::Reference}
    , m_new{StorageMode::Embedded}
    , m_beingRead{true}
{
}

SetStorage::SetStorage(const ProcessModel& p, ReadAgain)
    : SetStorage{p, StorageMode::Reference}
{
  m_readAgain = true;
}

SetStorage::~SetStorage() = default;

void SetStorage::undo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  // The table read for it, kept for the redo: the file may change meanwhile
  // As read: the units set on its columns are kept apart, and set again
  if(m_beingRead && !m_embedded && p.table() && p.status() == ProcessModel::Status::Ready)
    m_embedded = p.tableAsRead();
  const auto set = [&] {
    p.setStorage(m_old);
    if(m_old == StorageMode::Embedded && m_embedded && p.table() != m_embedded)
      p.setTableAsRead(m_embedded);
  };
  // The file being read embedded: the outlets do not change
  if(m_beingRead)
    set();
  else
    restoreOutletsAndCables(p, m_outlets, ctx, set);
}

void SetStorage::redo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  if(m_beingRead)
  {
    // Done again: what was read the first time, and not what a read of the
    // file now, started by the commands before, would give
    if(m_embedded)
    {
      // Embedded first: the table given then cancels the read in flight
      p.setStorage(StorageMode::Embedded);
      if(p.table() != m_embedded)
        p.setTableAsRead(m_embedded);
    }
    else
      p.embedTableBeingRead();
    return;
  }
  p.setStorage(m_new);
  if(m_new == StorageMode::Embedded && m_embedded && p.table() != m_embedded)
    p.setTableAsRead(m_embedded);
  // Linked without a table, the file is being read already
  if(m_readAgain && p.status() != ProcessModel::Status::Loading)
    p.reload();
}

void SetStorage::serializeImpl(DataStreamInput& s) const
{
  QByteArray table;
  if(m_embedded)
  {
    DataStreamReader r{&table};
    serializeTable(r, *m_embedded);
  }
  s << m_path << int8_t(m_old) << int8_t(m_new) << table << m_beingRead << m_readAgain;
  writeOutlets(s, m_outlets);
}

void SetStorage::deserializeImpl(DataStreamOutput& s)
{
  int8_t o{}, n{};
  QByteArray table;
  s >> m_path >> o >> n >> table >> m_beingRead >> m_readAgain;
  readOutlets(s, m_outlets);
  m_old = o == 1 ? StorageMode::Embedded : StorageMode::Reference;
  m_new = n == 1 ? StorageMode::Embedded : StorageMode::Reference;
  m_embedded.reset();
  if(!table.isEmpty())
  {
    DataStreamWriter w{table};
    m_embedded = deserializeTable(w);
  }
}

SetReading::SetReading(const ProcessModel& p, Reading r)
    : m_path{p}
    , m_old{p.viewMode(), p.stripDelta()}
    , m_new{r}
{
}

SetReading::~SetReading() = default;

void SetReading::undo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  p.setViewMode(m_old.mode);
  p.setStripDelta(m_old.delta);
}

void SetReading::redo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  p.setViewMode(m_new.mode);
  p.setStripDelta(m_new.delta);
}

void SetReading::serializeImpl(DataStreamInput& s) const
{
  s << m_path << int8_t(m_old.mode) << m_old.delta << int8_t(m_new.mode) << m_new.delta;
}

void SetReading::deserializeImpl(DataStreamOutput& s)
{
  int8_t o{}, n{};
  s >> m_path >> o >> m_old.delta >> n >> m_new.delta;
  m_old.mode = ViewMode(std::clamp<int8_t>(o, 0, 2));
  m_new.mode = ViewMode(std::clamp<int8_t>(n, 0, 2));
}

SetEditorReading::SetEditorReading(const ProcessModel& p, Reading r)
    : m_path{p}
    , m_old{p.editorReading()}
    , m_new{r}
{
}

SetEditorReading::~SetEditorReading() = default;

void SetEditorReading::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setEditorReading(m_old);
}

void SetEditorReading::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setEditorReading(m_new);
}

void SetEditorReading::serializeImpl(DataStreamInput& s) const
{
  s << m_path << int8_t(m_old.mode) << m_old.delta << int8_t(m_new.mode) << m_new.delta;
}

void SetEditorReading::deserializeImpl(DataStreamOutput& s)
{
  int8_t o{}, n{};
  s >> m_path >> o >> m_old.delta >> n >> m_new.delta;
  m_old.mode = ViewMode(std::clamp<int8_t>(o, 0, 2));
  m_new.mode = ViewMode(std::clamp<int8_t>(n, 0, 2));
}

SetColumnUnit::SetColumnUnit(
    const ProcessModel& p, const std::string& column, std::optional<std::string> unit)
    : m_path{p}
    , m_old{p.columnUnits()}
    , m_new{p.columnUnits()}
{
  if(unit)
    m_new.insert_or_assign(column, std::move(*unit));
  else
    m_new.erase(column);
}

SetColumnUnit::~SetColumnUnit() = default;

void SetColumnUnit::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setColumnUnits(m_old);
}

void SetColumnUnit::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setColumnUnits(m_new);
}

namespace
{
void writeUnits(DataStreamInput& s, const ProcessModel::ColumnUnits& u)
{
  s << qint32(u.size());
  for(const auto& [name, unit] : u)
    s << QString::fromStdString(name) << QString::fromStdString(unit);
}
void readUnits(DataStreamOutput& s, ProcessModel::ColumnUnits& u)
{
  qint32 n{};
  s >> n;
  u.clear();
  for(qint32 i = 0; i < n && s.stream.status() == QDataStream::Ok; i++)
  {
    QString name, unit;
    s >> name >> unit;
    u.insert_or_assign(name.toStdString(), unit.toStdString());
  }
}
}

void SetColumnUnit::serializeImpl(DataStreamInput& s) const
{
  s << m_path;
  writeUnits(s, m_old);
  writeUnits(s, m_new);
}

void SetColumnUnit::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path;
  readUnits(s, m_old);
  readUnits(s, m_new);
}

EditCell::EditCell(const ProcessModel& p, int64_t row, int column, Cell value)
    : m_path{p}
{
  if(const auto& t = p.table())
  {
    const int columns[]{column};
    m_old = cellsOf(*t, row, 1, columns);
    m_new = m_old;
    if(m_new.columns.empty() || !setCell(m_new.columns[0], t->columns[column], 0, value))
      m_old = m_new = {};
  }
}

EditCell::EditCell(const ProcessModel& p, CellRange cells)
    : m_path{p}
    , m_new{std::move(cells)}
{
  if(const auto& t = p.table(); t && cellsFit(*t, m_new))
  {
    std::vector<int> columns;
    columns.reserve(m_new.columns.size());
    for(const auto& b : m_new.columns)
      columns.push_back(b.column);
    m_old = cellsOf(*t, m_new.firstRow, m_new.rows, columns);
  }
  else
  {
    m_new = {};
  }
}

EditCell::~EditCell() = default;

void EditCell::undo(const score::DocumentContext& ctx) const
{
  apply(m_old, ctx);
}

void EditCell::redo(const score::DocumentContext& ctx) const
{
  apply(m_new, ctx);
}

void EditCell::apply(const CellRange& c, const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setCells(c);
}

namespace
{
template <typename T>
void writeVector(DataStreamInput& s, const std::vector<T>& v)
{
  s << QByteArray(
      reinterpret_cast<const char*>(v.data()), qsizetype(v.size() * sizeof(T)));
}

template <typename T>
void readVector(DataStreamOutput& s, std::vector<T>& v)
{
  QByteArray bytes;
  s >> bytes;
  v.resize(bytes.size() / sizeof(T));
  if(!v.empty())
    std::memcpy(v.data(), bytes.constData(), v.size() * sizeof(T));
}

void writeRange(DataStreamInput& s, const CellRange& r)
{
  s << r.firstRow << r.rows << int32_t(r.columns.size());
  for(const auto& b : r.columns)
  {
    s << b.column;
    writeVector(s, b.floats);
    writeVector(s, b.offsets);
    writeVector(s, b.integers);
    s << int64_t(b.values.size());
    for(const auto& v : b.values)
      s << v;
  }
}

void readRange(DataStreamOutput& s, CellRange& r)
{
  int32_t n{};
  s >> r.firstRow >> r.rows >> n;
  r.columns.clear();
  r.columns.resize(std::max(0, n));
  for(auto& b : r.columns)
  {
    s >> b.column;
    readVector(s, b.floats);
    readVector(s, b.offsets);
    readVector(s, b.integers);
    int64_t values{};
    s >> values;
    b.values.resize(std::max<int64_t>(0, values));
    for(auto& v : b.values)
      s >> v;
  }
}
}

void EditCell::serializeImpl(DataStreamInput& s) const
{
  s << m_path;
  writeRange(s, m_old);
  writeRange(s, m_new);
}

void EditCell::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path;
  readRange(s, m_old);
  readRange(s, m_new);
}

Recipe withRowOrder(const ProcessModel& p, RowOrder order)
{
  Recipe r = p.recipe();
  r.order = order;
  return r;
}

void changeRowOrder(
    const ProcessModel& p, const score::DocumentContext& ctx, RowOrder order,
    const std::string& timeColumnName,
    const ColumnsRead& columns)
{
  if(p.recipe().order == order)
    return;
  const Recipe r = withRowOrder(p, order);
  MacroCommandDispatcher<ChangeRowOrder> disp{ctx.commandStack};
  // Read as a column, the time column has an outlet: also when the columns
  // are chosen one by one. Found by its name once the file is read.
  auto sel = p.selection();
  if(atRate(order) && r.timeColumn >= 0 && !sel.empty()
     && !timeColumnName.empty()
     && std::ranges::none_of(sel, [&](const ColumnRef& c) { return c.name == timeColumnName; }))
  {
    sel.push_back({timeColumnName, -1});
    disp.submit(new SetSelectedColumns{p, sel, ctx});
  }
  // The outlets of its columns, with the selection set before it
  const auto cols = columns ? *columns : columnsToRead(p, p.source(), r);
  if(cols)
    disp.submit(new SetRecipe{p, r, p.planOutlets(*cols, nullptr, &sel)});
  else
    disp.submit(new SetRecipe{p, r, std::nullopt});
  disp.commit();
}

void changeTable(
    const ProcessModel& p, const score::DocumentContext& ctx, const Recipe& r,
    const ColumnsRead& columns)
{
  if(r == p.recipe())
    return;
  MacroCommandDispatcher<ChangeTable> disp{ctx.commandStack};
  // The columns chosen were of the other table: its names mean nothing here
  if(!p.selection().empty())
    disp.submit(new SetSelectedColumns{p, ColumnSelection{}, ctx});
  const ColumnSelection all;
  const auto cols = columns ? *columns : columnsToRead(p, p.source(), r);
  if(cols)
    disp.submit(new SetRecipe{p, r, p.planOutlets(*cols, nullptr, &all)});
  else
    disp.submit(new SetRecipe{p, r, std::nullopt});
  disp.commit();
}

void changeFile(
    const ProcessModel& p, const score::DocumentContext& ctx, const QString& source,
    const Recipe& r, bool embed, const ColumnGroups* groups, const TimeScale* scale,
    const Interpolation* interpolation, const RowRange* range,
    const ColumnsRead& columns)
{
  const bool embedded = p.storage() == StorageMode::Embedded;
  // The file is read, linked first if embedded
  const auto cols = columns ? *columns : p.columnsOf(source, r);
  if(groups && *groups == p.groups())
    groups = nullptr;
  MacroCommandDispatcher<ChangeFile> disp{ctx.commandStack};
  // The recipe and the storage first, the outlets as they are: the source
  // starts the read, and its command makes the outlets of the new file's
  // columns, with the groups given, set before it
  disp.submit(new SetRecipe{p, r, std::nullopt});
  // The same file: the table embedded is of it as read before, read again as
  // asked now. Another one is read as its source is set.
  if(embedded && source == p.source())
    disp.submit(new SetStorage{p, SetStorage::ReadAgain{}});
  else if(embedded)
    disp.submit(new SetStorage{p, StorageMode::Reference});
  if(groups)
    disp.submit(new SetGroups{p, *groups, ctx});
  if(cols)
    disp.submit(new SetSource{p, source, p.planOutlets(*cols, groups)});
  else
    disp.submit(new SetSource{p, source, std::optional<ColumnList>{}});
  if(scale && *scale != p.timeScale())
    disp.submit(new SetTimeScale{p, *scale});
  if(interpolation && *interpolation != p.interpolation())
    disp.submit(new SetInterpolation{p, *interpolation});
  if(range && *range != p.range())
    disp.submit(new SetRange{p, *range});
  if(embedded && embed)
    disp.submit(new SetStorage{p, SetStorage::TableBeingRead{}});
  disp.commit();
}

QString streamedReadOnlyText()
{
  return QObject::tr("Streamed data cannot be edited");
}

QString submitCells(
    const ProcessModel& p, const score::CommandStackFacade& stack, CellRange cells,
    const std::function<bool()>& confirmEmbed)
{
  if(p.stream())
    return streamedReadOnlyText();
  // The table there is that of the file before
  if(p.status() == ProcessModel::Status::Loading)
    return QObject::tr("The file is being read, try again once it is");
  if(p.status() == ProcessModel::Status::Error)
    return QObject::tr("The file could not be read: %1").arg(p.loadError());
  const auto& t = p.table();
  if(!t || !cellsFit(*t, cells))
    return QObject::tr("These cells are not in the table");

  if(p.storage() == StorageMode::Embedded)
  {
    CommandDispatcher<>{stack}.submit(new EditCell{p, std::move(cells)});
    return {};
  }

  // The question runs an event loop: a read finishing, a command or the
  // process removed meanwhile, and the cells are of another table
  const QPointer<const ProcessModel> process{&p};
  const TablePtr asked = t;
  if(!confirmEmbed || !confirmEmbed())
    return QObject::tr("Embed the table in the document to edit it");
  if(!process || process->stream() || process->table() != asked)
    return QObject::tr("The table changed, try again");
  if(p.storage() == StorageMode::Embedded)
  {
    CommandDispatcher<>{stack}.submit(new EditCell{p, std::move(cells)});
    return {};
  }

  MacroCommandDispatcher<EmbedAndEditCells> disp{stack};
  disp.submit(new SetStorage{p, StorageMode::Embedded});
  disp.submit(new EditCell{p, std::move(cells)});
  disp.commit();
  return {};
}
}
