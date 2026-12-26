#include <score/application/ApplicationServices.hpp>
#include <score/tools/ThreadPool.hpp>

#include <QDebug>

#include <algorithm>
#include <mutex>
#include <string>
#include <thread>
#if __has_include(<sys/resource.h>)
#include <sys/resource.h>
#endif
#include <ossia/detail/thread.hpp>

namespace score
{
ThreadPool::ThreadPool() { }

ThreadPool::~ThreadPool()
{
  if(m_threads)
  {
    for(int i = 0; i < m_numThreads; i++)
    {
      m_threads[i].quit();
    }
    for(int i = 0; i < m_numThreads; i++)
    {
      m_threads[i].wait();
    }

    m_threads.reset();
  }
}

ThreadPool& ThreadPool::instance()
{
  static std::once_flag init{};
  std::call_once(init, [] { score::AppServices().threadpool.emplace(); });
  return *score::AppServices().threadpool;
}

QThread* ThreadPool::acquireThread()
{
  if(!m_threads)
  {
    m_numThreads = std::thread::hardware_concurrency();
    if(m_numThreads > 2)
      m_numThreads = m_numThreads / 2;
    if(m_numThreads < 2)
      m_numThreads = 2;
    m_threads = std::make_unique<QThread[]>(m_numThreads);

    for(int i = 0; i < m_numThreads; i++)
    {
#if __has_include(<sys/resource.h>)
      ::rlimit lim{0, 0};
      getrlimit(RLIMIT_STACK, &lim);

      if(lim.rlim_cur > m_threads[i].stackSize())
        m_threads[i].setStackSize(lim.rlim_cur);
#endif
      m_threads[i].setObjectName(QString("ossia uitask %1").arg(i));
      m_threads[i].start();
      m_threads[i].setPriority(QThread::Priority::HighPriority);
    }
    m_currentThread = 0;
  }

  QThread& t = m_threads[m_currentThread];
  m_currentThread++;
  m_currentThread = m_currentThread % m_numThreads;
  m_inFlight++;
  return &t;
}

void ThreadPool::releaseThread()
{
  m_inFlight--;

  if(m_inFlight == 0)
  {
    for(int i = 0; i < m_numThreads; i++)
    {
      m_threads[i].quit();
    }
    for(int i = 0; i < m_numThreads; i++)
    {
      m_threads[i].wait();
    }

    m_threads.reset();
  }
}

static int shortTaskThreads() noexcept
{
  const int cores = std::thread::hardware_concurrency();
  if(cores > 8)
    return 4;
  else if(cores >= 4)
    return 2;
  else
    return 1;
}

TaskPool::TaskPool()
    : TaskPool{shortTaskThreads(), "ossia task"}
{
}

TaskPool::TaskPool(int max_n, std::string_view name)
{
  m_running = true;

  int i = 0;
  for(auto& t : m_threads)
  {
    t = std::thread{[this, name = std::string(name) + ' ' + std::to_string(i++)] {
      ossia::set_thread_name(name);
      task t{};
      while(m_running)
      {
        if(m_queue.wait_dequeue_timed(t, 100000))
        {
          try
          {
            t();
          }
          catch(const std::exception& e)
          {
            qDebug() << "TaskPool: task threw:" << e.what();
          }
          catch(...)
          {
            qDebug() << "TaskPool: task threw an unknown exception";
          }
        }
      }
    }};
    if(i >= max_n)
      break;
  }
}

TaskPool::~TaskPool()
{
  m_running = false;
  for(auto& t : m_threads)
  {
    if(t.joinable())
      t.join();
  }
}

TaskPool& TaskPool::instance()
{
  static std::once_flag init{};
  std::call_once(init, [] { score::AppServices().taskpool.emplace(); });
  return *score::AppServices().taskpool;
}

int TaskPool::longTaskThreads() noexcept
{
  // A quarter of the cores: the rest is for the audio, the rendering and what
  // the decoders of videos start.
  return std::clamp(int(std::thread::hardware_concurrency()) / 4, 1, 4);
}

TaskPool& TaskPool::longTasks()
{
  static std::once_flag init{};
  std::call_once(init, [] {
    score::AppServices().longtaskpool.emplace(longTaskThreads(), "ossia long");
  });
  return *score::AppServices().longtaskpool;
}

}
