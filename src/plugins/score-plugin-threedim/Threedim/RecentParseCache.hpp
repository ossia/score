#pragma once
#include <ossia/detail/hash.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QString>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace Threedim
{
/**
 * @brief The last few parses of the files a loader port read.
 *
 * Undo/redo of a graph edit, or anything else re-initialising the renderers,
 * re-runs a file port: without a cache every step re-parses the whole file on
 * the GUI thread. A parse is immutable once made, so recent results are shared.
 *
 * Keyed by file name, size, modification time and a hash of the first and last
 * 64 KiB of the bytes read: hashing the whole file on every lookup would cost a
 * full pass over a file of hundreds of megabytes. An entry expires some time
 * after its last use, as the key does not cover the external files (buffers,
 * textures) an asset may reference, and so that the memory of a closed document
 * is given back: a timer of the application drops it, whether or not the cache
 * is used again. The entries also have a budget of bytes, all together.
 */
template <typename T>
class RecentParseCache
{
public:
  using clock = std::chrono::steady_clock;

  explicit RecentParseCache(
      std::chrono::milliseconds ttl = std::chrono::seconds(30),
      std::size_t max_bytes = std::size_t(2) << 30)
      : m_state{std::make_shared<State>(ttl, max_bytes)}
  {
  }

  struct Key
  {
    std::string filename;
    std::size_t size{};
    std::size_t fingerprint{};

    bool operator==(const Key&) const = default;
  };

  static Key key(std::string_view filename, std::string_view bytes)
  {
    constexpr std::size_t window = 64 * 1024;
    std::size_t h = std::hash<std::string_view>{}(bytes.substr(0, window));
    if(bytes.size() > window)
      ossia::hash_combine(
          h, std::hash<std::string_view>{}(bytes.substr(bytes.size() - window)));
    const QFileInfo fi = info(filename);
    if(fi.exists())
      ossia::hash_combine(h, fi.lastModified().toMSecsSinceEpoch());
    return Key{std::string{filename}, bytes.size(), h};
  }

  // For a file that is not read where the key is made: what the file system
  // says of it. Taken before the file is read, it never names a later one.
  static Key file_key(std::string_view filename)
  {
    const QFileInfo fi = info(filename);
    if(!fi.exists())
      return Key{std::string{filename}, 0, 0};
    std::size_t h = 0;
    ossia::hash_combine(h, fi.lastModified().toMSecsSinceEpoch());
    return Key{std::string{filename}, std::size_t(fi.size()), h};
  }

  std::shared_ptr<const T> find(const Key& k)
  {
    m_state->expire(clock::now());
    std::lock_guard lock{m_state->mutex};
    for(auto& e : m_state->entries)
    {
      if(e.key == k)
      {
        e.last_use = clock::now();
        return e.data;
      }
    }
    return {};
  }

  // The last parse of a file of that name, whatever became of the file since.
  std::shared_ptr<const T> find_named(std::string_view filename)
  {
    m_state->expire(clock::now());
    std::lock_guard lock{m_state->mutex};
    for(const Entry& e : m_state->entries | std::views::reverse)
      if(e.key.filename == filename)
        return e.data;
    return {};
  }

  // `bytes` is what `data` takes in memory. A result over the whole budget is
  // not kept.
  void store(Key k, std::shared_ptr<const T> data, std::size_t bytes)
  {
    if(bytes > m_state->max_bytes)
      return;

    Entries dropped;
    bool arm = false;
    {
      std::lock_guard lock{m_state->mutex};
      auto& entries = m_state->entries;
      std::size_t total = bytes;
      for(const Entry& e : entries)
        total += e.bytes;
      while(!entries.empty()
            && (entries.size() >= max_entries || total > m_state->max_bytes))
      {
        auto oldest = std::min_element(
            entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.last_use < b.last_use; });
        total -= oldest->bytes;
        dropped.push_back(std::move(*oldest));
        entries.erase(oldest);
      }
      entries.push_back(Entry{std::move(k), std::move(data), bytes, clock::now()});
      arm = !std::exchange(m_state->armed, true);
    }
    if(arm)
      State::arm(m_state);
  }

  // For a result about as large as its file.
  void store(Key k, std::shared_ptr<const T> data)
  {
    const std::size_t bytes = k.size;
    store(std::move(k), std::move(data), bytes);
  }

  // Drops what was not used for the lifetime of an entry before `now`.
  void expire(clock::time_point now) { m_state->expire(now); }

private:
  static QFileInfo info(std::string_view filename)
  {
    return QFileInfo{QString::fromUtf8(filename.data(), qsizetype(filename.size()))};
  }

  static constexpr std::size_t max_entries = 4;

  struct Entry
  {
    Key key;
    std::shared_ptr<const T> data;
    std::size_t bytes{};
    clock::time_point last_use;
  };
  using Entries = ossia::small_vector<Entry, max_entries>;

  // Shared with the timer, which can fire after the cache is gone.
  struct State
  {
    State(std::chrono::milliseconds t, std::size_t b)
        : ttl{t}
        , max_bytes{b}
    {
    }

    const std::chrono::milliseconds ttl;
    const std::size_t max_bytes;
    std::mutex mutex;
    Entries entries;
    // A timer is on its way.
    bool armed{};

    void expire(clock::time_point now)
    {
      // Freed once the mutex is released.
      Entries dropped;
      std::lock_guard lock{mutex};
      for(auto it = entries.begin(); it != entries.end();)
      {
        if(now - it->last_use > ttl)
        {
          dropped.push_back(std::move(*it));
          it = entries.erase(it);
        }
        else
        {
          ++it;
        }
      }
    }

    // store() is called from any thread, and a timer needs one that has an
    // event loop: the one of the application.
    static void arm(const std::shared_ptr<State>& self)
    {
      auto* app = QCoreApplication::instance();
      if(!app)
      {
        std::lock_guard lock{self->mutex};
        self->armed = false;
        return;
      }
      QMetaObject::invokeMethod(app, [app, weak = std::weak_ptr{self}] {
        const auto self = weak.lock();
        if(!self)
          return;
        QTimer::singleShot(self->ttl + std::chrono::milliseconds(1), app, [weak] {
          const auto self = weak.lock();
          if(!self)
            return;
          self->expire(clock::now());
          {
            std::lock_guard lock{self->mutex};
            self->armed = !self->entries.empty();
            if(!self->armed)
              return;
          }
          arm(self);
        });
      }, Qt::QueuedConnection);
    }
  };

  std::shared_ptr<State> m_state;
};
}
