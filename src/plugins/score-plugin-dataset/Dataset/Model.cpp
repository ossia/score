#include "Model.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExternalFiles.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/serialization/JSONParse.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/ThreadPool.hpp>

#include <core/document/Document.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <ossia-qt/invoke.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QCoreApplication>
#include <QStringList>
#include <limits>
#include <QFileInfo>
#include <QLocale>
#include <QPointer>

#include <algorithm>
#include <utility>

#include <Dataset/Playback.hpp>
#include <Dataset/Serialization.hpp>
#include <Dataset/Readers/MappedFile.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/StreamWindow.hpp>
#include <Dataset/Units.hpp>

#if defined(SCORE_DATASET_GPU)
#include <Gfx/TexturePort.hpp>
#endif

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::ProcessModel)

namespace Dataset
{
namespace
{
score::Document* documentOf(const QObject* obj) noexcept
{
  // Not score::IDocument::documentFromObject: it throws outside a document
  for(QObject* o = obj->parent(); o; o = o->parent())
    if(auto doc = qobject_cast<score::Document*>(o))
      return doc;
  return nullptr;
}

template <typename T>
T* portWithId(const auto& ports, int id) noexcept
{
  for(auto* p : ports)
    if(p->id().val() == id)
      return static_cast<T*>(p);
  return nullptr;
}
}

ProcessModel::ProcessModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{
          duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
{
  m_inlets.push_back(
      new Process::FloatSlider{0.f, 4.f, 1.f, "Speed", Id<Process::Port>(speedId), this});
  m_inlets.push_back(new Process::Toggle{false, "Loop", Id<Process::Port>(loopId), this});
  m_inlets.push_back(new Process::ValueInlet{"Position", Id<Process::Port>(positionId), this});
  position().setDescription(tr("Jump to a position, 0 to 1"));
  addMaxGap();

  init();
  metadata().setInstanceName(*this);
}

namespace
{
//! The last owner of a large table freeing it on the GUI thread blocks it: the
//! 4.3 M rows of a taxi file take 0.77 s to free in a debug build. Freed on
//! the task pool instead when this was its last reference.
void releaseOnWorker(TablePtr t)
{
  if(t && t.use_count() == 1)
    score::TaskPool::instance().post([t = std::move(t)]() mutable { t.reset(); });
}
}

ProcessModel::~ProcessModel()
{
  if(m_progress)
    m_progress->cancel = true;
  // The editor reads this process: it goes now, wherever it is placed, not
  // at a deferred deletion that would find the process gone.
  if(auto ui = externalUI)
  {
    externalUI = nullptr;
    delete ui;
  }
  releaseOnWorker(std::move(m_table));
}

void ProcessModel::init()
{
  // Also in documents saved before it said so
  if(auto* s = portWithId<Process::FloatSlider>(m_inlets, speedId))
    s->setDescription(
        tr("Own clock: times the time scale (Source tab); 1 plays at that scale"));
  // An embedded table saved before its file was read is read from the file
  if(!m_source.isEmpty() && !m_table)
  {
    // Once the document this process is loaded in is complete: the path may
    // be relative to it.
    ossia::qt::run_async(this, [this] { reload(); });
  }
  else if(m_table)
  {
    m_status = Status::Ready;
    if(!m_columnsKnown)
    {
      m_expected = m_table->columns;
      m_columnsKnown = true;
    }
    m_table = withColumnUnits(std::move(m_table));
    applyUnits();
  }
}

QString ProcessModel::prettyName() const noexcept
{
  if(!m_source.isEmpty())
    return QFileInfo{m_source}.completeBaseName();
  return tr("Dataset");
}

void ProcessModel::mapExternalFiles(Process::ExternalFileMap& map)
{
  Process::ProcessModel::mapExternalFiles(map);
  // Embedded without the table in the document (still being read, or
  // streamed): the file is what the document reads it from
  if(!embedsTable() && !m_source.isEmpty())
    map.property(*this, "source", score::FileKind::Data);
}

bool ProcessModel::embedsTable() const noexcept
{
  // While another file is read, or when it could not be, the table there is
  // that of the file before
  return m_storage == StorageMode::Embedded && m_table && !m_stream && !m_progress
         && m_status != Status::Error;
}

Process::FloatSlider& ProcessModel::speed() const noexcept
{
  return *portWithId<Process::FloatSlider>(m_inlets, speedId);
}

Process::Toggle& ProcessModel::loop() const noexcept
{
  return *portWithId<Process::Toggle>(m_inlets, loopId);
}

Process::ValueInlet& ProcessModel::position() const noexcept
{
  return *portWithId<Process::ValueInlet>(m_inlets, positionId);
}

Process::IntSpinBox& ProcessModel::maxGap() const noexcept
{
  return *portWithId<Process::IntSpinBox>(m_inlets, maxGapId);
}

void ProcessModel::addMaxGap()
{
  // After Position: the node's inlets are matched by index
  if(portWithId<Process::IntSpinBox>(m_inlets, maxGapId))
    return;
  auto* gap = new Process::IntSpinBox{
      0, int(Playback::maxMissingScan), int(Playback::maxMissingScan), "Max gap",
      Id<Process::Port>(maxGapId), this};
  gap->setDescription(
      tr("Longest run of missing rows to interpolate"));
  m_inlets.push_back(gap);
}

void ProcessModel::setSource(const QString& s)
{
  if(m_source == s)
    return;
  m_source = s;
  m_loadWhole = false;
  sourceChanged(s);
  prettyNameChanged();
  if(m_storage == StorageMode::Reference)
    reload();
}

void ProcessModel::loadWholeFile()
{
  m_loadWhole = true;
  reload();
}

void ProcessModel::setRecipe(const Recipe& r)
{
  if(m_recipe == r)
    return;
  m_recipe = r;
  recipeChanged(r);
  if(m_storage == StorageMode::Reference)
    reload();
}

double ProcessModel::readProgress() const noexcept
{
  if(!m_progress)
    return -1.;
  const int64_t total = m_progress->total.load(std::memory_order_relaxed);
  const int64_t done = m_progress->done.load(std::memory_order_relaxed);
  return total > 0 ? std::clamp(double(done) / double(total), 0., 1.) : -1.;
}

void ProcessModel::setStorage(StorageMode s)
{
  if(m_storage == s)
    return;
  m_storage = s;
  storageChanged(s);
  if(m_storage == StorageMode::Reference && !m_table)
  {
    reload();
  }
  else if(m_storage == StorageMode::Embedded && m_table && m_status == Status::Loading)
  {
    // The table there is the one embedded: a read in flight does not replace it
    if(m_progress)
      m_progress->cancel = true;
    m_progress.reset();
    ++m_loadToken;
    m_cellsToSet.clear();
    setStatus(Status::Ready);
  }
}

void ProcessModel::embedTableBeingRead()
{
  if(m_storage == StorageMode::Embedded)
    return;
  m_storage = StorageMode::Embedded;
  storageChanged(m_storage);
  // Nothing in flight: the table there is the one kept
  if(!m_progress && m_table)
    setStatus(Status::Ready);
}

void ProcessModel::setTiming(Timing t)
{
  if(m_timing == t)
    return;
  m_timing = t;
  timingChanged(t);
}

TimeVal scoreDuration(int64_t dataNs, const TimeScale& s) noexcept
{
  // A time is infinite from ossia::time_value::infinite_min, about 52 years:
  // a longer box does not exist, and its end is further than where it is
  // dropped. Past about 13 years the box stops there.
  constexpr double longest = double(ossia::time_value::infinite_min / 4);
  const double flicks
      = double(std::max<int64_t>(dataNs, 0)) * Playback::flicksPerNs * s.ratio();
  return TimeVal{int64_t(std::llround(std::min(flicks, longest)))};
}

TimeVal scoreDuration(int64_t firstNs, int64_t dataNs, Calendar c, const TimeScale& s) noexcept
{
  if(c == Calendar::None || dataNs < 0
     || firstNs > std::numeric_limits<int64_t>::max() - dataNs)
    return scoreDuration(dataNs, s);
  return scoreDuration(calendar::span(firstNs, firstNs + dataNs, c), s);
}

bool timesAreDates(const Recipe& r) noexcept
{
  return r.timeColumn >= 0 && !atRate(r.order) && isAbsolute(r.timeUnit);
}

Calendar ProcessModel::calendar() const noexcept
{
  return calendarOf(m_timeScale, timesAreDates(m_recipe));
}

void ProcessModel::setTimeScale(const TimeScale& s)
{
  if(m_timeScale == s)
    return;
  m_timeScale = s;
  timeScaleChanged(s);
}

std::optional<TimeVal> ProcessModel::scaledDuration() const
{
  // A streamed file's times are in its schema
  const Table* t = m_stream ? &m_stream->schema : m_table.get();
  if(!t || t->rows <= 0)
    return std::nullopt;
  Rows rows{*t};
  rows.calendar = calendar();
  const auto span = Playback::computeSpan(rows, m_range);
  if(span.empty())
    return std::nullopt;
  return scoreDuration(span.dataNs, m_timeScale);
}

void ProcessModel::setInterpolation(Interpolation i)
{
  if(m_interpolation == i)
    return;
  m_interpolation = i;
  interpolationChanged(i);
}

void ProcessModel::setMissing(MissingPolicy m)
{
  if(m_missing == m)
    return;
  m_missing = m;
  missingChanged(m);
  rebuildOutlets();
}

void ProcessModel::setSelection(const ColumnSelection& s)
{
  auto sel = s;
  auto cols = resolve(sel);
  if(sel == m_selection && cols == m_selectedColumns)
    return;
  m_selection = std::move(sel);
  const bool moved = cols != m_selectedColumns;
  m_selectedColumns = std::move(cols);
  selectionChanged(m_selection);
  if(moved)
    selectedColumnsChanged(m_selectedColumns);
  rebuildOutlets();
}

void ProcessModel::setSelectedColumns(const std::vector<int>& c)
{
  setSelection(selectionOf(c));
}

ColumnSelection ProcessModel::selectionOf(const std::vector<int>& c) const
{
  ColumnSelection s;
  s.reserve(c.size());
  const auto* cols = currentColumns();
  const int n = cols ? int(std::ssize(*cols)) : 0;
  for(int i : c)
  {
    if(i < 0)
      continue;
    s.push_back({i < n ? (*cols)[i].name : std::string{}, int32_t(i)});
  }
  return s;
}

const ColumnList* ProcessModel::currentColumns() const noexcept
{
  if(m_table)
    return &m_table->columns;
  return m_columnsKnown ? &m_expected : nullptr;
}

std::vector<int> ProcessModel::resolve(ColumnSelection& s) const
{
  return resolveIn(s, currentColumns());
}

void ProcessModel::resolveSelection()
{
  auto sel = m_selection;
  auto cols = resolve(sel);
  if(sel != m_selection)
  {
    m_selection = std::move(sel);
    selectionChanged(m_selection);
  }
  if(cols != m_selectedColumns)
  {
    m_selectedColumns = std::move(cols);
    selectedColumnsChanged(m_selectedColumns);
  }
}

std::vector<int> ProcessModel::resolveIn(ColumnSelection& s, const ColumnList* columns)
{
  std::vector<int> cols;
  cols.reserve(s.size());
  if(!columns)
  {
    for(const auto& r : s)
      if(r.index >= 0)
        cols.push_back(r.index);
    return cols;
  }

  const auto& tc = *columns;
  const int n = int(std::ssize(tc));
  for(auto& r : s)
  {
    int found = -1;
    if(r.name.empty())
    {
      if(r.index >= 0 && r.index < n)
        found = r.index;
    }
    else if(r.index >= 0 && r.index < n && tc[r.index].name == r.name)
    {
      // Among columns of the same name, the one chosen
      found = r.index;
    }
    else
    {
      for(int k = 0; k < n; k++)
        if(tc[k].name == r.name)
        {
          found = k;
          break;
        }
    }
    if(found >= 0 && std::find(cols.begin(), cols.end(), found) == cols.end())
    {
      r.index = found;
      cols.push_back(found);
    }
  }
  return cols;
}

void ProcessModel::setRowOutput(RowOutput r)
{
  if(m_rowOutput == r)
    return;
  m_rowOutput = r;
  rowOutputChanged(r);
  rebuildOutlets();
}

void ProcessModel::setTimeOutput(TimeOutput t)
{
  if(m_timeOutput == t)
    return;
  m_timeOutput = t;
  timeOutputChanged(t);
  rebuildOutlets();
}

void ProcessModel::setRowIndexOutput(bool r)
{
  if(m_rowIndexOutput == r)
    return;
  m_rowIndexOutput = r;
  rowIndexOutputChanged(r);
  rebuildOutlets();
}

void ProcessModel::setRange(RowRange r)
{
  if(m_range == r)
    return;
  m_range = r;
  // The rows read ahead of play are those it starts with
  if(m_stream && m_window)
    requestFirstRow();
  rangeChanged(r);
}

void ProcessModel::setMaxEventsPerTick(int m)
{
  m = std::max(0, m);
  if(m_maxEventsPerTick == m)
    return;
  m_maxEventsPerTick = m;
  maxEventsPerTickChanged(m);
}

void ProcessModel::setGroups(const ColumnGroups& g)
{
  auto groups = g;
  if(std::ssize(groups) > maxColumnGroups)
    groups.resize(maxColumnGroups);
  if(m_groups == groups)
    return;
  m_groups = std::move(groups);
  groupsChanged(m_groups);
  rebuildOutlets();
}

void ProcessModel::setGpuOutputs(const GpuOutputs& o)
{
  auto outs = o;
  normalizeGpuOutputs(outs);
  if(m_gpuOutputs == outs)
    return;
  // The outlets change with the outputs' keys, kinds and names only
  const bool outlets = !std::ranges::equal(
      m_gpuOutputs, outs, [](const GpuOutput& a, const GpuOutput& b) {
    return a.key == b.key && a.kind == b.kind && a.name == b.name;
  });
  m_gpuOutputs = std::move(outs);
  gpuOutputsChanged();
  if(outlets)
  {
    rebuildOutlets();
    return;
  }
  // The same outlets: their layout, said in their description, may change
  for(const auto& g : m_gpuOutputs)
    if(auto* port = portWithId<Process::Outlet>(m_outlets, gpuOutletId(g.key)))
      port->setDescription(gpuOutletDescription(g));
}

QString ProcessModel::gpuOutletDescription(const GpuOutput& g) const
{
  const bool buffer = g.kind == GpuOutputKind::Buffer;
  QString text = buffer ? tr("A GPU buffer of columns.") : tr("Vertices made of columns.");
  // The layout as the table is now: what a shader reads
  if(m_table)
    text += QStringLiteral("\n") + layoutText(resolveOutput(g, PackRows::of(*m_table)));
  return text;
}

std::vector<ProcessModel::ColumnOutput> ProcessModel::columnOutputs() const
{
  if(!m_table)
    return {};
  return columnOutputsOf(m_table->columns, m_selectedColumns, m_selection.empty(), m_groups);
}

namespace
{
std::vector<int> outputColumnsOf(int n, bool all, const std::vector<int>& selected)
{
  std::vector<int> cols;
  if(all)
  {
    cols.resize(n);
    for(int i = 0; i < n; i++)
      cols[i] = i;
  }
  else
  {
    // None of the columns chosen is in the table: no column outlet, until a
    // file that has them is read
    cols.reserve(selected.size());
    for(int c : selected)
      if(c >= 0 && c < n && std::find(cols.begin(), cols.end(), c) == cols.end())
        cols.push_back(c);
  }
  return cols;
}
}

std::vector<ProcessModel::ColumnOutput> ProcessModel::columnOutputsOf(
    const ColumnList& tc, const std::vector<int>& selected, bool all,
    const ColumnGroups& groups) const
{
  std::vector<ColumnOutput> out;
  const auto cols = outputColumnsOf(int(std::ssize(tc)), all, selected);
  std::vector<int> groupOf(tc.size(), -1);
  std::vector<std::vector<int>> members(groups.size());
  for(std::size_t g = 0; g < groups.size(); g++)
  {
    auto m = groupColumns(groups[g], tc);
    const bool ok = !m.empty() && std::ranges::all_of(m, [&](int c) {
      return groupOf[c] < 0 && std::find(cols.begin(), cols.end(), c) != cols.end();
    });
    if(!ok)
      continue;
    for(int c : m)
      groupOf[c] = int(g);
    members[g] = std::move(m);
  }

  std::vector<bool> placed(groups.size());
  out.reserve(cols.size());
  for(int c : cols)
  {
    const int g = groupOf[c];
    if(g < 0)
      out.push_back({columnOutletId(c), -1, {c}});
    else if(!placed[g])
    {
      placed[g] = true;
      out.push_back({groupOutletId(g), g, members[g]});
    }
  }
  return out;
}

std::vector<int> ProcessModel::outputColumns() const
{
  if(!m_table)
    return {};
  return outputColumnsOf(int(std::ssize(m_table->columns)), m_selection.empty(), m_selectedColumns);
}

void ProcessModel::setTable(TablePtr t)
{
  if(t)
  {
    m_expected = t->columns;
    m_columnsKnown = true;
  }
  replaceTable(std::move(t));
}

void ProcessModel::replaceTable(TablePtr t)
{
  // Embedded: the table given is the one kept, not that of a read in flight
  if(m_storage == StorageMode::Embedded && m_progress)
  {
    m_progress->cancel = true;
    m_progress.reset();
    ++m_loadToken;
    m_cellsToSet.clear();
  }
  m_stream.reset();
  m_window.reset();
  m_readTable.reset();
  m_readStream.reset();
  m_readWindow.reset();
  m_columnChange = {};
  installTable(std::move(t));
}

void ProcessModel::setTableAsRead(TablePtr t)
{
  m_readUnits.clear();
  setTable(std::move(t));
}

void ProcessModel::setCells(const CellRange& c)
{
  if(m_storage == StorageMode::Embedded && m_progress)
    m_cellsToSet.push_back(c);
  else if(m_table)
    if(auto next = withCells(*m_table, c))
      replaceTable(std::move(next));
}

void ProcessModel::setStream(StreamPtr s, std::shared_ptr<StreamWindow> window)
{
  if(!s)
  {
    setTable({});
    return;
  }
  m_readTable.reset();
  m_readStream.reset();
  m_readWindow.reset();
  m_columnChange = {};
  m_expected = s->schema.columns;
  m_columnsKnown = true;
  installStream(std::move(s), std::move(window), true);
}

void ProcessModel::installStream(
    StreamPtr s, std::shared_ptr<StreamWindow> window, bool structure)
{
  // The columns of the stream, without rows: what the outlets, the inspector
  // and the editor's column list read.
  auto t = std::make_shared<Table>();
  t->rate = s->schema.rate;
  t->columns = s->schema.columns;
  for(const auto& c : t->columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
        t->numericBlocks.resize(std::max<std::size_t>(t->numericBlocks.size(), c.offset + 1));
        break;
      case Storage::Ragged:
        t->ragged.resize(std::max<std::size_t>(t->ragged.size(), c.offset + 1));
        break;
      case Storage::Generic:
        t->generic.resize(std::max<std::size_t>(t->generic.size(), c.offset + 1));
        break;
    }
  }
  for(auto& r : t->ragged)
    r.offsets = std::vector<uint64_t>{0};
  m_stream = std::move(s);
  m_window = window && window->stream() == m_stream ? std::move(window) : nullptr;
  m_streamMisses = 0;
  installTable(std::move(t), structure);
  prepareWindow();
}

std::shared_ptr<StreamWindow> ProcessModel::takeWindow() const noexcept
{
  if(m_window && m_window->stream() != m_stream)
    m_window.reset();
  return std::exchange(m_window, nullptr);
}

void ProcessModel::prepareWindow() const
{
  if(!m_stream || m_window)
    return;
  m_window = StreamWindow::create(m_stream);
  requestFirstRow();
}

void ProcessModel::requestFirstRow() const
{
  // Not yet given to an execution: this thread asks for the first row
  StreamWindow::Request r;
  r.row = std::clamp<int64_t>(m_range.first, 0, std::max<int64_t>(m_stream->schema.rows - 1, 0));
  m_window->update(r);
}

void ProcessModel::setStreamMisses(int64_t m)
{
  if(m == m_streamMisses)
    return;
  m_streamMisses = m;
  streamMissesChanged();
}

TablePtr ProcessModel::withColumnUnits(TablePtr t)
{
  if(!t)
    return t;
  bool differs = false;
  for(const auto& c : t->columns)
  {
    auto it = m_columnUnits.find(c.name);
    if(it == m_columnUnits.end())
    {
      // Read as it is: what it goes back to
      m_readUnits.erase(c.name);
      continue;
    }
    if(!m_readUnits.contains(c.name))
      m_readUnits.emplace(c.name, c.unit);
    differs = differs || c.unit != it->second;
  }
  if(!differs)
    return t;
  auto copy = std::make_shared<Table>(*t);
  for(auto& c : copy->columns)
    if(auto it = m_columnUnits.find(c.name); it != m_columnUnits.end())
      c.unit = it->second;
  return copy;
}

std::string ProcessModel::readUnit(int column) const
{
  if(!m_table || column < 0 || column >= std::ssize(m_table->columns))
    return {};
  const auto& c = m_table->columns[column];
  if(auto it = m_readUnits.find(c.name); it != m_readUnits.end())
    return it->second;
  return c.unit;
}

TablePtr ProcessModel::tableAsRead() const
{
  if(!m_table)
    return m_table;
  const auto read = [&](const ColumnInfo& c) -> const std::string* {
    auto it = m_readUnits.find(c.name);
    return it != m_readUnits.end() && it->second != c.unit ? &it->second : nullptr;
  };
  if(std::ranges::none_of(m_table->columns, read))
    return m_table;
  // The blocks are shared: only the columns' descriptions are copied
  auto copy = std::make_shared<Table>(*m_table);
  for(auto& c : copy->columns)
    if(const auto* u = read(c))
      c.unit = *u;
  return copy;
}

void ProcessModel::setColumnUnits(const ColumnUnits& u)
{
  if(u == m_columnUnits)
    return;
  m_columnUnits = u;
  if(m_table)
  {
    // The units read back for the columns no longer given one
    auto t = std::make_shared<Table>(*m_table);
    for(auto& c : t->columns)
      if(auto it = m_readUnits.find(c.name);
         it != m_readUnits.end() && !m_columnUnits.contains(c.name))
        c.unit = it->second;
    m_table = withColumnUnits(std::move(t));
    // The same outlets: their units, and their description that says them
    rebuildOutlets();
    tableChanged();
  }
  else
  {
    // Being read: the outlets of the columns expected declare them already
    rebuildOutlets();
  }
  columnUnitsChanged();
}

void ProcessModel::installTable(TablePtr t, bool structure)
{
  // The columns chosen are those of the same name in the new table: a file
  // read again can have gained, lost or reordered columns.
  releaseOnWorker(std::exchange(m_table, withColumnUnits(std::move(t))));
  resolveSelection();
  rebuildOutlets(structure);
  tableChanged();
  if(m_table)
    setStatus(Status::Ready);
}

namespace
{
ColumnChange columnsChange(const ColumnList& expected, const ColumnList& read)
{
  ColumnChange c;
  std::vector<bool> taken(read.size());
  for(const auto& e : expected)
  {
    bool found = false;
    for(std::size_t i = 0; i < read.size() && !found; i++)
      if(!taken[i] && read[i].name == e.name)
        found = taken[i] = true;
    if(!found)
      c.missing.push_back(e.name);
  }
  for(std::size_t i = 0; i < read.size(); i++)
    if(!taken[i])
      c.added.push_back(read[i].name);
  return c;
}
}

void ProcessModel::installRead(
    TablePtr t, StreamPtr s, std::shared_ptr<StreamWindow> window)
{
  m_readTable.reset();
  m_readStream.reset();
  m_readWindow.reset();
  const ColumnList& cols = s ? s->schema.columns : t->columns;
  // No command said them (a document of an earlier build, a file given
  // without one): the file's columns, with their outlets
  if(!m_columnsKnown)
  {
    m_columnChange = {};
    if(s)
      setStream(std::move(s), std::move(window));
    else
      setTable(std::move(t));
    return;
  }

  m_columnChange = columnsChange(m_expected, cols);
  if(sameColumnNames(m_expected, cols))
  {
    // The units may have changed: their outlets declare the new ones
    m_expected = cols;
    if(s)
    {
      installStream(std::move(s), std::move(window), false);
    }
    else
    {
      m_stream.reset();
      m_window.reset();
      installTable(std::move(t), false);
    }
    return;
  }

  // Other columns: the outlets stay those of the command that chose the
  // file. The table is made of them; a stream is not played.
  m_stream.reset();
  m_window.reset();
  if(t)
  {
    m_readTable = t;
    installTable(conformTable(t, m_expected), false);
  }
  else
  {
    m_readStream = std::move(s);
    m_readWindow = std::move(window);
    releaseOnWorker(std::exchange(m_table, nullptr));
    tableChanged();
    setStatus(Status::Error, columnChangeText());
  }
}

void ProcessModel::conformRead()
{
  if(m_progress)
    return;
  // Back to a state whose columns no command said: the read as it is
  if(!m_columnsKnown)
  {
    m_columnChange = {};
    if(m_readTable)
      installTable(std::exchange(m_readTable, nullptr), false);
    return;
  }
  if(m_stream && !sameColumnNames(m_stream->schema.columns, m_expected))
  {
    // Not played until its columns are those expected again
    m_readStream = std::exchange(m_stream, nullptr);
    m_readWindow = std::exchange(m_window, nullptr);
    m_columnChange = columnsChange(m_expected, m_readStream->schema.columns);
    releaseOnWorker(std::exchange(m_table, nullptr));
    tableChanged();
    setStatus(Status::Error, columnChangeText());
    return;
  }
  if(m_readStream)
  {
    m_columnChange = columnsChange(m_expected, m_readStream->schema.columns);
    if(!sameColumnNames(m_readStream->schema.columns, m_expected))
    {
      setStatus(Status::Error, columnChangeText());
      return;
    }
    auto s = std::exchange(m_readStream, nullptr);
    auto w = std::exchange(m_readWindow, nullptr);
    m_expected = s->schema.columns;
    installStream(std::move(s), std::move(w), false);
    return;
  }
  if(m_stream)
    return;
  TablePtr raw = m_readTable ? m_readTable : m_table;
  if(!raw)
    return;
  m_columnChange = columnsChange(m_expected, raw->columns);
  const bool same = sameColumnNames(m_expected, raw->columns);
  m_readTable = same ? nullptr : raw;
  if(same && raw == m_table)
    return;
  installTable(conformTable(raw, m_expected), false);
}

void ProcessModel::expectColumns(const ColumnList& c, bool known)
{
  const bool same = known == m_columnsKnown && sameColumnNames(c, m_expected);
  m_expected = c;
  m_columnsKnown = known;
  if(!same)
    conformRead();
}

std::optional<ColumnList> ProcessModel::changedColumns() const
{
  if(m_readTable)
    return m_readTable->columns;
  if(m_readStream)
    return m_readStream->schema.columns;
  return std::nullopt;
}

QString ProcessModel::columnChangeText() const
{
  const auto list = [](const std::vector<std::string>& names) {
    QStringList l;
    for(const auto& n : names)
      l.push_back(QString::fromStdString(n));
    return l.join(QStringLiteral(", "));
  };
  QStringList lines;
  if(!m_columnChange.missing.empty())
    lines.push_back(tr("Not in the file, no data: %1").arg(list(m_columnChange.missing)));
  if(!m_columnChange.added.empty())
    lines.push_back(tr("New in the file, no outlet: %1").arg(list(m_columnChange.added)));
  return lines.join(QChar('\n'));
}

std::optional<ColumnList>
ProcessModel::columnsOf(const QString& source, const Recipe& r) const
{
  if(source.isEmpty())
    return std::nullopt;
  QString path;
  if(auto doc = documentOf(this))
    path = score::locateFilePath(source, doc->context());
  else
    path = score::locateFilePath(source);
  const auto& readers = score::AppContext().interfaces<ReaderList>();
  const Reader* reader = r.format.isEmpty() ? nullptr : readers.forFormat(r.format);
  if(!reader)
    reader = readers.forPath(path);
  if(!reader)
    return std::nullopt;
  return readColumns(*reader, path, r);
}

void ProcessModel::notifyOutlets()
{
  if(m_outletChanges > 0)
    m_outletsChanged = true;
  else
    outletsChanged();
}

ProcessModel::OutletChanges::OutletChanges(ProcessModel& p) noexcept
    : m_process{p}
{
  if(m_process.m_outletChanges++ == 0)
    m_process.m_outletsChanged = false;
}

ProcessModel::OutletChanges::~OutletChanges()
{
  auto& p = m_process;
  if(--p.m_outletChanges > 0)
    return;
  if(p.m_outletsChanged)
  {
    p.m_outletsChanged = false;
    p.outletsChanged();
  }
  for(auto* o : std::exchange(p.m_retiredOutlets, {}))
    delete o;
}

SavedOutlets ProcessModel::saveOutlets() const
{
  SavedOutlets o;
  o.ports.reserve(m_outlets.size());
  o.ids.reserve(m_outlets.size());
  o.descriptions.reserve(m_outlets.size());
  o.units.reserve(m_outlets.size());
  QObjectList objs;
  objs.reserve(m_outlets.size());
  for(auto* port : m_outlets)
  {
    o.ports.push_back({port->name(), port->type(), port->saveData()});
    o.ids.push_back(port->id().val());
    o.descriptions.push_back(port->description());
    const auto unit = ossia::get_pretty_unit_text(port->unit().get());
    o.units.push_back(QString::fromUtf8(unit.data(), qsizetype(unit.size())));
    objs.push_back(port);
  }
  if(auto* doc = documentOf(this))
    o.cables = Dataflow::saveCables(objs, doc->context());
  o.columns = m_expected;
  o.columnsKnown = m_columnsKnown;
  return o;
}

SavedOutlets ProcessModel::planOutlets(
    const ColumnList& columns, const ColumnGroups* groups,
    const ColumnSelection* selection) const
{
  ColumnGroups g = groups ? *groups : m_groups;
  if(std::ssize(g) > maxColumnGroups)
    g.resize(maxColumnGroups);
  ColumnSelection sel = selection ? *selection : m_selection;
  const auto selected = resolveIn(sel, &columns);
  const auto wanted = wantedOutlets(columns, selected, sel.empty(), g, false);
  const auto chosen = matchOutlets(wanted);

  SavedOutlets o;
  o.ports.reserve(wanted.size());
  o.ids.reserve(wanted.size());
  o.descriptions.reserve(wanted.size());
  o.units.reserve(wanted.size());
  for(std::size_t i = 0; i < wanted.size(); i++)
  {
    const auto& w = wanted[i];
    o.ports.push_back({w.name, w.type, chosen[i] ? chosen[i]->saveData() : QByteArray{}});
    o.ids.push_back(w.id);
    o.descriptions.push_back(w.description);
    const auto unit = ossia::get_pretty_unit_text(outletUnit(w.id, columns, g));
    o.units.push_back(QString::fromUtf8(unit.data(), qsizetype(unit.size())));
  }
  // The cables of every outlet: those an outlet kept lists come back on it,
  // the others go
  QObjectList objs;
  objs.reserve(m_outlets.size());
  for(auto* port : m_outlets)
    objs.push_back(port);
  if(auto* doc = documentOf(this))
    o.cables = Dataflow::saveCables(objs, doc->context());
  o.columns = columns;
  o.columnsKnown = true;
  return o;
}

void ProcessModel::restoreOutlets(const SavedOutlets& o)
{
  // The columns first: the table there is made of them
  if(!o.columnsKnown || !m_columnsKnown || !sameColumnNames(o.columns, m_expected))
  {
    // The table there is the other side's, a read in flight the one of
    // these columns: nothing plays until it is there
    if(m_progress && m_table)
    {
      m_stream.reset();
      m_window.reset();
      releaseOnWorker(std::exchange(m_table, nullptr));
      tableChanged();
    }
    expectColumns(o.columns, o.columnsKnown);
    resolveSelection();
  }
  else
  {
    m_expected = o.columns;
  }

  const std::size_t n = std::min({o.ports.size(), o.ids.size(), o.descriptions.size(), o.units.size()});
  const auto unitOf = [&](std::size_t i) {
    return o.units[i] == QStringLiteral("none")
               ? ossia::unit_t{}
               : ossia::parse_pretty_unit(o.units[i].toStdString());
  };
  bool same = m_outlets.size() == n;
  for(std::size_t i = 0; i < n && same; i++)
    same = m_outlets[i]->id().val() == o.ids[i] && m_outlets[i]->type() == o.ports[i].type
           && m_outlets[i]->name() == o.ports[i].name;
  if(same)
  {
    for(std::size_t i = 0; i < n; i++)
    {
      auto* port = m_outlets[i];
      if(!o.ports[i].data.isEmpty())
        port->loadData(o.ports[i].data, Process::PortLoadDataFlags{});
      port->setDescription(o.descriptions[i]);
      if(auto u = unitOf(i); port->unit().get() != u)
      {
        port->setUnit(std::move(u));
        notifyOutlets();
      }
    }
    return;
  }

  const std::size_t count = m_outlets.size();
  std::vector<bool> taken(count);
  std::vector<Process::Outlet*> chosen(n);
  for(std::size_t i = 0; i < n; i++)
    for(std::size_t j = 0; j < count; j++)
      if(!taken[j] && m_outlets[j]->id().val() == o.ids[i]
         && m_outlets[j]->type() == o.ports[i].type)
      {
        chosen[i] = m_outlets[j];
        taken[j] = true;
        break;
      }
  std::vector<Process::Outlet*> removed;
  for(std::size_t j = 0; j < count; j++)
    if(!taken[j])
      removed.push_back(m_outlets[j]);
  // Out of the paths before an outlet takes their id
  for(auto* p : removed)
    p->setParent(nullptr);

  Process::Outlets next;
  next.reserve(n);
  for(std::size_t i = 0; i < n; i++)
  {
    auto* port = chosen[i];
    if(port)
      port->setName(o.ports[i].name);
    else
      port = makeOutlet(o.ports[i].type, o.ports[i].name, o.ids[i]);
    if(!o.ports[i].data.isEmpty())
      port->loadData(o.ports[i].data, Process::PortLoadDataFlags{});
    port->setDescription(o.descriptions[i]);
    port->setUnit(unitOf(i));
    next.push_back(port);
  }
  m_outlets = std::move(next);
  notifyOutlets();

  // The views of an outlet go when they are told: not before
  if(m_outletChanges > 0)
    m_retiredOutlets.insert(m_retiredOutlets.end(), removed.begin(), removed.end());
  else
    for(auto* p : removed)
      delete p;
}

Process::Outlet*
ProcessModel::makeOutlet(Process::PortType type, const QString& name, int id)
{
#if defined(SCORE_DATASET_GPU)
  if(type == Process::PortType::Texture)
    return new Gfx::TextureOutlet{name, Id<Process::Port>(id), this};
  if(type == Process::PortType::Geometry)
    return new Gfx::GeometryOutlet{name, Id<Process::Port>(id), this};
#endif
  return new Process::ValueOutlet{name, Id<Process::Port>(id), this};
}

void ProcessModel::setViewMode(ViewMode m)
{
  if(m_viewMode == m)
    return;
  m_viewMode = m;
  viewModeChanged(m);
}

void ProcessModel::setEditorReading(Reading r)
{
  if(r.mode == ViewMode::Rows)
    r = {};
  if(r.mode != ViewMode::Strip)
    r.delta = false;
  if(m_editorReading == r)
    return;
  m_editorReading = r;
  editorReadingChanged();
}

void ProcessModel::setStripDelta(bool d)
{
  if(m_stripDelta == d)
    return;
  m_stripDelta = d;
  stripDeltaChanged(d);
}

void ProcessModel::setPlayhead(
    int64_t row, double time, int64_t playedFirst, int64_t playedLast)
{
  if(m_playheadRow == row && m_playheadTime == time && m_playedFirst == playedFirst
     && m_playedLast == playedLast)
    return;
  m_playheadRow = row;
  m_playheadTime = time;
  m_playedFirst = playedFirst;
  m_playedLast = playedLast;
  if(row >= 0)
    m_lastPlayedRow = row;
  playheadChanged();
}

void ProcessModel::setStatus(Status s, QString error)
{
  if(s != Status::Error)
    m_wholeFileSize = 0;
  if(m_status == s && m_loadError == error)
    return;
  m_status = s;
  m_loadError = std::move(error);
  statusChanged();
}

std::vector<ProcessModel::WantedOutlet> ProcessModel::wantedOutlets(
    const ColumnList& cols, const std::vector<int>& selected, bool all,
    const ColumnGroups& groups, bool ranges) const
{
  using Wanted = WantedOutlet;
  const auto outs = columnOutputsOf(cols, selected, all, groups);
  std::vector<Wanted> wanted;
  wanted.reserve(outs.size() + 4);

  ossia::hash_set<std::string> used;
  used.reserve(outs.size() + 4);
  auto unique = [&](std::string name) {
    if(used.contains(name))
    {
      for(int k = 2;; k++)
      {
        auto n = name + "_" + std::to_string(k);
        if(!used.contains(n))
        {
          name = std::move(n);
          break;
        }
      }
    }
    used.insert(name);
    return QString::fromStdString(name);
  };

  if(m_rowOutput != RowOutput::None)
    used.insert("Row");
  if(m_missing == MissingPolicy::Flag)
    used.insert("Flags");
  if(m_timeOutput != TimeOutput::None)
    used.insert("Time");
  if(m_rowIndexOutput)
    used.insert("Index");
  if(gpuAvailable())
    for(const auto& g : m_gpuOutputs)
      used.insert(g.name);

  for(const auto& o : outs)
  {
    if(o.group >= 0)
    {
      const auto& g = groups[o.group];
      QStringList names;
      for(int c : o.columns)
        names.push_back(QString::fromStdString(cols[c].name));
      wanted.push_back(
          {o.id, unique(sanitizeColumnName(g.name, o.group)),
           tr("%1: %2")
               .arg(
                   groupUnitName(groupUnit(g) ? g.unit : std::string{}, int(o.columns.size())),
                   names.join(QStringLiteral(", ")))});
      continue;
    }
    const int c = o.columns.front();
    const auto& info = cols[c];
    QString desc;
    if(!info.unit.empty())
      desc += tr("Unit: %1. ").arg(unitLabel(info.unit));
    if(ranges && info.storage != Storage::Generic)
      desc += tr("Range: %1 to %2.").arg(info.min).arg(info.max);
    wanted.push_back(
        {columnOutletId(c), unique(sanitizeColumnName(info.name, c)), desc.trimmed()});
  }
  if(m_rowOutput != RowOutput::None)
    wanted.push_back(
        {rowOutletId, QStringLiteral("Row"),
         m_rowOutput == RowOutput::List ? tr("The whole row as a list")
                                        : tr("The whole row, by column name")});
  if(m_missing == MissingPolicy::Flag)
    wanted.push_back(
        {flagsOutletId, QStringLiteral("Flags"),
         tr("The columns whose cell is missing in the row")});
  if(m_timeOutput == TimeOutput::Raw)
    wanted.push_back(
        {timeOutletId, QStringLiteral("Time"),
         tr("Row time as in the file, in its unit, no unit declared")});
  else if(m_timeOutput != TimeOutput::None)
    wanted.push_back(
        {timeOutletId, QStringLiteral("Time"),
         tr("Row time in %1, from the first row")
             .arg(m_timeOutput == TimeOutput::Seconds ? tr("seconds")
                                                      : tr("milliseconds"))});
  if(m_rowIndexOutput)
    wanted.push_back(
        {rowIndexOutletId, QStringLiteral("Index"),
         tr("The index of the row playing in the table, from 0")});
  if constexpr(gpuAvailable())
  {
    for(const auto& g : m_gpuOutputs)
      wanted.push_back(
          {gpuOutletId(g.key), QString::fromStdString(g.name), gpuOutletDescription(g),
           g.kind == GpuOutputKind::Buffer ? Process::PortType::Texture
                                           : Process::PortType::Geometry});
  }
  return wanted;
}

std::vector<Process::Outlet*>
ProcessModel::matchOutlets(const std::vector<WantedOutlet>& wanted) const
{
  // A wanted outlet takes the outlet of its name and kind, so that the
  // cables of a column stay with it when it moves in a file read again; else
  // the outlet of its id, as when a column is renamed in place.
  const std::size_t count = m_outlets.size();
  std::vector<bool> taken(count);
  std::vector<Process::Outlet*> chosen(wanted.size());
  for(std::size_t i = 0; i < wanted.size(); i++)
    for(std::size_t j = 0; j < count && !isGpuOutlet(wanted[i].id); j++)
      if(!taken[j] && m_outlets[j]->name() == wanted[i].name
         && m_outlets[j]->type() == wanted[i].type
         && outletKind(m_outlets[j]->id().val()) == outletKind(wanted[i].id))
      {
        chosen[i] = m_outlets[j];
        taken[j] = true;
        break;
      }
  for(std::size_t i = 0; i < wanted.size(); i++)
    if(!chosen[i])
      for(std::size_t j = 0; j < count; j++)
        if(!taken[j] && m_outlets[j]->id().val() == wanted[i].id
           && m_outlets[j]->type() == wanted[i].type)
        {
          chosen[i] = m_outlets[j];
          taken[j] = true;
          break;
        }
  return chosen;
}

void ProcessModel::rebuildOutlets(bool structure)
{
  // Columns not known yet: the outlets loaded with the document stay, with
  // their cables, until they are
  const auto* cols = currentColumns();
  if(!cols)
    return;
  const auto wanted
      = wantedOutlets(*cols, m_selectedColumns, m_selection.empty(), m_groups, bool(m_table));
  const auto chosen = matchOutlets(wanted);
  const std::size_t count = m_outlets.size();

  std::vector<Process::Outlet*> removed;
  for(std::size_t j = 0; j < count; j++)
    if(std::ranges::find(chosen, m_outlets[j]) == chosen.end())
      removed.push_back(m_outlets[j]);

  bool changed = !removed.empty() || wanted.size() != count;
  for(std::size_t i = 0; i < wanted.size() && !changed; i++)
    changed = chosen[i] != m_outlets[i] || chosen[i]->id().val() != wanted[i].id;
  if(changed && !structure)
  {
    // Only a command adds or removes outlets: those of the same id say what
    // they play now
    for(std::size_t i = 0; i < wanted.size(); i++)
      if(auto* port = portWithId<Process::Outlet>(m_outlets, wanted[i].id);
         port && port->type() == wanted[i].type)
        port->setDescription(wanted[i].description);
    if(applyUnits())
      notifyOutlets();
    return;
  }
  if(!changed)
  {
    for(std::size_t i = 0; i < wanted.size(); i++)
    {
      m_outlets[i]->setName(wanted[i].name);
      m_outlets[i]->setDescription(wanted[i].description);
    }
    // The node's ports declare them too: it is built again
    if(applyUnits())
      notifyOutlets();
    return;
  }

  // While every id is still unique: the cables are found by the path of
  // their ports
  removeCablesOfPorts(removed);
  auto* doc = documentOf(this);
  struct Moved
  {
    Process::Outlet* port;
    Dataflow::SerializedCables cables;
  };
  std::vector<Moved> moved;
  for(std::size_t i = 0; i < wanted.size(); i++)
  {
    if(chosen[i] && chosen[i]->id().val() != wanted[i].id && doc)
    {
      auto cables = Dataflow::saveCables({chosen[i]}, doc->context());
      Dataflow::removeCables(cables, doc->context());
      moved.push_back({chosen[i], std::move(cables)});
    }
  }
  // Out of the paths before an outlet takes their id
  for(auto* p : removed)
    p->setParent(nullptr);

  Process::Outlets next;
  next.reserve(wanted.size());
  for(std::size_t i = 0; i < wanted.size(); i++)
  {
    const auto& w = wanted[i];
    auto* port = chosen[i];
    if(!port)
    {
      port = makeOutlet(w.type, w.name, w.id);
    }
    else
    {
      if(port->id().val() != w.id)
        port->setId(Id<Process::Port>(w.id));
      port->setName(w.name);
    }
    port->setDescription(w.description);
    next.push_back(port);
  }
  m_outlets = std::move(next);
  applyUnits();

  for(auto& m : moved)
  {
    const Path<Process::Outlet> path{*m.port};
    for(auto& [id, data] : m.cables)
      data.source = path;
  }
  // Within OutletChanges, the command took the cables off before: none moved
  notifyOutlets();

  // After the executor has its new outlets, as a script edit does
  if(doc)
    for(auto& m : moved)
      (void)Dataflow::restoreCables(m.cables, doc->context());

  // The views of an outlet go when they are told: not before
  if(m_outletChanges > 0)
    m_retiredOutlets.insert(m_retiredOutlets.end(), removed.begin(), removed.end());
  else
    for(auto* p : removed)
      delete p;
}

ossia::unit_t ProcessModel::outletUnit(
    int id, const ColumnList& cols, const ColumnGroups& groups) const
{
  const int c = id - columnOutletId(0);
  if(c >= 0 && c < std::ssize(cols))
  {
    // As withColumnUnits() gives them
    if(auto it = m_columnUnits.find(cols[c].name); it != m_columnUnits.end())
    {
      ColumnInfo info = cols[c];
      info.unit = it->second;
      return columnUnit(info);
    }
    return columnUnit(cols[c]);
  }
  if(isGroupOutlet(id) && id - groupOutletId(0) < std::ssize(groups))
    return groupUnit(groups[id - groupOutletId(0)]);
  if(id == timeOutletId && m_timeOutput == TimeOutput::Seconds)
    return ossia::parse_pretty_unit("time.second");
  if(id == timeOutletId && m_timeOutput == TimeOutput::Milliseconds)
    return ossia::parse_pretty_unit("time.ms");
  return {};
}

bool ProcessModel::applyUnits()
{
  const auto* cols = currentColumns();
  if(!cols)
    return false;
  bool changed = false;
  for(auto* o : m_outlets)
  {
    auto u = outletUnit(o->id().val(), *cols, m_groups);
    if(o->unit().get() != u)
    {
      o->setUnit(std::move(u));
      changed = true;
    }
  }
  return changed;
}

void ProcessModel::removeCablesOfPorts(const std::vector<Process::Outlet*>& ports)
{
  if(ports.empty())
    return;
  auto doc = documentOf(this);
  if(!doc)
    return;

  QObjectList objs;
  objs.reserve(ports.size());
  for(auto p : ports)
    objs.push_back(p);

  const auto& ctx = doc->context();
  if(auto cables = Dataflow::saveCables(objs, ctx); !cables.empty())
    Dataflow::removeCables(cables, ctx);
}

void ProcessModel::reload()
{
  // Whatever happens below, a read started before is not installed: its
  // completion may be queued already.
  const bool tableIsOfSource = !m_progress && m_status != Status::Error;
  if(m_progress)
    m_progress->cancel = true;
  m_progress.reset();
  ++m_loadToken;
  m_cellsToSet.clear();

  // Embedded: the file is read only for the first table, as when the drop of
  // a file to embed made this process.
  if(m_storage == StorageMode::Embedded && m_table && tableIsOfSource)
    return;
  if(m_source.isEmpty())
  {
    // As the document saved now: no file, no table
    if(m_table)
      setTable({});
    setStatus(Status::Empty);
    return;
  }

  QString path;
  if(auto doc = documentOf(this))
    path = score::locateFilePath(m_source, doc->context());
  else
    path = score::locateFilePath(m_source);

  const auto& readers = score::AppContext().interfaces<ReaderList>();
  const Reader* reader = m_recipe.format.isEmpty() ? nullptr
                                                   : readers.forFormat(m_recipe.format);
  if(!reader)
    reader = readers.forPath(path);
  if(!reader)
  {
    setStatus(Status::Error, tr("Unsupported file: %1").arg(path));
    return;
  }

  struct Job
  {
    QPointer<ProcessModel> self;
    const Reader* reader{};
    QString path;
    Recipe recipe;
    uint64_t token{};
    std::shared_ptr<Progress> progress;
    int64_t budget{};
    //! Where the range starts: loaded before the file is ready to play
    int64_t firstRow{};
  };
  int64_t budget = std::numeric_limits<int64_t>::max();
  if(auto set = score::AppContext().findSettings<Settings::Model>(); set && !m_loadWhole)
    budget = set->memoryBudgetBytes();
  auto job = std::make_shared<Job>(Job{
      this, reader, path, readRecipe(m_recipe), m_loadToken, std::make_shared<Progress>(),
      budget, m_range.first});
  m_progress = job->progress;
  setStatus(Status::Loading);

  score::TaskPool::instance().post(
      [job, reply = m_replies.handle(), readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    QString error;
    TablePtr table;
    StreamPtr stream;
    std::shared_ptr<StreamWindow> window;
    // Larger than the budget: indexed and played from the file, when the
    // reader can; else the user decides whether to read it whole
    int64_t tooLarge = 0;
    // Thrown: an error, never a read that does not end
    try
    {
      if(const int64_t size = job->reader->memoryEstimate(job->path, job->recipe);
         size > job->budget)
      {
        stream = job->reader->openStream(job->path, job->recipe, *job->progress, error);
        if(!stream)
          tooLarge = size;
        else if(const int64_t rows = stream->schema.rows; rows > 0)
        {
          // The rows a play from the start begins with are read before the
          // file is ready, not after the first tick that needs them
          window = StreamWindow::create(stream);
          const int64_t first = std::clamp<int64_t>(job->firstRow, 0, rows - 1);
          for(int i = 0; i < 100 && !job->progress->cancelled(); i++)
            if(waitForRow(*window, first, 100))
              break;
        }
      }
      if(tooLarge > 0)
      {
        const QLocale loc;
        error = tr("%1 exceeds the memory budget (%2) and cannot be streamed: %3")
                    .arg(
                        QFileInfo{job->path}.fileName(), loc.formattedDataSize(job->budget),
                        error);
        // A file played from its file is not sorted: it can be played as stored
        if(job->recipe.order == RowOrder::Sorted && job->recipe.timeColumn >= 0
           && error.contains(rowsNotInTimeOrder()))
          error += QChar('\n') + tr("Set Order to \"File order\" to stream it.");
        else if(error.contains(orderNotStreamable()))
          error += QChar('\n')
                   + tr("Set Order to \"File order\", first row first, to stream it.");
      }
      else if(!stream && !job->progress->cancelled())
      {
        error.clear();
        // Asked for whole past the budget: as much as a table may hold
        std::optional<detail::TableLimit> whole;
        if(job->budget == std::numeric_limits<int64_t>::max())
          whole.emplace(detail::maxDecodedBatch);
        table = job->reader->read(job->path, job->recipe, *job->progress, error);
      }
    }
    catch(...)
    {
      table.reset();
      stream.reset();
      window.reset();
      tooLarge = 0;
      error = tr("Could not read %1: %2")
                  .arg(QFileInfo{job->path}.fileName(), exceptionText(std::current_exception()));
    }
    reply.post(
        [job, table = std::move(table), stream = std::move(stream),
               window = std::move(window), error = std::move(error), tooLarge]() mutable {
      auto self = job->self.data();
      if(!self || self->m_loadToken != job->token || job->progress->cancelled())
        return;
      self->m_progress.reset();
      self->m_wholeFileSize = tooLarge;
      const auto cells = std::exchange(self->m_cellsToSet, {});
      if(stream || table)
        self->m_readUnits.clear();
      if(stream)
        self->installRead({}, std::move(stream), std::move(window));
      else if(table)
      {
        // Edits redone while it was read
        for(const auto& c : cells)
          if(auto next = withCells(*table, c))
            table = std::move(next);
        self->installRead(std::move(table), {}, {});
      }
      else
      {
        self->setStatus(Status::Error, error);
      }
    });
  });
}
}

