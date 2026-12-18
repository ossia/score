#pragma once

#include <QString>

#include <stop_token>

namespace Library::CatalogRelease
{
struct Result
{
  QString path;
  QString error;
};

QString updateUnavailableReason();
Result checkedIndex(const QString& libraryRoot);
Result refresh(const QString& libraryRoot, std::stop_token stop = {});
Result refreshDirectory(const QString& libraryRoot, const QString& directory, std::stop_token stop = {});
}
