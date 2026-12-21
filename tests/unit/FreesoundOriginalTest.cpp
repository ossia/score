#include <Freesound/Original.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace
{
void ensureApp()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char arg[] = "freesound-original-test";
    static char* argv[] = {arg, nullptr};
    static QCoreApplication app{argc, argv};
  }
}

QByteArray wave()
{
  // Generated mono PCM, three silent 16-bit samples.
  return QByteArray::fromHex(
      "524946462a00000057415645666d74201000000001000100401f0000803e000002001000"
      "6461746106000000000000000000");
}

struct Response
{
  int status{200};
  QByteArray body{wave()}, mime{"audio/wav"}, location, declaredLength;
  bool hold{};
};

class Reply final : public QNetworkReply
{
  QByteArray bytes;
  qsizetype position{};

public:
  Reply(const QNetworkRequest& req, Response res, QObject* parent)
      : QNetworkReply{parent}
  {
    setRequest(req);
    setUrl(req.url());
    setOperation(QNetworkAccessManager::GetOperation);
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    QTimer::singleShot(0, this, [this, res = std::move(res)] {
      if(isFinished())
        return;
      setAttribute(QNetworkRequest::HttpStatusCodeAttribute, res.status);
      setRawHeader("Content-Type", res.mime);
      if(!res.declaredLength.isEmpty())
        setRawHeader("Content-Length", res.declaredLength);
      if(!res.location.isEmpty())
        setRawHeader("Location", res.location);
      Q_EMIT metaDataChanged();
      if(isFinished())
        return;
      bytes = res.body.left(8);
      Q_EMIT readyRead();
      if(isFinished() || res.hold)
        return;
      bytes += res.body.mid(8);
      Q_EMIT readyRead();
      if(isFinished())
        return;
      setFinished(true);
      Q_EMIT finished();
    });
  }
  void abort() override
  {
    if(isFinished())
      return;
    setError(OperationCanceledError, "cancelled");
    setFinished(true);
    Q_EMIT finished();
  }
  qint64 bytesAvailable() const override
  {
    return bytes.size() - position + QIODevice::bytesAvailable();
  }

private:
  qint64 readData(char* dst, qint64 max) override
  {
    const auto n = std::min<qint64>(bytes.size() - position, max);
    std::memcpy(dst, bytes.constData() + position, n);
    position += n;
    return n;
  }
};

struct Network final : QNetworkAccessManager
{
  QList<QNetworkRequest> requests;
  QList<Response> responses;
  QNetworkReply*
  createRequest(Operation op, const QNetworkRequest& req, QIODevice*) override
  {
    REQUIRE(op == GetOperation);
    REQUIRE(!responses.isEmpty());
    requests.push_back(req);
    return new Reply{req, responses.takeFirst(), this};
  }
};

void writeFile(const QString& path, const QByteArray& bytes)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes) == bytes.size());
}

QByteArray readFile(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}

struct Fixture
{
  QTemporaryDir temp;
  QString root = QFileInfo{temp.path()}.canonicalFilePath();
  QString media = root + "/medias/Freesound";
  QString file = media + "/42 - Bell.wav";
  QString metadata = media + "/.metadata";
  QString receipt = metadata + "/42.json";
  Network network;
  Freesound::Original original{nullptr, &network};
  Freesound::Sound sound;
  QString local, error;
  int calls{};
  Fixture()
  {
    REQUIRE(temp.isValid());
    sound.id = 42;
    sound.name = "Bell.wav";
    sound.username = "artist";
    sound.type = "wav";
    sound.license = QUrl{"https://creativecommons.org/licenses/by-nc/4.0/"};
    sound.page = QUrl{"https://freesound.org/people/artist/sounds/42/"};
    sound.duration = .001;
    sound.size = wave().size();
  }
  void start()
  {
    original.start("unit-test-only", sound, root, [this](QString p, QString e) {
      ++calls;
      local = std::move(p);
      error = std::move(e);
    });
  }
  void run()
  {
    int before = calls;
    start();
    QElapsedTimer timer;
    timer.start();
    while(calls == before && timer.elapsed() < 2000)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    REQUIRE(calls == before + 1);
  }
  QString installed() const { return Freesound::Original::installedPath(sound, root); }
};
}

