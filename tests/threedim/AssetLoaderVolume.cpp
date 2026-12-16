// The Asset Loader and volume files: a .vdb or .nvdb is parsed on the
// object's worker, not where the file port runs; the result of a file that
// was replaced meanwhile is dropped; a file parsed a moment ago is not parsed
// again.

#include <Threedim/AssetLoader.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
using Threedim::AssetLoader;

std::string slurp(const std::string& path)
{
  std::ifstream f(path, std::ios::binary);
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

const ossia::volume_component* volumeOf(const std::shared_ptr<const ossia::scene_state>& scene)
{
  if(!scene || !scene->roots || scene->roots->empty())
    return nullptr;
  const ossia::scene_node& node = *scene->roots->front();
  if(!node.children)
    return nullptr;
  for(const auto& payload : *node.children)
    if(const auto* volume = ossia::get_if<ossia::volume_component_ptr>(&payload))
      return volume->get();
  return nullptr;
}

// What the loader asked its worker for.
struct Requests
{
  std::vector<std::pair<std::string, uint32_t>> asked;
  void bind(AssetLoader& loader)
  {
    loader.worker.request = [this](std::string path, uint32_t load) {
      asked.emplace_back(std::move(path), load);
    };
  }
};

std::function<void(AssetLoader&)> open(const std::string& bytes, const std::string& path)
{
  const halp::text_file_view tv{.bytes = bytes, .filename = path};
  return AssetLoader::ins::asset_t::process(tv);
}
}

TEST_CASE("the Asset Loader parses a volume on its worker", "[threedim][vdb][asset_loader]")
{
  const std::string path = std::string(THREEDIM_TEST_DIR) + "/vdb-fog.vdb";
  const std::string bytes = slurp(path);

  // The file port asks the worker, and parses nothing itself.
  AssetLoader loader;
  Requests requests;
  requests.bind(loader);
  auto apply = open(bytes, path);
  REQUIRE(apply);
  apply(loader);
  REQUIRE(requests.asked.size() == 1);
  CHECK(requests.asked[0].first == path);
  CHECK(requests.asked[0].second == loader.m_load);
  CHECK(loader.m_parsed_state == nullptr);

  // The worker opens the file itself.
  auto result = AssetLoader::worker::work(path, requests.asked[0].second);
  REQUIRE(result);

  // Another file was loaded meanwhile: the result is not for that loader.
  {
    AssetLoader newer;
    newer.m_load = requests.asked[0].second + 1;
    result(newer);
    CHECK(newer.m_parsed_state == nullptr);
  }

  result(loader);
  REQUIRE(loader.m_parsed_state);
  const ossia::volume_component* volume = volumeOf(loader.m_parsed_state);
  REQUIRE(volume);
  REQUIRE(volume->grids.size() == 2);
  CHECK(volume->grids[0].name == "density");
  loader();
  CHECK(loader.outputs.scene_out.scene.state);

  // Parsed a moment ago: the same scene, at once, without the worker.
  {
    AssetLoader again;
    Requests none;
    none.bind(again);
    auto cached = open(bytes, path);
    REQUIRE(cached);
    cached(again);
    CHECK(none.asked.empty());
    CHECK(again.m_parsed_state == loader.m_parsed_state);
  }
}

TEST_CASE("without a host, a volume is parsed where it is asked", "[threedim][vdb][asset_loader]")
{
  const std::string path = std::string(THREEDIM_TEST_DIR) + "/vdb-fog-blosc.nvdb";
  AssetLoader loader;
  auto apply = open(slurp(path), path);
  REQUIRE(apply);
  apply(loader);
  REQUIRE(loader.m_parsed_state);
  const ossia::volume_component* volume = volumeOf(loader.m_parsed_state);
  REQUIRE(volume);
  CHECK(volume->grids.size() == 2);
}

TEST_CASE("a volume that cannot be read leaves the loader as it was", "[threedim][vdb][asset_loader]")
{
  CHECK_FALSE(AssetLoader::worker::work("/no/such/folder/smoke.vdb", 1));

  // The same through the file port, with no host: nothing is thrown, nothing
  // is shown.
  AssetLoader loader;
  auto apply = open("not a volume", "/no/such/folder/smoke.vdb");
  REQUIRE(apply);
  apply(loader);
  CHECK(loader.m_parsed_state == nullptr);
  loader();
  CHECK(loader.outputs.scene_out.scene.state == nullptr);
}

TEST_CASE("an asset loaded after a volume was asked is not replaced by the volume", "[threedim][vdb][asset_loader]")
{
  const std::string path = std::string(THREEDIM_TEST_DIR) + "/vdb-sphere.vdb";
  AssetLoader loader;
  Requests requests;
  requests.bind(loader);
  auto volume = open(slurp(path), path);
  REQUIRE(volume);
  volume(loader);
  REQUIRE(requests.asked.size() == 1);

  // A mesh, parsed where the file port runs, while the volume is on its way.
  auto mesh = open("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "triangle.obj");
  REQUIRE(mesh);
  mesh(loader);
  const auto shown = loader.m_parsed_state;
  REQUIRE(shown);
  CHECK(volumeOf(shown) == nullptr);

  auto result = AssetLoader::worker::work(path, requests.asked[0].second);
  REQUIRE(result);
  result(loader);
  CHECK(loader.m_parsed_state == shown);
}

TEST_CASE("a volume written again on disk is not the one parsed a moment ago", "[threedim][vdb][asset_loader]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString file = QDir(tmp.path()).filePath("smoke.vdb");
  const std::string path = file.toStdString();
  const std::string bytes = slurp(std::string(THREEDIM_TEST_DIR) + "/vdb-fog.vdb");
  const auto write = [&](const std::string& content, int seconds) {
    QFile f(file);
    REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(f.write(content.data(), qint64(content.size())) == qint64(content.size()));
    // The time is set, not waited for: file systems keep it more or less
    // finely.
    REQUIRE(f.setFileTime(
        QDateTime::currentDateTime().addSecs(seconds), QFileDevice::FileModificationTime));
  };
  const auto asked = [&](const std::string& content) {
    AssetLoader loader;
    Requests requests;
    requests.bind(loader);
    auto apply = open(content, path);
    REQUIRE(apply);
    apply(loader);
    return requests.asked.size();
  };

  write(bytes, -60);
  REQUIRE(asked(bytes) == 1);
  REQUIRE(AssetLoader::worker::work(path, 1));
  REQUIRE(asked(bytes) == 0);

  // The same bytes written later: the same size, the same first and last
  // bytes, as for a file whose middle alone changed.
  write(bytes, -30);
  CHECK(asked(bytes) == 1);
  REQUIRE(AssetLoader::worker::work(path, 1));
  REQUIRE(asked(bytes) == 0);

  // Another file under the same name.
  const std::string sphere = slurp(std::string(THREEDIM_TEST_DIR) + "/vdb-sphere.vdb");
  write(sphere, 0);
  CHECK(asked(sphere) == 1);
}
