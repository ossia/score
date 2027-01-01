// The Asset Loader and volume files: a .vdb or .nvdb is parsed on the
// object's worker, not where the file port runs; the result of a file that
// was replaced meanwhile is dropped; a file parsed a moment ago is not parsed
// again.

#include "VdbHandMade.hpp"

#include <Threedim/AssetLoader.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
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
    loader.worker.request = [this](std::string path, uint32_t load, Threedim::load_counter::shared) {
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
  CHECK(requests.asked[0].second == loader.m_load.latest());
  CHECK(loader.m_parsed_state == nullptr);

  // The worker opens the file itself.
  auto result = AssetLoader::worker::work(path, requests.asked[0].second);
  REQUIRE(result);

  // Another file was loaded meanwhile: the result is not for that loader.
  {
    AssetLoader newer;
    while(newer.m_load.latest() <= requests.asked[0].second)
      newer.m_load.next();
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

  // Parsed a moment ago: the same scene, at once, and the worker does not
  // parse it again.
  {
    AssetLoader again;
    Requests more;
    more.bind(again);
    auto cached = open(bytes, path);
    REQUIRE(cached);
    cached(again);
    CHECK(again.m_parsed_state == loader.m_parsed_state);
    REQUIRE(more.asked.size() == 1);
    auto same = AssetLoader::worker::work(path, more.asked[0].second);
    REQUIRE(same);
    same(again);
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
  // What is shown at once, then what the worker brings.
  const auto shown = [&](const std::string& content) {
    AssetLoader loader;
    Requests requests;
    requests.bind(loader);
    auto apply = open(content, path);
    REQUIRE(apply);
    apply(loader);
    const auto at_once = loader.m_parsed_state;
    REQUIRE(requests.asked.size() == 1);
    if(auto result = AssetLoader::worker::work(path, requests.asked[0].second))
      result(loader);
    return std::pair{at_once, loader.m_parsed_state};
  };

  write(bytes, -60);
  const auto first = shown(bytes);
  CHECK_FALSE(first.first);
  REQUIRE(first.second);
  CHECK(shown(bytes) == std::pair{first.second, first.second});

  // The same bytes written later: the same size, the same first and last
  // bytes, as for a file whose middle alone changed.
  write(bytes, -30);
  const auto second = shown(bytes);
  CHECK(second.first == first.second);
  CHECK(second.second);
  CHECK(second.second != first.second);
  CHECK(shown(bytes) == std::pair{second.second, second.second});

  // Another file under the same name.
  const std::string sphere = slurp(std::string(THREEDIM_TEST_DIR) + "/vdb-sphere.vdb");
  write(sphere, 0);
  const auto third = shown(sphere);
  CHECK(third.first == second.second);
  CHECK(third.second);
  CHECK(third.second != second.second);

  // The file port does not look at the disk: the file can be gone.
  REQUIRE(QFile::remove(file));
  CHECK(shown(sphere) == std::pair{third.second, third.second});
}

TEST_CASE("a volume that was replaced is not parsed", "[threedim][vdb][asset_loader]")
{
  const std::string path = std::string(THREEDIM_TEST_DIR) + "/vdb-sphere.vdb";
  auto loader = std::make_unique<AssetLoader>();
  std::vector<std::pair<uint32_t, Threedim::load_counter::shared>> asked;
  loader->worker.request
      = [&](std::string, uint32_t load, Threedim::load_counter::shared latest) {
    asked.emplace_back(load, std::move(latest));
  };
  // The files a user steps through: only the last one is worth its seconds.
  for(int i = 0; i < 3; i++)
    loader->load_volume(path);
  REQUIRE(asked.size() == 3);
  int parsed = 0;
  for(const auto& [load, latest] : asked)
    parsed += bool(AssetLoader::worker::work(path, load, latest));
  CHECK(parsed == 1);

  // Given up, a load says nothing went wrong.
  const auto old = Threedim::loadAssetFile(path, asked[0].first, asked[0].second.get());
  CHECK_FALSE(old.scene);
  CHECK(old.problems.empty());

  // Nor is any worth it once the object is gone.
  loader.reset();
  CHECK_FALSE(AssetLoader::worker::work(path, asked[2].first, asked[2].second));
}

TEST_CASE("a volume given up between two grids is not a volume", "[threedim][vdb][asset_loader]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const std::string path = QDir(tmp.path()).filePath("many.vdb").toStdString();
  constexpr std::size_t count = 200;
  {
    std::vector<vdb_hand_made::Grid> grids(count);
    for(std::size_t i = 0; i < count; i++)
      grids[i].name = "grid" + std::to_string(i);
    std::ofstream(path, std::ios::binary) << vdb_hand_made::file(grids);
  }
  using clock = std::chrono::steady_clock;
  const auto start = clock::now();
  auto whole = Threedim::loadAssetFile(path);
  const auto taken = clock::now() - start;
  REQUIRE(volumeOf(whole.scene));
  REQUIRE(volumeOf(whole.scene)->grids.size() == count);
  // Else the loads below would share it.
  whole = {};

  // Another file is asked for while this one is read, sooner or later.
  int parts = 0, given_up = 0;
  constexpr int tries = 40;
  for(int i = 0; i < tries; i++)
  {
    std::atomic<uint32_t> latest{1};
    std::thread user{[&, until = clock::now() + taken * i / tries] {
      while(clock::now() < until)
        std::this_thread::yield();
      latest = 2;
    }};
    const auto asset = Threedim::loadAssetFile(path, 1, &latest);
    user.join();
    given_up += !asset.scene;
    parts += asset.scene && volumeOf(asset.scene)->grids.size() != count;
  }
  CHECK(given_up > 0);
  CHECK(parts == 0);
}

// Parses nothing: a scene that says it takes 3 GiB, as a compressed file does
// once it is decoded.
static std::atomic<int> heavy_parses{0};
static std::shared_ptr<const ossia::scene_state> parseHeavy(const halp::text_file_view&)
{
  heavy_parses++;
  ossia::buffer_data data;
  data.data = std::make_shared<const int>(0);
  data.byte_size = int64_t(3) << 30;
  auto buffer = std::make_shared<ossia::buffer_resource>();
  buffer->resource = std::move(data);
  auto volume = std::make_shared<ossia::volume_component>();
  volume->grids.emplace_back();
  volume->grids.back().data = std::move(buffer);
  auto node = std::make_shared<ossia::scene_node>();
  node->children = std::make_shared<const std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{ossia::volume_component_ptr{std::move(volume)}});
  auto scene = std::make_shared<ossia::scene_state>();
  scene->roots = std::make_shared<const std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{std::move(node)});
  return scene;
}

