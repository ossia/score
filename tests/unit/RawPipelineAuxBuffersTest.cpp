// The AUXILIARY buffers of a raw pipeline node (RawPipelineAuxBuffers), without
// a renderer: what each entry is given when the node is set up and when its
// geometry changes. Null QRhi backend.
#include <Gfx/Graph/RawPipelineAuxBuffers.hpp>
#include <Gfx/Graph/RawPipelineBindings.hpp>

#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <isf.hpp>

#include <QtGui/private/qrhi_p.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <rhi/qrhi_platform.h>
#else
#include <QtGui/private/qrhinull_p.h>
#endif

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace score::gfx;

namespace
{
const char* const k_vert = "void main() { gl_Position = vec4(position, 1.0); }\n";

// A raw raster shader with these AUXILIARY entries and nothing else.
isf::descriptor describe(const std::string& auxiliary)
{
  const std::string frag = R"_(/*{
  "ISFVSN": "2",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec3", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "color" } ],
  "INPUTS": [],
  "AUXILIARY": [ )_" + auxiliary
                           + R"_( ]
}*/
void main() { color = vec4(1.0); }
)_";
  isf::parser p{std::string(k_vert), frag, 450, isf::parser::ShaderType::RawRasterPipeline};
  return p.data();
}

// An output that renders nothing: what a RenderList is made for.
struct StubOutput final : OutputNode
{
  OutputNodeRenderer* createRenderer(RenderList&) const noexcept override
  {
    return nullptr;
  }
  void setRenderer(std::shared_ptr<RenderList>) override { }
  RenderList* renderer() const override { return nullptr; }
  void startRendering() override { }
  void render() override { }
  void stopRendering() override { }
  bool canRender() const override { return false; }
  void onRendererChange() override { }
  void createOutput(OutputConfiguration) override { }
  void destroyOutput() override { }
  std::shared_ptr<RenderState> renderState() const override { return {}; }
  Configuration configuration() const noexcept override { return {}; }
};

// A Null QRhi with an update batch open, as a renderer's initState has.
struct Device
{
  std::unique_ptr<QRhi> rhi{[] {
    QRhiNullInitParams params;
    return QRhi::create(QRhi::Null, &params);
  }()};
  QRhiResourceUpdateBatch* batch{rhi ? rhi->nextResourceUpdateBatch() : nullptr};
  StubOutput output;

  // The state of a render list on this device.
  std::shared_ptr<RenderState> state() const
  {
    auto s = std::make_shared<RenderState>();
    s->rhi = rhi.get();
    return s;
  }

  ~Device()
  {
    if(batch)
      batch->release();
  }
};

// The entry of that name: the parser may declare others of its own.
RawPipelineAuxBuffer* entry(RawPipelineAuxBuffers& aux, std::string_view name)
{
  for(auto& b : aux.buffers)
    if(b.name == name)
      return &b;
  return nullptr;
}

constexpr int64_t k_megabyte = 1024 * 1024;
}

TEST_CASE("raw pipeline auxiliary buffers: a PERSISTENT pair has the size it is said to have", "[gfx][isf][auxiliary]")
{
  const auto desc = describe(R"_({
      "NAME": "state", "ACCESS": "read_write", "PERSISTENT": true, "SIZE": "$n",
      "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })_");
  Device dev;
  REQUIRE(dev.rhi);
  REQUIRE(dev.batch);

  // Elements of 16 bytes: what SIZE asks for, in bytes, and what the entry
  // may be given at most.
  struct Case
  {
    int count;
    int64_t limit;
  };
  // 2^28 + 1 elements are 16 bytes more than 32 bits count.
  for(const Case c : {Case{1000, k_megabyte}, Case{(1 << 28) + 1, k_megabyte}})
  {
    INFO("SIZE " << c.count);
    RawPipelineAuxBuffers aux;
    aux.init(
        desc, *dev.rhi, *dev.batch, {},
        [&](const std::string&, int) { return c.count; }, c.limit);
    const auto* found = entry(aux, "state");
    REQUIRE(found);
    const auto& e = *found;
    REQUIRE(e.persistent);
    REQUIRE(e.buffer);
    REQUIRE(e.prev_buffer);
    // What the node binds and what it believes it bound are one size.
    CHECK(int64_t(e.buffer->size()) == e.size);
    CHECK(int64_t(e.prev_buffer->size()) == e.size);
    CHECK(e.size <= c.limit);
    const int64_t wanted = int64_t(c.count) * 16;
    // More than the device binds: not cut short, which the shader would read
    // and write past the end of, but the least there is.
    CHECK(e.size == (wanted > c.limit ? 16 : wanted));
    CHECK(aux.unallocated == (wanted > c.limit));
    aux.release(*dev.rhi);
  }
}

