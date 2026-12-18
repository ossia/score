#pragma once
#include <Library/Catalog/ModelStore.hpp>

#include <QAbstractTableModel>
#include <QJsonObject>
#include <QSet>
#include <QSortFilterProxyModel>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Process { struct Preset; }

namespace Library::Catalog
{
QString words(const QJsonValue&);
QString uuid(const QString&);

struct Row
{
  QJsonObject item;
  QString id, name, kind, pack, factory, effect, mode, input, haystack;
  QString verified;
  std::shared_ptr<Process::Preset> nativePreset;
  QString samplePath, sampleSource;
  qint64 logicalBytes{}, verifiedSize{}, verifiedMtime{};
  qsizetype memberCount{};
  bool external{}, owned{}, current{}, damaged{}, factoryLoaded{}, blocked{};
  bool outputObserved{}, licenseKnown{};
  std::optional<ModelStore::Plan> plan, repairPlan;
  bool reviewingRepair{};
  bool usable() const { return !blocked && (kind == "dataset" || (factoryLoaded && nativePreset)); }
  bool canPreparePreset() const
  {
    return kind == "preset" && factoryLoaded && !blocked && !damaged && verified.isEmpty()
           && (current || !plan || plan->error.isEmpty());
  }
};
struct CatalogFile
{
  std::vector<Row> rows;
  QString error, recoveryError, source;
};
CatalogFile readCatalog(const QString& path, const QString& library, std::stop_token);

class Rows final : public QAbstractTableModel
{
public:
  enum Column { Name, Kind, Package, ColumnCount };
  std::vector<Row> items;
  bool allowDrag{true};
  std::function<QMimeData*(int)> pendingPreset;
  void replace(std::vector<Row> rows);
  void changed(int i) { Q_EMIT dataChanged(index(i, Name), index(i, Package)); }
  int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : int(items.size()); }
  int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : ColumnCount; }
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
  QVariant data(const QModelIndex&, int role) const override;
  Qt::ItemFlags flags(const QModelIndex&) const override;
  QStringList mimeTypes() const override { return {QStringLiteral("text/uri-list")}; }
  QMimeData* mimeData(const QModelIndexList&) const override;
  Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }
};

enum class Availability { All, Owned, NotOwned, Blocked, MissingPlugin, Compatible };
class Filter final : public QSortFilterProxyModel
{
public:
  QStringList terms;
  QString kind, mode, input, factory, effect, targetFactory, targetEffect;
  Availability availability{};
  bool knownRights{}, observed{};
  qint64 maxDownload{-1};
  void refresh() { invalidateFilter(); }
private:
  bool filterAcceptsRow(int sourceRow, const QModelIndex& parent) const override;
};
}
