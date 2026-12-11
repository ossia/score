#include <Library/DiscoverAsset.hpp>
#include <Library/DiscoverImport.hpp>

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
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
void ensureApp()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "discover-import-test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication app{argc, argv};
  }
}

template <typename Predicate>
bool waitFor(Predicate ready)
{
  QElapsedTimer timer;
  timer.start();
  while(!ready() && timer.elapsed() < 3000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
  return ready();
}

void writeFile(const QString& path, const QByteArray& data)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(data) == data.size());
}

QByteArray readFile(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}

struct Loopback final : QNetworkAccessManager
{
  QTcpServer server;
  QByteArray bytes;
  int requests{}, responses{};
  QByteArray location{"https://example.invalid/other"};
  int redirects{};
  bool hold{};
  QTcpSocket* held{};

  Loopback()
  {
    setProxy(QNetworkProxy::NoProxy);
    REQUIRE(server.listen(QHostAddress::LocalHost));
    connect(&server, &QTcpServer::newConnection, this, [this] {
      auto* s = server.nextPendingConnection();
      connect(s, &QTcpSocket::readyRead, this, [this, s] {
        if(!s->peek(s->bytesAvailable()).contains("\r\n\r\n"))
          return;
        s->readAll();
        ++responses;
        if(responses <= redirects)
          s->write("HTTP/1.1 302 Found\r\nLocation: " + location + "\r\nContent-Length: 0\r\n\r\n");
        else
        {
          s->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(bytes.size()) + "\r\n\r\n");
          s->write(hold ? bytes.left(2) : bytes);
        }
        if(hold)
          held = s;
        else
          s->disconnectFromHost();
      });
    });
  }

  QNetworkReply* createRequest(Operation op, const QNetworkRequest& request, QIODevice* outgoing) override
  {
    ++requests;
    auto local = request;
    local.setUrl(QUrl{QStringLiteral("http://127.0.0.1:%1/model").arg(server.serverPort())});
    return QNetworkAccessManager::createRequest(op, local, outgoing);
  }
};

struct Fixture
{
  QTemporaryDir tmp;
  QString root = QFileInfo{tmp.path()}.canonicalFilePath();
  QString provider = root + "/medias/Sample";
  QString folder = provider + "/sample";
  QString file = folder + "/sample.glb";
  QString receipt = folder + "/.metadata/sample.json";
  QByteArray model = QByteArray::fromHex("676c544602000000300000001c0000004a534f4e")
                     + R"({"asset":{"version":"2.0"}} )";
  QByteArray sha = QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex();
  Library::DiscoverAsset asset{"sample", "Sample", "sample.glb", "https://example.invalid/pinned/model.glb",
                               "https://example.invalid/source", "Example Artist", "https://example.invalid/license",
                               model.size(), sha.constData(), "Sample", "CC0 1.0", "collection credit"};
  Loopback network;
  Library::DiscoverImport importer{nullptr, &network};
  int calls{};
  QString local, error;

  Fixture()
  {
    REQUIRE(tmp.isValid());
    network.bytes = model;
  }

  void start()
  {
    importer.start(asset, root, [this](QString path, QString err) {
      ++calls;
      local = path;
      error = err;
    });
  }

  void complete()
  {
    const int before = calls;
    start();
    REQUIRE(calls == before);
    REQUIRE(waitFor([&] { return calls == before + 1; }));
  }

  QString installed() { return Library::DiscoverImport::installedPath(asset, root); }
};
}

