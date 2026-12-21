#pragma once
#include <ossia/detail/string_map.hpp>

#include <QDebug>
#include <QDir>
#include <QString>

#include <score_lib_base_export.h>
#include <smallfun.hpp>

#include <functional>
#include <memory>
#include <vector>

class QObject;
class QThread;

namespace score
{
class SCORE_LIB_BASE_EXPORT RecursiveWatch
{
public:
  struct Callbacks
  {
    std::function<void(std::string_view)> added;
    std::function<void(std::string_view)> removed;
  };

  struct Watched
  {
    std::string ext;
    Callbacks callbacks;
  };

  /// Async two-phase callbacks for off-main-thread scanning.
  /// \a filter is called on a worker thread for each file matching the extension.
  /// It should return a non-empty std::function<void()> (a "commit action") to
  /// accept the file; that action will be invoked on the GUI thread.
  /// Return an empty std::function (or {}) to reject the file.
  struct AsyncCallbacks
  {
    using Filter = smallfun::function<
        std::function<void()>(std::string_view),
#if defined(_MSC_VER) && !defined(NDEBUG)
        128,
#else
        64,
#endif
        smallfun::DefaultAlign, smallfun::Methods::Move>;

    Filter filter;
    //! GUI-thread removal, for watchAsync().
    std::function<void(std::string_view)> removed;
  };

  void setWatchedFolder(std::string root) { m_root = root; }

  //! Extensions are matched whatever their case: "sf2" also watches "A.SF2".
  void registerWatch(std::string extension, Callbacks callbacks)
  {
    m_watched[lowercase(std::move(extension))].push_back(std::move(callbacks));
  }

  void registerWatch(std::string extension, AsyncCallbacks callbacks)
  {
    m_asyncWatched[lowercase(std::move(extension))].push_back(std::move(callbacks));
  }

  //! ASCII only: an extension is letters, digits and a few signs.
  static std::string lowercase(std::string extension) noexcept
  {
    for(char& c : extension)
      if(c >= 'A' && c <= 'Z')
        c += 'a' - 'A';
    return extension;
  }

  /// Synchronous scan: calls Callbacks::added on the calling thread.
  void scan() const;

  /// Asynchronous scan: runs directory traversal + AsyncCallbacks::filter
  /// on a worker thread, then batch-delivers the returned commit actions
  /// on the GUI thread via \a context's event loop.
  void scanAsync(QObject* context);

  //! Watch the scanned tree for additions, modifications and removals after the initial scan.
  void watchAsync(QObject* context);

  /// Stops the running asynchronous scan, if any: waits for a filter call in
  /// progress to return, after which no filter runs again and commit actions
  /// already queued to the GUI thread are dropped.
  void cancelAsync() noexcept;

  void reset();

  /// Cancels the asynchronous scans of every live RecursiveWatch. Called
  /// before the application's plug-ins and interfaces are destroyed, since the
  /// scan filters call into them.
  static void cancelAll() noexcept;

  RecursiveWatch();
  RecursiveWatch(const RecursiveWatch&) = delete;
  RecursiveWatch& operator=(const RecursiveWatch&) = delete;
  ~RecursiveWatch();

  struct AsyncScan;

private:
  std::string m_root;
  ossia::string_map<std::vector<Callbacks>> m_watched;
  ossia::string_map<std::vector<AsyncCallbacks>> m_asyncWatched;
  std::shared_ptr<AsyncScan> m_scan;
  std::unique_ptr<QThread> m_liveThread;
};

SCORE_LIB_BASE_EXPORT
void for_all_files(std::string_view root, std::function<void(std::string_view)> f);
}
