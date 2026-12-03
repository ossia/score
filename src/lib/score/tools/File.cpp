#include <score/tools/File.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <score/tools/Environment.hpp>
#include <score/tools/File.hpp>
#include <score/tools/Uri.hpp>

#include <core/document/Document.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

#include <cstring>
#include <string_view>

namespace score
{
// Taken from https://stackoverflow.com/a/18073392/1495627
// Adds a unique suffix to a file name so no existing file has the same file
// name. Can be used to avoid overwriting existing files. Works for both
// files/directories, and both relative/absolute paths. The suffix is in the
// form - "path/to/file.tar.gz", "path/to/file (1).tar.gz",
// "path/to/file (2).tar.gz", etc.

QString addUniqueSuffix(const QString& fileName)
{
  QString concreteFileName = fileName;
  QString num;
  if(fileName.contains("%n"))
  {
    for(int i = 0;; i++)
    {
      num.setNum(i);
      while(num.length() < 4)
        num.prepend('0');
#if QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
      concreteFileName = fileName;
#else
      concreteFileName.assign(fileName);
#endif
      concreteFileName.replace("%n", num);
      if(!QFile::exists(concreteFileName))
        return concreteFileName;
    }
  }
  else
  {
    // If the file doesn't exist return the same name.
    if(!QFile::exists(fileName))
      return fileName;

    QFileInfo fileInfo{fileName};
    QString ret;

    // Split the file into 2 parts - dot+extension, and everything else. For
    // example, "path/file.tar.gz" becomes "path/file"+".tar.gz", while
    // "path/file" (note lack of extension) becomes "path/file"+"".
    QString secondPart = fileInfo.completeSuffix();
    QString firstPart;
    if(!secondPart.isEmpty())
    {
      secondPart = "." + secondPart;
      firstPart = fileName.left(fileName.size() - secondPart.size());
    }
    else
    {
      firstPart = fileName;
    }

    // Try with an ever-increasing number suffix, until we've reached a file
    // that does not yet exist.
    for(int i = 1;; i++)
    {
      // Construct the new file name by adding the unique number between the
      // first and second part.
      ret = QString("%1 (%2)%3").arg(firstPart).arg(i).arg(secondPart);
      // If no file exists with the new name, return it.
      if(!QFile::exists(ret))
      {
        return ret;
      }
    }
  }
}

QString locateFilePath(const QString& filename) noexcept
{
  static const QString library_prefix = QStringLiteral("<LIBRARY>:");
  if(filename.startsWith(library_prefix))
  {
    QSettings set;
    const QString root = set.value("Library/RootPath").toString();

    // With nothing to resolve against, stripping the prefix is the whole
    // operation and the remainder is returned as it was written. Substituting
    // an empty root as `"" + "/"` would turn "<LIBRARY>:/x.fs" into "//x.fs",
    // and on Windows a leading "//" is a UNC share: score would go looking for
    // a host literally named "x.fs" and could block on a network timeout
    // rather than failing to find a local file. The twin overload in
    // ProjectFiles.cpp guards the same case.
    if(root.isEmpty())
      return filename.mid(library_prefix.size());

    QString path = filename;
    path.replace(library_prefix, root + "/");

    // Already absolute: clean it rather than anchoring it. absoluteFilePath()
    // on Windows rewrites a rooted path that carries no drive letter, doubling
    // its leading slash into the same UNC form.
    if(QFileInfo{path}.isAbsolute())
      return QDir::cleanPath(path);
    return QFileInfo{path}.absoluteFilePath();
  }
  return filename;
}

QString
locateFilePath(const QString& filename, const score::DocumentContext& ctx) noexcept
{
  return score::locateFilePath(filename, score::pathRoots(ctx));
}

QString
relativizeFilePath(const QString& filename, const score::DocumentContext& ctx) noexcept
{
  return score::relativizeFilePath(filename, score::pathRoots(ctx));
}

QString relativizeFilePath(const QString& filename) noexcept
{
  return score::relativizeFilePath(filename, score::pathRoots());
}

PathInfo::PathInfo(std::string_view v) noexcept
    : absoluteFilePath{v}
{
  // Find the last dir separator
  auto last_slash = absoluteFilePath.rfind('/');
  if(last_slash == std::string_view::npos)
    last_slash = absoluteFilePath.rfind('\\');

  // Compute file name
  fileName = absoluteFilePath;
  if(last_slash != std::string_view::npos)
    fileName.remove_prefix(last_slash + 1);

  // Compute complete base name
  completeBaseName = fileName;
  if(auto last_dot = completeBaseName.rfind('.'); last_dot != std::string_view::npos)
    completeBaseName.remove_suffix(completeBaseName.size() - last_dot);

  // Compute base name
  baseName = completeBaseName;
  if(auto first_dot = baseName.find('.'); first_dot != std::string_view::npos)
    baseName.remove_prefix(first_dot + 1);

  // Compute parent dir
  absolutePath = absoluteFilePath;
  if(last_slash != std::string_view::npos)
    absolutePath.remove_suffix(absolutePath.size() - last_slash);

  // Compute parent dir name
  parentDirName = absolutePath;
  last_slash = absolutePath.rfind('/');
  if(last_slash == std::string_view::npos)
    last_slash = absolutePath.rfind('\\');
  if(last_slash != std::string_view::npos)
    parentDirName.remove_prefix(last_slash + 1);
  /*
  std::cerr << "input: " << absoluteFilePath << "\n";
  std::cerr << " - filename: " << fileName << "\n";
  std::cerr << " - completeBaseName: " << completeBaseName << "\n";
  std::cerr << " - baseName: " << baseName << "\n";
  std::cerr << " - absolutePath: " << absolutePath << "\n";
  std::cerr << " - parentDirName: " << parentDirName << "\n\n";
*/
}

alignas(32) thread_local char g_file_search_buffer[16384];

// Multiversioning: only valid where the avx2 variant exists (x86_64).
#if defined(__x86_64__) && !defined(_MSC_VER)
__attribute__((target("default")))
#endif
bool fast_contains(std::string_view data, std::string_view pattern);

bool fileContains(QFile& f, std::string_view pattern)
{
  if(!f.open(QIODevice::ReadOnly))
    return {};
  const qint64 sz = f.read(g_file_search_buffer, sizeof(g_file_search_buffer));
  if(sz < qint64(pattern.size()))
    return {};

  return fast_contains(std::string_view(g_file_search_buffer, sz), pattern);
}

static QString sanitizeImportName(const QString& suggestedName) noexcept
{
  QString name = QFileInfo{suggestedName}.fileName();
  name.replace(QRegularExpression{"[^A-Za-z0-9._-]"}, "_");
  if(name.isEmpty())
    name = "import.bin";
  return name;
}

QString importFile(
    const QString& suggestedName, const QByteArray& data, Environment& env) noexcept
{
  const QString root = mediaCacheRoot();
  if(root.isEmpty())
    return {};

  // Named by content: two machines that import the same file agree on the
  // entry, so a second import is a hit rather than a duplicate, and the name
  // keeps the original so a process is not called after a hash.
  const auto digest
      = QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex().left(16);
  const QString entry = QString::fromUtf8(digest) + "-" + sanitizeImportName(suggestedName);

  if(!env.isLocal() && data.size() > maxInlineTransferBytes())
  {
    // Better to refuse than to make a process that names a file the machine
    // running it will never have.
    qWarning() << "importFile: too large to send to the other machine:" << suggestedName
               << data.size();
    return {};
  }

  QDir{}.mkpath(root);
  const QString dest = root + "/" + entry;

  // Same content, same name: already here, and rewriting it would only race
  // with something reading it.
  if(!QFileInfo::exists(dest))
  {
    QFile f{dest};
    if(!f.open(QIODevice::WriteOnly))
      return {};
    if(f.write(data) != data.size())
      return {};
    f.close();
  }

  if(!env.isLocal())
  {
    env.write(
        Uri{UriScheme::Cache, entry}, data, {}, [suggestedName](const QString& why) {
      qWarning() << "importFile: the other machine did not take" << suggestedName << ':'
                 << why;
        });
  }

  return dest;
}

QString importPickedFile(const QString& chosenPath, Environment& env) noexcept
{
  if(chosenPath.isEmpty())
    return {};

  // The machine that will open it is this one: it is already where it needs to
  // be, and copying every file a user ever picks would be a copy for nothing.
  if(env.isLocal())
    return chosenPath;

  QFile f{chosenPath};
  if(!f.open(QIODevice::ReadOnly))
    return {};

  return importFile(QFileInfo{chosenPath}.fileName(), f.readAll(), env);
}


#if defined(__EMSCRIPTEN__)
static constexpr auto imports_dir = "/score/imports";

static QString ensureImportsDir() noexcept
{
  QDir{}.mkpath(imports_dir);
  return imports_dir;
}


QString stageImportedFile(const QString& suggestedName, const QByteArray& data) noexcept
{
  const QString dir = ensureImportsDir();
  const QString name = sanitizeImportName(suggestedName);
  QString dest = dir + "/" + name;

  // If a different file already occupies this name, disambiguate rather than
  // clobber (two "sample.wav" from different folders).
  if(QFileInfo info{dest}; info.exists() && info.size() != data.size())
  {
    const QString base = QFileInfo{name}.completeBaseName();
    const QString suffix = QFileInfo{name}.suffix();
    for(int i = 1;; ++i)
    {
      dest = dir + "/" + base + "_" + QString::number(i)
             + (suffix.isEmpty() ? QString{} : "." + suffix);
      QFileInfo cand{dest};
      if(!cand.exists() || cand.size() == data.size())
        break;
    }
  }

  QFile f{dest};
  if(!f.open(QIODevice::WriteOnly))
    return {};
  if(f.write(data) != data.size())
    return {};
  f.close();
  return dest;
}

QString stageImportedFileFromPath(const QString& sourcePath) noexcept
{
  QFileInfo src{sourcePath};
  if(!src.exists())
    return {};

  const QString dir = ensureImportsDir();
  const QString name = sanitizeImportName(src.fileName());
  QString dest = dir + "/" + name;

  // Disambiguate on a name clash with a differently-sized file.
  if(QFileInfo info{dest}; info.exists() && info.size() != src.size())
  {
    const QString base = src.completeBaseName();
    const QString suffix = src.suffix();
    for(int i = 1;; ++i)
    {
      dest = dir + "/" + base + "_" + QString::number(i)
             + (suffix.isEmpty() ? QString{} : "." + suffix);
      QFileInfo cand{dest};
      if(!cand.exists() || cand.size() == src.size())
        break;
    }
  }

  // If it's already staged, keep it. Otherwise move (O(1) within MEMFS).
  if(dest == QFileInfo{sourcePath}.absoluteFilePath())
    return dest;
  QFile::remove(dest);
  if(QFile::rename(sourcePath, dest))
    return dest;

  // Fallback: copy if rename across mounts failed.
  if(QFile::copy(sourcePath, dest))
    return dest;
  return {};
}
#endif
}

namespace score
{
static QString userDocumentsFolder() noexcept
{
  return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

QString
pickerStartFolder(const QString& current, const score::DocumentContext& ctx) noexcept
{
  return pickerStartFolder(
      current, pathRoots(ctx), userDocumentsFolder(), QDir::currentPath());
}

QString pickerStartFolder(const QString& current) noexcept
{
  return pickerStartFolder(
      current, pathRoots(), userDocumentsFolder(), QDir::currentPath());
}
}
