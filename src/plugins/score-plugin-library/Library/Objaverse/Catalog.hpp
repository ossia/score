#pragma once
#include <Library/DiscoverAsset.hpp>

#include <QByteArrayView>
#include <QHash>
#include <QStringList>
#include <QUrl>
#include <QVector>

namespace Library::Objaverse
{
inline constexpr qsizetype pageSize = 6;
inline constexpr qsizetype previewLimit = 256 * 1024;

struct Record
{
  QByteArrayView uid, shard, titleUtf8, creatorUtf8, profile, preview, sha256;
  QString title, categories, creator;
  qint64 size{};
  bool cc0{};
  QUrl thumbnail() const;
};

//! The bundled, immutable index. The first get() is slow; call it off the GUI thread.
class Catalog final
{
public:
  static const Catalog& get();
  const Record* find(QByteArrayView uid) const;
  QVector<const Record*> search(const QString& text, const QString& category) const;
  const QStringList& categories() const noexcept { return m_categories; }
  qsizetype count() const noexcept { return m_records.size(); }
private:
  Catalog();
  Q_DISABLE_COPY_MOVE(Catalog)
  QByteArray m_bytes;
  QVector<Record> m_records;
  QHash<QByteArrayView, qsizetype> m_ids;
  QHash<QString, QVector<qsizetype>> m_groups;
  QStringList m_categories;
};

//! Owns the strings that asset points to.
class Publication final
{
  Q_DISABLE_COPY_MOVE(Publication)
  QByteArray m_filename, m_download, m_source, m_attribution;
public:
  explicit Publication(const Record&);
  DiscoverAsset asset{};
};

//! A bounded Sketchfab preview of this uid from a public model record, or nothing.
QUrl refreshedThumbnail(QByteArrayView uid, const QByteArray& json);
}