namespace
{
template <typename E>
void readEnum(const JSONWriter& w, const char* key, E& out, E max)
{
  auto it = w.base.FindMember(key);
  if(it == w.base.MemberEnd() || !it->value.IsInt())
    return;
  const int v = it->value.GetInt();
  if(v >= 0 && v <= int(max))
    out = E(v);
}

template <typename E>
void readEnum(DataStreamWriter& w, E& out, E max)
{
  int8_t v{};
  w.stream().stream >> v;
  out = (v >= 0 && v <= int(max)) ? E(v) : E{};
}
}

template <>
void DataStreamReader::read(const Dataset::ProcessModel& p)
{
  Process::readPorts(*this, p.m_inlets, p.m_outlets);
  m_stream << p.m_source << p.m_recipe;
  m_stream.stream << int8_t(p.m_storage) << int8_t(p.m_timing)
                  << int8_t(p.m_interpolation) << int8_t(p.m_missing)
                  << int8_t(p.m_rowOutput);
  m_stream << p.m_selection << p.m_range << int32_t(p.m_maxEventsPerTick);
  m_stream.stream << int8_t(p.m_viewMode) << p.m_stripDelta;
  m_stream.stream << int8_t(p.m_editorReading.mode) << p.m_editorReading.delta;
  m_stream.stream << int8_t(p.m_timeOutput) << p.m_rowIndexOutput;
  m_stream << p.m_timeScale;
  m_stream << p.m_groups;
  m_stream.stream << qint32(p.m_columnUnits.size());
  for(const auto& [name, unit] : p.m_columnUnits)
    m_stream << QString::fromStdString(name) << QString::fromStdString(unit);
  m_stream << p.m_gpuOutputs;
  m_stream << p.m_columnsKnown << p.m_expected;

  // A streamed table is not embedded: it is read from its file again
  const bool embedded = p.embedsTable();
  m_stream << embedded;
  if(embedded)
    Dataset::serializeTable(*this, *p.tableAsRead());
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Dataset::ProcessModel& p)
{
  using namespace Dataset;
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), p.m_inlets, p.m_outlets,
      &p);
  m_stream >> p.m_source >> p.m_recipe;
  readEnum(*this, p.m_storage, StorageMode::Embedded);
  readEnum(*this, p.m_timing, Timing::Internal);
  readEnum(*this, p.m_interpolation, Interpolation::Cubic);
  readEnum(*this, p.m_missing, MissingPolicy::Flag);
  readEnum(*this, p.m_rowOutput, RowOutput::Map);
  int32_t max_events{};
  m_stream >> p.m_selection >> p.m_range >> max_events;
  p.m_maxEventsPerTick = std::max(0, max_events);
  readEnum(*this, p.m_viewMode, ViewMode::Rows);
  m_stream.stream >> p.m_stripDelta;
  {
    ViewMode m{};
    bool d{};
    readEnum(*this, m, ViewMode::Rows);
    m_stream.stream >> d;
    p.m_editorReading = {};
    p.setEditorReading({m, d});
  }
  readEnum(*this, p.m_timeOutput, TimeOutput::Raw);
  m_stream.stream >> p.m_rowIndexOutput;
  m_stream >> p.m_timeScale;
  m_stream >> p.m_groups;
  if(std::ssize(p.m_groups) > maxColumnGroups)
    p.m_groups.resize(maxColumnGroups);
  {
    qint32 units{};
    m_stream.stream >> units;
    p.m_columnUnits.clear();
    for(qint32 i = 0; i < units && m_stream.stream.status() == QDataStream::Ok; i++)
    {
      QString name, unit;
      m_stream >> name >> unit;
      p.m_columnUnits.insert_or_assign(name.toStdString(), unit.toStdString());
    }
  }
  m_stream >> p.m_gpuOutputs;
  normalizeGpuOutputs(p.m_gpuOutputs);
  m_stream >> p.m_columnsKnown >> p.m_expected;

  bool embedded{};
  m_stream >> embedded;
  if(embedded)
    p.m_table = deserializeTable(*this);
  p.m_selectedColumns = p.resolve(p.m_selection);
  checkDelimiter();
}

