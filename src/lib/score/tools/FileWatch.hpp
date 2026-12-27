#pragma once
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/flat_map.hpp>

#include <boost/container/small_vector.hpp>

#include <QString>

#include <score_lib_base_export.h>

#include <functional>
#include <memory>
#include <mutex>

namespace score
{
using comparable_function = std::shared_ptr<std::function<void()>>;
class SCORE_LIB_BASE_EXPORT FileWatch : public QObject
{
public:
  FileWatch() noexcept;
  ~FileWatch();

  static FileWatch& instance();

  void add(QString path, comparable_function cb);
  void remove(QString path, comparable_function cb);
  void timerEvent(QTimerEvent* ev);

private:
  class Worker;
  Worker* m_worker{};
  std::mutex m_mtx;
  struct watch
  {
    int64_t mtime{};
    boost::container::small_vector<comparable_function, 1> functions;
  };

  using map_type = ossia::flat_map<QString, watch>;
  map_type m_map;
  QThread* m_thread{};
  int m_count = 0;
  int m_timer = -1;
};

//! For the owner of a path where there may be no file yet. In the main thread.
class SCORE_LIB_BASE_EXPORT MissingFile
{
public:
  MissingFile() noexcept;
  ~MissingFile();
  MissingFile(const MissingFile&) = delete;
  MissingFile& operator=(const MissingFile&) = delete;

  //! `found` is called when the file comes, and each time that it changes from
  //! then on: it may still be being copied.
  void watch(const QString& absolutePath, std::function<void()> found);

  [[nodiscard]] bool missing() const noexcept;

private:
  struct State;
  void forget();
  std::shared_ptr<State> m_state;
};
}