namespace
{
// Which of the buffers created next is refused, and how many were asked for.
int g_refusedBuffer{};
int g_createdBuffers{};
bool createAllButOne(QRhiBuffer& b)
{
  return g_createdBuffers++ != g_refusedBuffer && b.create();
}
}

TEST_CASE("raw pipeline auxiliary buffers: a PERSISTENT pair the device refuses half of is given up whole", "[gfx][isf][auxiliary]")
{
  const auto desc = describe(R"_({
      "NAME": "state", "ACCESS": "read_write", "PERSISTENT": true, "SIZE": "1000",
      "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })_");
  for(const int refused : {0, 1})
  {
    INFO("refused: buffer " << refused);
    Device dev;
    REQUIRE(dev.rhi);
    REQUIRE(dev.batch);
    g_refusedBuffer = refused;
    g_createdBuffers = 0;
    RawPipelineAuxBuffers aux;
    aux.createBuffer = createAllButOne;
    aux.init(
        desc, *dev.rhi, *dev.batch, {}, [](const std::string&, int) { return 1000; },
        k_megabyte);
    CHECK(aux.unallocated);
    const auto* e = entry(aux, "state");
    REQUIRE(e);
    REQUIRE(e->buffer);
    REQUIRE(e->prev_buffer);
    CHECK(e->size == 16);
    CHECK(e->buffer->size() == 16u);
    CHECK(e->prev_buffer->size() == 16u);

    // The batch is submitted later: it names live buffers only, and zeroes
    // both of them.
    const auto* ops = QRhiResourceUpdateBatchPrivate::get(dev.batch);
    CHECK(ops->activeBufferOpCount == 2);
    for(int i = 0; i < ops->activeBufferOpCount; i++)
    {
      const auto* written = ops->bufferOps[i].buf;
      CHECK((written == e->buffer || written == e->prev_buffer));
      CHECK(ops->bufferOps[i].data.size() == 16u);
    }
    aux.release(*dev.rhi);
  }
}

namespace
{
// One mesh carrying `floats` on the CPU as the auxiliary `name`.
ossia::geometry_spec cpuAuxiliary(const std::string& name, const std::vector<float>& floats)
{
  const int64_t size = int64_t(floats.size() * sizeof(float));
  std::shared_ptr<void> copy(new char[size], std::default_delete<char[]>());
  std::memcpy(copy.get(), floats.data(), size);
  ossia::geometry g;
  g.buffers.push_back({.data = ossia::geometry::cpu_buffer{std::move(copy), size}});
  g.auxiliary.push_back({.name = name, .buffer = 0, .byte_offset = 0, .byte_size = size});
  ossia::geometry_spec spec;
  spec.meshes = std::make_shared<ossia::mesh_list>();
  spec.meshes->meshes.push_back(std::move(g));
  spec.filters = std::make_shared<ossia::geometry_filter_list>();
  return spec;
}
}

