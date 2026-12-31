#pragma once
#include <score/tools/FilePath.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentMetadata.hpp>

#include <QByteArray>
#include <QDateTime>
#include <QFile>

#include <memory>
#include <mutex>
#include <string>

namespace avnd_tools
{
//! Where the document is saved, for a worker that may run once the document is
//! closed. Follows a "save as" until then. Made on the main thread; roots() can
//! be called from any other.
class document_location
{
public:
  explicit document_location(const score::DocumentContext& ctx)
      : m_file{std::make_shared<file>()}
  {
    auto& metadata = ctx.document.metadata();
    m_file->name = metadata.fileName();
    m_renamed = QObject::connect(
        &metadata, &score::DocumentMetadata::fileNameChanged, &metadata,
        [f = std::weak_ptr{m_file}](const QString& name) {
      if(const auto file = f.lock())
      {
        std::lock_guard _{file->lock};
        file->name = name;
      }
    });
  }
  document_location(const document_location&) = delete;
  document_location& operator=(const document_location&) = delete;
  ~document_location() { QObject::disconnect(m_renamed); }

  score::PathRoots roots() const
  {
    auto r = score::pathRoots();
    std::lock_guard _{m_file->lock};
    r.documentFile = m_file->name;
    return r;
  }

private:
  struct file
  {
    std::mutex lock;
    QString name;
  };
  std::shared_ptr<file> m_file;
  QMetaObject::Connection m_renamed;
};

//! The absolute path of what a recorder writes, its %n not replaced yet.
inline QString
locate_file_pattern(const std::string& f, const score::PathRoots& roots)
{
  auto filename = QString::fromStdString(f);
  filename = filename.trimmed();
  if(filename.startsWith('"') && filename.endsWith('"') && filename.length() > 2)
    filename = filename.mid(1, filename.length() - 2);
  auto t = QDateTime::currentDateTimeUtc().toString();
  t.replace(':', '_');
  filename.replace("%t", t);
  return score::locateFilePath(filename, roots);
}

//! Creates the empty file of the first free number, and returns its name. The
//! choice and the creation are one step, for the other recorders and the other
//! instances of score too. Empty when the file cannot be created.
inline QString create_numbered_file(const QString& pattern)
{
  for(;;)
  {
    const QString name = score::addUniqueSuffix(pattern);
    if(QFile f{name}; f.open(QIODevice::WriteOnly | QIODevice::NewOnly))
      return name;
    if(!QFile::exists(name))
      return {};
  }
}

inline QByteArray filter_filename(const std::string& f, const score::PathRoots& roots)
{
  // The first free number where the file will actually be, not relative to
  // the working directory or with a <PROJECT>: prefix still in it.
  auto filename = locate_file_pattern(f, roots);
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
