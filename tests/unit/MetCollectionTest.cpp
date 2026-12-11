#include <Library/Met/Collection.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
using namespace Library::Met;
// Rights and source snapshot, not a claim about current live availability:
// https://collectionapi.metmuseum.org/public/collection/v1/objects/212157
// met-212157.jpg is the original Open Access JPEG returned by primaryImage, not a preview.
QJsonObject spoon()
{
  return {{"objectID", 212157}, {"isPublicDomain", true},
          {"title", "Souvenir spoon with green postage stamp and postmark for Wiesbaden"},
          {"artistDisplayName", ""}, {"creditLine", "Gift of Sir William H. Redding, in memory of his wife, 1900"},
          {"repository", "Metropolitan Museum of Art, New York, NY"}, {"rightsAndReproduction", ""},
          {"metadataDate", "2023-01-07T04:47:38.72Z"}, {"objectURL", "https://www.metmuseum.org/art/collection/search/212157"},
          {"primaryImageSmall", "https://images.metmuseum.org/CRDImages/es/web-large/SFES2788D.jpg"},
          {"primaryImage", "https://images.metmuseum.org/CRDImages/es/original/SFES2788D.jpg"}};
}
QByteArray payload()
{
  const QDir here{QFileInfo{QString::fromUtf8(__FILE__)}.absolutePath()};
  QFile f{here.filePath(QStringLiteral("../testdata/met-212157.jpg"))};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}
void app()
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "met-receipt-test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance{argc, argv};
  }
}
}

TEST_CASE("Met resolves only its exact canonical artwork and original-image rights", "[library][met]")
{
  const auto item = review(212157, spoon());
  REQUIRE(item.blocker().isEmpty());
  CHECK(objectId(item.page) == 212157);
  CHECK(item.preview == QUrl{"https://images.metmuseum.org/CRDImages/es/web-large/SFES2788D.jpg"});
  CHECK(stillEligible(item, review(212157, spoon())));
  CHECK(item.credit().contains("Sir William H. Redding"));
  CHECK(item.credit().contains("Artist not recorded"));
  CHECK(item.credit().contains(item.page.toString()));
  CHECK(item.credit().contains(license));
  CHECK(objectId(QUrl{"https://www.metmuseum.org.evil.invalid/art/collection/search/212157"}) == 0);
  CHECK(objectId(QUrl{"https://www.metmuseum.org/art/collection/search/212157?tracking=1"}) == 0);
  CHECK(objectId(QUrl{"https://user@www.metmuseum.org/art/collection/search/212157"}) == 0);
  CHECK(objectId(QUrl{"https://www.metmuseum.org/art/collection/search/0212157"}) == 0);
}

TEST_CASE("Met denies missing, non-eligible and changed source information", "[library][met]")
{
  auto json = spoon();
  const auto reviewed = review(212157, json);
  SECTION("non-public-domain, even if a JPEG URL remains") { json["isPublicDomain"] = false; }
  SECTION("no public-domain declaration") { json.remove("isPublicDomain"); }
  SECTION("untyped public-domain declaration") { json["isPublicDomain"] = "true"; }
  SECTION("no original supplied") { json["primaryImageSmall"] = json.take("primaryImage"); }
  SECTION("separate rights claim") { json["rightsAndReproduction"] = "Copyright notice"; }
  SECTION("off-site image") { json["primaryImage"] = "https://elsewhere.invalid/CRDImages/image.jpg"; }
  SECTION("a thumbnail is not an original") { json["primaryImage"] = "https://images.metmuseum.org/CRDImages/es/web-large/SFES2788D.jpg"; }
  SECTION("an image path cannot traverse out of the collection") { json["primaryImage"] = "https://images.metmuseum.org/CRDImages/../other.jpg"; }
  SECTION("a missing artist field is not a museum declaration of an unknown artist") { json.remove("artistDisplayName"); }
  SECTION("do not discard an overlong artist credit") { json["artistDisplayName"] = QString(2049, QLatin1Char('a')); }
  SECTION("wrong object or page") { json["objectID"] = 212150; }
  SECTION("no museum credit line") { json.remove("creditLine"); }
  SECTION("image URL changed while both records remained eligible")
  {
    json["primaryImage"] = "https://images.metmuseum.org/CRDImages/es/original/SFES2789D.jpg";
    REQUIRE(review(212157, json).blocker().isEmpty());
    CHECK_FALSE(stillEligible(reviewed, review(212157, json)));
    return;
  }
  SECTION("credit changed while both records remained eligible")
  {
    json["creditLine"] = "Revised credit";
    CHECK_FALSE(stillEligible(reviewed, review(212157, json)));
    return;
  }
  const auto denied = review(212157, json);
  REQUIRE_FALSE(denied.blocker().isEmpty());
  CHECK(denied.preview.isEmpty());
  CHECK_FALSE(stillEligible(denied, denied));
  CHECK_FALSE(stillEligible(reviewed, denied));
  QTemporaryDir root;
  REQUIRE_FALSE(publish(denied, {}, root.path()).error.isEmpty());
  CHECK_FALSE(QFileInfo::exists(root.filePath("medias")));
}

