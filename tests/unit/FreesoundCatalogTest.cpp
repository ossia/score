#include <Freesound/Catalog.hpp>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>

namespace
{
void ensureApp()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "freesound-catalog-test";
    static char* argv[]{name, nullptr};
    static QCoreApplication app{argc, argv};
  }
}

class Reply final : public QNetworkReply
{
public:
  Reply(const QNetworkRequest& request, QObject* parent)
      : QNetworkReply{parent}
  {
    setRequest(request);
    setUrl(request.url());
    open(ReadOnly | Unbuffered);
  }

  void respond(QByteArray data, int status = 200)
  {
    setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
    if(status == 429)
      setRawHeader("Retry-After", "120");
    if(status == 302)
      setAttribute(
          QNetworkRequest::RedirectionTargetAttribute, QUrl{"https://other.invalid/"});
    body = std::move(data);
    Q_EMIT readyRead();
    if(!isFinished())
    {
      setFinished(true);
      Q_EMIT finished();
    }
  }

  void abort() override
  {
    setError(OperationCanceledError, QStringLiteral("Aborted"));
    setFinished(true);
    Q_EMIT finished();
  }

  qint64 bytesAvailable() const override { return body.size() - position; }

private:
  qint64 readData(char* dest, qint64 max) override
  {
    const auto length = std::min(max, bytesAvailable());
    if(!length)
      return -1;
    std::memcpy(dest, body.constData() + position, length);
    position += length;
    return length;
  }
  QByteArray body;
  qint64 position{};
};

class Transport final : public QNetworkAccessManager
{
public:
  Reply* last{};
  int count{};

private:
  QNetworkReply*
  createRequest(Operation op, const QNetworkRequest& req, QIODevice*) override
  {
    REQUIRE(op == GetOperation);
    ++count;
    return last = new Reply{req, this};
  }
};

QJsonObject fixture()
{
  return {
      {"id", 42},
      {"name", "birds.aif"},
      {"username", "Field Recordist"},
      {"type", "AIF"},
      {"url", "https://freesound.org/people/Field%20Recordist/sounds/42/"},
      {"license", "https://creativecommons.org/licenses/by-nc/4.0/"},
      {"filesize", 9001},
      {"duration", 1.25},
      {"previews",
       QJsonObject{
           {"preview-hq-ogg", "https://cdn.freesound.org/previews/0/42_9-hq.ogg"}}}};
}

QByteArray json(const QJsonObject& obj)
{
  return QJsonDocument{obj}.toJson(QJsonDocument::Compact);
}
}

TEST_CASE("Only canonical HTTPS sound item URLs can initiate a lookup by ID")
{
  using Freesound::Catalog;
  REQUIRE(Catalog::soundIdFromUrl(QUrl{"https://freesound.org/s/42/"}) == 42);
  REQUIRE(
      Catalog::soundIdFromUrl(
          QUrl{"https://freesound.org/people/Field%20Recordist/sounds/1234/"})
      == 1234);
  for(const auto* invalid :
      {"https://api.freesound.org/s/42/", "http://freesound.org/s/42/",
       "https://freesound.org.invalid/s/42/", "https://artist@freesound.org/s/42/",
       "https://freesound.org:443/s/42/", "https://freesound.org/s/42/?other=1",
       "https://freesound.org/s/42/#section", "https://freesound.org/apiv2/sounds/42/",
       "https://freesound.org/s/0/", "https://freesound.org/s/0042/",
       "https://freesound.org/s/9999999999999999999/", "https://freesound.org/s/42",
       "https://freesound.org/people/%2e%2e/sounds/42/",
       "https://freesound.org/people/a%2Fb/sounds/42/",
       "https://freesound.org/people/a%5Cb/sounds/42/"})
  {
    CAPTURE(invalid);
    REQUIRE(
        Catalog::soundIdFromUrl(QUrl{QString::fromLatin1(invalid), QUrl::StrictMode})
        == 0);
  }
}

TEST_CASE("A resolved item must match the supplied Freesound page's ID and uploader")
{
  Freesound::Sound sound;
  sound.id = 42;
  sound.username = "Recordist";
  const QUrl item{"https://freesound.org/people/Recordist/sounds/42/"};
  const QUrl shortUrl{"https://freesound.org/s/42/"};
  sound.page = shortUrl;
  CHECK(Freesound::Catalog::matchesSoundUrl(item, sound));
  sound.page = item;
  CHECK(Freesound::Catalog::matchesSoundUrl(shortUrl, sound));
  CHECK_FALSE(Freesound::Catalog::matchesSoundUrl(
      QUrl{"https://freesound.org/people/Other/sounds/42/"}, sound));
  CHECK_FALSE(Freesound::Catalog::matchesSoundUrl(
      QUrl{"https://freesound.org/people/Recordist/sounds/43/"}, sound));
  sound.page = QUrl{"https://elsewhere.invalid/s/42/"};
  CHECK_FALSE(Freesound::Catalog::matchesSoundUrl(item, sound));
}