TEST_CASE("Discover publishes only pinned bytes and keeps their provenance offline", "[library][discover]")
{
  ensureApp();
  Fixture f;
  REQUIRE(f.installed().isEmpty());
  REQUIRE_FALSE(QFileInfo::exists(f.folder));
  REQUIRE(f.network.requests == 0);
  f.complete();
  INFO(f.error.toStdString());
  REQUIRE(f.error.isEmpty());
  REQUIRE(f.local == f.file);
  REQUIRE(f.installed() == f.file);
  REQUIRE(readFile(f.file) == f.model);
  auto record = QJsonDocument::fromJson(readFile(f.receipt)).object();
  REQUIRE(record["id"].toString() == f.asset.id);
  REQUIRE(record["sourceUrl"].toString() == f.asset.sourceUrl);
  REQUIRE(record["downloadUrl"].toString() == f.asset.downloadUrl);
  REQUIRE(record["creator"].toString() == f.asset.creator);
  REQUIRE(record["licenseUrl"].toString() == f.asset.licenseUrl);
  REQUIRE(record["sha256"].toString() == f.sha);
  REQUIRE(record["size"].toInteger() == f.model.size());

  SECTION("reuses a verified existing file")
  {
    f.complete();
    REQUIRE(f.local == f.file);
    REQUIRE(f.network.requests == 1);
  }
  SECTION("adopts a verified file after an interrupted receipt commit")
  {
    REQUIRE(QFile::remove(f.receipt));
    REQUIRE(f.installed().isEmpty());
    f.complete();
    REQUIRE(f.installed() == f.file);
    REQUIRE(f.network.requests == 1);
  }
  SECTION("does not adopt on filename, size or a stale receipt alone")
  {
    QByteArray edited = f.model;
    edited.back() = '!';
    writeFile(f.file, edited);
    f.complete();
    REQUIRE(f.local.isEmpty());
    REQUIRE_FALSE(f.error.isEmpty());
    REQUIRE(readFile(f.file) == edited);
    REQUIRE(f.network.requests == 1);
  }
  SECTION("does not overwrite an unrelated receipt")
  {
    writeFile(f.receipt, "my notes");
    REQUIRE(f.installed().isEmpty());
    f.complete();
    REQUIRE(f.local.isEmpty());
    REQUIRE_FALSE(f.error.isEmpty());
    REQUIRE(readFile(f.receipt) == "my notes");
    REQUIRE(readFile(f.file) == f.model);
    REQUIRE(f.network.requests == 1);
  }
}

TEST_CASE("Discover rejects corrupt, oversized, incomplete and redirected downloads", "[library][discover]")
{
  ensureApp();
  Fixture f;
  SECTION("same length, wrong hash") { f.network.bytes.front() = 'X'; }
  SECTION("too many bytes") { f.network.bytes.append('X'); }
  SECTION("too few bytes") { f.network.bytes.chop(1); }
  SECTION("redirect to another host") { f.network.redirects = 1; }
  f.complete();
  REQUIRE_FALSE(f.error.isEmpty());
  REQUIRE(f.local.isEmpty());
  REQUIRE_FALSE(QFileInfo::exists(f.file));
  REQUIRE_FALSE(QFileInfo::exists(f.receipt));
  REQUIRE(f.network.requests == 1);
  REQUIRE(QDir{f.folder}.entryList(QDir::Files | QDir::Hidden).isEmpty());
}

TEST_CASE("Discover follows one HTTPS redirect to a Hugging Face host", "[library][discover]")
{
  ensureApp();
  Fixture f;
  f.network.redirects = 1;
  SECTION("a signed delivery URL is followed but not recorded")
  {
    f.network.location = "https://cas-bridge.xethub.hf.co/xet-bridge-us/object?X-Amz-Signature=ephemeral";
    f.complete();
    INFO(f.error.toStdString());
    REQUIRE(f.local == f.file);
    REQUIRE(f.network.requests == 2);
    const auto bytes = readFile(f.receipt);
    auto record = QJsonDocument::fromJson(bytes).object();
    REQUIRE(record["provider"].toString() == "Sample");
    REQUIRE(record["attribution"].toString() == f.asset.attribution);
    REQUIRE(record["path"].toString() == "medias/Sample/sample/sample.glb");
    REQUIRE(!bytes.contains("ephemeral"));
  }
  SECTION("a second redirect is refused")
  {
    f.network.redirects = 2;
    f.network.location = "https://huggingface.co/again";
    f.complete();
    REQUIRE_FALSE(f.error.isEmpty());
    REQUIRE(f.network.requests == 2);
    REQUIRE(f.local.isEmpty());
  }
  SECTION("other locations are not requested")
  {
    for(const char* location : {"https://example.invalid/object", "http://cdn.hf.co/object",
                                "https://user@cdn.hf.co/object", "https://evilhf.co/object",
                                "https://hf.co.example.invalid/object"})
    {
      Fixture g;
      g.network.redirects = 1;
      g.network.location = location;
      g.complete();
      INFO(location);
      REQUIRE_FALSE(g.error.isEmpty());
      REQUIRE(g.network.requests == 1);
      REQUIRE(g.local.isEmpty());
    }
  }
}

