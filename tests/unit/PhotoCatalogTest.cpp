#include <Library/Photos/Catalog.hpp>
#include <Library/Photos/Store.hpp>

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>

namespace
{
using namespace Library::Photos;
constexpr auto unsplash = Provider::Unsplash;
constexpr auto pexels = Provider::Pexels;
QJsonObject unsplashPhoto()
{
  const QString base = QStringLiteral("https://images.unsplash.com/photo-1416339306562-f3d12fefd36f?ixid=score%2Fview&ixlib=rb-4.1.0");
  return {{"id", "eOLpJytrbsQ"}, {"alt_description", "Desk beside a window"},
          {"links", QJsonObject{{"html", "https://unsplash.com/photos/desk-beside-a-window-eOLpJytrbsQ"},
                                {"download_location", "https://api.unsplash.com/photos/eOLpJytrbsQ/download?ixid=score%2Fview"}}},
          {"user", QJsonObject{{"username", "ugmonk"}, {"name", "Jeff Sheldon"},
                               {"links", QJsonObject{{"html", "https://unsplash.com/@ugmonk?existing=1"}}}}},
          {"urls", QJsonObject{{"thumb", QString(base + "&w=200")}, {"regular", QString(base + "&w=1080")}, {"full", QString(base + "&fm=jpg")}}}};
}
QJsonObject photo()
{
  const QString base = QStringLiteral("https://images.pexels.com/photos/2014422/pexels-photo-2014422.jpeg");
  return {{"id", 2014422}, {"width", 3024}, {"height", 3024}, {"alt", "Brown Rocks During Golden Hour"},
          {"url", "https://www.pexels.com/photo/brown-rocks-during-golden-hour-2014422/"},
          {"photographer", "Joey Farina"}, {"photographer_url", "https://www.pexels.com/@joey"},
          {"src", QJsonObject{{"small", QString(base + "?h=130")}, {"large", QString(base + "?h=650")},
                              {"large2x", QString(base + "?h=1300")}, {"original", base}}}};
}
QJsonObject video()
{
  auto rendition = [](int w, int h, QString link, QString mime = QStringLiteral("video/mp4")) {
    return QJsonObject{{"width", w}, {"height", h}, {"link", link}, {"file_type", mime}};
  };
  const auto base = QStringLiteral("https://videos.pexels.com/video-files/1448735/");
  return {{"id", 1448735}, {"url", "https://www.pexels.com/video/video-of-forest-1448735/"},
          {"image", "https://images.pexels.com/videos/1448735/free-video-1448735.jpg?fit=crop&w=1200&h=630"},
          {"user", QJsonObject{{"name", "Ruvim Miksanskiy"}, {"url", "https://www.pexels.com/@digitech"}}},
          {"video_files", QJsonArray{rendition(4096, 2160, base + "uhd.mp4"), rendition(1920, 1080, base + "hd.mp4"),
                                    rendition(1920, 1080, base + "stream.m3u8", "application/x-mpegURL"),
                                    rendition(640, 360, base + "sd.mp4"), rendition(1920, 1080, "https://elsewhere.invalid/file.mp4")}}};
}
Item parsed(Provider p, bool movie, const QJsonObject& obj)
{
  const auto key = p == unsplash ? "results" : movie ? "videos" : "photos";
  const auto page = parsePage(p, movie, QJsonDocument{QJsonObject{{key, QJsonArray{obj}}}}.toJson());
  REQUIRE(page.error.isEmpty()); REQUIRE(page.items.size() == 1);
  return page.items.front();
}
void app()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "photo-catalog-test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance{argc, argv};
  }
}
QByteArray png()
{
  app();
  QImage img{8, 4, QImage::Format_RGB32}; img.fill(Qt::green);
  QByteArray bytes; QBuffer out{&bytes}; REQUIRE(out.open(QIODevice::WriteOnly));
  REQUIRE(img.save(&out, "png"));
  return bytes;
}
QByteArray clip()
{
  // One synthetic 16x16 red frame, MPEG-4 Part 2 in a fragmented MP4 container.
  return QByteArray::fromBase64(
    "AAAAHGZ0eXBpc281AAACAGlzbzVpc282bXA0MQAAAvdtb292AAAAbG12aGQAAAAAAAAAAAAAAAAAAAPoAAAAAAABAAABAAAA"
    "AAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAC"
    "AAACHnRyYWsAAABcdGtoZAAAAAMAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAA"
    "AAEAAAAAAAAAAAAAAAAAAEAAAAAAEAAAABAAAAAAAbptZGlhAAAAIG1kaGQAAAAAAAAAAAAAAAAAAEAAAAAAAFXEAAAAAAAt"
    "aGRscgAAAAAAAAAAdmlkZQAAAAAAAAAAAAAAAFZpZGVvSGFuZGxlcgAAAAFlbWluZgAAABR2bWhkAAAAAQAAAAAAAAAAAAAA"
    "JGRpbmYAAAAcZHJlZgAAAAAAAAABAAAADHVybCAAAAABAAABJXN0YmwAAADZc3RzZAAAAAAAAAABAAAAyW1wNHYAAAAAAAAA"
    "AQAAAAAAAAAAAAAAAAAAAAAAEAAQAEgAAABIAAAAAAAAAAEKTGF2YyBtcGVnNAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAY//8A"
    "AABPZXNkcwAAAAADgICAPgABAASAgIAwIBEAAAAAAw1AAAMNQAWAgIAeAAABsAEAAAG1iRMAAAEAAAABIADEjYgADQCEAhRj"
    "BoCAgAECAAAAEHBhc3AAAAABAAAAAQAAABRidHJ0AAAAAAADDUAAAw1AAAAAEHN0dHMAAAAAAAAAAAAAABBzdHNjAAAAAAAA"
    "AAAAAAAUc3RzegAAAAAAAAAAAAAAAAAAABBzdGNvAAAAAAAAAAAAAAAobXZleAAAACB0cmV4AAAAAAAAAAEAAAABAAAAAAAA"
    "AAAAAAAAAAAAPXVkdGEAAAA1bWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAbWRpcmFwcGwAAAAAAAAAAAAAAAAIaWxzdAAAAGht"
    "b29mAAAAEG1maGQAAAAAAAAAAQAAAFB0cmFmAAAAHHRmaGQAAgA4AAAAAQAAQAAAAAAUAQEAAAAAABR0ZmR0AQAAAAAAAAAA"
    "AAAAAAAAGHRydW4AAAAFAAAAAQAAAHACAAAAAAAAHG1kYXQAAAGzABAHAAABthYFGFBtgsgeDwAAAENtZnJhAAAAK3RmcmEB"
    "AAAAAAAAAQAAAAAAAAABAAAAAAAAAAAAAAAAAAADEwEBAQAAABBtZnJvAAAAAAAAAEM=");
}
struct RestoreVariable
{
  const char* name; QByteArray old{qgetenv(name)};
  ~RestoreVariable() { if(old.isNull()) qunsetenv(name); else qputenv(name, old); }
};
}

