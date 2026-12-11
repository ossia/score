#include <Threedim/AssetLoader.hpp>

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <catch2/catch_test_macros.hpp>

namespace
{
struct Geometry
{
  int primitives{};
  qint64 vertices{}, indices{};

  void count(const ossia::scene_node& node)
  {
    if(!node.children)
      return;
    for(const auto& child : *node.children)
    {
      if(const auto* nested = ossia::get_if<ossia::scene_node_ptr>(&child))
        count(**nested);
      else if(const auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&child))
      {
        for(const auto& p : (*mesh)->primitives)
        {
          ++primitives;
          vertices += p.vertex_count;
          indices += p.index_count;
        }
      }
    }
  }
};
}

// SCORE_OBJAVERSE_GLB: https://huggingface.co/datasets/allenai/objaverse/resolve/556637099bf4fa79ea7b239d0d9c328b8a2e9ac8/glbs/000-000/035940399e0f492ba614817a99243eb0.glb
TEST_CASE("Asset Loader opens the pinned museum GLB with no companions", "[assetloader][objaverse]")
{
  const auto path = qEnvironmentVariable("SCORE_OBJAVERSE_GLB");
  if(path.isEmpty())
    SKIP("Set SCORE_OBJAVERSE_GLB to the pinned Bronze bell GLB to qualify the real asset.");
  constexpr struct
  {
    qint64 size = 11794152;
    const char* sha256 = "8b452e10e9b761b3e02a10c80a3f113ce9de7b6ba86a4c2c72d14ab485555473";
    const char* sourceUrl = "https://sketchfab.com/3d-models/bronze-bell-035940399e0f492ba614817a99243eb0";
    const char* name = "Bronze bell";
  } a;
  QFile file{path};
  REQUIRE(file.open(QIODevice::ReadOnly));
  REQUIRE(file.size() == a.size);
  const auto bytes = file.readAll();
  REQUIRE(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() == a.sha256);

  REQUIRE(bytes.startsWith("glTF"));
  REQUIRE(qFromLittleEndian<quint32>(bytes.constData() + 4) == 2);
  REQUIRE(qFromLittleEndian<quint32>(bytes.constData() + 8) == bytes.size());
  const auto jsonSize = qFromLittleEndian<quint32>(bytes.constData() + 12);
  REQUIRE(jsonSize <= bytes.size() - 28);
  REQUIRE(QByteArrayView{bytes}.sliced(16, 4) == "JSON");
  const auto doc = QJsonDocument::fromJson(QByteArray::fromRawData(bytes.constData() + 20, jsonSize)).object();
  const auto buffers = doc["buffers"].toArray();
  REQUIRE(buffers.size() == 1);
  CHECK_FALSE(buffers.first().toObject().contains("uri"));
  CHECK(doc["images"].toArray().isEmpty());
  CHECK(doc["extensionsRequired"].toArray().isEmpty());
  const auto credit = doc["asset"].toObject()["extras"].toObject();
  CHECK(credit["author"].toString() == "The Hunt Museum (https://sketchfab.com/TheHuntMuseum)");
  CHECK(credit["license"].toString() == "CC0-1.0 (http://creativecommons.org/publicdomain/zero/1.0/)");
  CHECK(credit["source"].toString() == a.sourceUrl);
  CHECK(credit["title"].toString() == a.name);

  const auto filename = path.toStdString();
  halp::text_file_view input;
  input.filename = filename;
  input.bytes = std::string_view(bytes.constData(), bytes.size());
  auto apply = Threedim::AssetLoader::ins::asset_t::process(input);
  REQUIRE(bool(apply));
  Threedim::AssetLoader loader;
  apply(loader);
  loader();
  REQUIRE(loader.outputs.scene_out.scene.state);
  const auto& state = *loader.outputs.scene_out.scene.state;
  REQUIRE(state.roots);
  Geometry geometry;
  for(const auto& root : *state.roots)
    geometry.count(*root);
  CHECK(geometry.primitives == 4);
  CHECK(geometry.vertices == 171908);
  CHECK(geometry.indices == 3 * 294726);
}