template <>
void JSONReader::read(const Dataset::ProcessModel& p)
{
  Process::readPorts(*this, p.m_inlets, p.m_outlets);
  obj["Source"] = p.m_source;
  obj["Recipe"] = p.m_recipe;
  obj["Storage"] = int(p.m_storage);
  obj["Timing"] = int(p.m_timing);
  obj["TimeScale"] = p.m_timeScale;
  obj["Interpolation"] = int(p.m_interpolation);
  obj["Missing"] = int(p.m_missing);
  obj["RowOutput"] = int(p.m_rowOutput);
  {
    std::vector<int> indices;
    indices.reserve(p.m_selection.size());
    stream.Key("ColumnNames");
    stream.StartArray();
    for(const auto& r : p.m_selection)
    {
      indices.push_back(r.index);
      stream.String(r.name.data(), rapidjson::SizeType(r.name.size()));
    }
    stream.EndArray();
    obj["Columns"] = indices;
  }
  stream.Key("Range");
  stream.StartArray();
  stream.Int64(p.m_range.first);
  stream.Int64(p.m_range.last);
  stream.EndArray();
  obj["MaxEventsPerTick"] = p.m_maxEventsPerTick;
  obj["ViewMode"] = int(p.m_viewMode);
  obj["StripDelta"] = p.m_stripDelta;
  obj["EditorViewMode"] = int(p.m_editorReading.mode);
  obj["EditorStripDelta"] = p.m_editorReading.delta;
  obj["TimeOutput"] = int(p.m_timeOutput);
  obj["RowIndexOutput"] = p.m_rowIndexOutput;
  if(!p.m_groups.empty())
  {
    const auto str = [&](const std::string& v) {
      stream.String(v.data(), rapidjson::SizeType(v.size()));
    };
    stream.Key("Groups");
    stream.StartArray();
    for(const auto& g : p.m_groups)
    {
      stream.StartObject();
      stream.Key("Name");
      str(g.name);
      stream.Key("Members");
      stream.StartArray();
      for(const auto& m : g.members)
        str(m);
      stream.EndArray();
      stream.Key("Unit");
      str(g.unit);
      stream.EndObject();
    }
    stream.EndArray();
  }
  if(!p.m_columnUnits.empty())
  {
    stream.Key("ColumnUnits");
    stream.StartArray();
    for(const auto& [name, unit] : p.m_columnUnits)
    {
      stream.StartObject();
      stream.Key("Column");
      stream.String(name.data(), rapidjson::SizeType(name.size()));
      stream.Key("Unit");
      stream.String(unit.data(), rapidjson::SizeType(unit.size()));
      stream.EndObject();
    }
    stream.EndArray();
  }
  if(!p.m_gpuOutputs.empty())
  {
    stream.Key("GpuOutputs");
    Dataset::writeGpuOutputs(*this, p.m_gpuOutputs);
  }
  if(p.m_columnsKnown)
  {
    // What the outlets are made of: a file read again with other columns
    // keeps them
    const auto str = [&](const std::string& v) {
      stream.String(v.data(), rapidjson::SizeType(v.size()));
    };
    stream.Key("ExpectedColumns");
    stream.StartArray();
    for(const auto& c : p.m_expected)
    {
      stream.StartObject();
      stream.Key("Name");
      str(c.name);
      stream.Key("Unit");
      str(c.unit);
      stream.Key("Storage");
      stream.Int(int(c.storage));
      stream.Key("Type");
      stream.Int(int(c.type));
      stream.Key("Width");
      stream.Uint(c.width);
      stream.EndObject();
    }
    stream.EndArray();
  }
  if(p.embedsTable())
  {
    stream.Key("Table");
    Dataset::serializeTable(*this, *p.tableAsRead());
  }
}

