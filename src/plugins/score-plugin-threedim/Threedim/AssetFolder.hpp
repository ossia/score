#pragma once
#include <ossia/detail/hash_map.hpp>

#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QStringView>

#include <initializer_list>
#include <string_view>

namespace Threedim
{
//! The files that an asset names. The names are the ones of the machine that
//! wrote it, often under Windows: "\\" is a separator, and the case of the
//! letters matters only when two files differ by nothing else.
class AssetFolder
{
public:
  //! `asset` is in UTF-8, as all the paths and names here.
  explicit AssetFolder(std::string_view asset)
      : m_dir{
            QFileInfo{QString::fromUtf8(asset.data(), qsizetype(asset.size()))}
                .absolutePath()}
  {
  }

  //! The first of these names that is a file, absolute or relative to the folder
  //! of the asset; else a file of the same name next to the asset; else nothing.
  QString find(std::initializer_list<std::string_view> names)
  {
    for(const auto name : names)
      if(const auto path = findPath(slashes(name)); !path.isEmpty())
        return path;
    for(const auto name : names)
    {
      const QString s = slashes(name);
      if(const auto path = findPath(s.mid(s.lastIndexOf('/') + 1)); !path.isEmpty())
        return path;
    }
    return {};
  }
  QString find(std::string_view name) { return find({name}); }

  //! Where the file would be if it does not exist.
  QString expected(std::string_view name) const
  {
    return name.empty() ? QString{} : QDir::cleanPath(QDir{m_dir}.filePath(slashes(name)));
  }

private:
  static QString slashes(std::string_view name)
  {
    return QString::fromUtf8(name.data(), qsizetype(name.size())).replace('\\', '/');
  }

  QString findPath(const QString& name)
  {
    const QFileInfo exact{QDir{m_dir}.filePath(name)};
    if(exact.isFile())
      return exact.canonicalFilePath();
    if(name.isEmpty() || QDir::isAbsolutePath(name))
      return {};

    QString path = m_dir;
    const auto parts = QStringView{name}.split(u'/', Qt::SkipEmptyParts);
    for(const auto& part : parts)
    {
      if(part == QLatin1String("."))
        continue;
      if(part == QLatin1String(".."))
      {
        path = QFileInfo{path}.canonicalPath();
        continue;
      }
      const auto& names = list(path);
      const auto it = names.find(part.toString().toCaseFolded());
      if(it == names.end())
        return {};
      const QString same = path + '/' + part;
      path = QFileInfo::exists(same) ? same : path + '/' + it->second;
    }
    const QFileInfo found{path};
    return found.isFile() ? found.canonicalFilePath() : QString{};
  }

  using Names = ossia::hash_map<QString, QString>;
  const Names& list(const QString& dir)
  {
    const auto it = m_lists.find(dir);
    if(it != m_lists.end())
      return it->second;
    Names names;
    const auto filter
        = QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot;
    for(const auto& name : QDir{dir}.entryList(filter, QDir::Name))
      names.try_emplace(name.toCaseFolded(), name);
    return m_lists.emplace(dir, std::move(names)).first->second;
  }

  QString m_dir;
  ossia::hash_map<QString, Names> m_lists;
};
}
