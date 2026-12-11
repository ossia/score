#include "ModelCatalog.hpp"
#include <Library/Catalog/Release.hpp>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeData>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUuid>
#include <QUrl>

#include <limits>

namespace Library::Catalog
{
QString words(const QJsonValue& v)
{
  if(v.isUndefined() || v.isNull()) return {};
  if(v.isString()) return v.toString();
  if(v.isDouble()) return QString::number(v.toDouble());
  QStringList list;
  for(const auto& s : v.toArray())
    if(s.isString()) list.push_back(s.toString());
  return list.join(QStringLiteral(", "));
}

QString uuid(const QString& s)
{
  const QUuid u{s};
  return u.isNull() ? QString{} : u.toString(QUuid::WithoutBraces);
}

CatalogFile readCatalog(const QString& path, const QString& library, std::stop_token stop)
{
  CatalogFile result;
  if(stop.stop_requested()) return result;
  result.recoveryError = ModelStore::recover(library).error;
  QString filename = path;
  result.source = QObject::tr("Trusted local file: %1").arg(path);
  if(filename.isEmpty())
  {
    const auto cache = CatalogRelease::checkedIndex(library);
    if(!cache.error.isEmpty())
      result.recoveryError += QObject::tr("\nSigned catalog: %1").arg(cache.error);
    filename = cache.path.isEmpty() ? QStringLiteral(":/discover/model-zoo.json") : cache.path;
    result.source = cache.path.isEmpty() ? QObject::tr("Bundled offline catalog") : QObject::tr("Signed offline catalog");
  }
  if(stop.stop_requested()) return result;
  QFile file{filename};
  if(!file.open(QIODevice::ReadOnly))
  {
    result.error = QObject::tr("Cannot read %1: %2").arg(filename, file.errorString());
    return result;
  }
  if(file.size() > 256 * 1024 * 1024)
  {
    result.error = QObject::tr("Catalog exceeds the 256 MiB metadata limit.");
    return result;
  }
  QJsonParseError parse;
  const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
  if(parse.error != QJsonParseError::NoError || doc.object().value("schema").toInt() != 1
     || !doc.object().value("items").isArray())
  {
    result.error = parse.error == QJsonParseError::NoError
        ? QObject::tr("Expected catalog schema 1 with an items array.") : parse.errorString();
    return result;
  }
  const auto items = doc.object().value("items").toArray();
  result.rows.reserve(items.size());
  QSet<QString> ids;
  static const QRegularExpression safeId{QStringLiteral("^[a-z0-9][a-z0-9-]*$")};
  for(const auto& v : items)
  {
    if(stop.stop_requested()) break;
    Row r;
    const auto o = v.toObject();
    r.item = o;
    r.id = o.value("id").toString();
    r.kind = o.value("kind").toString();
    r.name = o.value("name").toString();
    if(!safeId.match(r.id).hasMatch() || ids.contains(r.id) || r.name.isEmpty()
       || (r.kind != "preset" && r.kind != "dataset" && r.kind != "candidate"))
    {
      result.error = QObject::tr("Invalid or duplicate catalog item at row %1.").arg(result.rows.size()+1);
      return result;
    }
    ids.insert(r.id);
    const auto factory = o.value("factory").toObject();
    r.factory = uuid(factory.value("Uuid").toString());
    r.effect = factory.value("Effect").toString();
    r.pack = o.value("pack").toString();
    r.mode = words(o.value("mode"));
    r.input = words(o.value("input"));
    r.blocked = r.kind == "candidate" || !o.value("blockers").toArray().isEmpty()
                || (r.kind == "preset" && r.factory.isEmpty());
    r.outputObserved = o.value("outputObserved").toBool();
    r.licenseKnown = o.value("licenseKnown").toBool();
    const auto members = o.value("members").toArray();
    r.memberCount = members.size();
    for(const auto& v : members)
    {
      const auto m = v.toObject();
      const auto n = m.value("size").toInteger(-1);
      if(n < 0 || r.logicalBytes < 0 || n > std::numeric_limits<qint64>::max() - r.logicalBytes)
        r.logicalBytes = -1;
      else
        r.logicalBytes += n;
      if(r.kind == "dataset" && r.samplePath.isEmpty())
      {
        const auto p = m.value("path").toString();
        const auto type = QMimeDatabase{}.mimeTypeForFile(p, QMimeDatabase::MatchExtension).name();
        if(type.startsWith("audio/") || type.startsWith("video/") || type.startsWith("image/"))
        {
          r.samplePath = p;
          r.sampleSource = m.value("source").toString();
        }
      }
    }
    QStringList terms{r.id, r.name, r.kind, r.pack, r.factory, r.effect, r.mode, r.input};
    for(auto key : {"outcome", "category", "description", "tags", "aliases", "task", "language",
                    "modality", "output", "process", "family", "variants", "requirements",
                    "attribution", "collection", "split", "format", "labels"})
      terms.push_back(words(o.value(key)));
    const auto dataset = o.value("dataset").toObject();
    for(auto key : {"collection", "modality", "split", "language", "schema", "format", "labels", "release"})
      terms.push_back(words(dataset.value(key)));
    r.haystack = terms.join(QLatin1Char(' ')).toCaseFolded();
    r.owned = ModelStore::hasReceipt(o, library);
    if(r.owned) r.current = !ModelStore::installedPath(o, library).isEmpty();
    result.rows.push_back(std::move(r));
  }
  return result;
}

void Rows::replace(std::vector<Row> rows)
{
  beginResetModel();
  items = std::move(rows);
  endResetModel();
}

QVariant Rows::headerData(int section, Qt::Orientation orientation, int role) const
{
  if(orientation == Qt::Horizontal && role == Qt::DisplayRole)
  {
    switch(section)
    {
      case Name: return tr("Name");
      case Kind: return tr("Kind");
      case Package: return tr("Package");
    }
  }
  return QAbstractTableModel::headerData(section, orientation, role);
}

QVariant Rows::data(const QModelIndex& i, int role) const
{
  if(!i.isValid() || i.row() >= int(items.size())) return {};
  const auto& r = items[i.row()];
  switch(role)
  {
    case Qt::DisplayRole:
      switch(i.column())
      {
        case Name: return r.name;
        case Kind: return r.kind;
        case Package: return r.pack;
      }
      return {};
    case Qt::ToolTipRole: return r.item.value("description").toString();
    case Qt::UserRole: return r.id;
    default: return {};
  }
}
Qt::ItemFlags Rows::flags(const QModelIndex& i) const
{
  auto f = QAbstractTableModel::flags(i);
  if(i.isValid())
  {
    const auto& r = items[i.row()];
    if(allowDrag && ((r.usable() && !r.verified.isEmpty()) || (pendingPreset && r.canPreparePreset())))
      f |= Qt::ItemIsDragEnabled;
  }
  return f;
}
QMimeData* Rows::mimeData(const QModelIndexList& list) const
{
  if(list.empty() || !flags(list.front()).testFlag(Qt::ItemIsDragEnabled)) return nullptr;
  const int row = list.front().row();
  for(const auto& i : list)
    if(!i.isValid() || i.row() != row) return nullptr;
  const auto& r = items[row];
  if(r.verified.isEmpty()) return pendingPreset(row);
  const QFileInfo f{r.verified};
  if(f.size() != r.verifiedSize || f.lastModified().toMSecsSinceEpoch() != r.verifiedMtime)
    return nullptr;
  if(!f.isReadable() || (r.kind == "dataset" ? !f.isDir()
                         : !f.isFile() || f.suffix().compare("scp", Qt::CaseInsensitive) != 0))
    return nullptr;
  auto* mime = new QMimeData;
  mime->setUrls({QUrl::fromLocalFile(f.absoluteFilePath())});
  return mime;
}

bool Filter::filterAcceptsRow(int n, const QModelIndex&) const
{
  const auto& r = static_cast<const Rows*>(sourceModel())->items[n];
  if((!kind.isEmpty() && kind != r.kind) || (!factory.isEmpty() && factory != r.factory)
     || (!effect.isEmpty() && effect != r.effect) || (!mode.isEmpty() && mode != r.mode)
     || (!input.isEmpty() && input != r.input) || (observed && !r.outputObserved)
     || (knownRights && !r.licenseKnown)) return false;
  if(maxDownload >= 0 && !(r.current || (r.plan && r.plan->error.isEmpty()
                      && r.plan->networkBytes <= maxDownload))) return false;
  switch(availability)
  {
    case Availability::Owned: if(!r.owned) return false; break;
    case Availability::NotOwned: if(r.owned) return false; break;
    case Availability::Blocked: if(!r.blocked && !r.damaged) return false; break;
    case Availability::MissingPlugin: if(r.kind != "preset" || r.factoryLoaded) return false; break;
    case Availability::Compatible: if(targetFactory.isEmpty() || r.factory != targetFactory
                                     || r.effect != targetEffect) return false; break;
    default: break;
  }
  for(const auto& term : terms)
    if(!r.haystack.contains(term)) return false;
  return true;
}
}