TEST_CASE(
    "Freesound records the original and verified offline credit, not the preview",
    "[freesound]")
{
  ensureApp();
  Fixture f;
  f.network.responses
      = {{302, {}, {}, "https://cdn.example.invalid/original?signature=ephemeral"},
         {307, {}, {}, "https://freesound.org/final"},
         {}};
  f.run();
  REQUIRE(f.error.isEmpty());
  REQUIRE(f.local == f.file);
  REQUIRE(readFile(f.file) == wave());
  REQUIRE(f.network.requests.size() == 3);
  CHECK(
      f.network.requests[0].url().toString()
      == "https://freesound.org/apiv2/sounds/42/download/");
  CHECK(f.network.requests[0].rawHeader("Authorization") == "Bearer unit-test-only");
  CHECK(!f.network.requests[1].hasRawHeader("Authorization"));
  CHECK(!f.network.requests[2].hasRawHeader("Authorization"));
  const auto bytes = readFile(f.receipt);
  CHECK(!bytes.contains("unit-test-only"));
  CHECK(!bytes.contains("ephemeral"));
  const auto rec = QJsonDocument::fromJson(bytes).object();
  CHECK(
      rec.value("sha256").toString().toLatin1()
      == QCryptographicHash::hash(wave(), QCryptographicHash::Sha256).toHex());
  CHECK(rec.value("bytes").toInteger() == f.sound.size);
  CHECK(rec.value("license").toString() == f.sound.license.toString());
  CHECK(rec.value("credit").toString().contains(f.sound.username));
  CHECK(f.installed() == f.local);
  CHECK_FALSE(Freesound::Original::mediaCreditForFile(f.file, f.root).projectCopy);
  CHECK(
      Freesound::Original::mediaCreditForFile(f.file, f.root).credit
      == Freesound::Original::credits(f.sound));
  std::stop_source cancelled;
  cancelled.request_stop();
  CHECK(
      Freesound::Original::mediaCreditForFile(f.file, f.root, cancelled.get_token()).credit
          .isEmpty());

  SECTION("older credit title lines still verify without rewriting the receipt")
  {
    auto old = rec;
    old["credit"] = QStringLiteral("%1 — %2\nFreesound: %3\nLicense: %4")
                        .arg(f.sound.name, f.sound.username,
                             f.sound.page.toString(QUrl::FullyEncoded),
                             f.sound.license.toString(QUrl::FullyEncoded));
    const auto previous = QJsonDocument{old}.toJson();
    writeFile(f.receipt, previous);
    CHECK(f.installed() == f.file);
    CHECK(Freesound::Original::mediaCreditForFile(f.file, f.root).credit
          == Freesound::Original::credits(f.sound));
    CHECK(readFile(f.receipt) == previous);
  }
  SECTION("same-size edits never become originals or lose their data")
  {
    auto edited = wave();
    edited.back() = 1;
    writeFile(f.file, edited);
    CHECK(f.installed().isEmpty());
    CHECK(Freesound::Original::mediaCreditForFile(f.file, f.root).credit.isEmpty());
    f.network.responses = {{}};
    f.run();
    CHECK(f.local.isEmpty());
    CHECK(!f.error.isEmpty());
    CHECK(readFile(f.file) == edited);
    CHECK(readFile(f.receipt) == bytes);
  }
  SECTION("changed license gets a separate publication even for identical audio")
  {
    const auto priorCredit = Freesound::Original::credits(f.sound);
    f.sound.license = QUrl{"https://creativecommons.org/licenses/by/4.0/"};
    CHECK(f.installed().isEmpty());
    f.network.responses = {{}};
    f.run();
    REQUIRE(f.error.isEmpty());
    REQUIRE(f.local != f.file);
    CHECK(f.installed() == f.local);
    CHECK(Freesound::Original::mediaCreditForFile(f.local, f.root).projectCopy);
    CHECK(Freesound::Original::mediaCreditForFile(f.file, f.root).credit == priorCredit);
    CHECK(
        Freesound::Original::mediaCreditForFile(f.local, f.root).credit
        == Freesound::Original::credits(f.sound));
    CHECK(readFile(f.receipt) == bytes);
  }
  SECTION("a forged or incomplete rights record cannot release the file")
  {
    auto altered = rec;
    altered.remove("license");
    writeFile(f.receipt, QJsonDocument{altered}.toJson());
    CHECK(f.installed().isEmpty());
    CHECK(Freesound::Original::mediaCreditForFile(f.file, f.root).credit.isEmpty());
  }
  SECTION("a dangling receipt can be reconciled only with the original bytes")
  {
    REQUIRE(QFile::remove(f.file));
    CHECK(f.installed().isEmpty());
    f.network.responses = {{}};
    f.run();
    CHECK(f.local == f.file);
    CHECK(f.installed() == f.file);
  }
}

