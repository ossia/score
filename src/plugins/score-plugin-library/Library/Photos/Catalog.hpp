#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QUrl>

namespace Library::Photos
{
enum class Provider { Unsplash, Pexels };
inline constexpr qsizetype imageLimit = 32 * 1024 * 1024;
inline constexpr qsizetype videoLimit = 64 * 1024 * 1024;
struct Item
{
  QString id, title, creator;
  QUrl page, profile, thumb, preview, file, tracking;
  bool video{};
};
struct Page
{
  QList<Item> items;
  bool hasNext{};
  QString error;
};
QUrl searchUrl(Provider, bool video, const QString& query, int page);
Page parsePage(Provider, bool video, const QByteArray& bytes, int page = 1);
bool allowedMedia(Provider, const QUrl&);
//! Validate the provider's identifiers, attribution, CDN URLs and (if present) tracking target.
bool validItem(Provider, const Item&);
}
