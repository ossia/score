#include <Library/DiscoverImport.hpp>
#include <Library/DiscoverAsset.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("A replacement of the correct Objaverse length earns no museum receipt", "[discover][objaverse]")
{
  static int argc = 1;
  static char name[] = "objaverse-test";
  static char* argv[]{name, nullptr};
  if(!QCoreApplication::instance())
  {
    static QCoreApplication app{argc, argv};
  }
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  constexpr Library::DiscoverAsset a{
      .id = "035940399e0f492ba614817a99243eb0", .name = "Bronze bell", .fileName = "Bronze bell.glb",
      .downloadUrl = "https://huggingface.co/datasets/allenai/objaverse/resolve/556637099bf4fa79ea7b239d0d9c328b8a2e9ac8/glbs/000-000/035940399e0f492ba614817a99243eb0.glb",
      .sourceUrl = "https://sketchfab.com/3d-models/035940399e0f492ba614817a99243eb0",
      .creator = "The Hunt Museum", .licenseUrl = "https://creativecommons.org/publicdomain/zero/1.0/",
      .size = 11794152, .sha256 = "8b452e10e9b761b3e02a10c80a3f113ce9de7b6ba86a4c2c72d14ab485555473",
      .provider = "Objaverse", .licenseName = "CC0 1.0"};
  const auto folder = tmp.filePath("medias/Objaverse/035940399e0f492ba614817a99243eb0");
  REQUIRE(QDir{}.mkpath(folder));
  QFile file{QDir{folder}.filePath(QString::fromUtf8(a.fileName))};
  REQUIRE(file.open(QIODevice::WriteOnly));
  REQUIRE(file.write("mine") == 4);
  REQUIRE(file.resize(a.size));
  file.close();

  struct Offline final : QNetworkAccessManager
  {
    int requests{};
    QNetworkReply* createRequest(Operation op, const QNetworkRequest&, QIODevice* out) override
    {
      ++requests;
      return QNetworkAccessManager::createRequest(op, QNetworkRequest{QUrl{"data:,"}}, out);
    }
  } network;
  Library::DiscoverImport importer{nullptr, &network};
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  QString localPath, error;
  importer.start(a, tmp.path(), [&](QString path, QString err) {
    localPath = path;
    error = err;
    loop.quit();
  });
  timeout.start(3000);
  loop.exec();
  REQUIRE_FALSE(error.isEmpty());
  CHECK(network.requests == 0);
  CHECK(localPath.isEmpty());
  CHECK(Library::DiscoverImport::installedPath(a, tmp.path()).isEmpty());
  CHECK(QDir{folder + "/.metadata"}.entryList(QDir::Files | QDir::Hidden).isEmpty());
  REQUIRE(file.open(QIODevice::ReadOnly));
  CHECK(file.read(4) == "mine");
  CHECK(file.size() == a.size);
}
