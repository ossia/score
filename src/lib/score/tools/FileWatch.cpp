#include "FileWatch.hpp"

#include <score/application/ApplicationServices.hpp>

#include <ossia-qt/invoke.hpp>

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <utility>

namespace score
{
static int64_t get_mtime(const QString& path)
{
  QFileInfo f{path};
  if(!f.exists())
    return 0;

  return f.lastModified().toMSecsSinceEpoch();
}

// Carries the pool thread's affinity so the directory scan runs off the GUI
// thread, while the FileWatch and its timer stay on the thread that created it.
// Previously the FileWatch itself was moveToThread()'d after startTimer(), so the
// timer was registered in the pool thread's dispatcher; Qt cannot unregister a
// timer from a foreign thread, so destroying the FileWatch from the GUI thread
// left it armed on freed memory. Destroying this receiver also drops any queued
// scan, as Gfx/Graph/RenderClock.hpp does with its m_receiver.
class FileWatch::Worker : public QObject
{
};

FileWatch::FileWatch() noexcept
{
  m_thread = score::ThreadPool::instance().acquireThread();

  // The scan context lives on the pool thread; this object does not.
  m_worker = new Worker;
  m_worker->moveToThread(m_thread);

  m_timer = startTimer(500);
}

FileWatch::~FileWatch()
{
  // Same thread as the constructor, so this unregisters rather than warning.
  if(m_timer != -1)
  {
    killTimer(m_timer);
    m_timer = -1;
  }

  // Destroyed on its own thread. A posted DeferredDelete is still honoured
  // when a QThread finishes, so this holds even when the releaseThread() below
  // is what stops the pool (same reasoning as Gfx/Video/View.cpp).
  if(m_worker)
  {
    m_worker->deleteLater();
    m_worker = nullptr;
  }

  score::ThreadPool::instance().releaseThread();
}

FileWatch& FileWatch::instance()
{
  // Each application has its own
  static std::mutex mutex;
  std::lock_guard l{mutex};
  auto& watch = score::AppServices().filewatch;
  if(!watch)
    watch.emplace();
  return *watch;
}

void FileWatch::add(QString path, comparable_function cb)
{
  auto mtime = get_mtime(path);
  std::lock_guard l{m_mtx};

  if(auto it = m_map.find(path); it != m_map.end())
  {
    it->second.functions.push_back(std::move(cb));
  }
  else
  {
    m_map.emplace(path, watch{.mtime = mtime, .functions{std::move(cb)}});
  }
}

void FileWatch::remove(QString path, comparable_function cb)
{
  std::lock_guard l{m_mtx};
  auto& v = m_map[path].functions;
  auto it = std::find(v.begin(), v.end(), cb);
  if(it != v.end())
  {
    v.erase(it);
    if(v.empty())
      m_map.erase(path);
  }
}

void FileWatch::timerEvent(QTimerEvent* ev)
{
  if(!m_worker)
    return;

  // This executes in the pool thread (m_worker lives there):
  ossia::qt::run_async(m_worker, [this] {
    map_type cur_map;
    {
      std::lock_guard l{m_mtx};
      cur_map = m_map;
    }

    struct pair
    {
      QString path;
      int64_t mtime;
    };
    boost::container::small_vector<pair, 4> vec;

    for(auto& [path, watch] : cur_map)
    {
      if(!QFileInfo::exists(path))
        continue;

      if(auto mtime = get_mtime(path); mtime > watch.mtime)
      {
        vec.push_back(pair{path, mtime});
        watch.mtime = mtime;
        for(auto& f : watch.functions)
          (*f)();
      }
    }

    {
      std::lock_guard l{m_mtx};
      for(auto& elt : vec)
      {
        if(auto it = m_map.find(elt.path); it != m_map.end())
          it->second.mtime = elt.mtime;
      }
    }
  });
}

struct MissingFile::State
{
  QString path;
  std::function<void()> found;
  comparable_function callback;
  bool missing{true};
};

MissingFile::MissingFile() noexcept = default;
MissingFile::~MissingFile()
{
  forget();
}

bool MissingFile::missing() const noexcept
{
  return m_state && m_state->missing;
}

void MissingFile::watch(const QString& path, std::function<void()> found)
{
  const bool missing = !path.isEmpty() && !QFileInfo::exists(path);
  if(m_state && m_state->path == path)
  {
    m_state->missing = missing;
    return;
  }
  forget();
  if(!missing)
    return;

  m_state = std::make_shared<State>(path, std::move(found));
  m_state->callback = std::make_shared<std::function<void()>>(
      [self = std::weak_ptr{m_state}] {
    ossia::qt::run_async(qApp, [self] {
      if(const auto state = self.lock())
      {
        state->missing = !QFileInfo::exists(state->path);
        state->found();
      }
    });
  });
  FileWatch::instance().add(path, m_state->callback);
}

void MissingFile::forget()
{
  if(const auto state = std::exchange(m_state, {}))
    FileWatch::instance().remove(state->path, state->callback);
}

}
