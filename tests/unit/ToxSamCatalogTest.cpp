#include <Library/ToxSam/Catalog.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
using namespace Library::ToxSam;
// Original 512px display PNG and self-contained, 16-vertex GLB from the pinned
// Polygonal Mind lunar-year collection (CC0); not substitutes or synthetic bytes.
QByteArray sample(const QString& filename)
{
  QDir root{QFileInfo{QString::fromUtf8(__FILE__)}.absolutePath()};
  QFile f{root.filePath(QStringLiteral("../../src/plugins/score-plugin-library/Library/ToxSam/fixtures/") + filename)};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}
void app()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "tox-sam-test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication application{argc, argv};
  }
}
}

TEST_CASE("ToxSam searches the published catalog, including collection-specific tags", "[library][toxsam]")
{
  REQUIRE(collections().size() == 18);
  REQUIRE(assets().size() == 991);
  for(int i = 0; i < int(collections().size()); ++i)
  {
    const auto& p = collections()[i];
    CHECK(QByteArrayView{p.license} == "CC0");
    CHECK(QByteArrayView{p.creator} == "Polygonal Mind");
    CHECK_FALSE(search(i, {}).isEmpty());
  }
  const auto lights = search(-1, "cEiling Light");
  REQUIRE(lights.size() == 1);
  const auto& a = assets()[lights.front()];
  CHECK(QByteArrayView{a.id} == "lunar-year-052");
  CHECK(search(a.collection, "UpperLights02") == lights);
  CHECK(search(0, "UpperLights02").isEmpty());
  CHECK(search(-1, "Creature").size() == 60);
  CHECK(search(-1, "Park Furniture").size() == 10);
  CHECK(search(-1, "notinpublishedmetadata").isEmpty());
  CHECK(url(a, false).toString() == "https://raw.githubusercontent.com/ToxSam/cc0-models-Polygonal-Mind/56db2d4088512531a070d0bf3eb9d284d077528d/projects/lunar-year/UpperLights02.glb");
  CHECK(url(a, true).path().endsWith("/UpperLights02_thumbnail.png"));
  CHECK(blocker(a).isEmpty());
  bool haveOversize = false;
  for(const auto& entry : assets()) if(entry.size > modelLimit) { haveOversize = true; CHECK_FALSE(blocker(entry).isEmpty()); }
  CHECK(haveOversize);
}

TEST_CASE("ToxSam verifies the actual pinned preview and selected GLB offline", "[library][toxsam]")
{
  app();
  QTemporaryDir root;
  REQUIRE(root.isValid());
  const auto found = search(-1, "lunar-year-052");
  REQUIRE(found.size() == 1);
  const auto index = found.front();
  const auto& a = assets()[index];
  auto glb = sample("UpperLights02.glb");
  auto png = sample("UpperLights02_thumbnail.png");
  REQUIRE(a.size == 1776);
  REQUIRE(a.previewSize == 11685);
  const auto expectedHash = QByteArrayLiteral("44fe93b931981a1d019908beb5a21e81eeaddee09cada569f0c5484527cf7853");
  REQUIRE(QCryptographicHash::hash(glb, QCryptographicHash::Sha256).toHex() == expectedHash);
  CHECK(previewImage(a, png).size() == QSize{512, 512});
  CHECK_FALSE(QFileInfo::exists(root.filePath("medias")));

  SECTION("tampered or truncated thumbnails are not decoded as the published preview")
  {
    png[64] ^= 1;
    CHECK(previewImage(a, png).isNull());
    png.chop(2);
    CHECK(previewImage(a, png).isNull());
    CHECK(previewImage(a, glb).isNull());
  }
  SECTION("publish only intact mesh bytes, never the display PNG, an HTML response or the wrong row")
  {
    CHECK(publish(index, png, root.path()).path.isEmpty());
    CHECK(publish(index, QByteArray(a.size, '<'), root.path()).path.isEmpty());
    CHECK(publish(0, glb, root.path()).path.isEmpty());
    glb[glb.size() - 1] ^= 1;
    CHECK(publish(index, glb, root.path()).path.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias/ToxSam/lunar-year-052")));
  }
  SECTION("cancelled before publication")
  {
    std::stop_source stop;
    stop.request_stop();
    auto result = publish(index, glb, root.path(), stop.get_token());
    CHECK(result.path.isEmpty()); CHECK_FALSE(result.error.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias")));
  }
#ifdef Q_OS_UNIX
  SECTION("a linked media folder cannot redirect import outside the library")
  {
    QTemporaryDir outside;
    REQUIRE(outside.isValid());
    REQUIRE(QFile::link(outside.path(), root.filePath("medias")));
    CHECK(publish(index, glb, root.path()).path.isEmpty());
    CHECK_FALSE(QFileInfo::exists(outside.filePath("ToxSam")));
  }
#endif
  SECTION("asset and attribution receipt travel together and are verified from disk")
  {
    const auto installed = publish(index, glb, root.path());
    INFO(installed.error.toStdString());
    REQUIRE(installed.error.isEmpty());
    REQUIRE(installed.path == root.filePath("medias/ToxSam/lunar-year-052/UpperLights02.glb"));
    const auto credit = verify(installed.path, root.path());
    REQUIRE(credit.sha256 == expectedHash);
    CHECK(credit.projectCopy); CHECK(credit.companions.isEmpty());
    CHECK(credit.credit.contains("Polygonal Mind"));
    CHECK(credit.credit.contains("https://creativecommons.org/publicdomain/zero/1.0/"));
    CHECK(credit.credit.contains("/lunar-year/UpperLights02.glb"));
    CHECK(publish(index, glb, root.path()).path == installed.path);
    QTemporaryDir other;
    CHECK(verify(installed.path, other.path()).credit.isEmpty());
    SECTION("changed model cannot retain its receipt or be overwritten")
    {
      QFile f{installed.path};
      REQUIRE(f.open(QIODevice::ReadWrite));
      REQUIRE(f.write("x") == 1); f.close();
      CHECK(verify(installed.path, root.path()).credit.isEmpty());
      auto refused = publish(index, glb, root.path());
      CHECK(refused.path.isEmpty()); CHECK_FALSE(refused.error.isEmpty());
      REQUIRE(f.open(QIODevice::ReadOnly)); CHECK(f.read(1) == "x");
    }
    SECTION("changed receipt is not a grant of rights")
    {
      QFile f{root.filePath("medias/ToxSam/lunar-year-052/.receipt.json")};
      REQUIRE(f.open(QIODevice::ReadOnly)); auto doc = QJsonDocument::fromJson(f.readAll()).object(); f.close();
      doc["license"] = "CC-BY";
      REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      REQUIRE(f.write(QJsonDocument{doc}.toJson()) > 0); f.close();
      CHECK(verify(installed.path, root.path()).credit.isEmpty());
      CHECK(publish(index, glb, root.path()).path.isEmpty());
    }
  }
}
