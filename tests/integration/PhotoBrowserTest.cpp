// Replay only the providers' HTTP responses. Every image, preview, receipt,
// library path, MIME drag payload and offline credit passes through the plugin.
#include "DesktopHandoff.hpp"
#include <Library/ExternalSettings.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/Photos/Catalog.hpp>
#include <Library/Photos/Source.hpp>
#include <score_test/App.hpp>

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <memory>

namespace
{
using Library::Photos::Provider;
const QString query = QStringLiteral("sea & sky");

class Environment
{
public:
  Environment(const char* n, QByteArray value) : name{n}, old{qgetenv(n)}
  {
    if(value.isNull()) qunsetenv(n); else qputenv(n, value);
  }
  ~Environment() { if(old.isNull()) qunsetenv(name); else qputenv(name, old); }
private:
  const char* name;
  QByteArray old;
};

struct Body
{
  QByteArray bytes, mime{"application/json"};
  int status{200};
  QUrl redirect;
  bool hold{};
};

class Reply final : public QNetworkReply
{
public:
  Reply(const QNetworkRequest& req, Body body, QObject* parent) : QNetworkReply{parent}
  {
    setRequest(req); setUrl(req.url());
    setAttribute(QNetworkRequest::HttpStatusCodeAttribute, body.status);
    if(!body.redirect.isEmpty()) setAttribute(QNetworkRequest::RedirectionTargetAttribute, body.redirect);
    setHeader(QNetworkRequest::ContentTypeHeader, body.mime);
    setHeader(QNetworkRequest::ContentLengthHeader, body.bytes.size());
    buffer.setData(std::move(body.bytes)); buffer.open(ReadOnly);
    open(ReadOnly | Unbuffered);
    if(!body.hold) QTimer::singleShot(0, this, [this] {
      if(isFinished()) return;
      Q_EMIT readyRead();
      if(!isFinished()) { setFinished(true); Q_EMIT finished(); }
    });
  }
  void abort() override
  {
    if(isFinished()) return;
    setError(OperationCanceledError, "cancelled"); setFinished(true); Q_EMIT finished();
  }
  qint64 bytesAvailable() const override { return buffer.bytesAvailable(); }
private:
  qint64 readData(char* dest, qint64 n) override { return buffer.read(dest, n); }
  QBuffer buffer;
};

QByteArray raster(QSize size, QColor color)
{
  QImage image{size, QImage::Format_RGB32}; image.fill(color);
  QBuffer output; output.open(QIODevice::WriteOnly);
  REQUIRE(image.save(&output, "PNG"));
  return output.data();
}

// ffmpeg -f lavfi -i color=c=blue:size=16x16:rate=1 -frames:v 1 -c:v mpeg4
//        -fflags +bitexact -flags:v +bitexact -movflags empty_moov+frag_keyframe -f mp4 -
QByteArray videoBytes()
{
  return QByteArray::fromBase64(
      "AAAAIGZ0eXBpc29tAAACAGlzb21pc282aXNvMm1wNDEAAAL3bW9vdgAAAGxtdmhkAAAAAAAAAAAAAAAAAAAD6AAAAAAAAQAAAQAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAgAAAh50cmFrAAAAXHRraGQAAAADAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAABAAAAAQAAAAAAG6bWRpYQAAACBtZGhkAAAAAAAAAAAAAAAAAABAAAAAAABVxAAAAAAALWhkbHIAAAAAAAAAAHZpZGUAAAAAAAAAAAAAAABWaWRlb0hhbmRsZXIAAAABZW1pbmYAAAAUdm1oZAAAAAEAAAAAAAAAAAAAACRkaW5mAAAAHGRyZWYAAAAAAAAAAQAAAAx1cmwgAAAAAQAAASVzdGJsAAAA2XN0c2QAAAAAAAAAAQAAAMltcDR2AAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAABAAEABIAAAASAAAAAAAAAABCkxhdmMgbXBlZzQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAGP//AAAAT2VzZHMAAAAAA4CAgD4AAQAEgICAMCARAAAAAAMNQAADDUAFgICAHgAAAbABAAABtYkTAAABAAAAASAAxI2IAA0AhAIUYwaAgIABAgAAABBwYXNwAAAAAQAAAAEAAAAUYnRydAAAAAAAAw1AAAMNQAAAABBzdHRzAAAAAAAAAAAAAAAQc3RzYwAAAAAAAAAAAAAAFHN0c3oAAAAAAAAAAAAAAAAAAAAQc3RjbwAAAAAAAAAAAAAAKG12ZXgAAAAgdHJleAAAAAAAAAABAAAAAQAAAAAAAAAAAAAAAAAAAD11ZHRhAAAANW1ldGEAAAAAAAAAIWhkbHIAAAAAAAAAAG1kaXJhcHBsAAAAAAAAAAAAAAAACGlsc3QAAABwbW9vZgAAABBtZmhkAAAAAAAAAAEAAABYdHJhZgAAACR0ZmhkAAAAOQAAAAEAAAAAAAADFwAAQAAAAAAUAQEAAAAAABR0ZmR0AQAAAAAAAAAAAAAAAAAAGHRydW4AAAAFAAAAAQAAAHgCAAAAAAAAHG1kYXQAAAGzABAHAAABthYFGCobYHgFrwAAAENtZnJhAAAAK3RmcmEBAAAAAAAAAQAAAAAAAAABAAAAAAAAAAAAAAAAAAADFwEBAQAAABBtZnJvAAAAAAAAAEM=");
}

class Replay final : public QNetworkAccessManager
{
public:
  explicit Replay(Provider p) : provider{p} { }
  const Provider provider;
  const QByteArray thumbnail = raster({64, 40}, Qt::red);
  const QByteArray preview = raster({400, 200}, Qt::blue);
  const QByteArray original = raster({640, 360}, Qt::green);
  QStringList calls;
  int trackingStatus{200}, activeThumbs{}, maxThumbs{}, aborted{};
  bool holdThumbs{}, holdTrack{};

private:
  QJsonObject photo(int id) const
  {
    const auto n = QString::number(id);
    const QString artist = QStringLiteral("Artist %1").arg(n);
    if(provider == Provider::Pexels)
    {
      const QString cdn = QStringLiteral("https://images.pexels.com/photos/%1/item.png?").arg(n);
      return {{"id", id}, {"alt", "Light over water"}, {"photographer", artist},
              {"url", QStringLiteral("https://www.pexels.com/photo/water-%1/").arg(n)},
              {"photographer_url", QStringLiteral("https://www.pexels.com/@artist%1/").arg(n)},
              {"src", QJsonObject{{"small", QString(cdn + "view=thumb")}, {"large", QString(cdn + "view=preview")}, {"original", QString(cdn + "view=file")}}}};
    }
    const QString cdn = QStringLiteral("https://images.unsplash.com/photo-%1?ixid=replay&").arg(n);
    return {{"id", n}, {"alt_description", "Light over water"},
            {"user", QJsonObject{{"name", artist}, {"username", QStringLiteral("artist%1").arg(n)},
                                {"links", QJsonObject{{"html", QStringLiteral("https://unsplash.com/@artist%1").arg(n)}}}}},
            {"links", QJsonObject{{"html", QStringLiteral("https://unsplash.com/photos/light-%1").arg(n)},
                                 {"download_location", QStringLiteral("https://api.unsplash.com/photos/%1/download?ixid=replay").arg(n)}}},
            {"urls", QJsonObject{{"thumb", QString(cdn + "view=thumb")}, {"regular", QString(cdn + "view=preview")}, {"full", QString(cdn + "view=file")}}}};
  }
  QNetworkReply* createRequest(Operation op, const QNetworkRequest& req, QIODevice* post) override
  {
    const auto url = req.url();
    const auto host = url.host(), path = url.path();
    const QUrlQuery params{url};
    const bool us = provider == Provider::Unsplash;
    const auto api = us ? u"api.unsplash.com" : u"api.pexels.com";
    const bool isApi = host == api;
    CHECK(op == GetOperation); CHECK_FALSE(post);
    CHECK_FALSE(url.toEncoded().contains("fixture-key"));
    CHECK(req.rawHeader("Authorization") == (isApi ? (us ? "Client-ID fixture-key" : "fixture-key") : ""));
    CHECK(req.rawHeader("Cookie").isEmpty());
    CHECK(req.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt() == QNetworkRequest::ManualRedirectPolicy);
    CHECK(req.attribute(QNetworkRequest::AuthenticationReuseAttribute).toInt() == QNetworkRequest::Manual);
    CHECK(req.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt() == QNetworkRequest::Manual);
    Body b;
    QString event;
    if(isApi && (path == (us ? u"/search/photos" : u"/v1/search") || (!us && path == u"/v1/videos/search")))
    {
      CHECK(params.queryItemValue("query", QUrl::FullyDecoded) == query);
      CHECK(params.queryItemValue("per_page") == "15");
      auto page = params.queryItemValue("page").toInt();
      QJsonObject record;
      if(path == u"/v1/videos/search")
      {
        event = "videos";
        const QJsonObject file{{"file_type", "video/mp4"}, {"width", 16}, {"height", 16}, {"link", "https://videos.pexels.com/video-files/7/sea.mp4"}};
        const QJsonObject v{{"id", 7}, {"url", "https://www.pexels.com/video/sea-7/"},
                            {"image", "https://images.pexels.com/videos/7/poster.png"},
                            {"user", QJsonObject{{"name", "Artist 7"}, {"url", "https://www.pexels.com/@artist7/"}}},
                            {"video_files", QJsonArray{file}}};
        record = {{"videos", QJsonArray{v}}};
      }
      else
      {
        QJsonArray records;
        for(int i = 1; i <= 5; ++i) records.append(photo((page - 1) * 5 + i));
        record.insert(us ? "results" : "photos", records);
        if(us) record.insert("total_pages", 2);
        else if(page == 1) record.insert("next_page", "https://api.pexels.com/v1/search?page=2");
        event = QStringLiteral("search-%1").arg(page);
      }
      b.bytes = QJsonDocument{record}.toJson();
    }
    else if(us && isApi && path == u"/photos/2/download")
    {
      event = "track-2";
      CHECK(params.queryItemValue("ixid") == "replay");
      b.status = trackingStatus; b.hold = holdTrack;
      if(b.status == 302) b.redirect = QUrl{"https://outside.invalid/capture"};
      b.bytes = R"({"url":"https://images.unsplash.com/photo-2?ixid=replay"})";
    }
    else if(host == (us ? u"images.unsplash.com" : u"images.pexels.com"))
    {
      const QString id = us ? path.section('-', -1) : path.section('/', 2, 2);
      auto view = params.queryItemValue("view");
      if(path.endsWith("poster.png")) view = params.hasQueryItem("w") ? "thumb" : "preview";
      if(us) CHECK(params.queryItemValue("ixid") == "replay");
      event = view + u'-' + id;
      b.mime = "image/png";
      if(view == "thumb")
      {
        b.bytes = thumbnail; b.hold = holdThumbs;
        ++activeThumbs; maxThumbs = std::max(activeThumbs, maxThumbs);
      }
      else if(view == "preview") b.bytes = preview;
      else if(view == "file") b.bytes = original;
      else b.status = 418;
    }
    else if(!us && host == "videos.pexels.com" && path == "/video-files/7/sea.mp4")
    { event = "video-7"; b.mime = "video/mp4"; b.bytes = videoBytes(); }
    else { event = "unexpected: " + url.toString(); b.status = 418; }
    CHECK(b.status != 418);
    calls << event;
    auto* reply = new Reply{req, std::move(b), this};
    connect(reply, &QNetworkReply::finished, this, [this, reply, event] {
      if(event.startsWith("thumb-")) --activeThumbs;
      if(reply->error() == QNetworkReply::OperationCanceledError) ++aborted;
    });
    return reply;
  }
};

struct Artist
{
  Artist(Provider p, const score::GUIApplicationContext& c) : ctx{c}, api{p}, browser{Library::Photos::makeBrowser(p, c, nullptr, &api)}
  {
    browser->resize(264, 650); browser->show();
    CHECK(api.calls.empty());
  }
  template<class T> T* control(const char* name) const
  {
    auto* result = browser->findChild<T*>(name);
    REQUIRE(result); return result;
  }
  template<class F> void until(F ready)
  {
    QElapsedTimer timer; timer.start();
    while(!ready() && timer.elapsed() < 3000) { QApplication::processEvents(); QThread::msleep(1); }
    INFO(control<QLabel>("photoStatus")->text().toStdString());
    REQUIRE(ready());
  }
  void search()
  {
    control<QLineEdit>("photoQuery")->setText(query);
    auto* button = control<QPushButton>("photoSearch");
    REQUIRE(button->isEnabled()); button->click();
  }
  void thumbnails(int n)
  {
    auto* rows = control<QListWidget>("photoResults");
    until([&] {
      if(rows->count() != n) return false;
      for(int i = 0; i < n; ++i) if(rows->item(i)->icon().isNull()) return false;
      return true;
    });
    CHECK(api.maxThumbs <= 3);
  }
  void select(int row, int id)
  {
    auto* rows = control<QListWidget>("photoResults");
    rows->setCurrentRow(row);
    auto* picture = control<QLabel>("photoPreview");
    until([&] { return !picture->pixmap().isNull(); });
    CHECK(picture->pixmap().width() > rows->iconSize().width());
    CHECK(picture->pixmap().toImage().pixelColor(0, 0) == QColor(Qt::blue));
    CHECK(control<QLabel>("photoAttribution")->text().contains(QStringLiteral("Artist %1").arg(id)));
    CHECK(control<QLabel>("photoAttribution")->text().contains(QStringLiteral("/@artist%1").arg(id)));
    CHECK(control<QLabel>("photoPermission")->text().contains("License"));
  }
  std::unique_ptr<QMimeData> mime() const
  {
    auto* rows = control<QListWidget>("photoResults");
    return std::unique_ptr<QMimeData>{rows->model()->mimeData({rows->currentIndex()})};
  }
  std::unique_ptr<QMimeData> hover()
  {
    const auto calls = api.calls;
    auto data = mime();
    REQUIRE(data);
    CHECK_FALSE(data->hasUrls());
    CHECK(Process::deferredFileDropSuffix(*data) == (control<QComboBox>("photoMediaType")->currentIndex() ? "mp4" : "jpg"));
    CHECK(api.calls == calls);
    return data;
  }
  void commit(const QMimeData& data)
  {
    dropped.clear();
    REQUIRE(Process::commitDeferredFileDrop(data, *browser, [this](const QMimeData& local) {
      REQUIRE(local.urls().size() == 1);
      REQUIRE(local.urls().front().isLocalFile());
      dropped = local.urls().front().toLocalFile();
    }));
  }
  void imported(const QByteArray& expected, const QString& creator, bool fromDrop = true)
  {
    auto* rows = control<QListWidget>("photoResults");
    until([&] { return !rows->currentItem()->data(Qt::UserRole).toString().isEmpty()
                       && (!fromDrop || !dropped.isEmpty()); });
    std::unique_ptr<QMimeData> mime{rows->model()->mimeData({rows->currentIndex()})};
    REQUIRE(mime); REQUIRE(mime->urls().size() == 1); REQUIRE(mime->urls().front().isLocalFile());
    const auto file = mime->urls().front().toLocalFile();
    if(fromDrop) CHECK(dropped == file);
    QFile f{file}; REQUIRE(f.open(QIODevice::ReadOnly)); CHECK(f.readAll() == expected);
    const auto root = ctx.settings<Library::Settings::Model>().getUserLibraryPath();
    const auto& sources = ctx.interfaces<Library::ContentSourceList>();
    const auto source = std::find_if(sources.begin(), sources.end(), [this](const auto& s) {
      return s.name() == (api.provider == Provider::Unsplash ? u"Unsplash" : u"Pexels");
    });
    REQUIRE(source != sources.end());
    const auto credit = (*source).mediaCreditForFile(file, root, {});
    CHECK(credit.sha256 == QCryptographicHash::hash(expected, QCryptographicHash::Sha256).toHex());
    CHECK(credit.credit.contains(creator)); CHECK(credit.credit.contains("https://"));
    CHECK_FALSE(credit.projectCopy);
    CHECK(control<QPushButton>("photoShowLocal")->isVisible());
  }
  const score::GUIApplicationContext& ctx;
  Replay api;
  std::unique_ptr<QWidget> browser;
  QString dropped;
};
}

