#include <Library/Preview/Scene.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtEndian>

#include <catch2/catch_test_macros.hpp>

#include <bit>

namespace
{
void save(const QString& path, const QByteArray& bytes)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes) == bytes.size());
}

template <typename T>
void appendLE(QByteArray& b, T value)
{
  char data[sizeof(T)];
  qToLittleEndian<T>(value, data);
  b.append(data, sizeof(data));
}

QByteArray triangle()
{
  QByteArray b;
  for(float n : {0.f, 0.f, 0.f, 3.f, 0.f, 0.f, 0.f, 2.f, 0.f})
    appendLE(b, std::bit_cast<quint32>(n));
  for(quint16 i : {0, 1, 2}) appendLE(b, i);
  return b;
}

QByteArray document(const QByteArray& uri = {})
{
  QByteArray json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
    "nodes":[{"name":"Parent","children":[1]},{"name":"Child","mesh":0}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
    "materials":[{}],"buffers":[{"byteLength":42RESOURCE}],
    "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[3,2,0]},
                 {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
  return json.replace("RESOURCE", uri.isEmpty() ? QByteArray{} : (",\"uri\":\"" + uri + '"'));
}

QByteArray glb(QByteArray json, QByteArray bin)
{
  while(json.size() % 4) json += ' ';
  while(bin.size() % 4) bin += '\0';
  QByteArray b{"glTF"};
  appendLE<quint32>(b, 2);
  appendLE<quint32>(b, 28 + json.size() + bin.size());
  appendLE<quint32>(b, json.size()); b += "JSON"; b += json;
  appendLE<quint32>(b, bin.size()); b.append("BIN\0", 4); b += bin;
  return b;
}

void checkTriangle(const Library::Preview::Result& r)
{
  INFO(r.blocker.toStdString());
  REQUIRE(r.blocker.isEmpty());
  REQUIRE(r.image.size() == QSize(256, 256));
  REQUIRE(r.description.contains("Node 0: Parent\n  Node 1: Child [mesh 0]"));
  REQUIRE(r.description.contains("materials: 1, animations: 0"));
  REQUIRE(r.description.contains("Primitives: 1"));
  REQUIRE(r.description.contains("3 vertices; mesh-local bounds (0, 0, 0) to (3, 2, 0)"));
  int ink = 0;
  const QRgb background = r.image.pixel(0, 0);
  for(int y = 0; y < r.image.height(); ++y)
    for(int x = 0; x < r.image.width(); ++x)
      ink += r.image.pixel(x, y) != background;
  CHECK(ink > 300); // Projected edges, not just three markers or an empty image.
}
}

TEST_CASE("Local GLB v2 preview reads indexed geometry and node hierarchy")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const auto path = QDir{QFileInfo{tmp.path()}.canonicalFilePath()}.filePath("triangle.glb");
  save(path, glb(document(), triangle()));
  const auto r = Library::Preview::inspectScene(path, {});
  checkTriangle(r);
  CHECK(r.companions.isEmpty());
}

TEST_CASE("Local glTF preview reports missing buffers and resolves safe encoded companions")
{
  QTemporaryDir tmp;
  const QDir root{QFileInfo{tmp.path()}.canonicalFilePath()};
  REQUIRE(tmp.isValid());
  REQUIRE(root.mkdir("assets"));
  const auto path = root.filePath("model.gltf");
  save(path, document("assets/the%20mesh.bin"));
  auto r = Library::Preview::inspectScene(path, {});
  CHECK(r.blocker.contains("Missing"));
  CHECK(r.blocker.contains("assets/the mesh.bin"));
  CHECK(r.image.isNull());
  CHECK(r.companions.isEmpty());

  save(root.filePath("assets/the mesh.bin"), triangle());
  const auto png = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aH2AAAAAASUVORK5CYII=");
  save(root.filePath("assets/texture.png"), png);
  auto doc = document("assets/the%20mesh.bin");
  doc.chop(1);
  save(path, doc + R"(,"images":[{"uri":"assets/texture.png"}]})");
  r = Library::Preview::inspectScene(path, {});
  checkTriangle(r);
  const QStringList expected{"assets/the mesh.bin", "assets/texture.png"};
  CHECK(r.companions == expected);

  REQUIRE(QFile::remove(root.filePath("assets/the mesh.bin")));
  REQUIRE(QFile::remove(root.filePath("assets/texture.png")));
  r = Library::Preview::inspectScene(path, {});
  CHECK(r.blocker.contains("assets/the mesh.bin"));
  CHECK(r.blocker.contains("assets/texture.png"));
  CHECK(r.companions.isEmpty());
}