TEST_CASE("Met previews use only the museum display rendition", "[library][met]")
{
  auto json = spoon();
  SECTION("absent display image") { json.remove("primaryImageSmall"); }
  SECTION("external image host") { json["primaryImageSmall"] = "https://evil.invalid/CRDImages/es/web-large/image.jpg"; }
  SECTION("URL with credentials") { json["primaryImageSmall"] = "https://user@images.metmuseum.org/CRDImages/es/web-large/image.jpg"; }
  SECTION("path traversal") { json["primaryImageSmall"] = "https://images.metmuseum.org/CRDImages/es/web-large/../image.jpg"; }
  SECTION("original in the display field") { json["primaryImageSmall"] = json["primaryImage"].toString(); }
  const auto item = review(212157, json);
  CHECK(item.blocker().isEmpty()); // The separately verified original is still importable.
  CHECK(item.preview.isEmpty());
}

TEST_CASE("Met previews decode bounded JPEG pixels in memory", "[library][met]")
{
  app();
  const auto jpeg = payload();
  const auto image = decodePreview(jpeg);
  REQUIRE_FALSE(image.isNull());
  CHECK(image.width() <= 480);
  CHECK(image.height() <= 480);
  CHECK(decodePreview("<html/>").isNull());
  CHECK(decodePreview(jpeg.chopped(3)).isNull());
  CHECK(decodePreview(QByteArray(previewLimit + 1, 'x')).isNull());
}

TEST_CASE("Met publishes an original JPEG and verifiable offline museum credit together", "[library][met]")
{
  app();
  const auto item = review(212157, spoon());
  auto image = payload();
  constexpr auto pinned = "dfd888df272231ad49fc43098bad4519a23d22cdabb0d6194f06fa1d3c526200";
  REQUIRE(QCryptographicHash::hash(image, QCryptographicHash::Sha256).toHex() == pinned);
  QTemporaryDir root;
  REQUIRE(root.isValid());
  SECTION("HTML cannot substitute for an original")
  {
    CHECK_FALSE(publish(item, "<html/>", root.path()).error.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias"))); return;
  }
  SECTION("truncated JPEG cannot earn a receipt")
  {
    image.chop(3);
    CHECK_FALSE(publish(item, image, root.path()).error.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root.filePath("medias"))); return;
  }
  const auto result = publish(item, image, root.path());
  INFO(result.error.toStdString());
  REQUIRE(result.error.isEmpty());
  REQUIRE_FALSE(result.path.isEmpty());
  const auto proof = verify(result.path, root.path());
  CHECK(proof.sha256 == pinned);
  CHECK(proof.credit == item.credit());
  CHECK(publish(item, image, root.path()).path == result.path);
  SECTION("same-sized local modification cannot earn credit or be silently replaced")
  {
    QFile file{result.path};
    REQUIRE(file.open(QIODevice::ReadWrite)); REQUIRE(file.write("!") == 1); file.close();
    CHECK(verify(result.path, root.path()).credit.isEmpty());
    CHECK_FALSE(publish(item, image, root.path()).error.isEmpty());
    REQUIRE(file.open(QIODevice::ReadOnly)); CHECK(file.read(1) == "!");
  }
  SECTION("modified receipt cannot authorize distribution")
  {
    QFile note{QFileInfo{result.path}.dir().filePath(".receipt.json")};
    REQUIRE(note.open(QIODevice::ReadWrite));
    auto obj = QJsonDocument::fromJson(note.readAll()).object();
    REQUIRE(obj["variant"].toString() == "primaryImage");
    obj["credit"] = "Different attribution";
    REQUIRE(note.resize(0)); REQUIRE(note.seek(0));
    REQUIRE(note.write(QJsonDocument{obj}.toJson()) > 0); note.close();
    CHECK(verify(result.path, root.path()).credit.isEmpty());
    CHECK_FALSE(publish(item, image, root.path()).error.isEmpty());
  }
  SECTION("a newly reviewed credit receives a separate revision")
  {
    auto json = spoon(); json["creditLine"] = "Updated credit from the museum";
    const auto changed = publish(review(212157, json), image, root.path());
    REQUIRE(changed.error.isEmpty()); CHECK(changed.path != result.path);
    CHECK(verify(result.path, root.path()).credit == proof.credit);
    CHECK(verify(changed.path, root.path()).credit.contains("Updated credit"));
  }
}