TEST_CASE("Without a photo API key searches go to the system browser", "[discover][photos]")
{
  Environment unsplash{"SCORE_UNSPLASH_ACCESS_KEY", {}};
  Environment pexels{"SCORE_PEXELS_API_KEY", {}};
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    DesktopHandoff desktop;
    for(const auto provider : {Provider::Unsplash, Provider::Pexels})
    {
      Artist a{provider, ctx};
      a.search();
      CHECK(desktop.url.host() == (provider == Provider::Unsplash ? "unsplash.com" : "www.pexels.com"));
      CHECK(desktop.url.path(QUrl::FullyDecoded) == (provider == Provider::Unsplash ? "/s/photos/" : "/search/") + query);
      CHECK_FALSE(desktop.url.hasQuery());
      if(provider == Provider::Pexels)
      {
        a.control<QComboBox>("photoMediaType")->setCurrentIndex(1);
        a.search();
        CHECK(desktop.url.path(QUrl::FullyDecoded) == "/search/videos/" + query);
      }
      CHECK(a.api.calls.empty());
      CHECK_FALSE(a.control<QListWidget>("photoResults")->isVisible());
      CHECK_FALSE(a.control<QPushButton>("photoImport")->isVisible());
    }
  });
}

TEST_CASE("Unsplash previews are independent of offline authorization; only tracked selections import", "[discover][photos][unsplash]")
{
  QTemporaryDir library; REQUIRE(library.isValid());
  bool personal{}, authorized{};
  SECTION("Preview-only deployment") { }
  SECTION("Authorized deployment") { authorized = true; }
  SECTION("Session key and permission in Settings") { personal = true; }
  Environment deployment{"SCORE_UNSPLASH_ACCESS_KEY", personal ? QByteArray{} : QByteArray{"fixture-key"}};
  Environment importPolicy{"SCORE_UNSPLASH_OFFLINE_IMPORT", authorized ? QByteArray{"1"} : QByteArray{}};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Library::Settings::Model>();
    auto old = settings.getRootPath(); auto restore = qScopeGuard([&] { settings.setRootPath(old); });
    settings.setRootPath(library.path());
    if(!personal && !authorized)
    {
      Artist a{Provider::Unsplash, ctx}; a.search(); a.thumbnails(5); a.select(1, 2);
      CHECK_FALSE(a.browser->findChild<QCheckBox*>("photoSessionOfflinePermission"));
      CHECK_FALSE(a.browser->findChild<QLineEdit*>("photoSessionKey"));
      CHECK_FALSE(a.control<QListWidget>("photoResults")->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
      CHECK_FALSE(a.mime());
      CHECK(a.control<QLabel>("photoPermission")->text().contains("Settings → Library → Unsplash"));
      CHECK(a.control<QLabel>("photoAttribution")->text().contains("utm_source=ossia_score"));
      CHECK_FALSE(a.control<QPushButton>("photoImport")->isEnabled());
      CHECK_FALSE(a.api.calls.contains("track-2")); CHECK_FALSE(a.api.calls.contains("file-2"));
      a.control<QPushButton>("photoNext")->click(); a.thumbnails(5);
      CHECK(a.api.calls.contains("search-2")); CHECK_FALSE(a.control<QPushButton>("photoNext")->isEnabled());
    }
    else if(authorized)
    {
      Artist a{Provider::Unsplash, ctx}; a.search(); a.thumbnails(5); a.select(1, 2);
      auto* import = a.control<QPushButton>("photoImport"); REQUIRE(import->isEnabled());
      a.api.trackingStatus = 302; a.commit(*a.hover());
      a.until([&] { return a.control<QLabel>("photoStatus")->text().contains("Redirect refused"); });
      CHECK_FALSE(a.api.calls.contains("file-2"));
      a.api.trackingStatus = 200; a.api.holdTrack = true; a.commit(*a.hover());
      REQUIRE(a.api.calls.last() == "track-2");
      a.browser->hide(); CHECK(a.api.aborted == 1); CHECK_FALSE(a.api.calls.contains("file-2"));
      a.api.holdTrack = false;
      a.browser->show(); a.search(); a.thumbnails(5); a.select(1, 2);
      import->click(); a.imported(a.api.original, "Artist 2", false);
      CHECK(a.api.calls.count("file-2") == 1);
    }
    else
    {
      Artist a{Provider::Unsplash, ctx};
      auto& prefs = ctx.settings<Library::External::Model>();
      using Library::External::Service;
      CHECK(a.control<QLabel>("photoStatus")->text().contains("Settings → Library → Unsplash"));
      prefs.setSessionKey(Service::Unsplash, "fixture-key");
      a.search(); a.thumbnails(5); a.select(1, 2);
      auto* import = a.control<QPushButton>("photoImport");
      CHECK_FALSE(prefs.offlineCopiesAllowed()); CHECK_FALSE(import->isEnabled()); CHECK_FALSE(a.mime());
      prefs.setSessionOfflineCopiesAuthorized(true);
      a.search(); a.thumbnails(5); a.select(1, 2);
      REQUIRE(import->isEnabled());
      auto drag = a.hover(); CHECK_FALSE(a.api.calls.contains("track-2"));
      a.commit(*drag); import->click(); a.imported(a.api.original, "Artist 2");
      CHECK(a.api.calls.count("track-2") == 1); CHECK(a.api.calls.count("file-2") == 1);
      CHECK(a.api.calls.indexOf("file-2") == a.api.calls.indexOf("track-2") + 1);
      CHECK(a.api.calls.filter("file-").size() == 1);
      prefs.setSessionKey(Service::Unsplash, "another-key");
      CHECK_FALSE(prefs.sessionOfflineCopiesAuthorized());
      CHECK(a.control<QListWidget>("photoResults")->count() == 0);
    }
  });
}

