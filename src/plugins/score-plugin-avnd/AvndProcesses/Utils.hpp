#pragma once
#include <score/tools/FilePath.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <QByteArray>
#include <QDateTime>

#include <string>

namespace avnd_tools
{
//! @p roots is a copy of the document's: a file thread can use it after the
//! document is closed.
inline QByteArray filter_filename(const std::string& f, const score::PathRoots& roots)
{
  auto filename = QString::fromStdString(f);
  filename = filename.trimmed();
  if(filename.startsWith('"') && filename.endsWith('"') && filename.length() > 2)
    filename = filename.mid(1, filename.length() - 2);
  auto t = QDateTime::currentDateTimeUtc().toString();
  t.replace(':', '_');
  filename.replace("%t", t);
  // The first free number where the file will actually be, not relative to
  // the working directory or with a <PROJECT>: prefix still in it.
  filename = score::locateFilePath(filename, roots);
  if(filename.contains("%n"))
    filename = score::addUniqueSuffix(filename);
  return filename.toUtf8();
}

inline QByteArray
filter_filename(const std::string& f, const score::DocumentContext& ctx)
{
  return filter_filename(f, score::pathRoots(ctx));
}
}