TEST_CASE(
    "Freesound reconciles a pilot sidecar in place, only after an authenticated byte "
    "comparison",
    "[freesound]")
{
  ensureApp();
  Fixture f;
  REQUIRE(QDir{}.mkpath(f.metadata));
  const QString old = f.media + "/42 - Old title.wav";
  const QByteArray pilot
      = R"({"id":42,"file":"42 - Old title.wav","username":"artist","user_note":"Keep this annotation"})";
  writeFile(f.receipt, pilot);
  auto bytes = wave();
  SECTION("same bytes") { }
  SECTION("same size but different audio")
  {
    bytes.back() = 42;
  }
  writeFile(old, bytes);
  CHECK(f.installed().isEmpty());
  CHECK(Freesound::Original::mediaCreditForFile(old, f.root).credit.isEmpty());
  f.network.responses = {{}};
  f.run();
  REQUIRE(f.error.isEmpty());
  REQUIRE(!f.local.isEmpty());
  CHECK((f.local == old) == (bytes == wave()));
  CHECK(f.installed() == f.local);
  CHECK(
      Freesound::Original::mediaCreditForFile(f.local, f.root).credit
      == Freesound::Original::credits(f.sound));
  CHECK(readFile(f.local) == wave());
  CHECK(readFile(old) == bytes);
  CHECK(readFile(f.receipt) == pilot);
}

TEST_CASE("Freesound rejects bad replies before publishing anything", "[freesound]")
{
  ensureApp();
  Fixture f;
  Response r;
  SECTION("insecure redirect")
  {
    r.status = 302;
    r.location = "http://cdn.example.invalid/file";
  }
  SECTION("redirect with embedded credentials")
  {
    r.status = 302;
    r.location = "https://other:pass@example.invalid/file";
  }
  SECTION("quota")
  {
    r.status = 429;
  }
  SECTION("partial response")
  {
    r.status = 206;
  }
  SECTION("HTTP length differs")
  {
    r.declaredLength = QByteArray::number(f.sound.size + 10);
  }
  SECTION("oversized chunked stream")
  {
    r.body += 'x';
  }
  SECTION("truncated chunked stream")
  {
    r.body.chop(1);
  }
  SECTION("HTML Content-Type")
  {
    r.mime = "text/html";
  }
  SECTION("JSON with audio headers")
  {
    r.body = QByteArray(f.sound.size, ' ');
    r.body.replace(0, 2, "{}");
  }
  SECTION("RIFF video")
  {
    r.body.replace(8, 4, "AVI ");
  }
  SECTION("different valid audio extension")
  {
    f.sound.type = "flac";
  }
  SECTION("missing WAVE sample data")
  {
    r.body.replace(36, 4, "JUNK");
  }
  SECTION("truncated RIFF chunk")
  {
    r.body.replace(40, 4, QByteArray(4, '\xff'));
  }
  SECTION("unrecognized Ogg payload")
  {
    f.sound.type = "ogg";
    r.body = QByteArray(f.sound.size, '\0');
    r.body.replace(0, 4, "OggS");
    r.body[5] = 2;
    r.body[26] = 1;
    r.body[27] = 7;
    r.body.replace(28, 7, "\x80theora");
  }
  SECTION("fake MP4 ftyp")
  {
    f.sound.type = "m4a";
    r.body.replace(4, 4, "ftyp");
  }
  SECTION("only an MP3 ID3 marker")
  {
    f.sound.type = "mp3";
    r.body.replace(0, 3, "ID3");
  }
  f.network.responses = {r};
  f.run();
  CHECK(!f.error.isEmpty());
  CHECK(f.local.isEmpty());
  CHECK(!QFileInfo::exists(f.file));
  CHECK(!QFileInfo::exists(f.receipt));
  CHECK(f.installed().isEmpty());
  CHECK(QDir{f.metadata}.entryList(QDir::Files | QDir::Hidden).isEmpty());
}

