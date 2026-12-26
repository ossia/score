#include "FileDrag.hpp"

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>
#include <QVariant>

namespace score
{
bool isPlainFileDrag(const QMimeData& mime)
{
  if(!mime.hasUrls())
    return false;
  for(const auto& fmt : mime.formats())
    if(fmt.startsWith(QLatin1String("application/x-score-")))
      return false;
  return true;
}

QString singleDroppedFile(const QMimeData& mime)
{
  if(!isPlainFileDrag(mime))
    return {};
  const auto urls = mime.urls();
  if(urls.size() != 1)
    return {};
  QString path = urls.front().toLocalFile();
  if(path.isEmpty() || !QFileInfo{path}.isFile())
    return {};
  return path;
}

bool fileSuffixAccepted(const QStringList& suffixes, const QString& path)
{
  return suffixes.isEmpty() || suffixes.contains(QFileInfo{path}.suffix().toLower());
}

bool refusesFileDrag(const QObject& item, const QMimeData& mime)
{
  const auto suffixes = item.property("acceptedFileSuffixes");
  if(!suffixes.isValid() || !isPlainFileDrag(mime))
    return false;
  const QString file = singleDroppedFile(mime);
  return file.isEmpty() || !fileSuffixAccepted(suffixes.toStringList(), file);
}
}