TEST_CASE("raw pipeline auxiliary buffers: a uniform block published short on the CPU is bound whole", "[gfx][isf][auxiliary]")
{
  // Four vec4: a block of 64 bytes. The geometry carries one vec4 of it. A
  // uniform buffer binding must cover the block the stages declare: the
  // rest is zeros.
  const auto desc = describe(R"_({
      "NAME": "params", "TYPE": "uniform",
      "LAYOUT": [ { "NAME": "a", "TYPE": "vec4" }, { "NAME": "b", "TYPE": "vec4" },
                  { "NAME": "c", "TYPE": "vec4" }, { "NAME": "d", "TYPE": "vec4" } ] })_");
  Device dev;
  REQUIRE(dev.rhi);
  REQUIRE(dev.batch);
  const auto none = [](const std::string&, int fallback) { return fallback; };

  SECTION("when the node is set up")
  {
    RawPipelineAuxBuffers aux;
    aux.init(
        desc, *dev.rhi, *dev.batch, cpuAuxiliary("params", {1.f, 2.f, 3.f, 4.f}), none,
        k_megabyte);
    const auto* e = entry(aux, "params");
    REQUIRE(e);
    REQUIRE(e->is_uniform);
    REQUIRE(e->min_size == 64);
    REQUIRE(e->buffer);
    CHECK(e->buffer->size() >= 64u);
    CHECK(e->size == int64_t(e->buffer->size()));
    aux.release(*dev.rhi);
  }

  SECTION("when the geometry changes")
  {
    RenderList list{dev.output, dev.state()};
    RawPipelineAuxBuffers aux;
    aux.init(desc, *dev.rhi, *dev.batch, {}, none, k_megabyte);
    auto* e = entry(aux, "params");
    REQUIRE(e);
    REQUIRE(!e->buffer);
    const auto spec = cpuAuxiliary("params", {1.f, 2.f, 3.f, 4.f});
    CHECK(aux.rematch(list, *dev.batch, spec.meshes->meshes[0], false));
    REQUIRE(e->buffer);
    CHECK(e->buffer->size() >= 64u);
    CHECK(e->size == int64_t(e->buffer->size()));
    // The same bytes again: nothing to upload, nothing to rebind.
    CHECK(!aux.rematch(list, *dev.batch, spec.meshes->meshes[0], false));
    CHECK(!aux.contentChanged);
    aux.release(*dev.rhi);
  }
}

TEST_CASE("raw pipeline auxiliary buffers: a PERSISTENT pair is not replaced by a buffer of the geometry", "[gfx][isf][auxiliary]")
{
  // The pair is the node's own, exchanged every frame: a geometry that
  // publishes an auxiliary of the same name does not take the place of one
  // half of it.
  const auto desc = describe(R"_({
      "NAME": "state", "ACCESS": "read_write", "PERSISTENT": true, "SIZE": "4",
      "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })_");
  Device dev;
  REQUIRE(dev.rhi);
  REQUIRE(dev.batch);
  RenderList list{dev.output, dev.state()};

  RawPipelineAuxBuffers aux;
  aux.init(
      desc, *dev.rhi, *dev.batch, {}, [](const std::string&, int) { return 4; },
      k_megabyte);
  auto* e = entry(aux, "state");
  REQUIRE(e);
  REQUIRE(e->persistent);
  QRhiBuffer* const current = e->buffer;
  QRhiBuffer* const previous = e->prev_buffer;
  REQUIRE(current);
  REQUIRE(previous);

  std::unique_ptr<QRhiBuffer> theirs{
      dev.rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 64)};
  REQUIRE(theirs->create());
  ossia::geometry g;
  g.buffers.push_back({.data = ossia::geometry::gpu_buffer{theirs.get(), 64}});
  g.auxiliary.push_back({.name = "state", .buffer = 0, .byte_offset = 0, .byte_size = 64});

  CHECK(!aux.rematch(list, *dev.batch, g, false));
  CHECK(!aux.contentChanged);
  CHECK(e->owned);
  CHECK(e->buffer == current);
  CHECK(e->prev_buffer == previous);

  // And the same with the bytes on the CPU.
  const auto spec = cpuAuxiliary("state", std::vector<float>(16, 1.f));
  CHECK(!aux.rematch(list, *dev.batch, spec.meshes->meshes[0], false));
  CHECK(e->buffer == current);
  CHECK(e->prev_buffer == previous);
  aux.release(*dev.rhi);
}

