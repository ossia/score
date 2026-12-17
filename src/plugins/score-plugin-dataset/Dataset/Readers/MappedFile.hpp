#pragma once
#include <QFile>
#include <QObject>
#include <QString>

#include <string_view>

namespace Dataset::detail
{
//! A read-only memory map of a whole file.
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

  QFile file;
  std::string_view data;
  QString error;
  bool ok{};
};
}
