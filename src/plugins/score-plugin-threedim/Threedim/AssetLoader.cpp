#include "AssetLoader.hpp"

#include "FbxParser.hpp"
#include "GltfParser.hpp"
#include "Ply.hpp"
#include "Vdb/SceneFromVolume.hpp"
#include "PrimitiveCloud/FormatOverride.hpp"
#include "PrimitiveCloud/PlyParser.hpp"
#include "PrimitiveCloud/SceneFromCloud.hpp"
#include "PrimitiveCloud/SplatBinary.hpp"
#include "PrimitiveCloud/SpzCodec.hpp"
#include "RecentParseCache.hpp"
#include "SceneFromMeshes.hpp"
#include "SharedParses.hpp"
#include "VcgImporters.hpp"

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <score/application/ApplicationServices.hpp>
#include <score/tools/SystemMemory.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QQuaternion>
#include <QString>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace Threedim
{

// =============================================================================
// AssetLoaderRegistry — process-wide parser dispatch table.
//
// Storage is a function-local Meyers singleton so registrations at
// static-init time work without worrying about dynamic-init order across
// translation units.
// =============================================================================
namespace
{
struct RegistryState
{
  std::mutex mutex;
  std::vector<std::pair<std::string, AssetLoaderRegistry::ParseFn>> entries;
};
RegistryState& registryInstance()
{
  static RegistryState s;
  return s;
}

std::string toLower(std::string_view s)
{
  std::string out;
  out.reserve(s.size());
  for(char c : s)
    out.push_back(char(std::tolower((unsigned char)c)));
  return out;
}
} // namespace

void AssetLoaderRegistry::register_parser(
    std::string_view extension, ParseFn fn)
{
  if(!fn || extension.empty())
    return;
  auto key = toLower(extension);
  auto& r = registryInstance();
  std::lock_guard lock{r.mutex};
  for(auto& e : r.entries)
  {
    if(e.first == key)
    {
      e.second = fn;  // Last writer wins.
      return;
    }
  }
  r.entries.emplace_back(std::move(key), fn);
}

AssetLoaderRegistry::ParseFn
AssetLoaderRegistry::lookup(std::string_view extension_lower) noexcept
{
  if(extension_lower.empty())
    return nullptr;
  auto& r = registryInstance();
  std::lock_guard lock{r.mutex};
  for(auto const& e : r.entries)
    if(e.first == extension_lower)
      return e.second;
  return nullptr;
}

namespace
{

static bool hasSuffixCI(std::string_view path, std::string_view ext) noexcept
{
  if(path.size() < ext.size() + 1)
    return false;
  if(path[path.size() - ext.size() - 1] != '.')
    return false;
  auto a = path.rbegin();
  auto b = ext.rbegin();
  for(; b != ext.rend(); ++a, ++b)
  {
    char x = (char)std::tolower((unsigned char)*a);
    char y = (char)std::tolower((unsigned char)*b);
    if(x != y) return false;
  }
  return true;
}

// Extract the lowercased suffix after the final '.' (no dot). Empty
// on a dotless path. Used to consult AssetLoaderRegistry after the
// built-in dispatch misses.
static std::string extensionLowerCI(std::string_view path)
{
  auto pos = path.find_last_of('.');
  if(pos == std::string_view::npos || pos + 1 >= path.size())
    return {};
  return toLower(path.substr(pos + 1));
}

// Pin the file_type explicitly (halp::text_file_view — the default for
// every loader's halp::file_port<"..."> here). A forwarding-reference
// template parameter deduced from both the data arg and the function
// pointer's by-value parameter produces a deduction conflict
// (FileT& vs FileT), so we skip deduction.
template <typename Loader>
static std::shared_ptr<const ossia::scene_state>
runInnerParser(const halp::text_file_view& data,
               std::function<void(Loader&)> (*parse)(halp::text_file_view))
{
  auto apply = parse(data);
  if(!apply)
    return nullptr;
  Loader inner;
  apply(inner);
  return inner.m_raw_state;
}

// Dispatches on the extension. `dispatched` is set when a parser was found.
// `lim` and `problems` are for the volumes: see loadVolumeScene.
std::shared_ptr<const ossia::scene_state> parseAsset(
    const halp::text_file_view& tv, bool& dispatched, const vdb::limits& lim = {},
    std::vector<std::string>* problems = nullptr)
{
  const std::string_view fname{tv.filename};
  std::shared_ptr<const ossia::scene_state> loaded;
  if(hasSuffixCI(fname, "fbx"))
  {
    dispatched = true;
    loaded = runInnerParser<FbxParser>(tv, &FbxParser::ins::fbx_t::process);
  }
  else if(hasSuffixCI(fname, "gltf") || hasSuffixCI(fname, "glb"))
  {
    dispatched = true;
    loaded = runInnerParser<GltfParser>(tv, &GltfParser::ins::gltf_t::process);
  }
  else if(hasSuffixCI(fname, "obj"))
  {
    dispatched = true;
    Threedim::float_vec buf;
    auto meshes = Threedim::ObjFromString(tv.bytes, buf);
    if(!meshes.empty())
    {
      const QString label = QFileInfo(QString::fromStdString(std::string{fname}))
                                .fileName();
      loaded = Threedim::sceneStateFromMeshes(
          std::move(meshes), std::move(buf), label.toStdString());
    }
  }
  else if(hasSuffixCI(fname, "ply"))
  {
    dispatched = true;
    // Sniff the header first: a PLY whose vertex element carries
    // splat-style columns (or no face element) goes through the
    // primitive-cloud path; everything else stays on the existing
    // mesh path. The sniff only reads the textual header, no row data.
    if(Threedim::PrimitiveCloud::ply_is_splat_shaped(fname))
    {
      auto cloud = Threedim::PrimitiveCloud::parse_ply(fname);
      if(cloud)
      {
        const QString label
            = QFileInfo(QString::fromStdString(std::string{fname})).fileName();
        loaded = Threedim::PrimitiveCloud::sceneStateFromCloud(
            std::move(cloud), label.toStdString());
      }
    }
    else
    {
      Threedim::float_vec buf;
      auto meshes = Threedim::PlyFromFile(fname, buf);
      if(!meshes.empty())
      {
        const QString label
            = QFileInfo(QString::fromStdString(std::string{fname})).fileName();
        loaded = Threedim::sceneStateFromMeshes(
            std::move(meshes), std::move(buf), label.toStdString());
      }
    }
  }
  else if(hasSuffixCI(fname, "stl"))
  {
    dispatched = true;
    Threedim::float_vec buf;
    auto meshes = Threedim::StlFromFile(fname, buf);
    if(!meshes.empty())
    {
      const QString label = QFileInfo(QString::fromStdString(std::string{fname}))
                                .fileName();
      loaded = Threedim::sceneStateFromMeshes(
          std::move(meshes), std::move(buf), label.toStdString());
    }
  }
  else if(hasSuffixCI(fname, "off"))
  {
    dispatched = true;
    Threedim::float_vec buf;
    auto meshes = Threedim::OffFromFile(fname, buf);
    if(!meshes.empty())
    {
      const QString label = QFileInfo(QString::fromStdString(std::string{fname}))
                                .fileName();
      loaded = Threedim::sceneStateFromMeshes(
          std::move(meshes), std::move(buf), label.toStdString());
    }
  }
  else if(hasSuffixCI(fname, "splat"))
  {
    dispatched = true;
    // Antimatter15 binary .splat: 32 bytes/primitive, fixed schema.
    auto cloud = Threedim::PrimitiveCloud::parse_splat_binary(tv.bytes);
    if(cloud)
    {
      const QString label
          = QFileInfo(QString::fromStdString(std::string{fname})).fileName();
      loaded = Threedim::PrimitiveCloud::sceneStateFromCloud(
          std::move(cloud), label.toStdString());
    }
  }
  else if(hasSuffixCI(fname, "vdb") || hasSuffixCI(fname, "nvdb"))
  {
    dispatched = true;
    // OpenVDB and NanoVDB volumes: every float and vector grid of the file
    // becomes a NanoVDB grid of one volume_component.
    loaded = Threedim::vdb::loadVolumeScene(
        tv.bytes, fname, hasSuffixCI(fname, "nvdb"), lim, problems);
  }
  else if(hasSuffixCI(fname, "spz"))
  {
    dispatched = true;
    // Niantic .spz v1-3: gzip-compressed column-grouped 3DGS data.
    // Decoded via the vendored Niantic library (3rdparty/spz),
    // transposed into the canonical 62-float row layout that the
    // 3dgs.classic preset reads. v4 (NGSP-magic + ZSTD) returns
    // nullptr — see 3rdparty/spz/CMakeLists.txt for the rationale.
    auto cloud = Threedim::PrimitiveCloud::parse_spz(tv.bytes);
    if(cloud)
    {
      const QString label
          = QFileInfo(QString::fromStdString(std::string{fname})).fileName();
      loaded = Threedim::PrimitiveCloud::sceneStateFromCloud(
          std::move(cloud), label.toStdString());
    }
  }
  else
  {
    // Built-ins all missed — consult the addon-registered parsers.
    // score-addon-academy registers its USD loader here at module load.
    const std::string ext = extensionLowerCI(fname);
    if(auto fn = AssetLoaderRegistry::lookup(ext))
    {
      dispatched = true;
      loaded = fn(tv);
    }
  }
  return loaded;
}

using ParseCache = Threedim::RecentParseCache<ossia::scene_state>;
ParseCache& parseCache()
{
  // Made after the services, and destroyed before them: what it holds is
  // freed by the task pool.
  static ParseCache cache = (score::AppServices(), ParseCache{});
  return cache;
}

SharedParses<ParseCache::Key, ossia::scene_state>& sharedParses()
{
  static SharedParses<ParseCache::Key, ossia::scene_state> parses;
  return parses;
}

vdb::memory_pool& decodeMemory()
{
  static vdb::memory_pool pool{
      score::physicalMemory(), score::TaskPool::longTaskThreads()};
  return pool;
}

bool isVolumeFile(std::string_view fname) noexcept
{
  return hasSuffixCI(fname, "vdb") || hasSuffixCI(fname, "nvdb");
}

// What the scene takes in memory: its buffers are what a compressed file is
// many times smaller than; for the rest, the size of the file stands for it.
uint64_t sceneBytes(const ossia::scene_state& scene, uint64_t file_size);

// See RecentParseCache: undo/redo storms re-run the file port.
std::shared_ptr<const ossia::scene_state>
cachedParseAsset(const halp::text_file_view& tv, bool& dispatched)
{
  auto& cache = parseCache();
  auto key = cache.key(tv.filename, {tv.bytes.data(), tv.bytes.size()});
  if(auto hit = cache.find(key))
  {
    dispatched = true;
    return hit;
  }

  auto loaded = parseAsset(tv, dispatched);
  if(loaded)
  {
    const uint64_t bytes = sceneBytes(*loaded, key.size);
    cache.store(std::move(key), loaded, bytes);
  }
  return loaded;
}

// Calls `f` for each buffer of a node and of those under it, as many times as
// it is used.
template <typename F>
void forEachBuffer(const ossia::scene_node& node, F& f)
{
  if(!node.children)
    return;
  const auto visit = [&](const ossia::buffer_resource_ptr& buffer) {
    if(buffer)
      f(*buffer);
  };
  for(const ossia::scene_payload& payload : *node.children)
  {
    if(const auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      if(*child)
        forEachBuffer(**child, f);
    }
    else if(const auto* volume = ossia::get_if<ossia::volume_component_ptr>(&payload))
    {
      if(*volume)
        for(const auto& grid : (*volume)->grids)
          visit(grid.data);
    }
    else if(
        const auto* cloud = ossia::get_if<ossia::primitive_cloud_component_ptr>(&payload))
    {
      if(!*cloud)
        continue;
      visit((*cloud)->raw_data);
      for(const auto& extra : (*cloud)->extra_buffers)
        visit(extra.data);
    }
    else if(const auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      if(!*mesh)
        continue;
      for(const auto& prim : (*mesh)->primitives)
      {
        for(const auto& buffer : prim.vertex_buffers)
          visit(buffer);
        visit(prim.index_buffer);
      }
      for(const auto& target : (*mesh)->morph_targets)
      {
        visit(target.position_deltas);
        visit(target.normal_deltas);
        visit(target.tangent_deltas);
      }
    }
  }
}

// Each buffer of the scene, once.
template <typename F>
void forEachBuffer(const ossia::scene_state& scene, F f)
{
  if(!scene.roots)
    return;
  ossia::hash_set<const ossia::buffer_resource*> seen;
  const auto once = [&](const ossia::buffer_resource& buffer) {
    if(seen.insert(&buffer).second)
      f(buffer);
  };
  for(const auto& root : *scene.roots)
    if(root)
      forEachBuffer(*root, once);
}

uint64_t sceneBytes(const ossia::scene_state& scene, uint64_t file_size)
{
  uint64_t bytes = 0;
  forEachBuffer(scene, [&](const ossia::buffer_resource& buffer) {
    if(const auto* cpu = ossia::get_if<ossia::buffer_data>(&buffer.resource))
      bytes += uint64_t(std::max<int64_t>(cpu->byte_size, 0));
  });
  return std::max(bytes, file_size);
}

// Giving a gigabyte back to the system takes tens of milliseconds, and it is
// the render thread that lets go of a frame last: it only hands it over.
// For a scene that was just parsed and that nothing else sees yet.
void freeOnTaskPool(const ossia::scene_state& scene)
{
  constexpr int64_t worth_it = 1 << 20;
  // Makes the pool now, so that the deleters only have to look whether it is
  // still there.
  score::TaskPool::instance();
  forEachBuffer(scene, [](const ossia::buffer_resource& buffer) {
    // The parsers make them, and make them non-const.
    auto& resource = const_cast<ossia::buffer_resource&>(buffer).resource;
    auto* cpu = ossia::get_if<ossia::buffer_data>(&resource);
    if(!cpu || !cpu->data || cpu->byte_size < worth_it)
      return;
    const void* bytes = cpu->data.get();
    cpu->data = std::shared_ptr<const void>(
        bytes, [owner = std::move(cpu->data)](const void*) mutable {
          if(auto& pool = score::AppServices().taskpool)
            pool->post([o = std::move(owner)]() mutable noexcept { o.reset(); });
        });
  });
}

// The parsers of these formats open the file by its name.
bool isOpenedByName(std::string_view path) noexcept
{
  return hasSuffixCI(path, "ply") || hasSuffixCI(path, "stl") || hasSuffixCI(path, "off");
}

std::shared_ptr<const ossia::scene_state>
readAsset(std::string_view path, vdb::limits lim, std::vector<std::string>& problems)
{
  vdb::memory_use memory{decodeMemory()};
  lim.file_bytes = decodeMemory().most();
  lim.memory = &memory;

  // Read, not mapped: reading a mapped page of a file that another program
  // has cut short ends the process. The buffer counts as memory of the
  // decode, for as long as that lasts.
  std::unique_ptr<char[]> buffer;
  std::size_t size = 0;
  if(!isOpenedByName(path))
  {
    QFile f(QString::fromUtf8(path.data(), qsizetype(path.size())));
    if(!f.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
      throw std::runtime_error("cannot open the file");
    const qint64 file_size = std::max<qint64>(f.size(), 0);
    memory.take(uint64_t(file_size));
    buffer.reset(new char[std::size_t(file_size)]);
    while(qint64(size) < file_size)
    {
      if(lim.stopped())
        return nullptr;
      constexpr qint64 piece = qint64(64) << 20;
      const qint64 n
          = f.read(buffer.get() + size, std::min(piece, file_size - qint64(size)));
      if(n <= 0)
        throw std::runtime_error("the file was cut short while it was read");
      size += std::size_t(n);
    }
  }

  const halp::text_file_view tv{
      .bytes = std::string_view(buffer.get(), size), .filename = path};
  bool dispatched = false;
  auto scene = parseAsset(tv, dispatched, lim, &problems);
  // A volume given up between two grids has the ones read until then: a part
  // of the file must not pass for the file.
  if(lim.stopped())
    return nullptr;
  if(!dispatched)
    problems.push_back("unsupported file type");
  if(scene)
    freeOnTaskPool(*scene);
  return scene;
}

void logProblems(std::string_view path, const std::vector<std::string>& problems)
{
  for(const std::string& problem : problems)
    qWarning().noquote() << "Asset Loader:"
                         << QString::fromUtf8(path.data(), (qsizetype)path.size()) << ":"
                         << problem.c_str();
}

} // namespace

loaded_asset loadAssetFile(
    std::string_view path, uint32_t number, const std::atomic<uint32_t>* latest)
{
  loaded_asset out;
  vdb::limits lim;
  lim.latest = latest;
  lim.number = number;
  if(lim.stopped())
    return out;

  const auto key = ParseCache::file_key(path);
  try
  {
    out.scene = sharedParses().get(key, [&] { return readAsset(path, lim, out.problems); });
  }
  catch(const std::exception& e)
  {
    out.problems.push_back(e.what());
  }

  if(out.scene)
    out.bytes = sceneBytes(*out.scene, key.size);
  else if(lim.stopped())
    out.problems.clear();
  else if(out.problems.empty())
    out.problems.push_back("could not be parsed");
  return out;
}

std::shared_ptr<const ossia::scene_state>
readAssetFile(std::string_view path)
{
  std::vector<std::string> problems;
  auto scene = readAsset(path, vdb::limits{}, problems);
  logProblems(path, problems);
  return scene;
}

bool AssetLoader::ins::asset_t::reads_contents(std::string_view filename)
{
  return !isVolumeFile(filename);
}

std::function<void(AssetLoader&)>
AssetLoader::ins::asset_t::process(file_type file)
{
  const halp::text_file_view tv{.bytes = file.bytes, .filename = file.filename};
  if(tv.filename.empty())
    return [](AssetLoader& self) {
      self.m_load.next();
      self.set_parsed(nullptr);
    };

  const std::string_view fname{tv.filename};
  std::shared_ptr<const ossia::scene_state> loaded;
  // Set by the dispatch when an extension was recognised, so a rejection can
  // say WHICH of the two failures happened: a format we do not handle, or a
  // file whose parser refused it.
  bool dispatched = false;

  // A volume goes to the worker: this runs on the render thread, and decoding
  // and converting a .vdb takes seconds. What was parsed of it a moment ago is
  // shown at once; only the worker looks whether the file is still the same.
  if(isVolumeFile(fname))
    return [path = std::string(fname),
            recent = parseCache().find_named(fname)](AssetLoader& self) mutable {
      if(recent)
        self.set_parsed(std::move(recent));
      self.load_volume(std::move(path));
    };

  try
  {
    loaded = cachedParseAsset(tv, dispatched);
  }
  catch(const std::exception& e)
  {
    // A file can declare counts that exhaust memory before any of its data is
    // read; the parsers run on the GUI thread, so this must not escape.
    qWarning() << "Asset Loader: could not parse"
               << QString::fromUtf8(fname.data(), int(fname.size())) << ":"
               << e.what();
    return {};
  }

  if(!loaded)
  {
    // Say so: the node cannot observe its own failure afterwards. An empty
    // function makes the avnd runtime apply nothing, so operator()() only ever
    // sees "I have no scene", which is also what a brand-new instance sees.
    // A rejected asset is a normal outcome -- assets are addressed through
    // several path syntaxes, including C:/Users/... paths opened on Linux --
    // and without this it is a black frame with no message anywhere.
    if(dispatched)
      qWarning() << "Asset Loader: could not parse"
                 << QString::fromUtf8(fname.data(), int(fname.size()))
                 << "(" << qint64(tv.bytes.size()) << "bytes read)";
    else
      qWarning() << "Asset Loader: unsupported file type"
                 << QString::fromUtf8(fname.data(), int(fname.size()))
                 << "- no built-in parser and no registered parser for"
                 << QString::fromStdString(extensionLowerCI(fname));
    return {};
  }

  return [state = std::move(loaded)](AssetLoader& self) mutable {
    // What a volume still being parsed for this object will bring is stale.
    self.m_load.next();
    self.set_parsed(std::move(state));
  };
}

void AssetLoader::set_parsed(std::shared_ptr<const ossia::scene_state> state)
{
  m_parsed_state = std::move(state);
  rebuild_format_state();        // m_parsed → m_overridden
  m_cached_xform.valid = false;  // force wrap rebuild
  rebuild_wrapped_state();
}

void AssetLoader::load_volume(std::string path)
{
  const uint32_t load = m_load.next();
  if(worker.request)
    worker.request(std::move(path), load, m_load.share());
  else if(auto apply = worker::work(path, load))
    // No host bound the worker: parsed here.
    apply(*this);
}

std::function<void(AssetLoader&)> AssetLoader::worker::work(
    std::string_view path, uint32_t load, const load_counter::shared& latest)
{
  if(latest && latest->load(std::memory_order_relaxed) != load)
    return {};

  const auto show = [load](std::shared_ptr<const ossia::scene_state> scene) {
    return [load, parsed = std::move(scene)](AssetLoader& self) mutable {
      if(load == self.m_load.latest() && parsed != self.m_parsed_state)
        self.set_parsed(std::move(parsed));
    };
  };
  auto key = ParseCache::file_key(path);
  if(auto recent = parseCache().find(key))
    return show(std::move(recent));

  loaded_asset asset = loadAssetFile(path, load, latest.get());
  logProblems(path, asset.problems);
  if(!asset.scene)
    return {};

  parseCache().store(std::move(key), asset.scene, asset.bytes);
  return show(std::move(asset.scene));
}

void AssetLoader::rebuild_format_state()
{
  m_cached_format_override = inputs.format_override.value;
  m_overridden_state = Threedim::PrimitiveCloud::applyFormatOverride(
      m_parsed_state, m_cached_format_override);
  // The wrapped state derives from m_overridden_state and must be
  // rebuilt whenever the override changes.
  m_cached_xform.valid = false;
  rebuild_wrapped_state();
}

void AssetLoader::rebuild_wrapped_state()
{
  m_wrapped_state = Threedim::wrapSceneWithTransform(
      m_overridden_state, inputs, m_cached_xform, m_version_counter, m_xform_ref);
}

void AssetLoader::operator()()
{
  if(!m_parsed_state)
  {
    outputs.scene_out.scene.state = nullptr;
    outputs.scene_out.dirty = 0;
    return;
  }

  if(!m_overridden_state)
    rebuild_format_state();
  else if(Threedim::transformChanged(inputs, m_cached_xform))
    rebuild_wrapped_state();

  outputs.scene_out.scene.state = m_wrapped_state;
  outputs.scene_out.dirty = ossia::scene_port::dirty_transform;
}

void AssetLoader::init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res)
{
  if(!raw_transform_slot.valid())
  {
    raw_transform_slot = r.registry().allocate(
        score::gfx::GpuResourceRegistry::Arena::RawTransform,
        sizeof(score::gfx::RawLocalTransform));
    m_xform_ref = r.registry().toOssiaRef(raw_transform_slot);
    // Force the wrapped state to be rebuilt so the emitted
    // scene_transform carries the fresh ref.
    m_cached_xform.valid = false;
  }
  if(raw_transform_slot.valid())
  {
    score::gfx::RawLocalTransform seed{};
    r.registry().updateSlot(res, raw_transform_slot, &seed, sizeof(seed));
  }
}

void AssetLoader::update(
    score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*)
{
  if(!raw_transform_slot.valid())
    return;

  score::gfx::RawLocalTransform xform{};
  xform.translation[0] = inputs.position.value.x;
  xform.translation[1] = inputs.position.value.y;
  xform.translation[2] = inputs.position.value.z;
  QQuaternion q = QQuaternion::fromEulerAngles(
      inputs.rotation.value.x, inputs.rotation.value.y,
      inputs.rotation.value.z);
  xform.rotation[0] = q.x();
  xform.rotation[1] = q.y();
  xform.rotation[2] = q.z();
  xform.rotation[3] = q.scalar();
  xform.scale[0] = inputs.scale.value.x;
  xform.scale[1] = inputs.scale.value.y;
  xform.scale[2] = inputs.scale.value.z;
  r.registry().updateSlot(res, raw_transform_slot, &xform, sizeof(xform));
}

void AssetLoader::release(score::gfx::RenderList& r)
{
  if(raw_transform_slot.valid())
    r.registry().free(raw_transform_slot);
  m_xform_ref = {};
  // Clear cached scene_state so the next operator()() rebuilds against
  // the post-release registry.  m_parsed_state stays valid
  // (parser output, no slot refs); only m_overridden_state and
  // m_wrapped_state embed registry refs and need clearing.
  m_overridden_state.reset();
  m_wrapped_state.reset();
}

} // namespace Threedim
