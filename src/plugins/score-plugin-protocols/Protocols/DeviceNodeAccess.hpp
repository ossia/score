#pragma once
#include <QString>

#if defined(__linux__)
#include <QFile>

#include <cerrno>
#include <cstring>

#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Protocols
{
/**
 * Why a device node such as /dev/input/event4 or /dev/hidraw2 cannot be
 * opened, in words a user can act on; empty when it can be.
 *
 * Which group owns these nodes is up to the udev rules of the system: often
 * "input", but any package can install a rule that hands them to another
 * group, and being in the usual one is then not enough.
 */
inline QString deviceNodeAccessProblem(const QString& path, bool write = false)
{
#if defined(__linux__)
  const QByteArray p = QFile::encodeName(path);
  if(::access(p.constData(), write ? (R_OK | W_OK) : R_OK) == 0)
    return {};
  const int err = errno;
  if(err != EACCES)
    return QStringLiteral("%1: %2").arg(path, QString::fromLocal8Bit(std::strerror(err)));

  const QString denied = QStringLiteral("%1: permission denied").arg(path);
  struct stat st{};
  if(::stat(p.constData(), &st) != 0)
    return denied;

  // Not a matter of group for its owner, or for who is already in its group
  bool member = st.st_uid == ::geteuid() || st.st_gid == ::getegid();
  gid_t groups[256];
  const int count = ::getgroups(256, groups);
  for(int i = 0; i < count && !member; i++)
    member = groups[i] == st.st_gid;
  const auto* g = ::getgrgid(st.st_gid);
  const auto* pw = ::getpwuid(::getuid());
  if(member || !g || !pw)
    return denied;

  const QString group = QString::fromLocal8Bit(g->gr_name);
  const QString user = QString::fromLocal8Bit(pw->pw_name);
  return QStringLiteral(
             "%1. The device belongs to the group '%2', which the user '%3' is "
             "not in. Add it with 'sudo usermod -aG %2 %3', then log out and in "
             "again.")
      .arg(denied, group, user);
#else
  return {};
#endif
}
}
