#pragma once
#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Library
{
inline bool isLinkedEntry(const QFileInfo& info)
{
  return info.isSymLink() || info.isJunction();
}

//! The canonical path of a configured library root, created on request.
//! Links in the configured path itself are resolved, not rejected.
inline QString canonicalLibraryRoot(const QString& root, bool create)
{
  const QString path = QDir::fromNativeSeparators(root);
  if(!QDir::isAbsolutePath(path) || path.startsWith(u"//") || path.startsWith(':') || path.contains(QChar::Null))
    return {};
  if(create && !QFileInfo::exists(path) && !QDir{}.mkpath(path))
    return {};
  const QFileInfo info{path};
  return info.isDir() ? info.canonicalFilePath() : QString{};
}

//! A real (unlinked) subdirectory of a canonical folder, created on request.
inline QString libraryChildFolder(const QString& parent, const QString& name, bool create)
{
  if(parent.isEmpty())
    return {};
  const QString path = QDir{parent}.filePath(name);
  QFileInfo info{path};
  if(create && !info.exists() && !isLinkedEntry(info) && QDir{}.mkdir(path))
    info.refresh();
  return info.isDir() && !isLinkedEntry(info) ? path : QString{};
}

//! Open a single bounded regular file, not a socket, pipe, device or URL.
//! On Unix, recheck the actual descriptor after the nonblocking no-follow open.
inline bool openLocalMedia(QFile& f, qint64 limit)
{
  const QString path = QDir::fromNativeSeparators(f.fileName());
  if(!QDir::isAbsolutePath(path) || path.startsWith(u"//") || path.startsWith(':') || path.contains(QChar::Null))
    return false;
  const QFileInfo info{path};
  if(!info.isFile() || info.isSymLink() || info.isJunction() || info.size() > limit)
    return false;
#ifdef Q_OS_UNIX
  const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if(fd < 0) return false;
  struct stat st{};
  if(::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= limit
     && f.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
    return true;
  ::close(fd);
  return false;
#else
  return f.open(QIODevice::ReadOnly) && !f.isSequential() && f.size() <= limit;
#endif
}
}
