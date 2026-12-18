#include <Library/DiscoverImport.hpp>
#include <Library/Objaverse/Catalog.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <utility>

namespace
{
using namespace Library::Objaverse;
constexpr auto uid = "045b91b6257141d285c74a6bf1fceb9c";
constexpr auto sha = "0be5f124dabf04a4365b4ab256c1817ccd09ce53a11704156e0259bfe55807d2";
constexpr auto bookPreview = "https://media.sketchfab.com/models/045b91b6257141d285c74a6bf1fceb9c/thumbnails/45fbab1a2d594350b35dfb2b88fa3369/720x405.jpeg";

void createApp()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "objaverse-catalog-test";
    static char* argv[]{name, nullptr};
    static QCoreApplication app{argc, argv};
  }
}
}

TEST_CASE("Objaverse finds pinned licensed models by LVIS category, title, creator and UID", "[discover][objaverse]")
{
  createApp();
  const auto& catalog = Catalog::get();
  REQUIRE(catalog.count() == 40356);
  REQUIRE(catalog.categories().size() == 1154);
  auto found = catalog.search("bOok01 moyicat", "book");
  REQUIRE(found.size() == 1);
  const auto& book = *found.front();
  CHECK(book.uid == uid);
  CHECK(catalog.find(uid) == &book);
  CHECK(catalog.search(uid, {}) == found);
  CHECK(catalog.search("Book01", "bell").isEmpty());
  CHECK(catalog.search("", "piano").size() > pageSize);
  CHECK(book.thumbnail() == QUrl{QString::fromLatin1(bookPreview)});
  CHECK(book.title == "Book01 0.1x0.2x0.3");
  CHECK(book.creator == "moyicat");
  CHECK(book.size == 5864);
  CHECK(book.sha256 == sha);
  Publication publication{book};
  const auto& a = publication.asset;
  CHECK(QByteArrayView{a.fileName} == "Book01 0.1x0.2x0.3.glb");
  CHECK(QByteArrayView{a.licenseUrl} == "https://creativecommons.org/licenses/by/4.0/");
  CHECK(QByteArrayView{a.attribution}.contains("https://sketchfab.com/moyicat"));
  CHECK(QByteArrayView{a.attribution}.contains("metadata/000-000.json.gz#045b91b6257141d285c74a6bf1fceb9c"));
  CHECK(QByteArrayView{a.downloadUrl} == "https://huggingface.co/datasets/allenai/objaverse/resolve/556637099bf4fa79ea7b239d0d9c328b8a2e9ac8/glbs/000-000/045b91b6257141d285c74a6bf1fceb9c.glb");
}

TEST_CASE("Objaverse titles become portable GLB names without changing the remote ID", "[discover][objaverse]")
{
  const auto& catalog = Catalog::get();
  for(const auto& [id, name] : {std::pair{"a9a7aab6a54748bca8496fb06eced203", "BAGIAN-BAGIAN AVOMETER.glb"},
                               std::pair{"47678170ffaa4de19a0c13608a3f9367", "1_3.glb"},
                               std::pair{"02230deb5a8c4050824692b2ca4e9ba1", "Book.glb"},
                               std::pair{"0cae68e893dc4d94bf2013a02789efe6", "Book.glb"}})
  {
    const auto* record = catalog.find(id);
    REQUIRE(record);
    Publication publication{*record};
    CHECK(QByteArrayView{publication.asset.fileName} == name);
    CHECK(QByteArrayView{publication.asset.id} == id);
  }
}

