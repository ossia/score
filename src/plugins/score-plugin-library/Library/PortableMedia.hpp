#pragma once
#include <Library/MediaCredit.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <stop_token>

namespace Library::PortableMedia
{
struct Copy
{
  QString path;
  QString error;
};
//! Worker thread only.
Copy collect(const QString& projectFolder, const QString& source, score::FileKind kind,
             const MediaCredit&, const std::vector<QString>& required, std::stop_token = {});
QString readCredit(const QString& projectFolder, const QString& path, std::stop_token = {});
QByteArray digest(const QString& path, std::stop_token stop = {});
}
