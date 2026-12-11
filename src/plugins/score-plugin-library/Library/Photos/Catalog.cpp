#include "Catalog.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QUrlQuery>

#include <algorithm>

namespace Library::Photos
{
namespace
{
QUrl url(const QJsonObject& object, const char* key)
{
  return QUrl{object.value(QLatin1String(key)).toString(), QUrl::StrictMode};
}

bool web(const QUrl& u)
{
  if(!u.isValid() || u.scheme() != u"https" || u.port() != -1 || u.hasFragment()
     || u.authority().contains(u'@') || u.toEncoded().size() > 4096)
    return false;
  const auto path = u.path(QUrl::FullyDecoded);
  return path.startsWith(u'/') && path.size() > 1 && !path.contains(u'\\')
         && !path.contains(QChar::Null) && !path.contains(u"//") && !path.contains(u"/../")
         && !path.contains(u"/./") && !path.endsWith(u"/..") && !path.endsWith(u"/.");
}

bool text(const QString& s, int limit)
{
  return !s.trimmed().isEmpty() && s.size() <= limit
         && std::none_of(s.begin(), s.end(), [](QChar c) { return c.category() == QChar::Other_Control; });
}

bool identifier(Provider p, const QString& id)
{
  if(id.isEmpty() || id.size() > 64) return false;
  for(auto c : id)
    if(!(c >= u'0' && c <= u'9') && !(p == Provider::Unsplash
       && ((c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z') || c == u'-' || c == u'_')))
      return false;
  return p == Provider::Unsplash || !id.startsWith(u'0');
}

bool attributedPage(Provider p, const QUrl& u)
{
  if(!web(u)) return false;
  if(p == Provider::Pexels) return u.host() == u"www.pexels.com" || u.host() == u"pexels.com";
  const QUrlQuery q{u};
  return u.host() == u"unsplash.com" && q.queryItemValue(QStringLiteral("utm_source")) == u"ossia_score"
         && q.queryItemValue(QStringLiteral("utm_medium")) == u"referral";
}

QUrl referral(QUrl u)
{
  if(!web(u) || u.host() != u"unsplash.com") return {};
  QUrlQuery q{u};
  for(const auto& key : {QStringLiteral("utm_source"), QStringLiteral("utm_medium")})
    q.removeAllQueryItems(key);
  q.addQueryItem(QStringLiteral("utm_source"), QStringLiteral("ossia_score"));
  q.addQueryItem(QStringLiteral("utm_medium"), QStringLiteral("referral"));
  u.setQuery(q);
  return u;
}

bool trackingFor(const QUrl& u, const QString& id)
{
  return web(u) && u.host() == u"api.unsplash.com"
         && u.path() == QStringLiteral("/photos/%1/download").arg(id);
}

QString pageSlug(const QUrl& u, QStringView prefix)
{
  auto path = u.path(QUrl::FullyDecoded);
  if(!path.startsWith(prefix)) return {};
  path.remove(0, prefix.size());
  if(path.endsWith(u'/')) path.chop(1);
  return path.contains(u'/') ? QString{} : path;
}

bool pexelsVideo(const QUrl& u, const QString& id)
{
  if(!allowedMedia(Provider::Pexels, u) || !u.path().endsWith(u".mp4", Qt::CaseInsensitive)) return false;
  if(u.host() == u"player.vimeo.com") return u.path().startsWith(u"/external/");
  return u.host() == u"videos.pexels.com" && (u.path().startsWith(QStringLiteral("/video-files/%1/").arg(id))
                                          || u.path().startsWith(u"/videos/files/"));
}

Item unsplash(const QJsonObject& o)
{
  if(o.value("premium").toBool() || o.value("plus").toBool()) return {};
  const auto links = o.value("links").toObject(), urls = o.value("urls").toObject(), user = o.value("user").toObject();
  Item i;
  i.id = o.value("id").toString();
  i.creator = user.value("name").toString().simplified();
  i.title = o.value("alt_description").toString().simplified();
  if(i.title.isEmpty()) i.title = o.value("description").toString().simplified();
  if(i.title.isEmpty()) i.title = QStringLiteral("Photo %1").arg(i.id);
  i.page = referral(url(links, "html"));
  i.profile = referral(url(user.value("links").toObject(), "html"));
  const QString username = user.value("username").toString();
  if(!username.isEmpty() && pageSlug(i.profile, u"/@") != username) return {};
  i.thumb = url(urls, "thumb");
  i.preview = url(urls, "regular");
  i.file = qint64(o.value("width").toInt()) * o.value("height").toInt() > 32 * 1024 * 1024
               ? i.preview : url(urls, "full");
  const auto tracking = url(links, "download_location");
  if(trackingFor(tracking, i.id)) i.tracking = tracking;
  return i;
}

Item pexels(const QJsonObject& o, bool video)
{
  const auto id = o.value("id").toInteger(-1);
  if(id <= 0) return {};
  Item i;
  i.video = video;
  i.id = QString::number(id);
  i.page = url(o, "url");
  i.title = o.value("alt").toString().simplified();
  if(video)
  {
    const auto user = o.value("user").toObject();
    i.creator = user.value("name").toString().simplified();
    i.profile = url(user, "url");
    i.preview = url(o, "image");
    i.thumb = i.preview;
    QUrlQuery q{i.thumb};
    q.removeAllQueryItems(QStringLiteral("w")); q.removeAllQueryItems(QStringLiteral("h"));
    q.addQueryItem(QStringLiteral("w"), QStringLiteral("240"));
    i.thumb.setQuery(q);
    qint64 best{};
    for(const auto& f : o.value("video_files").toArray())
    {
      const auto v = f.toObject();
      const auto w = v.value("width").toInt(), h = v.value("height").toInt();
      const qint64 area = qint64(w) * h;
      if(w <= 0 || h <= 0 || std::max(w, h) > 1920 || std::min(w, h) > 1080 || area <= best
         || v.value("file_type").toString() != u"video/mp4") continue;
      const auto link = url(v, "link");
      if(pexelsVideo(link, i.id)) { i.file = link; best = area; }
    }
  }
  else
  {
    const auto src = o.value("src").toObject();
    i.creator = o.value("photographer").toString().simplified();
    i.profile = url(o, "photographer_url");
    i.thumb = url(src, "small"); i.preview = url(src, "large");
    i.file = url(src, "original");
    if(qint64(o.value("width").toInt()) * o.value("height").toInt() > 32 * 1024 * 1024)
      i.file = url(src, "large2x");
  }
  if(i.title.isEmpty())
  {
    const auto slug = pageSlug(i.page, video ? u"/video/" : u"/photo/");
    if(slug.endsWith(u'-' + i.id)) i.title = slug.left(slug.size() - i.id.size() - 1).replace(u'-', u' ');
    if(i.title.isEmpty()) i.title = (video ? QStringLiteral("Video %1") : QStringLiteral("Photo %1")).arg(i.id);
  }
  return i;
}
}

bool allowedMedia(Provider p, const QUrl& u)
{
  if(!web(u)) return false;
  if(p == Provider::Unsplash) return u.host() == u"images.unsplash.com";
  const auto host = u.host(), path = u.path();
  return (host == u"images.pexels.com" && (path.startsWith(u"/photos/") || path.startsWith(u"/videos/")))
         || (host == u"videos.pexels.com" && (path.startsWith(u"/video-files/") || path.startsWith(u"/videos/files/")))
         || (host == u"player.vimeo.com" && path.startsWith(u"/external/") && path.endsWith(u".mp4"));
}

bool validItem(Provider p, const Item& i)
{
  if(!identifier(p, i.id) || !text(i.title, 4096) || !text(i.creator, 512)
     || !attributedPage(p, i.page) || !attributedPage(p, i.profile) || pageSlug(i.profile, u"/@").isEmpty()
     || !allowedMedia(p, i.thumb) || !allowedMedia(p, i.preview) || !allowedMedia(p, i.file)) return false;
  const auto slug = pageSlug(i.page, p == Provider::Unsplash ? u"/photos/" : i.video ? u"/video/" : u"/photo/");
  if(slug != i.id && !slug.endsWith(u'-' + i.id)) return false;
  if(p == Provider::Unsplash)
    return !i.video && i.file.path() == i.thumb.path() && i.file.path() == i.preview.path()
           && (i.tracking.isEmpty() || trackingFor(i.tracking, i.id));
  const auto prefix = (i.video ? QStringLiteral("/videos/%1/") : QStringLiteral("/photos/%1/")).arg(i.id);
  const auto still = [&](const QUrl& u) { return u.host() == u"images.pexels.com" && u.path().startsWith(prefix); };
  return i.tracking.isEmpty() && still(i.preview) && still(i.thumb) && (i.video ? pexelsVideo(i.file, i.id) : still(i.file));
}

QUrl searchUrl(Provider p, bool video, const QString& query, int page)
{
  const auto term = query.trimmed();
  if(page < 1 || term.isEmpty() || (p == Provider::Unsplash && video)) return {};
  QByteArray endpoint = p == Provider::Unsplash ? "https://api.unsplash.com/search/photos"
                        : video ? "https://api.pexels.com/v1/videos/search" : "https://api.pexels.com/v1/search";
  endpoint += "?per_page=15&page=" + QByteArray::number(page) + "&query=" + QUrl::toPercentEncoding(term);
  return QUrl::fromEncoded(endpoint, QUrl::StrictMode);
}

Page parsePage(Provider p, bool video, const QByteArray& bytes, int page)
{
  Page result;
  if(bytes.size() > 2 * 1024 * 1024)
  { result.error = QObject::tr("The provider returned too much search data."); return result; }
  const auto doc = QJsonDocument::fromJson(bytes);
  const auto root = doc.object();
  QString message = root.value("error").toString();
  if(message.isEmpty()) message = root.value("errors").toArray().at(0).toString();
  if(!message.isEmpty()) { result.error = message.simplified().left(512); return result; }
  const auto records = root.value(p == Provider::Unsplash ? "results" : video ? "videos" : "photos");
  if(page < 1 || (p == Provider::Unsplash && video) || !records.isArray())
  { result.error = QObject::tr("The provider did not return a valid search result page."); return result; }
  const auto array = records.toArray();
  if(array.size() > 15)
  { result.error = QObject::tr("The provider returned more results than requested."); return result; }
  result.items.reserve(array.size());
  for(const auto& record : array)
  {
    auto item = p == Provider::Unsplash ? unsplash(record.toObject()) : pexels(record.toObject(), video);
    if(validItem(p, item)) result.items.push_back(std::move(item));
  }
  result.hasNext = p == Provider::Unsplash ? root.value("total_pages").toInteger() > page
                                           : !root.value("next_page").toString().isEmpty();
  if(!array.isEmpty() && result.items.isEmpty())
    result.error = QObject::tr("No results on this page had a supported rendition and verifiable provider attribution.");
  return result;
}
}