TEST_CASE("Scene resources cannot escape the scene directory")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  QDir root{QFileInfo{tmp.path()}.canonicalFilePath()};
  REQUIRE(root.mkdir("inside"));
  save(root.filePath("outside.bin"), triangle());
  const auto path = root.filePath("inside/model.gltf");
  for(const auto* uri : {"../outside.bin", "%2e%2e/outside.bin", "..%2Foutside.bin", "file:///outside.bin",
                         "https://example.invalid/outside.bin", "//example.invalid/share", "C%3A/outside.bin",
                         "%5c%5cserver%5cshare", "a%00.bin", "/absolute.bin"})
  {
    CAPTURE(uri);
    save(path, document(uri));
    auto r = Library::Preview::inspectScene(path, {});
    CHECK(r.blocker.contains("Rejected"));
    CHECK(r.companions.isEmpty());
    CHECK(r.image.isNull());
  }
#ifdef Q_OS_UNIX
  REQUIRE(QFile::link(root.filePath("outside.bin"), root.filePath("inside/link.bin")));
  REQUIRE(QFile::link(root.absolutePath(), root.filePath("inside/dir-link")));
  for(auto* uri : {"link.bin", "dir-link/outside.bin"})
  {
    save(path, document(uri));
    auto r = Library::Preview::inspectScene(path, {});
    CHECK(r.blocker.contains("linked"));
    CHECK(r.image.isNull());
    CHECK(r.companions.isEmpty());
  }
#endif
}

#ifdef Q_OS_UNIX
TEST_CASE("Local glTF preview opens scenes through a linked ancestor directory")
{
  QTemporaryDir tmp, links;
  REQUIRE(tmp.isValid());
  REQUIRE(links.isValid());
  const QDir real{QFileInfo{tmp.path()}.canonicalFilePath()};
  save(real.filePath("model.bin"), triangle());
  save(real.filePath("model.gltf"), document("model.bin"));
  const auto linked = links.filePath("library");
  REQUIRE(QFile::link(real.absolutePath(), linked));
  auto r = Library::Preview::inspectScene(linked + "/model.gltf", {});
  checkTriangle(r);
  CHECK(r.companions == QStringList{"model.bin"});
}
#endif

TEST_CASE("Malformed or unsupported scenes and cancelled inspection produce explicit blockers")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  QDir root{QFileInfo{tmp.path()}.canonicalFilePath()};
  const auto path = root.filePath("bad.glb");
  auto truncated = glb(document(), triangle());
  truncated.chop(3);
  auto badIndex = triangle();
  badIndex[40] = 3;
  for(const auto& bytes : {truncated, glb("not JSON", {}), glb(document(), badIndex),
                           glb(document().replace("\"byteOffset\":36", "\"byteOffset\":37"), triangle()),
                           glb(document().replace("\"name\":\"Child\"", "\"name\":\"Child\",\"children\":[0]"), triangle())})
  {
    save(path, bytes);
    const auto r = Library::Preview::inspectScene(path, {});
    CHECK_FALSE(r.blocker.isEmpty());
    CHECK(r.image.isNull());
  }
  CHECK(Library::Preview::inspectScene(root.filePath("model.usdz"), {}).blocker.contains("No local scene preview"));
  std::stop_source cancelled;
  cancelled.request_stop();
  CHECK(Library::Preview::inspectScene(path, cancelled.get_token()).blocker.contains("cancelled"));
}

TEST_CASE("OBJ preview projects real local faces with relative indices")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const auto path = QDir{QFileInfo{tmp.path()}.canonicalFilePath()}.filePath("mesh.obj");
  save(path, "v -2 0 0\nv 1 0 0\nv 0 1 3\nf -3/1 -2/1 -1/1\n");
  auto r = Library::Preview::inspectScene(path, {});
  CHECK(r.blocker.isEmpty());
  CHECK_FALSE(r.image.isNull());
  CHECK(r.description.contains("faces: 1"));
  CHECK(r.description.contains("(-2, 0, 0) to (1, 1, 3)"));
  save(path, "v 0 0 nan\nf 1 1 1\n");
  CHECK_FALSE(Library::Preview::inspectScene(path, {}).blocker.isEmpty());
}