TEST_CASE("Pexels searches photos and videos and imports only the reviewed local file", "[discover][photos][pexels]")
{
  QTemporaryDir library, moved; REQUIRE(library.isValid()); REQUIRE(moved.isValid());
  Environment deployment{"SCORE_PEXELS_API_KEY", "fixture-key"};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Library::Settings::Model>();
    auto old = settings.getRootPath(); auto restore = qScopeGuard([&] { settings.setRootPath(old); });
    settings.setRootPath(library.path());
    Artist a{Provider::Pexels, ctx};
    a.api.holdThumbs = true; a.search();
    a.until([&] { return a.api.activeThumbs == 3; });
    settings.setRootPath(moved.path());
    CHECK(a.api.aborted == 3); CHECK(a.control<QListWidget>("photoResults")->count() == 0);
    a.api.holdThumbs = false;
    a.search(); a.thumbnails(5); a.select(1, 2);
    auto* import = a.control<QPushButton>("photoImport");
    REQUIRE(import->isEnabled());
    auto cancelled = a.hover();
    a.select(0, 1);
    a.commit(*cancelled);
    CHECK(a.api.calls.filter("file-").empty());
    a.select(1, 2);
    a.commit(*a.hover()); a.imported(a.api.original, "Artist 2");
    CHECK(a.api.calls.filter("file-").size() == 1); CHECK(a.api.calls.filter("track-").empty());
    a.control<QComboBox>("photoMediaType")->setCurrentIndex(1);
    a.search(); a.thumbnails(1); a.select(0, 7);
    REQUIRE(import->isEnabled()); CHECK(import->text() == "Import video");
    auto drag = a.hover();
    CHECK_FALSE(a.api.calls.contains("video-7"));
    a.commit(*drag);
#if defined(SCORE_TEST_PHOTO_VIDEO)
    a.imported(videoBytes(), "Artist 7");
#else
    a.until([&] { return import->isEnabled(); });
    CHECK(a.control<QLabel>("photoStatus")->text().contains("FFmpeg"));
#endif
    CHECK(a.api.calls.count("video-7") == 1);
  });
}