TEST_CASE("an asset counts for what it decodes to in the recent ones", "[threedim][asset_loader]")
{
  Threedim::AssetLoaderRegistry::register_parser("heavytest", &parseHeavy);
  // Over the 2 GiB of all that is kept, in a file of a few bytes.
  AssetLoader loader;
  for(int i = 0; i < 2; i++)
  {
    auto apply = open("heavy", "/no/such/folder/a.heavytest");
    REQUIRE(apply);
    apply(loader);
    REQUIRE(volumeOf(loader.m_parsed_state));
  }
  CHECK(heavy_parses == 2);
}

TEST_CASE("a file is parsed once for all that show it, and weighs what it decodes to", "[threedim][vdb][asset_loader]")
{
  const std::string path = std::string(THREEDIM_TEST_DIR) + "/vdb-fog-blosc.nvdb";
  const auto one = Threedim::loadAssetFile(path);
  REQUIRE(one.scene);
  CHECK(one.problems.empty());
  CHECK(Threedim::loadAssetFile(path).scene == one.scene);

  const ossia::volume_component* volume = volumeOf(one.scene);
  REQUIRE(volume);
  uint64_t grids = 0;
  for(const auto& grid : volume->grids)
    grids += uint64_t(ossia::get_if<ossia::buffer_data>(&grid.data->resource)->byte_size);
  REQUIRE(grids > std::filesystem::file_size(path));
  CHECK(one.bytes == grids);

  // Not only volumes: the position and the normal of each corner of the
  // two sides.
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const std::string obj = QDir(tmp.path()).filePath("tri.obj").toStdString();
  std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\nf 3 2 1\n";
  const auto mesh = Threedim::loadAssetFile(obj);
  REQUIRE(mesh.scene);
  CHECK(mesh.bytes == 6 * (3 + 3) * sizeof(float));

  const auto missing = Threedim::loadAssetFile("/no/such/folder/smoke.vdb");
  CHECK_FALSE(missing.scene);
  CHECK(missing.problems.size() == 1);
}

TEST_CASE("a file read for the Scene Editor is read anew each time", "[threedim][asset_loader]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  // One that is parsed from its bytes, and one that its parser opens.
  const std::string obj = QDir(tmp.path()).filePath("tri.obj").toStdString();
  std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
  const std::string off = QDir(tmp.path()).filePath("tri.off").toStdString();
  std::ofstream(off) << "OFF\n3 1 0\n0 0 0\n1 0 0\n0 1 0\n3 0 1 2\n";
  for(const std::string& path : {obj, off})
  {
    INFO(path);
    const auto shared = Threedim::loadAssetFile(path);
    REQUIRE(shared.scene);
    const auto one = Threedim::readAssetFile(path);
    REQUIRE(one);
    CHECK(one != shared.scene);
  }
  // A type nothing parses.
  const std::string other = QDir(tmp.path()).filePath("tri.nothing").toStdString();
  std::ofstream(other) << "nothing";
  CHECK_FALSE(Threedim::readAssetFile(other));
}

TEST_CASE("a volume written again while it is read is read or refused", "[threedim][vdb][asset_loader]")
{
  // What an exporter does: the file is cut to nothing, then written. A page
  // of a file that is mapped and cut raises SIGBUS.
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const std::string path = QDir(tmp.path()).filePath("smoke.vdb").toStdString();
  const std::string bytes = slurp(std::string(THREEDIM_TEST_DIR) + "/vdb-fog.vdb");
  std::atomic<bool> stop{false};
  std::thread exporter{[&] {
    while(!stop)
    {
      std::ofstream f(path, std::ios::binary | std::ios::trunc);
      f.write(bytes.data(), std::streamsize(bytes.size()));
    }
  }};
  int wrong = 0;
  for(int i = 0; i < 500; i++)
  {
    const auto asset = Threedim::loadAssetFile(path);
    wrong += !asset.scene && asset.problems.empty();
  }
  stop = true;
  exporter.join();
  CHECK(wrong == 0);
  CHECK(Threedim::loadAssetFile(path).scene);
}
