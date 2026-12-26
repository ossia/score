#include "GpuFeeder.hpp"

#include <score/tools/ThreadPool.hpp>

#include <QCoreApplication>

namespace Dataset
{
struct GpuFeeder::Shared
{
  //! GUI thread: null once the feeder is gone
  GpuFeeder* self{};
  //! The newest request: a job of an older one stops before its work
  std::atomic<uint64_t> generation{};
};

namespace
{
//! @p a points to what @p b holds, and it is still there
template <typename T>
bool same(const std::weak_ptr<T>& a, const std::shared_ptr<T>& b) noexcept
{
  return b && !a.owner_before(b) && !b.owner_before(a) && !a.expired();
}

//! Before reading again rows that failed: 50 ms, doubled each time, 1.6 s at most
std::chrono::milliseconds retryDelay(int failures) noexcept
{
  return std::chrono::milliseconds{50 << std::clamp(failures - 1, 0, 5)};
}
}

GpuFeeder::GpuFeeder(std::shared_ptr<GpuFeed> feed)
    : m_feed{std::move(feed)}
    , m_shared{std::make_shared<Shared>()}
    , m_replies{QCoreApplication::instance()}
{
  m_shared->self = this;
}

GpuFeeder::~GpuFeeder()
{
  m_shared->self = nullptr;
}

void GpuFeeder::set(TablePtr table, StreamPtr stream, std::vector<ResolvedOutput> outputs)
{
  if(stream)
  {
    // Bounded: a window, or a trail of the last rows
    for(auto& o : outputs)
    {
      if(o.extent == GpuExtent::All)
        o.extent = GpuExtent::Window;
      o.windowRows
          = std::clamp<int64_t>(o.windowRows > 0 ? o.windowRows : 1024, 1, maxStreamWindowRows);
    }
  }
  // Asked already: published, or on its way
  if(m_asked && table == m_table && stream == m_stream && outputs == m_outputs)
    return;
  m_asked = true;
  m_table = std::move(table);
  m_stream = std::move(stream);
  m_outputs = std::move(outputs);
  m_generation++;
  m_shared->generation.store(m_generation, std::memory_order_relaxed);
  m_failures = 0;
  m_retryAt = {};
  m_error.clear();
  if(m_stream)
    m_coverage = {0, 0};

  // One job at a time: the last request waits for the one in flight, which
  // stops if it has not started its work
  if(m_inFlight)
  {
    m_pending = true;
    return;
  }
  start();
}

void GpuFeeder::start()
{
  m_pending = false;
  if(m_stream)
    post(wanted(m_feed->playhead.load(std::memory_order_relaxed)));
  else if(m_table)
  {
    // What the last payload was packed from keeps its bytes: an output
    // resolved as one of it, on its table, wherever it is now
    const bool rows = m_last && same(m_lastTable, m_table) && m_lastStream.expired();
    std::vector<PackedOutputPtr> kept(m_outputs.size());
    bool all = rows && m_outputs.size() == m_lastOutputs.size();
    for(std::size_t i = 0; i < m_outputs.size(); i++)
    {
      if(rows)
        for(std::size_t j = 0; j < m_lastOutputs.size() && j < m_last->outputs.size(); j++)
          if(m_lastOutputs[j] == m_outputs[i])
          {
            kept[i] = m_last->outputs[j];
            break;
          }
      all = all && (kept[i] || m_outputs[i].empty()) && m_lastOutputs[i] == m_outputs[i];
    }
    if(all)
      return;
    post({0, m_table->rows}, std::move(kept));
  }
  else
    done(m_generation, {0, 0}, Result::Packed, GpuPayload{}, {});
}

void GpuFeeder::setFeed(std::shared_ptr<GpuFeed> feed)
{
  feed->playhead.store(
      m_feed->playhead.load(std::memory_order_relaxed), std::memory_order_relaxed);
  m_feed = std::move(feed);
  if(m_last)
    m_feed->publish(m_last);
}

RowSpan GpuFeeder::needed(int64_t playhead) const noexcept
{
  const int64_t rows = m_stream ? m_stream->schema.rows : 0;
  RowSpan r{rows, 0};
  for(const auto& o : m_outputs)
  {
    if(o.empty())
      continue;
    const auto s = extentRows(o.extent, playhead, o.windowRows, rows);
    r.first = std::min(r.first, s.first);
    r.end = std::max(r.end, s.end);
  }
  return r.end > r.first ? r : RowSpan{0, 0};
}

RowSpan GpuFeeder::wanted(int64_t playhead) const noexcept
{
  const int64_t rows = m_stream ? m_stream->schema.rows : 0;
  RowSpan r{rows, 0};
  for(const auto& o : m_outputs)
  {
    if(o.empty())
      continue;
    const auto s = streamCoverage(o.extent, playhead, o.windowRows, rows);
    r.first = std::min(r.first, s.first);
    r.end = std::max(r.end, s.end);
  }
  return r.end > r.first ? r : RowSpan{0, 0};
}

void GpuFeeder::poll()
{
  if(!m_stream || m_inFlight)
    return;
  if(m_failures > 0 && std::chrono::steady_clock::now() < m_retryAt)
    return;
  const auto need = needed(m_feed->playhead.load(std::memory_order_relaxed));
  if(need.end <= need.first)
    return;
  if(need.first >= m_coverage.first && need.end <= m_coverage.end)
    return;
  post(wanted(m_feed->playhead.load(std::memory_order_relaxed)));
}

void GpuFeeder::post(RowSpan cells, std::vector<PackedOutputPtr> kept)
{
  struct Job
  {
    std::weak_ptr<Shared> shared;
    uint64_t generation{};
    RowSpan cells;
    TablePtr table;
    StreamPtr stream;
    //! Those packed already for these rows are empty here
    std::vector<ResolvedOutput> outputs;
    //! Packed already for these rows and options, per output
    std::vector<PackedOutputPtr> kept;

    //! A newer request, or the feeder gone
    bool stale() const noexcept
    {
      auto s = shared.lock();
      return !s || s->generation.load(std::memory_order_relaxed) != generation;
    }
  };
  kept.resize(m_outputs.size());
  auto job = std::make_shared<Job>(
      Job{m_shared, m_generation, cells, m_table, m_stream, m_outputs, std::move(kept)});
  // Not packed again
  for(std::size_t i = 0; i < job->outputs.size(); i++)
    if(job->kept[i])
      job->outputs[i] = ResolvedOutput{};
  m_inFlight = true;
  m_requested = cells;
  m_jobs++;

  score::TaskPool::instance().post([job, reply = m_replies.handle()] {
    GpuPayload payload;
    Result result = Result::Packed;
    QString error;
    try
    {
      if(job->stale())
        result = Result::Cancelled;
      else if(job->stream)
      {
        // The rows of the file, as the prefetch thread reads them
        const auto& schema = job->stream->schema;
        Table cells;
        const int64_t count = job->cells.end - job->cells.first;
        if(count <= 0)
          payload.tableRows = schema.rows;
        else if(!job->stream->source->read(job->cells.first, count, cells, error))
          result = Result::Failed;
        else if(job->stale())
          result = Result::Cancelled;
        else
        {
          PackRows rows{
              &schema.columns, &cells, job->cells.first, schema.time.get(), schema.rate,
              schema.rows};
          payload = packPayload(rows, job->cells, job->outputs);
        }
      }
      else if(job->table)
      {
        payload = packPayload(PackRows::of(*job->table), job->cells, job->outputs);
        for(std::size_t i = 0; i < payload.outputs.size(); i++)
          if(job->kept[i])
            payload.outputs[i] = std::move(job->kept[i]);
      }
    }
    catch(const std::exception& e)
    {
      result = Result::Failed;
      error = QString::fromUtf8(e.what());
    }
    catch(...)
    {
      result = Result::Failed;
    }
    if(result == Result::Failed && error.isEmpty())
      error = QObject::tr("The rows could not be read");
    // Every job comes back, so that the next one can start
    reply.post(
        [job, result, payload = std::move(payload), error = std::move(error)]() mutable {
      if(auto s = job->shared.lock(); s && s->self)
        s->self->done(job->generation, job->cells, result, std::move(payload), error);
    });
  });
}

void GpuFeeder::done(
    uint64_t generation, RowSpan cells, Result result, GpuPayload p, const QString& error)
{
  m_inFlight = false;
  if(generation == m_generation)
  {
    switch(result)
    {
      case Result::Packed:
        m_failures = 0;
        m_error.clear();
        m_coverage = cells;
        p.version = ++m_version;
        // The outputs packed now get a serial of their own; those kept,
        // theirs: the render thread uploads only the new ones
        for(auto& o : p.outputs)
          if(o && o->serial == 0)
            const_cast<PackedOutput&>(*o).serial = ++m_serial;
        m_last = std::make_shared<const GpuPayload>(std::move(p));
        m_lastTable = m_table;
        m_lastStream = m_stream;
        m_lastOutputs = m_outputs;
        m_feed->publish(m_last);
        m_published++;
        break;
      case Result::Failed:
        // The last payload and its rows stay; read again later
        m_failures++;
        m_failed++;
        m_error = error;
        m_retryAt = std::chrono::steady_clock::now() + retryDelay(m_failures);
        break;
      case Result::Cancelled:
        break;
    }
  }
  if(m_pending)
  {
    start();
    return;
  }
  // The playhead may have left it while it was packed
  poll();
}
}