TEST_CASE("Objaverse thumbnail refresh accepts only the selected public model's bounded image", "[discover][objaverse]")
{
  // Projection of the public Book01 publication: the old-style dimension-based filename is real.
  QByteArray data = R"({"uid":"045b91b6257141d285c74a6bf1fceb9c","isAgeRestricted":false,"thumbnails":{"images":[{"width":720,"height":405,"size":6792,"url":"URL"}]}})";
  data.replace("URL", bookPreview);
  REQUIRE(refreshedThumbnail(uid, data) == QUrl{QString::fromLatin1(bookPreview)});
  CHECK(refreshedThumbnail("035940399e0f492ba614817a99243eb0", data).isEmpty());
  CHECK(refreshedThumbnail(uid, QByteArray{data}.replace(".jpeg", ".jpeg?url=test")).isEmpty());
  CHECK(refreshedThumbnail(uid, QByteArray{data}.replace("media.sketchfab.com", "example.com")).isEmpty());
  CHECK(refreshedThumbnail(uid, QByteArray{data}.replace("6792", "524288")).isEmpty());
  CHECK(refreshedThumbnail(uid, QByteArray{data}.replace("false", "true")).isEmpty());
}

TEST_CASE("Objaverse verifies the actual chosen book before issuing its import receipt", "[discover][objaverse]")
{
  createApp();
  QTemporaryDir root;
  REQUIRE(root.isValid());
  const auto* record = Catalog::get().find(uid);
  REQUIRE(record);
  Publication publication{*record};
  const auto& a = publication.asset;
  // Unmodified fixture: Book01 0.1x0.2x0.3 by moyicat, CC BY 4.0.
  // https://sketchfab.com/3d-models/045b91b6257141d285c74a6bf1fceb9c
  // https://creativecommons.org/licenses/by/4.0/ ; pinned origin above and in asset.extras.
  const QDir tests{QFileInfo{QString::fromUtf8(__FILE__)}.absolutePath()};
  QFile fixture{tests.filePath("../../src/plugins/score-plugin-library/Library/Objaverse/fixtures/Book01.glb")};
  REQUIRE(fixture.open(QIODevice::ReadOnly));
  auto bytes = fixture.readAll();
  REQUIRE(bytes.size() == a.size);
  REQUIRE(bytes.startsWith("glTF"));
  REQUIRE(bytes.contains("CC-BY-4.0"));
  const auto folder = root.filePath("medias/Objaverse/" + QString::fromLatin1(uid));
  REQUIRE(QDir{}.mkpath(folder));
  const auto path = QDir{folder}.filePath(QString::fromUtf8(a.fileName));
  bool tampered = false;
  SECTION("the titled GLB is adopted without a network request") { }
  SECTION("a same-length substitution earns no receipt") { bytes[100] ^= 1; tampered = true; }
  QFile file{path};
  REQUIRE(file.open(QIODevice::WriteOnly));
  REQUIRE(file.write(bytes) == bytes.size());
  file.close();
  Library::DiscoverImport importer;
  QEventLoop loop;
  QTimer timer; timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  QString imported, error;
  importer.start(a, root.path(), [&](QString result, QString err) { imported = result; error = err; loop.quit(); });
  timer.start(3000);
  loop.exec();
  REQUIRE(timer.isActive());
  QFile receipt{QDir{folder}.filePath(QStringLiteral(".metadata/%1.json").arg(QString::fromLatin1(uid)))};
  if(tampered)
  {
    CHECK(imported.isEmpty()); CHECK_FALSE(error.isEmpty()); CHECK_FALSE(receipt.exists());
    CHECK(Library::DiscoverImport::installedPath(a, root.path()).isEmpty());
  }
  else
  {
    CHECK(error.isEmpty()); REQUIRE(imported == path);
    CHECK(Library::DiscoverImport::installedPath(a, root.path()) == path);
    REQUIRE(receipt.open(QIODevice::ReadOnly));
    const auto obj = QJsonDocument::fromJson(receipt.readAll()).object();
    CHECK(obj.value("name").toString() == record->title);
    CHECK(obj.value("path").toString() == QDir{root.path()}.relativeFilePath(path));
    CHECK(obj.value("id").toString() == uid); CHECK(obj.value("sha256").toString() == sha);
    CHECK(obj.value("creator").toString() == "moyicat"); CHECK(obj.value("licenseUrl").toString() == QString::fromLatin1(a.licenseUrl));
  }
}