TEST_CASE("Cancelling Discover drops a partial transfer and its stale callback", "[library][discover]")
{
  ensureApp();
  Fixture f;
  f.network.hold = true;
  f.start();
  REQUIRE(waitFor([&] { return f.network.responses == 1; }));
  f.importer.cancel();
  REQUIRE_FALSE(QFileInfo::exists(f.file));
  REQUIRE_FALSE(QFileInfo::exists(f.receipt));
  REQUIRE(QDir{f.folder}.entryList(QDir::Files | QDir::Hidden).isEmpty());

  f.network.hold = false;
  f.complete();
  REQUIRE(f.installed() == f.file);
  REQUIRE(f.calls == 1);
}

TEST_CASE("Discover preserves a file created while a download is in flight", "[library][discover]")
{
  ensureApp();
  Fixture f;
  f.network.hold = true;
  f.start();
  REQUIRE(waitFor([&] { return f.network.held != nullptr; }));
  writeFile(f.file, "artist's own file");
  f.network.held->write(f.model.mid(2));
  f.network.held->disconnectFromHost();
  REQUIRE(waitFor([&] { return f.calls == 1; }));
  REQUIRE(f.local.isEmpty());
  REQUIRE_FALSE(f.error.isEmpty());
  REQUIRE(readFile(f.file) == "artist's own file");
  REQUIRE_FALSE(QFileInfo::exists(f.receipt));
}

#ifdef Q_OS_UNIX
TEST_CASE("Discover rejects linked import directories and destination files", "[library][discover]")
{
  ensureApp();
  Fixture f;
  QTemporaryDir outside;
  REQUIRE(outside.isValid());
  SECTION("provider directory")
  {
    REQUIRE(QDir{}.mkpath(f.root + "/medias"));
    REQUIRE(QFile::link(outside.path(), f.provider));
  }
  SECTION("item directory")
  {
    REQUIRE(QDir{}.mkpath(f.provider));
    REQUIRE(QFile::link(outside.path(), f.folder));
  }
  SECTION("receipt directory")
  {
    REQUIRE(QDir{}.mkpath(f.folder));
    REQUIRE(QFile::link(outside.path(), f.folder + "/.metadata"));
  }
  SECTION("dangling media symlink")
  {
    REQUIRE(QDir{}.mkpath(f.folder));
    REQUIRE(QFile::link(outside.filePath("not-there"), f.file));
  }
  SECTION("dangling receipt symlink")
  {
    REQUIRE(QDir{}.mkpath(f.folder + "/.metadata"));
    REQUIRE(QFile::link(outside.filePath("not-there"), f.receipt));
  }
  f.complete();
  REQUIRE(f.installed().isEmpty());
  REQUIRE_FALSE(f.error.isEmpty());
  REQUIRE(f.network.requests == 0);
  REQUIRE(QDir{outside.path()}.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
}

TEST_CASE("Discover resolves a linked User Library root", "[library][discover]")
{
  ensureApp();
  Fixture f;
  QTemporaryDir links;
  REQUIRE(links.isValid());
  const auto linkedRoot = links.filePath("library");
  REQUIRE(QFile::link(f.root, linkedRoot));
  f.importer.start(f.asset, linkedRoot, [&](QString path, QString err) {
    ++f.calls;
    f.local = path;
    f.error = err;
  });
  REQUIRE(waitFor([&] { return f.calls == 1; }));
  INFO(f.error.toStdString());
  REQUIRE(f.local == f.file);
  REQUIRE(Library::DiscoverImport::installedPath(f.asset, linkedRoot) == f.file);
}
#endif
