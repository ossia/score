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

#include <ossia-qt/invoke.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>

#include <Dataset/Serialization.hpp>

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

  init();
  metadata().setInstanceName(*this);
}

ProcessModel::~ProcessModel()
{
  if(m_progress)
    m_progress->cancel = true;
}

void ProcessModel::init()
{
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
  // Embedded without the table in the document (still being read): the file
  // is what the document reads it from
  if(!embedsTable() && !m_source.isEmpty())
    map.property(*this, "source", score::FileKind::Data);
}

bool ProcessModel::embedsTable() const noexcept
{
  return m_storage == StorageMode::Embedded && m_table;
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

void ProcessModel::setSource(const QString& s)
{
  if(m_source == s)
    return;
  m_source = s;
  sourceChanged(s);
  prettyNameChanged();
  if(m_storage == StorageMode::Reference)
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

void ProcessModel::setStorage(StorageMode s)
{
  if(m_storage == s)
    return;
  m_storage = s;
  storageChanged(s);
  if(m_storage == StorageMode::Reference && !m_table)
    reload();
}

void ProcessModel::setTiming(Timing t)
{
  if(m_timing == t)
    return;
  m_timing = t;
  timingChanged(t);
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

void ProcessModel::setSelectedColumns(const std::vector<int>& c)
{
  if(m_selectedColumns == c)
    return;
  m_selectedColumns = c;
  selectedColumnsChanged(c);
  rebuildOutlets();
}

void ProcessModel::setRowOutput(RowOutput r)
{
  if(m_rowOutput == r)
    return;
  m_rowOutput = r;
  rowOutputChanged(r);
  rebuildOutlets();
}

void ProcessModel::setRange(RowRange r)
{
  if(m_range == r)
    return;
  m_range = r;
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

std::vector<int> ProcessModel::outputColumns() const
{
  std::vector<int> cols;
  if(!m_table)
    return cols;
  const int n = std::ssize(m_table->columns);
  if(m_selectedColumns.empty())
  {
    cols.resize(n);
    for(int i = 0; i < n; i++)
      cols[i] = i;
  }
  else
  {
    cols.reserve(m_selectedColumns.size());
    for(int c : m_selectedColumns)
      if(c >= 0 && c < n && std::find(cols.begin(), cols.end(), c) == cols.end())
        cols.push_back(c);
  }
  return cols;
}

void ProcessModel::setTable(TablePtr t)
{
  m_table = std::move(t);
  rebuildOutlets();
  tableChanged();
  if(m_table)
    setStatus(Status::Ready);
}

void ProcessModel::setPlayhead(int64_t row, double time)
{
  if(m_playheadRow == row && m_playheadTime == time)
    return;
  m_playheadRow = row;
  m_playheadTime = time;
  playheadChanged();
}

void ProcessModel::setStatus(Status s, QString error)
{
  if(m_status == s && m_loadError == error)
    return;
  m_status = s;
  m_loadError = std::move(error);
  statusChanged();
}

void ProcessModel::rebuildOutlets()
{
  // Without a table the outlets loaded with the document stay, with their
  // cables, until the table arrives.
  if(!m_table)
    return;

  struct Wanted
  {
    int id;
    QString name;
    QString description;
  };
  const auto cols = outputColumns();
  std::vector<Wanted> wanted;
  wanted.reserve(cols.size() + 2);

  ossia::hash_set<std::string> used;
  used.reserve(cols.size() + 2);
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

  for(int c : cols)
  {
    const auto& info = m_table->columns[c];
    QString desc;
    if(!info.unit.empty())
      desc += tr("Unit: %1. ").arg(QString::fromStdString(info.unit));
    if(info.storage != Storage::Generic)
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

  Process::Outlets next;
  next.reserve(wanted.size());
  for(const auto& w : wanted)
  {
    auto* port = portWithId<Process::Outlet>(m_outlets, w.id);
    if(!port)
      port = new Process::ValueOutlet{w.name, Id<Process::Port>(w.id), this};
    else
      port->setName(w.name);
    port->setDescription(w.description);
    next.push_back(port);
  }

  std::vector<Process::Outlet*> removed;
  for(auto* p : m_outlets)
    if(std::find(next.begin(), next.end(), p) == next.end())
      removed.push_back(p);

  const bool changed = !removed.empty() || next.size() != m_outlets.size()
                       || !std::equal(next.begin(), next.end(), m_outlets.begin());
  if(!changed)
    return;

  m_outlets = std::move(next);
  removeCablesOfPorts(removed);
  outletsChanged();
  for(auto* p : removed)
    delete p;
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
  if(m_progress)
    m_progress->cancel = true;
  m_progress.reset();

  // Embedded: the file is read only for the first table, as when the drop of
  // a file to embed made this process.
  if(m_source.isEmpty() || (m_storage == StorageMode::Embedded && m_table))
    return;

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
  };
  auto job = std::make_shared<Job>(
      Job{this, reader, path, m_recipe, ++m_loadToken, std::make_shared<Progress>()});
  m_progress = job->progress;
  setStatus(Status::Loading);

  score::TaskPool::instance().post([job] {
    QString error;
    TablePtr table = job->reader->read(job->path, job->recipe, *job->progress, error);
    ossia::qt::run_async(
        qApp, [job, table = std::move(table), error = std::move(error)]() mutable {
      auto self = job->self.data();
      if(!self || self->m_loadToken != job->token)
        return;
      self->m_progress.reset();
      if(table)
        self->setTable(std::move(table));
      else if(!job->progress->cancelled())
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
  m_stream << p.m_selectedColumns << p.m_range << int32_t(p.m_maxEventsPerTick);

  const bool embedded = p.m_storage == Dataset::StorageMode::Embedded && p.m_table;
  m_stream << embedded;
  if(embedded)
    Dataset::serializeTable(*this, *p.m_table);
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
  m_stream >> p.m_selectedColumns >> p.m_range >> max_events;
  p.m_maxEventsPerTick = std::max(0, max_events);

  bool embedded{};
  m_stream >> embedded;
  if(embedded)
    p.m_table = deserializeTable(*this);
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
  obj["Interpolation"] = int(p.m_interpolation);
  obj["Missing"] = int(p.m_missing);
  obj["RowOutput"] = int(p.m_rowOutput);
  obj["Columns"] = p.m_selectedColumns;
  stream.Key("Range");
  stream.StartArray();
  stream.Int64(p.m_range.first);
  stream.Int64(p.m_range.last);
  stream.EndArray();
  obj["MaxEventsPerTick"] = p.m_maxEventsPerTick;
  if(p.m_storage == Dataset::StorageMode::Embedded && p.m_table)
  {
    stream.Key("Table");
    Dataset::serializeTable(*this, *p.m_table);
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
  readEnum(*this, "Interpolation", p.m_interpolation, Interpolation::Cubic);
  readEnum(*this, "Missing", p.m_missing, MissingPolicy::Flag);
  readEnum(*this, "RowOutput", p.m_rowOutput, RowOutput::Map);

  p.m_selectedColumns.clear();
  if(auto c = obj.tryGet("Columns"); c && c->obj.IsArray())
  {
    const auto& arr = c->obj.GetArray();
    p.m_selectedColumns.reserve(arr.Size());
    for(const auto& v : arr)
      if(v.IsInt() && v.GetInt() >= 0)
        p.m_selectedColumns.push_back(v.GetInt());
  }
  if(auto r = obj.tryGet("Range"); r && r->obj.IsArray() && r->obj.Size() == 2
                                   && r->obj[0].IsInt64() && r->obj[1].IsInt64())
  {
    p.m_range = {r->obj[0].GetInt64(), r->obj[1].GetInt64()};
  }
  int max_events = 0;
  score::parseJsonField(obj, "MaxEventsPerTick", max_events);
  p.m_maxEventsPerTick = std::max(0, max_events);

  if(p.m_storage == StorageMode::Embedded)
    if(auto t = obj.tryGet("Table"); t && t->obj.IsObject())
      p.m_table = deserializeTable(t->obj);
}
