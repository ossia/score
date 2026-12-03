#pragma once
#include <QDir>
#include <QFileInfo>
#include <QString>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Threedim
{
namespace sequence_detail
{
// A file name split around its last run of digits before the extension.
struct numbered
{
  QString before, after;
  qulonglong number{};
  bool ok{};
};

inline numbered split(const QString& name)
{
  numbered n;
  const int dot = name.lastIndexOf('.');
  int end = dot < 0 ? name.size() : dot;
  while(end > 0 && !name[end - 1].isDigit())
    end--;
  int begin = end;
  while(begin > 0 && name[begin - 1].isDigit())
    begin--;
  if(begin == end)
    return n;
  n.before = name.left(begin);
  n.after = name.mid(end);
  n.number = name.mid(begin, end - begin).toULongLong(&n.ok);
  return n;
}
}

// The files of the numbered sequence `filename` belongs to, in the order of
// their numbers: the files of the same folder whose name differs only by the
// last run of digits before the extension (smoke_0001.vdb, smoke_0002.vdb...).
// A name without digits, or alone of its kind, is a sequence of one. Lists
// the folder: not for the render thread.
inline std::vector<std::string> sequenceFiles(std::string_view filename)
{
  using sequence_detail::numbered;
  using sequence_detail::split;
  std::vector<std::string> out;
  if(filename.empty())
    return out;

  const QFileInfo info(QString::fromUtf8(filename.data(), (qsizetype)filename.size()));
  const numbered self = split(info.fileName());
  if(!self.ok)
  {
    out.emplace_back(filename);
    return out;
  }

  std::vector<std::pair<qulonglong, QString>> found;
  const QDir dir = info.dir();
  for(const QString& name : dir.entryList(QDir::Files))
  {
    const numbered n = split(name);
    if(n.ok && n.before == self.before
       && n.after.compare(self.after, Qt::CaseInsensitive) == 0)
      found.emplace_back(n.number, dir.filePath(name));
  }
  std::sort(found.begin(), found.end());
  for(auto& [number, path] : found)
    out.push_back(path.toStdString());
  if(out.empty())
    out.emplace_back(filename);
  return out;
}
}