TEST_CASE("raw pipeline auxiliary buffers: a block whose name is withdrawn reads its placeholder", "[gfx][isf][auxiliary]")
{
  // Whether the geometry carried the block on the CPU or in a GPU buffer.
  const auto desc = describe(R"_({
      "NAME": "params", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })_");
  Device dev;
  REQUIRE(dev.rhi);
  REQUIRE(dev.batch);
  RenderList list{dev.output, dev.state()};
  const auto none = [](const std::string&, int fallback) { return fallback; };

  std::unique_ptr<QRhiBuffer> theirs{
      dev.rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 64)};
  REQUIRE(theirs->create());
  ossia::geometry gpu;
  gpu.buffers.push_back({.data = ossia::geometry::gpu_buffer{theirs.get(), 64}});
  gpu.auxiliary.push_back(
      {.name = "params", .buffer = 0, .byte_offset = 0, .byte_size = 64});
  const auto cpu = cpuAuxiliary("params", std::vector<float>(16, 1.f));

  for(const auto* published : {&cpu.meshes->meshes[0], &gpu})
  {
    INFO((published == &gpu ? "GPU" : "CPU"));
    RawPipelineAuxBuffers aux;
    aux.init(desc, *dev.rhi, *dev.batch, {}, none, k_megabyte);
    auto* e = entry(aux, "params");
    REQUIRE(e);
    REQUIRE(aux.rematch(list, *dev.batch, *published, false));
    REQUIRE(e->buffer);
    REQUIRE(e->size == 64);

    // Published still: nothing changes.
    CHECK(!aux.follow(list, *dev.batch, published, false, {}));
    CHECK(aux.rangeChanged.empty());
    CHECK(e->size == 64);

    // The same mesh without the block: another buffer to bind, once.
    const ossia::geometry without{};
    CHECK(!aux.rematch(list, *dev.batch, without, false));
    CHECK(!aux.follow(list, *dev.batch, &without, false, {}));
    REQUIRE(e->buffer);
    CHECK(e->owned);
    CHECK(e->cpu_source == nullptr);
    CHECK(e->size == 16);
    CHECK(e->offset == 0);
    QRhiBuffer* const placeholder = e->buffer;
    aux.rangeChanged.clear();
    CHECK(!aux.follow(list, *dev.batch, &without, false, {}));
    CHECK(aux.rangeChanged.empty());
    CHECK(e->buffer == placeholder);

    // And back.
    CHECK(aux.rematch(list, *dev.batch, *published, false));
    CHECK(e->size == 64);
    aux.release(*dev.rhi);
  }
}

TEST_CASE("raw pipeline auxiliary buffers: a block is bound to the stages that declare it", "[gfx][isf][auxiliary][visibility]")
{
  using B = QRhiShaderResourceBinding;
  const auto block = [](const std::string& name, const std::string& more) {
    return R"_({ "NAME": ")_" + name + R"_(", "ACCESS": "read_only", )_" + more
           + R"_( "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })_";
  };
  const auto desc = describe(
      block("plain", "") + "," + block("frag", R"_("VISIBILITY": "fragment",)_") + ","
      + block("off", R"_("VISIBILITY": "none",)_") + ","
      + block("vert", R"_("VISIBILITY": "vertex",)_") + ","
      + block("both", R"_("VISIBILITY": "vertex+fragment",)_"));
  Device dev;
  REQUIRE(dev.rhi);
  REQUIRE(dev.batch);
  RawPipelineAuxBuffers aux;
  aux.init(
      desc, *dev.rhi, *dev.batch, {},
      [](const std::string&, int fallback) { return fallback; }, k_megabyte);
  GraphicsStorageResources storage;
  RawPipelineInputTextures tex;
  const auto list = buildRawPipelineBindings(
      *dev.rhi, *dev.batch, {}, computeRawPipelineSlots(desc, 0), 0, storage, aux, tex,
      nullptr, B::VertexStage | B::FragmentStage);

  const auto check = [&](const char* name, int binding, B::StageFlags stages) {
    INFO(name);
    const auto* e = entry(aux, name);
    REQUIRE(e);
    CHECK(e->binding == binding);
    int found = 0;
    for(const auto& b : list)
    {
      const auto* d = reinterpret_cast<const B::Data*>(&b);
      if(d->binding != binding)
        continue;
      found++;
      CHECK(d->stage == stages);
    }
    CHECK(found == (binding >= 0 ? 1 : 0));
  };
  check("plain", 3, B::VertexStage | B::FragmentStage);
  check("frag", 4, B::FragmentStage);
  check("off", -1, {});
  check("vert", 5, B::VertexStage);
  check("both", 6, B::VertexStage | B::FragmentStage);
  aux.release(*dev.rhi);
}