TEST_CASE("Photo search uses provider endpoints, literal query text and real pagination", "[library][photos]")
{
  const auto u = searchUrl(unsplash, false, "C++ & café", 2);
  CHECK(u.host() == "api.unsplash.com"); CHECK(u.path() == "/search/photos");
  CHECK(u.toEncoded().contains("C%2B%2B%20%26%20caf%C3%A9"));
  CHECK(searchUrl(unsplash, true, "lake", 1).isEmpty());
  CHECK(searchUrl(pexels, false, "lake", 1).path() == "/v1/search");
  CHECK(searchUrl(pexels, true, "lake", 1).path() == "/v1/videos/search");
  const auto response = QJsonDocument{QJsonObject{{"total_pages", 2}, {"results", QJsonArray{unsplashPhoto()}}}}.toJson();
  const auto page = parsePage(unsplash, false, response, 1);
  REQUIRE(page.items.size() == 1); CHECK(page.hasNext);
  CHECK_FALSE(parsePage(unsplash, false, response, 2).hasNext);
  const auto& i = page.items.front();
  CHECK(i.id == "eOLpJytrbsQ"); CHECK(i.creator == "Jeff Sheldon"); CHECK(i.title == "Desk beside a window");
  CHECK(i.thumb.toEncoded().endsWith("ixid=score%2Fview&ixlib=rb-4.1.0&w=200"));
  CHECK(i.preview.toEncoded().endsWith("ixid=score%2Fview&ixlib=rb-4.1.0&w=1080"));
  CHECK(i.tracking.toEncoded().endsWith("/eOLpJytrbsQ/download?ixid=score%2Fview"));
  CHECK(QUrlQuery{i.profile}.queryItemValue("utm_medium") == "referral");
  CHECK(QUrlQuery{i.page}.queryItemValue("utm_source") == "ossia_score");
  CHECK(QUrlQuery{i.profile}.queryItemValue("existing") == "1");
  const auto p = parsePage(pexels, false, R"({"photos":[],"next_page":"https://api.pexels.com/v1/search/?page=2"})");
  CHECK(p.hasNext); CHECK(p.error.isEmpty());
  CHECK(parsePage(unsplash, false, R"({"errors":["Application not found"]})").error == "Application not found");
  CHECK(parsePage(pexels, true, R"({"error":"Rate limit exceeded"})").error == "Rate limit exceeded");
  CHECK_FALSE(parsePage(pexels, true, "<html>denied</html>").error.isEmpty());
}

TEST_CASE("Photo metadata binds attribution and renditions to the selected item", "[library][photos]")
{
  auto i = parsed(pexels, false, photo());
  CHECK(i.title == "Brown Rocks During Golden Hour"); CHECK(i.creator == "Joey Farina");
  CHECK(i.file.toEncoded().endsWith("/pexels-photo-2014422.jpeg")); CHECK(i.thumb != i.preview);
  auto large = photo(); large["width"] = 10000; large["height"] = 8000;
  CHECK(QUrlQuery{parsed(pexels, false, large).file}.queryItemValue("h") == "1300");
  const auto v = parsed(pexels, true, video());
  CHECK(v.video); CHECK(v.file.toEncoded().endsWith("/1448735/hd.mp4")); CHECK(v.preview != v.thumb);
  CHECK(v.creator == "Ruvim Miksanskiy"); CHECK(v.profile.toString() == "https://www.pexels.com/@digitech");
  CHECK_FALSE(allowedMedia(pexels, QUrl{"https://images.pexels.com.evil.invalid/photos/1/img.jpg"}));
  CHECK_FALSE(allowedMedia(pexels, QUrl{"https://videos.pexels.com@media.istockphoto.com/video-files/1/photo.mp4"}));
  CHECK_FALSE(allowedMedia(unsplash, QUrl{"http://images.unsplash.com/photo-1"}));
  CHECK_FALSE(allowedMedia(unsplash, QUrl{"https://images.unsplash.com:8443/photo-1"}));
  i.page = QUrl{"https://www.pexels.com/photo/different-120/"}; CHECK_FALSE(validItem(pexels, i));
  i = v; i.file = QUrl{"https://videos.pexels.com/video-files/999/hd.mp4"}; CHECK_FALSE(validItem(pexels, i));
  i = v; i.id = "../outside"; CHECK_FALSE(validItem(pexels, i));
  i = v; i.profile = QUrl{"https://elsewhere.invalid/@joey"}; CHECK_FALSE(validItem(pexels, i));
  auto u = unsplashPhoto(); auto links = u["links"].toObject();
  links["download_location"] = "https://api.unsplash.com/photos/different/download"; u["links"] = links;
  CHECK(parsed(unsplash, false, u).tracking.isEmpty()); // Browse even when no trackable import is available.
}

TEST_CASE("Photo publication verifies exact files and preserves private-library scope offline", "[library][photos]")
{
  const auto i = parsed(pexels, false, photo()); const auto bytes = png();
  QTemporaryDir root; REQUIRE(root.isValid()); QString error;
  SECTION("Reject HTML and corrupt image data before publication")
  {
    for(const auto& bad : {QByteArray{"<html/>"}, bytes.chopped(3), QByteArray::fromHex("ffd80000ffd9")})
    { CHECK(publish(pexels, i, bad, root.path(), error).isEmpty()); CHECK_FALSE(error.isEmpty()); }
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias"))); return;
  }
  SECTION("Cancellation is not an import")
  {
    std::stop_source source; source.request_stop();
    CHECK(publish(pexels, i, bytes, root.path(), error, source.get_token()).isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias"))); return;
  }
#ifdef Q_OS_UNIX
  SECTION("Do not follow a redirected media folder")
  {
    QTemporaryDir other; REQUIRE(QFile::link(other.path(), root.filePath("medias")));
    CHECK(publish(pexels, i, bytes, root.path(), error).isEmpty()); CHECK_FALSE(QFileInfo::exists(other.filePath("Pexels"))); return;
  }
#endif
  SECTION("Reject excessive image dimensions, even when the encoded file is tiny")
  {
    QImage wide{32769, 1, QImage::Format_RGB32}; wide.fill(Qt::black);
    QByteArray data; QBuffer out{&data}; REQUIRE(out.open(QIODevice::WriteOnly)); REQUIRE(wide.save(&out, "png")); out.close();
    CHECK(publish(pexels, i, data, root.path(), error).isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias"))); return;
  }
  const auto path = publish(pexels, i, bytes, root.path(), error); INFO(error.toStdString()); REQUIRE_FALSE(path.isEmpty());
  CHECK(path.endsWith("/photo.png")); CHECK(publish(pexels, i, bytes, root.path(), error) == path);
  const auto evidence = credit(pexels, path, root.path());
  CHECK(evidence.sha256 == QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  CHECK(evidence.credit.contains(i.creator)); CHECK(evidence.credit.contains(i.page.toString()));
  CHECK(evidence.credit.contains(i.profile.toString())); CHECK(evidence.credit.contains("https://www.pexels.com/license/"));
  CHECK_FALSE(evidence.projectCopy); CHECK(credit(unsplash, path, root.path()).credit.isEmpty());
  const auto note = QFileInfo{path}.dir().filePath(".receipt.json");
#ifdef Q_OS_UNIX
  SECTION("A linked User Library root resolves to the same receipt")
  {
    QTemporaryDir links; REQUIRE(links.isValid());
    const auto linkedRoot = links.filePath("library"); REQUIRE(QFile::link(root.path(), linkedRoot));
    CHECK(publish(pexels, i, bytes, linkedRoot, error) == path);
    const auto linkedPath = linkedRoot + path.mid(root.path().size());
    CHECK(credit(pexels, linkedPath, linkedRoot).sha256 == evidence.sha256);
  }
#endif
  SECTION("An exact copy outside its receipt directory earns no credit")
  {
    const auto copy = root.filePath("photo.png"); REQUIRE(QFile::copy(path, copy));
    CHECK(credit(pexels, copy, root.path()).credit.isEmpty());
  }
  SECTION("A same-size mutation loses its credit and must not be overwritten")
  {
    QFile f{path}; REQUIRE(f.open(QIODevice::ReadWrite)); REQUIRE(f.write("X", 1) == 1); f.close();
    CHECK(credit(pexels, path, root.path()).credit.isEmpty()); CHECK(publish(pexels, i, bytes, root.path(), error).isEmpty());
    REQUIRE(f.open(QIODevice::ReadOnly)); CHECK(f.read(1) == "X");
  }
  SECTION("A locally edited receipt cannot grant rights")
  {
    QFile f{note}; REQUIRE(f.open(QIODevice::ReadWrite)); auto r = QJsonDocument::fromJson(f.readAll()).object();
    r["scope"] = "project-copy"; REQUIRE(f.resize(0)); REQUIRE(f.seek(0)); REQUIRE(f.write(QJsonDocument{r}.toJson()) > 0); f.close();
    CHECK(credit(pexels, path, root.path()).credit.isEmpty()); CHECK(publish(pexels, i, bytes, root.path(), error).isEmpty());
  }
#ifdef Q_OS_UNIX
  SECTION("Do not follow a replaced receipt")
  {
    const auto outside = root.filePath("copy.json"); REQUIRE(QFile::rename(note, outside)); REQUIRE(QFile::link(outside, note));
    CHECK(credit(pexels, path, root.path()).credit.isEmpty());
  }
#endif
}

TEST_CASE("Unsplash offline authorization gates import but not credit or search", "[library][photos]")
{
  RestoreVariable gate{"SCORE_UNSPLASH_OFFLINE_IMPORT"}, deployment{"SCORE_UNSPLASH_ACCESS_KEY"};
  qunsetenv(gate.name); qunsetenv(deployment.name);
  const auto i = parsed(unsplash, false, unsplashPhoto()); const auto bytes = png();
  QTemporaryDir root; QString error;
  CHECK(publish(unsplash, i, bytes, root.path(), error).isEmpty());
  SECTION("A confirmed session cannot override deployment authorization")
  {
    qputenv(deployment.name, "configured");
    CHECK(publish(unsplash, i, bytes, root.path(), error, {}, true).isEmpty());
    qputenv(gate.name, "1");
  }
  SECTION("A separately authorized session can import with its own key") { }
  const auto path = publish(unsplash, i, bytes, root.path(), error, {}, true); REQUIRE_FALSE(path.isEmpty());
  qunsetenv(gate.name);
  const auto verified = credit(unsplash, path, root.path());
  CHECK(verified.credit.contains("Jeff Sheldon on Unsplash")); CHECK(verified.credit.contains("utm_medium=referral"));
  CHECK_FALSE(verified.projectCopy);
  auto noTracking = i; noTracking.tracking = QUrl{}; qputenv(gate.name, "1");
  CHECK(publish(unsplash, noTracking, bytes, root.path(), error).isEmpty());
}

TEST_CASE("Pexels video publication requires a complete decodable selected MP4", "[library][photos]")
{
  app(); QTemporaryDir root; QString error; const auto i = parsed(pexels, true, video());
  const auto videoBytes = clip();
  CHECK(publish(pexels, i, "<html/>", root.path(), error).isEmpty());
  CHECK(publish(pexels, i, videoBytes.chopped(1), root.path(), error).isEmpty());
  const auto path = publish(pexels, i, videoBytes, root.path(), error);
#if SCORE_DISCOVER_FFMPEG
  INFO(error.toStdString()); REQUIRE_FALSE(path.isEmpty()); CHECK(path.endsWith("/video.mp4"));
  const auto c = credit(pexels, path, root.path()); CHECK(c.credit.contains("Video by Ruvim Miksanskiy on Pexels"));
  CHECK(c.sha256 == QCryptographicHash::hash(videoBytes, QCryptographicHash::Sha256).toHex()); CHECK_FALSE(c.projectCopy);
#else
  CHECK(path.isEmpty()); CHECK_FALSE(error.isEmpty());
#endif
}