template <>
void JSONWriter::write(Dataset::ProcessModel& p)
{
  using namespace Dataset;
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), p.m_inlets, p.m_outlets,
      &p);
  score::parseJsonField(obj, "Source", p.m_source);
  if(auto r = obj.tryGet("Recipe"); r && r->obj.IsObject())
  {
    JSONWriter w{r->obj};
    w.write(p.m_recipe);
  }
  readEnum(*this, "Storage", p.m_storage, StorageMode::Embedded);
  readEnum(*this, "Timing", p.m_timing, Timing::Internal);
  // Documents of earlier builds: 1:1
  p.m_timeScale = {};
  if(auto ts = obj.tryGet("TimeScale"); ts && ts->obj.IsObject())
  {
    JSONWriter w{ts->obj};
    w.write(p.m_timeScale);
  }
  readEnum(*this, "Interpolation", p.m_interpolation, Interpolation::Cubic);
  readEnum(*this, "Missing", p.m_missing, MissingPolicy::Flag);
  readEnum(*this, "RowOutput", p.m_rowOutput, RowOutput::Map);

  p.m_selection.clear();
  if(auto c = obj.tryGet("Columns"); c && c->obj.IsArray())
  {
    const auto& arr = c->obj.GetArray();
    // Names next to the indices; older documents have the indices only
    auto names = obj.tryGet("ColumnNames");
    const bool named
        = names && names->obj.IsArray() && names->obj.Size() == arr.Size();
    p.m_selection.reserve(arr.Size());
    for(rapidjson::SizeType i = 0; i < arr.Size(); i++)
    {
      const auto& v = arr[i];
      if(!v.IsInt() || v.GetInt() < -1)
        continue;
      ColumnRef r{{}, v.GetInt()};
      if(named && names->obj[i].IsString())
        r.name.assign(names->obj[i].GetString(), names->obj[i].GetStringLength());
      if(r.index >= 0 || !r.name.empty())
        p.m_selection.push_back(std::move(r));
    }
  }
  if(auto r = obj.tryGet("Range"); r && r->obj.IsArray() && r->obj.Size() == 2
                                   && r->obj[0].IsInt64() && r->obj[1].IsInt64())
  {
    p.m_range = {r->obj[0].GetInt64(), r->obj[1].GetInt64()};
  }
  int max_events = 0;
  score::parseJsonField(obj, "MaxEventsPerTick", max_events);
  p.m_maxEventsPerTick = std::max(0, max_events);
  readEnum(*this, "ViewMode", p.m_viewMode, ViewMode::Rows);
  score::parseJsonField(obj, "StripDelta", p.m_stripDelta);
  {
    // Saved before the editor had its own: the layer's, which it followed
    Reading r{p.m_viewMode, p.m_stripDelta};
    if(obj.tryGet("EditorViewMode"))
    {
      readEnum(*this, "EditorViewMode", r.mode, ViewMode::Rows);
      r.delta = false;
      score::parseJsonField(obj, "EditorStripDelta", r.delta);
    }
    p.m_editorReading = {};
    p.setEditorReading(r);
  }
  readEnum(*this, "TimeOutput", p.m_timeOutput, TimeOutput::Raw);
  score::parseJsonField(obj, "RowIndexOutput", p.m_rowIndexOutput);
  p.m_groups.clear();
  if(auto gs = obj.tryGet("Groups"); gs && gs->obj.IsArray())
  {
    const auto text = [](const rapidjson::Value& v, std::string& out) {
      if(!v.IsString())
        return false;
      out.assign(v.GetString(), v.GetStringLength());
      return true;
    };
    for(const auto& v : gs->obj.GetArray())
    {
      if(!v.IsObject() || std::ssize(p.m_groups) >= maxColumnGroups)
        continue;
      ColumnGroup g;
      auto name = v.FindMember("Name");
      auto members = v.FindMember("Members");
      auto unit = v.FindMember("Unit");
      if(name == v.MemberEnd() || !text(name->value, g.name) || members == v.MemberEnd()
         || !members->value.IsArray())
        continue;
      if(unit != v.MemberEnd())
        text(unit->value, g.unit);
      bool ok = members->value.Size() >= 2
                && members->value.Size() <= rapidjson::SizeType(maxGroupMembers);
      for(const auto& m : members->value.GetArray())
        ok = ok && text(m, g.members.emplace_back());
      if(ok)
        p.m_groups.push_back(std::move(g));
    }
  }

  p.m_columnUnits.clear();
  if(auto us = obj.tryGet("ColumnUnits"); us && us->obj.IsArray())
  {
    for(const auto& v : us->obj.GetArray())
    {
      if(!v.IsObject())
        continue;
      auto name = v.FindMember("Column");
      auto unit = v.FindMember("Unit");
      if(name == v.MemberEnd() || !name->value.IsString() || unit == v.MemberEnd()
         || !unit->value.IsString())
        continue;
      p.m_columnUnits.insert_or_assign(
          std::string{name->value.GetString(), name->value.GetStringLength()},
          std::string{unit->value.GetString(), unit->value.GetStringLength()});
    }
  }
  p.m_gpuOutputs.clear();
  if(auto g = obj.tryGet("GpuOutputs"))
    p.m_gpuOutputs = readGpuOutputs(g->obj);
  p.m_expected.clear();
  p.m_columnsKnown = false;
  if(auto cs = obj.tryGet("ExpectedColumns"); cs && cs->obj.IsArray())
  {
    p.m_columnsKnown = true;
    for(const auto& v : cs->obj.GetArray())
    {
      if(!v.IsObject())
        continue;
      ColumnInfo c;
      if(auto it = v.FindMember("Name"); it != v.MemberEnd() && it->value.IsString())
        c.name.assign(it->value.GetString(), it->value.GetStringLength());
      if(auto it = v.FindMember("Unit"); it != v.MemberEnd() && it->value.IsString())
        c.unit.assign(it->value.GetString(), it->value.GetStringLength());
      if(auto it = v.FindMember("Storage"); it != v.MemberEnd() && it->value.IsInt()
         && it->value.GetInt() >= 0 && it->value.GetInt() <= int(Storage::Generic))
        c.storage = Storage(it->value.GetInt());
      if(auto it = v.FindMember("Type"); it != v.MemberEnd() && it->value.IsInt())
        c.type = ossia::val_type(it->value.GetInt());
      if(auto it = v.FindMember("Width"); it != v.MemberEnd() && it->value.IsUint())
        c.width = it->value.GetUint();
      p.m_expected.push_back(std::move(c));
    }
  }
  if(p.m_storage == StorageMode::Embedded)
    if(auto t = obj.tryGet("Table"); t && t->obj.IsObject())
      p.m_table = deserializeTable(t->obj);
  p.m_selectedColumns = p.resolve(p.m_selection);
}