TEST_CASE("Catalog sends one authenticated typed search and reads Freesound metadata")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  QString text = QStringLiteral("A+B & 50%25 #é");
  Freesound::Page page;
  QString err;
  int calls = 0;
  catalog.search(
      "test-access", text, {"CC BY-NC", {}}, "duration_asc", 2,
      [&](Freesound::Page p, QString e) {
    ++calls;
    page = std::move(p);
    err = std::move(e);
  });
  REQUIRE(net.count == 1);
  const auto req = net.last->request();
  REQUIRE(req.url().scheme() == "https");
  REQUIRE(req.url().host() == "freesound.org");
  REQUIRE(req.url().path() == "/apiv2/search/");
  REQUIRE_FALSE(req.url().toEncoded().contains("test-access"));
  REQUIRE(req.rawHeader("Authorization") == "Bearer test-access");
  REQUIRE(
      req.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt()
      == QNetworkRequest::ManualRedirectPolicy);
  const QUrlQuery q{req.url()};
  REQUIRE(q.queryItemValue("query", QUrl::FullyDecoded) == text);
  REQUIRE(req.url().toEncoded().contains("A%2BB"));
  REQUIRE(
      q.queryItemValue("filter", QUrl::FullyDecoded)
      == "license:\"Attribution NonCommercial\"");
  REQUIRE(q.queryItemValue("sort") == "duration_asc");
  REQUIRE(q.queryItemValue("page") == "2");
  REQUIRE(q.queryItemValue("page_size") == "25");
  REQUIRE(q.queryItemValue("fields").contains("license"));
  REQUIRE(q.queryItemValue("fields").split(',').contains("images"));
  net.last->respond(json(
      {{"results", QJsonArray{fixture()}}, {"next", "https://other.invalid/next"}}));
  REQUIRE(calls == 1);
  REQUIRE(err.isEmpty());
  REQUIRE(page.more);
  REQUIRE(net.count == 1);
  REQUIRE(page.sounds.size() == 1);
  const auto& s = page.sounds.first();
  REQUIRE(s.id == 42);
  REQUIRE(s.name == "birds.aif");
  REQUIRE(s.username == "Field Recordist");
  REQUIRE(s.type == "aif");
  REQUIRE(s.size == 9001);
  REQUIRE(s.duration == 1.25);
  REQUIRE(s.preview.host() == "cdn.freesound.org");
  REQUIRE(Freesound::Catalog::licenseName(s.license) == "CC BY-NC 4.0");
  REQUIRE(Freesound::Catalog::mayImport(s));
}

TEST_CASE("Catalog composes one server-side filter for duration, type and license")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  Freesound::SearchFilters filters;
  QString expected;
  SECTION("combined inclusive range")
  {
    filters = {"CC BY", "flac", 125, 2500};
    expected = "license:\"Attribution\" type:flac duration:[0.125 TO 2.500]";
  }
  SECTION("minimum only")
  {
    filters.minMilliseconds = 60123;
    expected = "duration:[60.123 TO *]";
  }
  SECTION("maximum only")
  {
    filters.maxMilliseconds = 10000;
    expected = "duration:[* TO 10.000]";
  }
  SECTION("only type")
  {
    filters.type = "wav";
    expected = "type:wav";
  }
  SECTION("unfiltered") { }
  catalog.search("access", {}, filters, {}, 3, [](auto, QString) {});
  REQUIRE(net.count == 1);
  const QUrlQuery query{net.last->request().url()};
  REQUIRE(query.queryItemValue("page") == "3");
  const auto clauses = query.allQueryItemValues("filter", QUrl::FullyDecoded);
  if(expected.isEmpty())
    REQUIRE(clauses.isEmpty());
  else
    REQUIRE(clauses == QStringList{expected});
}

