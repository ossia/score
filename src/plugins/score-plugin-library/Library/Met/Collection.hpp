#pragma once
#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QUrl>

#include <stop_token>

namespace Library::Met
{
inline constexpr qsizetype imageLimit = 32 * 1024 * 1024;
inline constexpr qsizetype previewLimit = 4 * 1024 * 1024;
inline constexpr auto license = "https://creativecommons.org/publicdomain/zero/1.0/";
QUrl objectPage(int id);
int objectId(const QUrl&);
struct Object
{
  int id{};
  bool publicDomain{}, hasArtistField{};
  QString title, artist, creditLine, museum, restriction, metadataDate;
  QUrl page, image, preview;
  QString blocker() const;
  QString credit() const;
  bool operator==(const Object&) const = default;
};
Object review(int requestedId, const QJsonObject&);
QImage decodePreview(const QByteArray& jpeg);
bool stillEligible(const Object& reviewed, const Object& resolved);
struct Result { QString path, error; };
struct Evidence { QString credit; QByteArray sha256; };
//! Worker thread only.
Result publish(const Object&, const QByteArray& jpeg, const QString& userRoot, std::stop_token = {});
Evidence verify(const QString& path, const QString& userRoot, std::stop_token = {});
}
