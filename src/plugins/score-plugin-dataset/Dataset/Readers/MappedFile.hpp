#pragma once
#include <QFile>
#include <QObject>
#include <QString>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include <score_plugin_dataset_export.h>

namespace Dataset::detail
{
//! A text without its UTF-8 byte order mark
inline std::string_view skipBom(std::string_view data) noexcept
{
  if(data.starts_with("\xEF\xBB\xBF"))
    data.remove_prefix(3);
  return data;
}

//! The whole pages of a mapped range leave the memory of the process.
SCORE_PLUGIN_DATASET_EXPORT
void releasePages(const void* ptr, std::size_t size) noexcept;

//! Files up to this size are read into memory rather than mapped: a file
//! truncated by another program while it is read then gives an error, not a
//! fault (SIGBUS) on a mapped page past its new end. Settings > Data.
inline constexpr int64_t defaultInMemoryFileLimit = int64_t(64) << 20;
//! The limit in use, in bytes; any thread.
SCORE_PLUGIN_DATASET_EXPORT
int64_t inMemoryFileLimit() noexcept;
SCORE_PLUGIN_DATASET_EXPORT
void setInMemoryFileLimit(int64_t bytes) noexcept;

//! The memory budget of Settings > Data by default, 1 GiB
inline constexpr int64_t defaultMemoryBudget = int64_t(1024) << 20;
//! The most a record batch of a columnar file may say it holds once
//! decompressed, whatever the budget: 64 GiB
inline constexpr int64_t maxDecodedBatch = int64_t(64) << 30;
//! The most a record batch may say it holds once decompressed, checked
//! before anything is allocated for it: the memory budget, at most
//! maxDecodedBatch. Any thread.
SCORE_PLUGIN_DATASET_EXPORT
int64_t decodeLimit() noexcept;
//! The memory budget in use, in bytes
SCORE_PLUGIN_DATASET_EXPORT
void setMemoryBudget(int64_t bytes) noexcept;

//! The bytes of a whole file: read into memory up to inMemoryFileLimit(),
//! mapped read-only above it.
struct MappedFile
{
  explicit MappedFile(const QString& path)
      : file{path}
  {
    if(!file.open(QIODevice::ReadOnly))
    {
      error = QObject::tr("Cannot open %1: %2").arg(path, file.errorString());
      return;
    }
    const auto sz = file.size();
    if(sz == 0)
    {
      ok = true;
      return;
    }
    if(sz <= inMemoryFileLimit())
    {
      // Checked reads: a file shorter than it was gives an error
      m_owned = std::make_unique_for_overwrite<char[]>(std::size_t(sz));
      int64_t done = 0;
      while(done < sz)
      {
        const auto n = file.read(m_owned.get() + done, sz - done);
        if(n <= 0)
          break;
        done += n;
      }
      if(done != sz)
      {
        m_owned.reset();
        error = QObject::tr("%1 changed while it was read").arg(path);
        return;
      }
      data = std::string_view(m_owned.get(), std::size_t(sz));
      ok = true;
      return;
    }
    if(auto p = file.map(0, sz))
    {
      data = std::string_view(reinterpret_cast<const char*>(p), std::size_t(sz));
      ok = true;
    }
    else
    {
      error = QObject::tr("Cannot map %1: %2").arg(path, file.errorString());
    }
  }

  //! The pages of [offset, offset + size) leave the memory of the process:
  //! read again from the file, or the system's cache, when touched. A pass
  //! over a file larger than memory then does not keep it all resident.
  void release(std::size_t offset, std::size_t size) const noexcept
  {
    // Read into memory: nothing to give back to the file
    if(m_owned || offset >= data.size())
      return;
    size = std::min(size, data.size() - offset);
    releasePages(data.data() + offset, size);
  }

  //! The mapping goes, the file stays open for readAt(). A file played from
  //! for a long time is read so: if it is truncated meanwhile, a mapped page
  //! past its new end faults (SIGBUS) where a read is only short.
  void unmap() noexcept
  {
    if(m_owned)
      m_owned.reset();
    else if(!data.empty())
      file.unmap(reinterpret_cast<uchar*>(const_cast<char*>(data.data())));
    data = {};
  }

  //! The bytes are those of a memory map of the file, not a copy in memory.
  bool mapped() const noexcept { return !m_owned && !data.empty(); }

  //! Bytes [offset, offset + size) of the file into @p out. False with
  //! @p error when fewer are there: the file changed. Thread-safe.
  bool readAt(int64_t offset, int64_t size, std::string& out, QString& error) const
  {
    std::lock_guard lock{m_read};
    out.resize(std::size_t(std::max<int64_t>(size, 0)));
    int64_t done = 0;
    if(offset >= 0 && file.seek(offset))
    {
      while(done < size)
      {
        const auto n = file.read(out.data() + done, size - done);
        if(n <= 0)
          break;
        done += n;
      }
    }
    if(done != size)
    {
      error = QObject::tr("The file changed since it was indexed");
      return false;
    }
    return true;
  }

  mutable QFile file;
  std::string_view data;
  QString error;
  bool ok{};

private:
  mutable std::mutex m_read;
  std::unique_ptr<char[]> m_owned;
};
}
