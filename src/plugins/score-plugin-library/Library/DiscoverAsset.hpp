#pragma once
#include <QtGlobal>

namespace Library
{
//! A pinned remote file, published as medias/<provider>/<id>/<fileName>.
struct DiscoverAsset
{
  const char* id;
  const char* name;
  const char* fileName;
  const char* downloadUrl;
  const char* sourceUrl;
  const char* creator;
  const char* licenseUrl;
  qint64 size;
  const char* sha256;
  const char* provider;
  const char* licenseName;
  const char* attribution{""};
};
}