TEST_CASE("Waveform rights require a source, a known license and applicable NC consent")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  auto obj = fixture();
  obj["images"] = QJsonObject{
      {"waveform_m", "https://cdn.freesound.org/displays/0/42_9_wave_bw_M.png"}};
  bool withoutConsent{}, withConsent{};
  SECTION("CC0")
  {
    obj["license"] = "https://creativecommons.org/publicdomain/zero/1.0/";
    withoutConsent = withConsent = true;
  }
  SECTION("attribution")
  {
    obj["license"] = "https://creativecommons.org/licenses/by/4.0/";
    withoutConsent = withConsent = true;
  }
  SECTION("noncommercial") { withConsent = true; }
  SECTION("unknown license") { obj["license"] = "https://example.org/rights"; }
  SECTION("missing identity") { obj.remove("url"); }
  bool called{};
  catalog.resolve("access", 42, [&](Freesound::Sound s, QString error) {
    called = true;
    REQUIRE(error.isEmpty());
    REQUIRE_FALSE(s.waveform.isEmpty());
    CHECK(Freesound::Catalog::mayShowWaveform(s, false) == withoutConsent);
    CHECK(Freesound::Catalog::mayShowWaveform(s, true) == withConsent);
  });
  net.last->respond(json(obj));
  REQUIRE(called);
}

TEST_CASE("Only the returned matching medium Freesound waveform can be fetched")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  for(const char* invalid : {
          "",
          "http://cdn.freesound.org/displays/0/42_9_wave_bw_M.png",
          "https://cdn.freesound.org.invalid/displays/0/42_9_wave_bw_M.png",
          "https://artist@cdn.freesound.org/displays/0/42_9_wave_bw_M.png",
          "https://cdn.freesound.org:443/displays/0/42_9_wave_bw_M.png",
          "https://cdn.freesound.org/displays/0/42_9_wave_bw_M.png?token=x",
          "https://cdn.freesound.org/displays/1/42_9_wave_bw_M.png",
          "https://cdn.freesound.org/displays/0/43_9_wave_bw_M.png",
          "https://cdn.freesound.org/displays/0/42_9_wave_bw_L.png",
          "https://cdn.freesound.org/displays/0/42_9_spec_bw_M.jpg"})
  {
    CAPTURE(invalid);
    auto obj = fixture();
    obj["images"] = QJsonObject{
        {"waveform_m", invalid},
        {"waveform_l", "https://cdn.freesound.org/displays/0/42_9_wave_bw_L.png"}};
    bool called{};
    catalog.resolve("access", 42, [&](Freesound::Sound s, QString error) {
      called = true;
      REQUIRE(error.isEmpty());
      CHECK(s.waveform.isEmpty());
      CHECK_FALSE(Freesound::Catalog::mayShowWaveform(s, true));
      CHECK(Freesound::Catalog::mayImport(s));
    });
    net.last->respond(json(obj));
    REQUIRE(called);
  }
}

TEST_CASE("Catalog rejects unsafe identity, licenses and audio metadata independently")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  auto obj = fixture();
  bool eligible = false, hasPage = true, hasPreview = true;
  SECTION("lookalike source")
  {
    obj["url"] = "https://freesound.org.invalid/people/Field%20Recordist/sounds/42/";
    hasPage = false;
  }
  SECTION("wrong ID")
  {
    obj["url"] = "https://freesound.org/s/24/";
    hasPage = false;
  }
  SECTION("wrong author")
  {
    obj["url"] = "https://freesound.org/people/Other/sounds/42/";
    hasPage = false;
  }
  SECTION("source carries credentials")
  {
    obj["url"] = "https://user@freesound.org/s/42/";
    hasPage = false;
  }
  SECTION("unrecognized rights")
  {
    obj["license"] = "https://creativecommons.org/licenses/sampling+/1.0/";
  }
  SECTION("license at wrong host")
  {
    obj["license"] = "https://elsewhere.invalid/licenses/by/4.0/";
  }
  SECTION("license with query")
  {
    obj["license"] = "https://creativecommons.org/licenses/by/4.0/?other";
  }
  SECTION("legacy HTTP CC0 identifier upgraded")
  {
    obj["license"] = "http://creativecommons.org/publicdomain/zero/1.0/";
    eligible = true;
  }
  SECTION("unverified file type")
  {
    obj["type"] = "exe";
  }
  SECTION("oversize original")
  {
    obj["filesize"] = Freesound::maxOriginalBytes + 1;
  }
  SECTION("wrong preview host")
  {
    obj["previews"] = QJsonObject{
        {"preview-hq-ogg", "https://cdn.freesound.org.invalid/previews/0/42_9-hq.ogg"}};
    hasPreview = false;
    eligible = true;
  }
  SECTION("wrong preview identity")
  {
    obj["previews"] = QJsonObject{
        {"preview-hq-ogg", "https://cdn.freesound.org/previews/0/24_9-hq.ogg"}};
    hasPreview = false;
    eligible = true;
  }
  SECTION("wrong preview variant")
  {
    obj["previews"] = QJsonObject{
        {"preview-lq-ogg", "https://cdn.freesound.org/previews/0/42_9-lq.ogg"}};
    hasPreview = false;
    eligible = true;
  }
  int calls = 0;
  catalog.resolve("access", 42, [&](Freesound::Sound s, QString error) {
    ++calls;
    REQUIRE(error.isEmpty());
    REQUIRE(Freesound::Catalog::mayImport(s) == eligible);
    REQUIRE(!s.page.isEmpty() == hasPage);
    REQUIRE(!s.preview.isEmpty() == hasPreview);
    if(!s.license.isEmpty())
      REQUIRE(s.license.scheme() == "https");
  });
  REQUIRE(net.last->request().url().path() == "/apiv2/sounds/42/");
  net.last->respond(json(obj));
  REQUIRE(calls == 1);
}

