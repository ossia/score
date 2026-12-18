#include "PortableMedia.hpp"
#include <Library/LocalMediaFile.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>

#include <algorithm>

namespace Library::PortableMedia
{
namespace
{
constexpr auto unitFolder = "Discover Media";
constexpr auto rightsFile = "credits.json";
constexpr qint64 maxBytes = 512LL * 1024 * 1024;
constexpr qint64 maxUnit = 2 * maxBytes;
constexpr int maxRecord = 256 * 1024;

bool regular(const QFileInfo& i)
{
  return i.isFile() && !i.isSymLink() && !i.isJunction();
}
bool hashName(QByteArrayView h)
{
  return h.size() == 64 && std::all_of(h.begin(), h.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}
bool portableName(const QString& rel)
{
  if(!score::isContainedRelativePath(rel) || rel.size() > 1024 || rel.contains('\\'))
    return false;
  for(const QString& part : rel.split('/'))
    if(part.isEmpty() || part == u"." || part == u".." || score::sanitizeFileName(part) != part)
      return false;
  return true;
}
QString cleanSource(const QString& dir, const QString& rel)
{
  if(!portableName(rel))
    return {};
  QString path = QDir{dir}.filePath(rel);
  const QFileInfo info{path};
  return regular(info) && info.canonicalFilePath() == path ? path : QString{};
}
QByteArray stream(const QString& path, QFile* out, std::stop_token stop)
{
  QFile f{path};
  if(stop.stop_requested() || !openLocalMedia(f, maxBytes))
    return {};
  const auto expected = f.size();
  QCryptographicHash hash{QCryptographicHash::Sha256};
  char block[64 * 1024];
  qint64 size{};
  while(!stop.stop_requested())
  {
    const auto n = f.read(block, sizeof(block));
    if(n < 0 || (size += n) > expected || (out && out->write(block, n) != n))
      break;
    if(n == 0)
      return size == expected ? hash.result().toHex() : QByteArray{};
    hash.addData(QByteArrayView{block, qsizetype(n)});
  }
  return {};
}
QString storeRoot(const QString& project, bool create)
{
  const QFileInfo projectInfo{project};
  if(!projectInfo.isAbsolute() || !projectInfo.isDir())
    return {};
  const auto path = QDir{projectInfo.canonicalFilePath()}.filePath(unitFolder);
  if(create && !QFileInfo::exists(path))
    QDir{}.mkdir(path);
  const QFileInfo info{path};
  return info.isDir() && info.canonicalFilePath() == path ? path : QString{};
}
}

QByteArray digest(const QString& path, std::stop_token stop)
{
  return stream(path, nullptr, stop);
}

QString readCredit(const QString& project, const QString& path, std::stop_token stop)
{
  const auto store = storeRoot(project, false);
  if(store.isEmpty() || !score::isUnderFolder(path, store) || stop.stop_requested())
    return {};
  const auto rel = QDir{store}.relativeFilePath(path);
  const QString id = rel.section('/', 0, 0);
  if(!hashName(id.toLatin1()))
    return {};
  const QString unit = QDir{store}.filePath(id);
  const auto rec = cleanSource(unit, rightsFile);
  if(rec.isEmpty() || QFileInfo{rec}.size() > maxRecord)
    return {};
  QFile f{rec};
  if(!openLocalMedia(f, maxRecord))
    return {};
  const auto bytes = f.read(maxRecord + 1);
  if(bytes.size() > maxRecord || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != id.toLatin1())
    return {};
  const auto obj = QJsonDocument::fromJson(bytes).object();
  const auto main = obj.value("entry").toString();
  const auto members = obj.value("members").toObject();
  if(obj.value("schema") != 1 || cleanSource(unit, main) != path || !members.contains(main)
     || members.size() > 257 || obj.value("credit").toString().isEmpty())
    return {};
  qint64 total{};
  for(auto it = members.begin(); it != members.end(); ++it)
  {
    const auto file = cleanSource(unit, it.key());
    const auto hash = it.value().toString().toLatin1();
    if(file.isEmpty() || !hashName(hash) || (total += QFileInfo{file}.size()) > maxUnit
       || digest(file, stop) != hash)
      return {};
  }
  return obj.value("credit").toString();
}

Copy collect(const QString& project, const QString& source, score::FileKind kind,
             const MediaCredit& credit, const std::vector<QString>& required, std::stop_token stop)
{
  if(!credit.projectCopy || credit.credit.isEmpty() || !hashName(credit.sha256))
    return {{}, QObject::tr("Project copying is not approved for this verified rendition. Use the source and license in its credits to reacquire it.")};
  const QFileInfo input{source};
  if(!input.isAbsolute() || !regular(input) || credit.companions.size() > 256 || stop.stop_requested())
    return {{}, QObject::tr("Missing, cancelled or unsupported media unit.")};
  for(const QString& rel : required)
    if(!credit.companions.contains(rel))
      return {{}, QObject::tr("No project-copy permission or digest for companion: %1").arg(rel)};
  const auto store = storeRoot(project, true);
  if(store.isEmpty())
    return {{}, QObject::tr("Save the score in a writable project folder first.")};
  QTemporaryDir stage{QDir{store}.filePath(".collect-XXXXXX")};
  if(!stage.isValid())
    return {{}, stage.errorString()};

  std::vector<QString> companions;
  companions.reserve(credit.companions.size());
  const auto sourceRoot = input.canonicalPath();
  for(auto it = credit.companions.begin(); it != credit.companions.end(); ++it)
  {
    if(!hashName(it.value()) || cleanSource(sourceRoot, it.key()).isEmpty())
      return {{}, QObject::tr("Unsafe or missing companion: %1").arg(it.key())};
    companions.push_back(it.key());
  }
  score::FilePlacement placement{stage.path()};
  const auto dest = placement.place(source, kind, companions).destination;
  const QDir stageDir{stage.path()};
  const auto entry = stageDir.relativeFilePath(dest);
  const QDir destDir = QFileInfo{dest}.dir();
  QJsonObject members;
  QSet<QString> claimed;
  qint64 total{};
  auto copy = [&](const QString& from, const QString& to, const QByteArray& hash) {
    const auto rel = stageDir.relativeFilePath(to);
    const auto key = rel.normalized(QString::NormalizationForm_C).toCaseFolded();
    if(!portableName(rel) || claimed.contains(key) || (total += QFileInfo{from}.size()) > maxUnit
       || !QDir{}.mkpath(QFileInfo{to}.absolutePath()))
      return false;
    QFile f{to};
    if(!f.open(QIODevice::WriteOnly | QIODevice::NewOnly) || stream(from, &f, stop) != hash || !f.flush())
      return false;
    claimed.insert(key);
    members.insert(rel, QString::fromLatin1(hash));
    return true;
  };
  if(!copy(source, dest, credit.sha256))
    return {{}, QObject::tr("Cannot copy the verified main file: changed bytes, insufficient space or cancellation.")};
  for(const auto& rel : companions)
    if(!copy(cleanSource(sourceRoot, rel), destDir.filePath(rel), credit.companions.value(rel)))
      return {{}, QObject::tr("Cannot verify and copy companion: %1").arg(rel)};
  const auto bytes = QJsonDocument{QJsonObject{
      {"schema", 1}, {"entry", entry}, {"members", members}, {"credit", credit.credit},
      {"changes", "Collected without modification"}}}.toJson(QJsonDocument::Indented);
  const auto unit = QDir{store}.filePath(QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
  const auto final = QDir{unit}.filePath(entry);
  QFile record{stageDir.filePath(rightsFile)};
  if(bytes.size() > maxRecord || !record.open(QIODevice::WriteOnly | QIODevice::NewOnly)
     || record.write(bytes) != bytes.size() || !record.flush())
    return {{}, QObject::tr("Could not save the portable credit record.")};
  record.close();
  if(stop.stop_requested() || storeRoot(project, false) != store)
    return {{}, QObject::tr("Collection cancelled or project folder changed.")};
  if(QDir{}.rename(stage.path(), unit))
  {
    stage.setAutoRemove(false);
    return {final, {}};
  }
  if(readCredit(project, final, stop) == credit.credit)
    return {final, {}};
  return {{}, QObject::tr("Cannot publish the media unit; an existing project copy may have changed.")};
}
}
