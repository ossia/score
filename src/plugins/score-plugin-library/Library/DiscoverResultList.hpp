#pragma once
#include <Process/Drop/DeferredFileDrop.hpp>

#include <QDateTime>
#include <QFileInfo>
#include <QListWidget>
#include <QMimeData>
#include <QPersistentModelIndex>
#include <QUrl>

#include <utility>

namespace Library
{
inline QMimeData* localFileMime(const QString& path)
{
  const QFileInfo file{path};
  if(!file.isAbsolute() || !file.isFile() || file.isSymLink() || file.isJunction()) return nullptr;
  auto* mime = new QMimeData;
  mime->setUrls({QUrl::fromLocalFile(path)});
  return mime;
}

struct PublishedOriginal
{
  QString path;
  QDateTime fileStamp, receiptStamp;

  void remember(const QString& file)
  {
    path = file;
    fileStamp = QFileInfo{path}.metadataChangeTime();
    receiptStamp = QFileInfo{receipt()}.metadataChangeTime();
  }
  QString localPath() const
  {
    if(path.isEmpty() || !fileStamp.isValid() || !receiptStamp.isValid()) return {};
    const QFileInfo file{path}, note{receipt()};
    if(!file.isFile() || !note.isFile() || file.canonicalFilePath() != path
       || note.canonicalFilePath() != note.absoluteFilePath()
       || file.metadataChangeTime() != fileStamp || note.metadataChangeTime() != receiptStamp)
      return {};
    return path;
  }
private:
  QString receipt() const { return QFileInfo{path}.absolutePath() + QStringLiteral("/.receipt.json"); }
};

class DiscoverResultList : public QListWidget
{
public:
  explicit DiscoverResultList(QWidget* parent = nullptr) : QListWidget{parent}
  {
    setDragDropMode(QAbstractItemView::DragOnly);
    setDefaultDropAction(Qt::CopyAction);
  }

  std::function<QMimeData*(const QListWidgetItem&)> makeMime;

  QMimeData* defer(QString suffix, std::function<void(Process::FileDropReady)> acquire)
  {
    return Process::makeDeferredFileDrop(*this, std::move(suffix),
        [this, row = QPersistentModelIndex{currentIndex()}, acquire = std::move(acquire)](Process::FileDropReady ready) {
      if(row.isValid() && row == currentIndex() && isEnabled() && dragEnabled()
         && row.flags().testFlag(Qt::ItemIsDragEnabled))
        acquire(std::move(ready));
    });
  }

private:
  Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override
  {
    if(!isEnabled() || !dragEnabled() || items.size() != 1 || items.front() != currentItem()
       || !items.front()->flags().testFlag(Qt::ItemIsDragEnabled) || !makeMime)
      return nullptr;
    return makeMime(*items.front());
  }
};
}