TEST_CASE("Catalog bounds parameters and cannot send raw filters")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  int calls = 0;
  const auto invalid = [&](auto, QString error) {
    ++calls;
    REQUIRE_FALSE(error.isEmpty());
  };
  catalog.search("ok", "", {"other", {}}, "score", 1, invalid);
  catalog.search("ok", "", {{}, "wav OR type:mp3"}, "score", 1, invalid);
  catalog.search("ok", "", {{}, {}, -1, 0}, "score", 1, invalid);
  catalog.search("ok", "", {{}, {}, 0, -1}, "score", 1, invalid);
  catalog.search("ok", "", {{}, {}, 500, 499}, "score", 1, invalid);
  catalog.search("ok", "", {}, "field:123", 1, invalid);
  catalog.search("ok", QString(513, 'a'), {}, {}, 1, invalid);
  catalog.search("ok", {}, {}, {}, 401, invalid);
  catalog.resolve("ok", -1, invalid);
  catalog.resolve("bad\r\nheader", 1, invalid);
  REQUIRE(calls == 10);
  REQUIRE(net.count == 0);
}

TEST_CASE(
    "Catalog cancellation suppresses stale success and synchronous abort callbacks")
{
  ensureApp();
  Transport net;
  int calls = 0;
  {
    Freesound::Catalog catalog{nullptr, &net};
    const auto count = [&](auto, QString) { ++calls; };
    catalog.resolve("access", 42, count);
    auto* old = net.last;
    catalog.search("access", {}, {}, {}, 1, count);
    REQUIRE(old->isFinished());
    old->respond(json(fixture()));
    catalog.cancel();
    REQUIRE(net.last->isFinished());
    catalog.resolve("access", 42, count);
  }
  REQUIRE(net.last->isFinished());
  REQUIRE(calls == 0);
}

TEST_CASE(
    "Catalog reports transport and shape failures without following links or retrying")
{
  ensureApp();
  Transport net;
  Freesound::Catalog catalog{nullptr, &net};
  QString error;
  int calls = 0;
  const auto finished = [&](auto, QString e) {
    ++calls;
    error = std::move(e);
  };
  SECTION("suspicious redirect")
  {
    catalog.resolve("access", 42, finished);
    net.last->respond({}, 302);
  }
  SECTION("deleted result")
  {
    catalog.resolve("access", 42, finished);
    net.last->respond({}, 404);
  }
  SECTION("not JSON")
  {
    catalog.resolve("access", 42, finished);
    net.last->respond("<html>error</html>");
  }
  SECTION("wrong resolved id")
  {
    catalog.resolve("access", 24, finished);
    net.last->respond(json(fixture()));
  }
  SECTION("response bound")
  {
    catalog.resolve("access", 42, finished);
    net.last->respond(QByteArray(512 * 1024 + 1, 'x'));
    REQUIRE(error.contains("too much"));
  }
  SECTION("row bound")
  {
    catalog.search("access", {}, {}, {}, 1, finished);
    QJsonArray rows;
    for(int i = 0; i < 26; ++i)
      rows.append(fixture());
    net.last->respond(json({{"results", rows}, {"next", QJsonValue::Null}}));
  }
  SECTION("rate limit")
  {
    catalog.resolve("access", 42, finished);
    net.last->respond({}, 429);
    REQUIRE(error.contains("120"));
    bool rejected = false;
    catalog.resolve("access", 42, [&](auto, QString e) { rejected = !e.isEmpty(); });
    REQUIRE(rejected);
  }
  REQUIRE(net.count == 1);
  REQUIRE(calls == 1);
  REQUIRE_FALSE(error.isEmpty());
}
