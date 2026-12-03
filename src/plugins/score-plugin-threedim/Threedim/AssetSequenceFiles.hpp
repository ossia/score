#pragma once
#include <QDir>
#include <QFileInfo>
#include <QString>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Threedim
{
// The files of a sequence and their numbers, which grow: one file per number,
// and no file for the numbers that are missing. A single file without a number
// has number 0.
struct sequence_files
{
  std::vector<std::string> paths;
  std::vector<int64_t> numbers;

  bool operator==(const sequence_files&) const = default;
};

namespace sequence_detail
{
// A file name split around its last run of digits before the extension.
struct numbered
{
  QString before, after;
  int64_t number{};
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
  n.number = name.mid(begin, end - begin).toLongLong(&n.ok);
  // Time is a double: the numbers above are not all told apart by one.
  n.ok = n.ok && n.number <= (int64_t(1) << 53);
  return n;
}
}

// The files of the numbered sequence `filename` belongs to, in the order of
// their numbers: the files of the same folder whose name differs only by the
// last run of digits before the extension (smoke_0001.vdb, smoke_0002.vdb...).
// A name without digits, or alone of its kind, is a sequence of one. Of two
// files with the same number (smoke_1.vdb, smoke_01.vdb), `filename` is kept if
// it is one of them, else the first by name. Lists the folder: not for the
// render thread.
inline sequence_files sequenceFiles(std::string_view filename)
{
  using sequence_detail::numbered;
  using sequence_detail::split;
  sequence_files out;
  if(filename.empty())
    return out;

  const QFileInfo info(QString::fromUtf8(filename.data(), (qsizetype)filename.size()));
  const QString chosen = info.fileName();
  const numbered self = split(chosen);
  if(!self.ok)
  {
    out.paths.emplace_back(filename);
    out.numbers.push_back(0);
    return out;
  }

  std::vector<std::pair<int64_t, QString>> found;
  const QDir dir = info.dir();
  for(const QString& name : dir.entryList(QDir::Files))
  {
    const numbered n = split(name);
    if(n.ok && n.before == self.before
       && n.after.compare(self.after, Qt::CaseInsensitive) == 0
       && (n.number != self.number || name == chosen || !info.exists()))
      found.emplace_back(n.number, name);
  }
  std::sort(found.begin(), found.end());
  found.erase(
      std::unique(
          found.begin(), found.end(),
          [](const auto& a, const auto& b) { return a.first == b.first; }),
      found.end());
  out.paths.reserve(found.size());
  out.numbers.reserve(found.size());
  for(auto& [number, name] : found)
  {
    out.paths.push_back(dir.filePath(name).toStdString());
    out.numbers.push_back(number);
  }
  if(out.paths.empty())
  {
    out.paths.emplace_back(filename);
    out.numbers.push_back(self.number);
  }
  return out;
}

// The numbers that have no file, as "3, 7-9"; empty when none is missing. The
// first few only when there are many.
inline std::string missingFrames(const sequence_files& files)
{
  constexpr int most = 8;
  std::string out;
  int listed = 0;
  for(std::size_t i = 1; i < files.numbers.size(); i++)
  {
    const int64_t from = files.numbers[i - 1] + 1, to = files.numbers[i] - 1;
    if(from > to)
      continue;
    if(listed++ == most)
      return out + ", ...";
    if(!out.empty())
      out += ", ";
    out += std::to_string(from);
    if(to > from)
      out += '-' + std::to_string(to);
  }
  return out;
}
}
