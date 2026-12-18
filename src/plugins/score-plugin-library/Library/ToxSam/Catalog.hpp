#pragma once
#include <Library/MediaCredit.hpp>

#include <QImage>
#include <QUrl>

#include <span>
#include <stop_token>

namespace Library::ToxSam
{
struct Collection
{
  const char *id, *name, *creator, *license;
};
struct Asset
{
  int collection;
  const char *id, *name, *tags;
  int size;
  const char* blob;
  int previewSize;
  const char* previewBlob;
};
std::span<const Collection> collections();
std::span<const Asset> assets();
QList<int> search(int collection, const QString& words);
QUrl url(const Asset&, bool preview);
QString attribution(const Asset&);
inline constexpr int modelLimit = 16 * 1024 * 1024, previewLimit = 512 * 1024;
QString blocker(const Asset&);
QImage previewImage(const Asset&, const QByteArray& png);
struct Result { QString path, error; };
Result publish(int index, const QByteArray& glb, const QString& root, std::stop_token = {});
MediaCredit verify(const QString& file, const QString& root, std::stop_token = {});
}