TEST_CASE(
    "Freesound rejects filesystem escapes, cancellation and missing rights",
    "[freesound]")
{
  ensureApp();
  Fixture f;
#ifdef Q_OS_UNIX
  SECTION("a link above a missing configured root is a legitimate volume location")
  {
    QTemporaryDir volume;
    REQUIRE(volume.isValid());
    const QString link = f.root + "/volume";
    REQUIRE(QFile::link(volume.path(), link));
    f.root = link + "/packages/user";
    f.network.responses = {{}};
    f.run();
    REQUIRE(f.error.isEmpty());
    CHECK(f.installed() == f.local);
    CHECK(
        Freesound::Original::mediaCreditForFile(
            f.root + "/medias/Freesound/42 - Bell.wav", f.root).credit
        == Freesound::Original::credits(f.sound));
  }
  SECTION("a replaced destination tree cannot receive a pending transfer")
  {
    f.network.responses = {{}};
    f.start();
    REQUIRE(QDir{}.rename(f.media, f.media + "-moved"));
    REQUIRE(QDir{}.mkpath(f.metadata));
    QCoreApplication::processEvents();
    CHECK(!f.error.isEmpty());
    CHECK(!QFileInfo::exists(f.file));
    CHECK(!QFileInfo::exists(f.receipt));
  }
#endif
  SECTION("unknown license or unbounded file size")
  {
    f.sound.license = QUrl{"https://example.invalid/unknown"};
    f.run();
    CHECK(f.local.isEmpty());
    CHECK(!f.error.isEmpty());
    CHECK(f.network.requests.isEmpty());
  }
  SECTION("advertised size exceeds policy")
  {
    f.sound.size = Freesound::maxOriginalBytes + 1;
    f.run();
    CHECK(!f.error.isEmpty());
    CHECK(f.network.requests.isEmpty());
  }
  SECTION("cancellation of an open response has no late completion")
  {
    Response r;
    r.hold = true;
    f.network.responses = {r};
    f.start();
    QCoreApplication::processEvents();
    CHECK(f.calls == 0);
    f.original.cancel();
    QCoreApplication::processEvents();
    CHECK(f.calls == 0);
    CHECK(QDir{f.metadata}.entryList(QDir::Files | QDir::Hidden).isEmpty());
    CHECK(!QFileInfo::exists(f.file));
  }
#ifdef Q_OS_UNIX
  SECTION("redirected media ancestor")
  {
    QTemporaryDir outside;
    REQUIRE(QFile::link(outside.path(), f.root + "/medias"));
    f.run();
    CHECK(!f.error.isEmpty());
    CHECK(f.network.requests.isEmpty());
    CHECK(!QFileInfo::exists(outside.filePath("Freesound")));
  }
  SECTION("dangling target link")
  {
    REQUIRE(QDir{}.mkpath(f.media));
    REQUIRE(QFile::link(f.root + "/outside", f.file));
    f.run();
    CHECK(!f.error.isEmpty());
    CHECK(f.network.requests.isEmpty());
    CHECK(QFileInfo{f.file}.isSymLink());
  }
#endif
  SECTION("artist-owned directory prevents committing a companion receipt")
  {
    REQUIRE(QDir{}.mkpath(f.metadata + "/42 - Bell.wav.score-original.json"));
    writeFile(f.receipt, "artist notes");
    f.network.responses = {{}};
    f.run();
    CHECK(!f.error.isEmpty());
    CHECK(!QFileInfo::exists(f.file));
    CHECK(readFile(f.receipt) == "artist notes");
  }
}
