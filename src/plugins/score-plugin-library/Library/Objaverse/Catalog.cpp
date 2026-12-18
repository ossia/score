#include "Catalog.hpp"

#include <score/tools/ProjectFiles.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QResource>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstring>

static void initObjaverseCatalog()
{
  Q_INIT_RESOURCE(objaverse);
}

namespace Library::Objaverse
{
namespace
{
constexpr auto base = "https://huggingface.co/datasets/allenai/objaverse/resolve/556637099bf4fa79ea7b239d0d9c328b8a2e9ac8/";
constexpr auto previewBase = "https://media.sketchfab.com/models/";

bool hex(QByteArrayView field, qsizetype size)
{
  return field.size() == size && std::all_of(field.begin(), field.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

bool validPreviewKey(QByteArrayView key)
{
  if(key.size() <= 38 || !key.endsWith(".jpeg") || key[32] != '/' || !hex(key.first(32), 32)) return false;
  const auto name = key.sliced(33, key.size() - 38);
  if(hex(name, 32)) return true;
  const auto x = name.indexOf('x');
  auto dimension = [](QByteArrayView s) {
    return !s.empty() && s.size() <= 3 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })
           && s.toInt() > 0 && s.toInt() <= 720;
  };
  return x > 0 && dimension(name.first(x)) && dimension(name.sliced(x + 1));
}
}

QUrl Record::thumbnail() const
{
  if(!validPreviewKey(preview)) return {};
  const QByteArray encoded = QByteArray{previewBase} + uid.data() + "/thumbnails/" + preview.data();
  return QUrl::fromEncoded(encoded);
}

QUrl refreshedThumbnail(QByteArrayView uid, const QByteArray& json)
{
  const auto model = QJsonDocument::fromJson(json).object();
  if(model.value("uid").toString() != QString::fromLatin1(uid)
     || model.value("isAgeRestricted").toBool(true)) return {};
  const QByteArray prefix = QByteArray{previewBase} + uid.toByteArray() + "/thumbnails/";
  QUrl selected;
  int best{};
  const auto images = model.value("thumbnails").toObject().value("images").toArray();
  for(const auto& entry : images)
  {
    const auto image = entry.toObject();
    int w = image.value("width").toInt(), h = image.value("height").toInt();
    auto size = image.value("size").toInteger();
    if(w <= best || w > 720 || h <= 0 || h > 720 || size <= 0 || size > previewLimit) continue;
    const auto raw = image.value("url").toString().toLatin1();
    if(raw.startsWith(prefix) && validPreviewKey(QByteArrayView{raw}.sliced(prefix.size())))
    {
      selected = QUrl::fromEncoded(raw);
      best = w;
    }
  }
  return selected;
}

Catalog::Catalog()
{
  initObjaverseCatalog();
  QFile input{QStringLiteral(":/discover/objaverse/catalog.tsv.z")};
  if(!input.open(QIODevice::ReadOnly) || input.size() < 4 || input.size() > 24 * 1024 * 1024) return;
  const auto packed = input.readAll();
  if(packed.size() < 4 || qFromBigEndian<quint32>(packed.constData()) > 32 * 1024 * 1024) return;
  m_bytes = qUncompress(packed);
  m_records.reserve(m_bytes.count('\n'));
  m_ids.reserve(m_records.capacity());
  char* cursor = m_bytes.data();
  const char* const end = cursor + m_bytes.size();
  while(cursor < end)
  {
    std::array<QByteArrayView, 11> cols;
    for(size_t i = 0; i < cols.size(); ++i)
    {
      auto* sep = static_cast<char*>(std::memchr(cursor, i + 1 == cols.size() ? '\n' : '\t', end - cursor));
      if(!sep) return;
      cols[i] = {cursor, sep - cursor};
      *sep = '\0';
      cursor = sep + 1;
    }
    const auto& [uid, shard, title, groups, creator, profile, license, thumb, length, sha, xet] = cols;
    const auto size = length.toLongLong();
    if(size <= 0 || size > 32 * 1024 * 1024 || (license != "cc0" && license != "by")
       || !hex(sha, 64) || !hex(xet, 64)) continue;
    auto pos = m_records.size();
    m_records.push_back({uid, shard, title, creator, profile, thumb, sha,
                         QString::fromUtf8(title), QString::fromUtf8(groups), QString::fromUtf8(creator), size, license == "cc0"});
    m_ids.insert(uid, pos);
    for(const auto& category : m_records.back().categories.split(QStringLiteral("; ")))
      m_groups[category].push_back(pos);
  }
  m_categories = m_groups.keys();
  m_categories.sort(Qt::CaseInsensitive);
}

const Catalog& Catalog::get()
{
  static const Catalog catalog;
  return catalog;
}

const Record* Catalog::find(QByteArrayView uid) const
{
  const auto it = m_ids.constFind(uid);
  return it == m_ids.cend() ? nullptr : &m_records[*it];
}

QVector<const Record*> Catalog::search(const QString& text, const QString& category) const
{
  const auto words = text.split(' ', Qt::SkipEmptyParts);
  QVector<const Record*> results;
  auto append = [&](const Record& row) {
    for(const QString& word : words)
      if(!row.title.contains(word, Qt::CaseInsensitive) && !row.categories.contains(word, Qt::CaseInsensitive)
         && !row.creator.contains(word, Qt::CaseInsensitive) && !QLatin1StringView{row.uid}.contains(word, Qt::CaseInsensitive))
        return;
    results.push_back(&row);
  };
  if(category.isEmpty())
  {
    results.reserve(m_records.size());
    for(const Record& row : m_records) append(row);
  }
  else if(const auto it = m_groups.constFind(category); it != m_groups.cend())
  {
    results.reserve(it->size());
    for(auto i : *it) append(m_records[i]);
  }
  return results;
}

Publication::Publication(const Record& r)
{
  QString title = r.title;
  if(title.size() > 1 && title.front() == u'"' && title.back() == u'"')
    title = title.mid(1, title.size() - 2);
  title.replace(u'/', u'_').replace(u'\\', u'_');
  title = score::sanitizeFileName(title);
  if(title.startsWith(u'.')) title.prepend(u'_');
  m_filename = title.toUtf8() + ".glb";
  m_download = QByteArray{base} + "glbs/" + r.shard.data() + '/' + r.uid.data() + ".glb";
  m_source = QByteArrayLiteral("https://sketchfab.com/3d-models/") + r.uid.data();
  m_attribution = r.titleUtf8.toByteArray() + " by " + r.creatorUtf8.data() + " (https://sketchfab.com/" + r.profile.data()
      + "). Catalog: Objaverse 1.0 (https://huggingface.co/datasets/allenai/objaverse), ODC-By 1.0 "
        "(https://opendatacommons.org/licenses/by/1-0/). Per-model license: "
      + (r.cc0 ? "cc0" : "by") + ", pinned annotation " + base + "metadata/" + r.shard.data() + ".json.gz#" + r.uid.data() + '.';
  asset = {.id = r.uid.data(), .name = r.titleUtf8.data(), .fileName = m_filename.constData(),
           .downloadUrl = m_download.constData(), .sourceUrl = m_source.constData(), .creator = r.creatorUtf8.data(),
           .licenseUrl = r.cc0 ? "https://creativecommons.org/publicdomain/zero/1.0/" : "https://creativecommons.org/licenses/by/4.0/",
           .size = r.size, .sha256 = r.sha256.data(), .provider = "Objaverse", .licenseName = r.cc0 ? "CC0 1.0" : "CC BY 4.0",
           .attribution = m_attribution.constData()};
}
}
