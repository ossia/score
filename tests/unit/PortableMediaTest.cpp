#include <Library/PortableMedia.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
void put(const QString& path, QByteArrayView bytes)
{
  REQUIRE(QDir{}.mkpath(QFileInfo{path}.absolutePath()));
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes.data(), bytes.size()) == bytes.size());
}
}
TEST_CASE("A collected scene keeps its exact companions and credits offline", "[library][portable]")
{
  using namespace Library::PortableMedia;
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  auto root = tmp.filePath("Project"), library = tmp.filePath("Library");
  const QString source = library + "/Object/scene.gltf";
  const QString rel = "buffers/positions.bin";
  const QString buf = QFileInfo{source}.dir().filePath(rel);
  put(source, R"({"asset":{"version":"2.0"},"buffers":[{"uri":"buffers/positions.bin","byteLength":12}]})");
  put(buf, QByteArray(12, '\0'));
  put(root + "/project.score", "{}");
  Library::MediaCredit record{"Artist — specimen\nSource: https://example.org/specimen\nCC BY 4.0", digest(source), true, {{rel, digest(buf)}}};
  auto copy = [&] { return collect(root, source, score::FileKind::Model3D, record, {rel}); };
  SECTION("a referenced verified unit can move with the score")
  {
    const auto result = copy();
    INFO(result.error.toStdString());
    REQUIRE(result.error.isEmpty());
    REQUIRE(copy().path == result.path);
    const auto stored = score::relativizeFilePath(result.path, {root + "/project.score", library});
    REQUIRE(score::isProjectRelativePath(stored));
    REQUIRE(QDir{library}.removeRecursively());
    const QString moved = tmp.filePath("Moved");
    REQUIRE(QDir{}.rename(root, moved));
    const auto path = score::locateFilePath(stored, {moved + "/project.score", {}});
    CHECK(digest(path) == record.sha256);
    const auto companion = QFileInfo{path}.dir().filePath(rel);
    CHECK(digest(companion) == record.companions.value(rel));
    CHECK(readCredit(moved, path) == record.credit);
    CHECK(readCredit(moved, companion).isEmpty());
    put(companion, QByteArray(12, 'x'));
    CHECK(readCredit(moved, path).isEmpty());
  }
  SECTION("unknown or restricted rights do not copy")
  {
    record.projectCopy = false;
    CHECK_FALSE(copy().error.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root + "/Discover Media"));
    record.projectCopy = true;
    record.companions.clear();
    CHECK_FALSE(copy().error.isEmpty());
  }
  SECTION("cancellation, changed bytes and a missing companion do not publish a unit")
  {
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(collect(root, source, score::FileKind::Model3D, record, {rel}, stop.get_token()).error.isEmpty());
    put(buf, QByteArray(12, 'x'));
    CHECK_FALSE(copy().error.isEmpty());
    REQUIRE(QFile::remove(buf));
    CHECK_FALSE(copy().error.isEmpty());
    CHECK(QDir{root + "/Discover Media"}.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
  }
  SECTION("even a known digest cannot authorize climbing outside the media root")
  {
    record.companions.insert("../Object/buffers/positions.bin", digest(buf));
    CHECK_FALSE(copy().error.isEmpty());
  }
#if defined(Q_OS_UNIX)
  SECTION("a symlinked companion is not followed")
  {
    const auto outside = tmp.filePath("elsewhere.bin");
    REQUIRE(QFile::rename(buf, outside));
    REQUIRE(QFile::link(outside, buf));
    CHECK_FALSE(copy().error.isEmpty());
  }
#endif
}
