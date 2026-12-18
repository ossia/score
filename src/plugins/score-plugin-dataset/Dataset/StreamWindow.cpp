#include "StreamWindow.hpp"

#include <ossia/detail/thread.hpp>

#include <lightweightsemaphore.h>

#include <QObject>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>

namespace Dataset
{
namespace
{
int64_t nowNs() noexcept
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

/**
 * @brief The thread that fills the chunks of every stream window.
 *
 * It sleeps on a semaphore that the audio thread signals when it asks for
 * another chunk: an atomic increment, and a system call to wake the thread
 * only when it waits. Windows are held weakly: the last owner of one can be
 * this thread, which then frees it.
 */
class Prefetcher
{
public:
  static Prefetcher& instance()
  {
    static Prefetcher p;
    return p;
  }

  void add(std::weak_ptr<StreamWindow> w)
  {
    {
      std::lock_guard lock{m_mutex};
      m_windows.push_back(std::move(w));
      if(!m_thread.joinable())
      {
        m_running = true;
        m_thread = std::thread{[this] { run(); }};
        ossia::set_thread_name(m_thread, "dataset prefetch");
      }
    }
    wake();
  }

  void wake() noexcept { m_sema.signal(); }

  ~Prefetcher()
  {
    m_running = false;
    wake();
    if(m_thread.joinable())
      m_thread.join();
  }

private:
  void run()
  {
    std::vector<std::shared_ptr<StreamWindow>> windows;
    while(m_running)
    {
      m_sema.wait(20'000);
      {
        std::lock_guard lock{m_mutex};
        std::erase_if(m_windows, [](const auto& w) { return w.expired(); });
        windows.reserve(m_windows.size());
        for(auto& w : m_windows)
          if(auto p = w.lock())
            windows.push_back(std::move(p));
      }
      // A few chunks of each window in turn, then the requests again
      for(bool again = true; again && m_running;)
      {
        again = false;
        for(auto& w : windows)
          again |= w->service();
      }
      windows.clear();
    }
  }

  moodycamel::LightweightSemaphore m_sema;
  std::mutex m_mutex;
  std::vector<std::weak_ptr<StreamWindow>> m_windows;
  std::thread m_thread;
  std::atomic_bool m_running{};
};
}

std::shared_ptr<StreamWindow>
StreamWindow::create(StreamPtr stream, int64_t chunkRows, int spare)
{
  if(chunkRows <= 0)
  {
    // About 4 MiB a chunk, whatever the width of a row: a row wider than that
    // is a chunk of its own
    constexpr int64_t chunkBytes = 4 * 1024 * 1024;
    chunkRows = std::clamp<int64_t>(chunkBytes / stream->rowBytes(), 1, 1 << 22);
  }
  std::shared_ptr<StreamWindow> w{
      new StreamWindow{std::move(stream), chunkRows, std::max(spare, 1)}};
  Prefetcher::instance().add(w);
  return w;
}

StreamWindow::StreamWindow(StreamPtr stream, int64_t chunkRows, int spare)
    : m_stream{std::move(stream)}
    , m_chunkRows{chunkRows}
    , m_filled(maxActive + spare)
    , m_returned(maxActive + spare)
{
  const int total = maxActive + spare;
  m_storage.reserve(total);
  m_free.reserve(total);
  m_out.reserve(total);
  m_unsent.reserve(total);
  m_unreturned.reserve(total);
  for(int i = 0; i < total; i++)
  {
    m_storage.push_back(std::make_unique<Chunk>());
    m_free.push_back(m_storage.back().get());
  }
}

StreamWindow::~StreamWindow() = default;

StreamWindow::Wanted
StreamWindow::wanted(const Request& r, int64_t rows, int64_t chunkRows) noexcept
{
  Wanted w;
  w.fill(-1);
  if(rows <= 0 || chunkRows <= 0)
    return w;
  const int64_t n = chunkRows;
  const bool loop = r.loopFirst >= 0 && r.loopLast >= r.loopFirst;
  const int64_t lo = loop ? r.loopFirst / n * n : 0;
  const int64_t hi = loop ? std::min(r.loopLast, rows - 1) : rows - 1;
  const int64_t row = std::clamp<int64_t>(r.row, 0, rows - 1);
  const int64_t base = row / n * n;
  const int dir = r.dir < 0 ? -1 : 1;

  int count = 0;
  const auto add = [&](int64_t s) {
    if(s < lo || s > hi || count == maxActive)
      return;
    for(int i = 0; i < count; i++)
      if(w[i] == s)
        return;
    w[count++] = s;
  };

  add(base);
  // Playing through the end of a loop: its start comes next
  if(loop && dir > 0 && hi - row < 2 * n)
  {
    add(base + n);
    add(lo);
  }
  add(base + dir * n);
  add(base + 2 * dir * n);
  // Fast: a chunk lasts less than a quarter of a second, all of them ahead
  const bool fast = r.rowsPerSecond > 0. && double(n) / r.rowsPerSecond < 0.25;
  if(fast || r.dir == 0)
    add(base + 3 * dir * n);
  add(base - dir * n);
  add(base + 3 * dir * n);
  return w;
}

int StreamWindow::rank(const Wanted& w, int64_t first) noexcept
{
  for(int i = 0; i < maxActive; i++)
    if(w[i] == first)
      return i;
  return maxActive;
}

void StreamWindow::update(const Request& r) noexcept
{
  const int64_t rows = m_stream->schema.rows;
  const auto w = wanted(r, rows, m_chunkRows);

  // Those the queue did not take before, first
  std::erase_if(m_unreturned, [this](Chunk* c) { return m_returned.try_enqueue(c); });

  Chunk* c{};
  while(m_filled.try_dequeue(c))
  {
    Chunk* out = c;
    if(m_activeCount < maxActive)
    {
      m_active[m_activeCount++] = c;
      out = nullptr;
    }
    else
    {
      // The one needed least makes room, if it is needed less than this one
      int worst = 0;
      for(int i = 1; i < m_activeCount; i++)
        if(rank(w, m_active[i]->first) > rank(w, m_active[worst]->first))
          worst = i;
      if(rank(w, m_active[worst]->first) > rank(w, c->first))
      {
        out = m_active[worst];
        m_active[worst] = c;
      }
    }
    if(out && !m_returned.try_enqueue(out))
      m_unreturned.push_back(out);
  }

  const int64_t chunk = std::clamp<int64_t>(r.row, 0, std::max<int64_t>(rows - 1, 0))
                        / m_chunkRows;
  const bool loop = r.loopFirst >= 0;
  m_request.produce(r);
  if(chunk != m_lastChunk || r.dir != m_lastDir || loop != m_lastLoop)
  {
    m_lastChunk = chunk;
    m_lastDir = r.dir;
    m_lastLoop = loop;
    m_missAt.store(nowNs(), std::memory_order_relaxed);
    Prefetcher::instance().wake();
  }
}

void StreamWindow::miss(int64_t count) noexcept
{
  m_misses.fetch_add(count, std::memory_order_relaxed);
  Prefetcher::instance().wake();
}

bool StreamWindow::service()
{
  Chunk* c{};
  while(m_returned.try_dequeue(c))
  {
    std::erase(m_out, c->first);
    m_free.push_back(c);
  }
  std::erase_if(m_unsent, [this](Chunk* c) { return m_filled.try_enqueue(c); });

  // The latest request, whole
  m_request.consume(m_current);
  const auto& r = m_current;
  const auto& source = *m_stream->source;
  const int64_t rows = m_stream->schema.rows;
  const auto w = wanted(r, rows, m_chunkRows);

  // After a failed read the source is asked again later, not at every
  // wake-up of this thread
  if(m_retryAt > 0 && nowNs() < m_retryAt)
    return false;

  bool filled = false;
  for(int i = 0; i < maxActive && w[i] >= 0; i++)
  {
    const int64_t first = w[i];
    if(std::find(m_out.begin(), m_out.end(), first) != m_out.end())
      continue;
    if(m_free.empty())
      break;
    c = m_free.back();
    const int64_t count = std::min(m_chunkRows, rows - first);
    QString error;
    bool ok = false;
    // This thread serves every window: what one source throws stays with it
    try
    {
      ok = source.read(first, count, c->data, error);
    }
    catch(const std::exception& e)
    {
      error = QString::fromUtf8(e.what());
    }
    catch(...)
    {
    }
    if(!ok)
    {
      failed(std::move(error));
      break;
    }
    m_retryAt = 0;
    m_failures = 0;
    m_failed.store(false, std::memory_order_relaxed);
    m_free.pop_back();
    c->first = first;
    c->count = count;
    m_out.push_back(first);
    if(!m_filled.try_enqueue(c))
      m_unsent.push_back(c);
    m_fills.fetch_add(1, std::memory_order_relaxed);
    filled = true;
    if(i == 0)
    {
      const int64_t since = m_missAt.load(std::memory_order_relaxed);
      if(since > 0)
        m_lastLatency.store(nowNs() - since, std::memory_order_relaxed);
    }
    // Asked for elsewhere meanwhile: that first
    if(m_request.has_new_data())
      return true;
  }
  return filled;
}

void StreamWindow::failed(QString error)
{
  if(error.isEmpty())
    error = QObject::tr("The rows could not be read");
  // 50 ms, doubled after each failure in a row, 1.6 s at most
  m_retryAt = nowNs() + (int64_t(50'000'000) << std::min(m_failures, 5));
  m_failures++;
  {
    std::lock_guard lock{m_errorMutex};
    m_error = std::move(error);
  }
  m_failureCount.fetch_add(1, std::memory_order_relaxed);
  m_failed.store(true, std::memory_order_release);
}

QString StreamWindow::error() const
{
  std::lock_guard lock{m_errorMutex};
  return m_error;
}

bool waitForRow(StreamWindow& w, int64_t row, int timeoutMs)
{
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  StreamWindow::Request r;
  r.row = row;
  for(;;)
  {
    w.update(r);
    if(w.rows().available(row))
      return true;
    if(std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
}
}
