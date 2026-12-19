// A raw raster reads an upstream geometry auxiliary from the range it is
// published at. The auxiliary carries a byte_offset into its buffer (the
// ScenePreprocessor bucket shape, or a CSF republishing a borrowed range);
// name-matching it into a storage INPUT bound the buffer from byte 0, and a
// CPU-side auxiliary was uploaded from its first byte, whatever the offset
// (shader board U42, plan step 4). aux_range::AuxProducerNode publishes item i
// = (i + 1, 0, 0, 0) at `offset`: at 256 bytes, the first item read is 17.
// An offset the device cannot bind a buffer at (off its storage offset
// alignment, 2 here: Intel aligns to 4, the others higher) is refused like a buffer of
// the wrong kind or size: the block keeps its zero placeholder, with one
// warning. It was bound from byte 0, so the shader read the data that many
// bytes off. A range that moves at run time is followed, and so is one that
// grows or shrinks in place: the block's range is the published extent, and
// items past the extent it was first bound with read as nothing (the Scene
// Preprocessor's per_draws when a draw is added within its capacity).
#include "GfxLogCapture.hpp"
#include "IsfTestCommon.hpp"

#include "GfxAuxRangeProducer.hpp"

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/IndirectCountClamp.hpp>
#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>
#include <Gfx/Graph/VertexFallbackPlan.hpp>
#include <ossia/detail/small_flat_map.hpp>

#include <QFile>
#include <QTemporaryDir>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <atomic>
#include <span>
#include <string>
#include <vector>

// The raster's passes and storage, to read the range `items` is bound at.
#define private public
#include <Gfx/Graph/RenderedRawRasterPipelineNode.hpp>
#undef private

using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
// `items` read either as a nested AUXILIARY block or as a storage INPUT that
// the upstream auxiliary is name-matched into.
std::string fragment(bool nested)
{
  const std::string block = R"({ "NAME": "items", )"
                            + std::string(nested ? "" : R"("TYPE": "storage", )")
                            + R"("ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })";
  return R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "first" } ],
  )_" + std::string(nested ? R"("AUXILIARY": [ )" + block + " ],\n  \"INPUTS\": []"
                           : R"("INPUTS": [ )" + block + " ]")
         + R"_(,
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none" }
}*/
void main() { first = vec4(items.data[0].x / 255.0, 0.0, 0.0, 1.0); }
)_";
}
}

namespace
{
struct Shot
{
  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> before{}, after{};
  int refusals = 0;
};

// Renders with the producer at `offset`, then at `moveTo` when >= 0.
Shot shoot(score::gfx::GraphicsApi api, const QString& fs, int offset, int moveTo = -1)
{
  Shot s;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    LogCapture log;
    GfxPipeline p;
    auto n = std::make_unique<aux_range::AuxProducerNode>();
    n->offset = offset;
    auto* producerNode = n.get();
    const int producer = p.addNode(std::move(n));
    const int raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
    if(producer < 0 || raster < 0)
    {
      s.err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.err = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    auto img = p.readback(sink);
    if(!img.valid())
    {
      s.err = "readback failed";
      return;
    }
    s.before = img.center();
    if(moveTo >= 0)
    {
      producerNode->offset = moveTo;
      p.render(3);
      img = p.readback(sink);
      if(!img.valid())
      {
        s.err = "readback failed";
        return;
      }
      s.after = img.center();
    }
    s.refusals = log.count({u"items", u"cannot bind a buffer at"});
  });
  return s;
}

QString writeShader(const QTemporaryDir& dir, bool nested)
{
  const QString fs = dir.filePath(nested ? "aux-first-nested.fs" : "aux-first-input.fs");
  QFile f{fs};
  if(f.open(QIODevice::WriteOnly))
    f.write(QByteArray::fromStdString(fragment(nested)));
  return fs;
}
}

TEST_CASE(
    "a raw raster reads an auxiliary from its published offset", "[gfx][auxiliary][U42]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool nested = GENERATE(true, false);
  const int offset = GENERATE(0, 256);
  CAPTURE(backend_name(api), nested, offset);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = dir.filePath("aux-first.fs");
  {
    QFile f{fs};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray::fromStdString(fragment(nested)));
  }

  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> centre{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto n = std::make_unique<aux_range::AuxProducerNode>();
    n->offset = offset;
    const int producer = p.addNode(std::move(n));
    const int raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
    if(producer < 0 || raster < 0)
    {
      err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    const auto img = p.readback(sink);
    if(!img.valid())
    {
      err = "readback failed";
      return;
    }
    centre = img.center();
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  INFO("first item read " << int(centre[0]));
  CHECK(int(centre[0]) == offset / 16 + 1);
}

TEST_CASE(
    "an auxiliary offset the device cannot bind at is refused, with one warning",
    "[gfx][auxiliary][U42]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool nested = GENERATE(true, false);
  CAPTURE(backend_name(api), nested);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto s = shoot(api, writeShader(dir, nested), 2);
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.err);
  REQUIRE(s.err.empty());
  CHECK(int(s.before[0]) == 0);
  CHECK(s.refusals == 1);
}

TEST_CASE(
    "a raw raster follows an auxiliary range that moves at run time",
    "[gfx][auxiliary][U42]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool nested = GENERATE(true, false);
  CAPTURE(backend_name(api), nested);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto s = shoot(api, writeShader(dir, nested), 0, 512);
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.err);
  REQUIRE(s.err.empty());
  CHECK(int(s.before[0]) == 1);
  CHECK(int(s.after[0]) == 512 / 16 + 1);
}

namespace
{
constexpr int kProbed = 20;

// Red: item kProbed. Green: how many items the block holds.
std::string probeFragment(bool nested, bool procedural)
{
  const std::string block = R"({ "NAME": "items", )"
                            + std::string(nested ? "" : R"("TYPE": "storage", )")
                            + R"("ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })";
  return R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ )_"
         + std::string(procedural ? "" : R"({ "TYPE": "vec4", "NAME": "position" })")
         + R"_( ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "first" } ],
  )_" + std::string(nested ? R"("AUXILIARY": [ )" + block + " ],\n  \"INPUTS\": []"
                           : R"("INPUTS": [ )" + block + " ]")
         + R"_(,
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none")_"
         + std::string(procedural ? R"(, "VERTEX_COUNT": 3, "TOPOLOGY": "triangles")" : "")
         + R"_( }
}*/
void main()
{
  first = vec4(items.data[)_"
         + std::to_string(kProbed) + R"_(].x / 255.0, float(items.data.length()) / 255.0, 0.0, 1.0);
}
)_";
}

// `count` vec4 at `offset` of one fixed 4096-byte storage or uniform buffer,
// published on a Buffer port; item i holds (i + 1, 0, 0, 0). A `count` of 0
// publishes a byte_size of 0: the rest of the buffer from `offset`.
struct ItemsBufferNode final : score::gfx::ProcessNode
{
  static constexpr int kCapacity = 4096;
  int count{8};
  int offset{0};
  bool uniform{false};
  ItemsBufferNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Buffer, {}});
  }
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct ItemsBufferRenderer final : score::gfx::NodeRenderer
{
  const ItemsBufferNode& node;
  QRhiBuffer* items{};
  explicit ItemsBufferRenderer(const ItemsBufferNode& n)
      : NodeRenderer{n}
      , node{n}
  {
  }
  score::gfx::BufferView bufferForOutput(const score::gfx::Port&) override
  {
    return {.handle = items,
            .byte_offset = node.offset,
            .byte_size = items ? node.count * 16 : 0};
  }
  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    auto& rhi = *renderer.state.rhi;
    items = node.uniform ? rhi.newBuffer(
                               QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                               ItemsBufferNode::kCapacity)
                         : rhi.newBuffer(
                               QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                               ItemsBufferNode::kCapacity);
    items->setName("aux_range.port_items");
    items->create();
    std::vector<float> v(ItemsBufferNode::kCapacity / 4, 0.f);
    for(int i = 0; i < ItemsBufferNode::kCapacity / 16; i++)
      v[i * 4] = float(i + 1);
    if(node.uniform)
      res.updateDynamicBuffer(items, 0, ItemsBufferNode::kCapacity, v.data());
    else
      res.uploadStaticBuffer(items, 0, ItemsBufferNode::kCapacity, v.data());
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*) override { }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override { }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList& renderer) override
  {
    renderer.releaseBuffer(items);
    items = nullptr;
    m_initialized = false;
  }
};

score::gfx::NodeRenderer*
ItemsBufferNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new ItemsBufferRenderer{*this};
}

struct Extent
{
  bool skipped = false;
  std::string err;
  // What the block reported with 8, 24 then 8 items published.
  std::array<uint8_t, 4> few{}, many{}, fewAgain{};
};
}

TEST_CASE(
    "a raw raster follows an auxiliary that grows and shrinks inside its buffer",
    "[gfx][auxiliary][extent]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The upstream geometry's auxiliary read as a nested block or name-matched
  // into a storage INPUT, or a storage INPUT fed through a Buffer port.
  enum Source { Nested, Matched, Port };
  const auto source = GENERATE(Nested, Matched, Port);
  CAPTURE(backend_name(api), int(source));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = dir.filePath("aux-extent.fs");
  {
    QFile f{fs};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray::fromStdString(probeFragment(source == Nested, source == Port)));
  }

  Extent x;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    int* count{};
    int raster = -1;
    if(source == Port)
    {
      auto n = std::make_unique<ItemsBufferNode>();
      count = &n->count;
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-input-buffer-count.vs"), fs);
      if(producer < 0 || raster < 0 || !p.bufferIn(raster, 0))
      {
        x.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeBufferOut(producer, 0), p.bufferIn(raster, 0));
    }
    else
    {
      auto n = std::make_unique<aux_range::AuxProducerNode>();
      n->count = 8;
      count = &n->count;
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
      if(producer < 0 || raster < 0)
      {
        x.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      x.skipped = p.skipped();
      x.err = x.skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](int items, std::array<uint8_t, 4>& into) {
      *count = items;
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
        x.err = "readback failed";
      else
        into = img.center();
    };
    shot(8, x.few);
    shot(24, x.many);
    shot(8, x.fewAgain);
  });
  if(x.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << x.err);
  REQUIRE(x.err.empty());

  CHECK(int(x.few[1]) == 8);
  // The item the buffer gained is read, and counted.
  CHECK(int(x.many[0]) == kProbed + 1);
  CHECK(int(x.many[1]) == 24);
  CHECK(int(x.fewAgain[1]) == 8);
}

TEST_CASE(
    "every mesh of a raw raster's input follows the auxiliary that grows inside "
    "its buffer",
    "[gfx][auxiliary][extent][multimesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool nested = GENERATE(true, false);
  CAPTURE(backend_name(api), nested);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = dir.filePath("aux-extent-meshes.fs");
  {
    QFile f{fs};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray::fromStdString(probeFragment(nested, false)));
  }

  // What each of the two meshes drew with 8, 24 then 8 items published.
  bool skipped = false;
  std::string err;
  std::array<std::array<uint8_t, 4>, 2> few{}, many{}, fewAgain{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto n = std::make_unique<aux_range::AuxProducerNode>();
    n->count = 8;
    n->meshes = 2;
    auto* node = n.get();
    const int producer = p.addNode(std::move(n));
    const int raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
    if(producer < 0 || raster < 0)
    {
      err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](int items, std::array<std::array<uint8_t, 4>, 2>& into) {
      node->count = items;
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      // Clip-space x = -0.5 and 0.5, mid height.
      into[0] = img.at(4, 8);
      into[1] = img.at(12, 8);
    };
    shot(8, few);
    shot(24, many);
    shot(8, fewAgain);
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());

  for(int mesh = 0; mesh < 2; mesh++)
  {
    CAPTURE(mesh);
    // Drawn at all, then with the item the buffer gained.
    CHECK(int(few[mesh][3]) == 255);
    CHECK(int(few[mesh][1]) == 8);
    CHECK(int(many[mesh][0]) == kProbed + 1);
    CHECK(int(many[mesh][1]) == 24);
    CHECK(int(fewAgain[mesh][1]) == 8);
  }
}

namespace
{
// How `items` reaches the raster: a nested AUXILIARY block or a storage /
// uniform INPUT name-matched from the upstream geometry's auxiliary
// (aux_range::AuxProducerNode), or an INPUT fed through its Buffer port
// (ItemsBufferNode, drawn procedurally).
enum class Feed
{
  Nested,
  Matched,
  Port
};

std::string itemsBlock(Feed feed, bool uniform)
{
  if(uniform)
    return std::string(R"({ "NAME": "items", "TYPE": "uniform", )")
           + (feed == Feed::Nested ? "" : R"("VISIBILITY": "fragment", )")
           + R"("LAYOUT": [ { "NAME": "tint", "TYPE": "vec4" } ] })";
  return std::string(R"({ "NAME": "items", )")
         + (feed == Feed::Nested ? "" : R"("TYPE": "storage", )")
         + R"("ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })";
}

// A raw raster declaring `items` as `feed` has it. `header` ends the JSON
// header (an EXECUTION_MODEL), `body` is main()'s.
std::string itemsRaster(
    Feed feed, bool uniform, const std::string& outputs, const std::string& header,
    const std::string& body)
{
  const bool procedural = feed == Feed::Port;
  return R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ )_"
         + std::string(procedural ? "" : R"({ "TYPE": "vec4", "NAME": "position" })")
         + R"_( ],
  "FRAGMENT_OUTPUTS": [ )_" + outputs + R"_( ],
  )_"
         + (feed == Feed::Nested
                ? R"("AUXILIARY": [ )" + itemsBlock(feed, uniform) + " ],\n  \"INPUTS\": []"
                : R"("INPUTS": [ )" + itemsBlock(feed, uniform) + " ]")
         + header + R"_(,
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none")_"
         + std::string(procedural ? R"(, "VERTEX_COUNT": 3, "TOPOLOGY": "triangles")" : "")
         + R"_( }
}*/
void main()
{
)_" + body
         + "\n}\n";
}

// MANUAL with COUNT "$BYTESIZE_items / 16", the red left on screen is that
// count: every invocation redraws the target with red = (PASSINDEX + 1) / 255.
// Two outputs, as the single-target path never runs the MANUAL loop.
std::string byteSizeRaster(Feed feed, bool uniform)
{
  return itemsRaster(
      feed, uniform,
      R"({ "TYPE": "vec4", "NAME": "counted" }, { "TYPE": "vec4", "NAME": "spare" })",
      R"(,
  "EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": "$BYTESIZE_items / 16" })",
      "  counted = vec4(float(PASSINDEX + 1) / 255.0, 0.0, 0.0, 1.0);\n"
      "  spare = vec4(0.0);");
}

// Red: the first item. Green: how many items the storage block holds.
std::string firstAndLengthRaster(Feed feed)
{
  return itemsRaster(
      feed, false, R"({ "TYPE": "vec4", "NAME": "first" })", "",
      "  first = vec4(items.data[0].x / 255.0, float(items.data.length()) / 255.0, "
      "0.0, 1.0);");
}

QString writeTo(const QTemporaryDir& dir, const char* name, const std::string& text)
{
  const QString path = dir.filePath(name);
  QFile f{path};
  if(!f.open(QIODevice::WriteOnly))
    return {};
  f.write(QByteArray::fromStdString(text));
  return path;
}

// Whichever producer `feed` uses.
struct Producer
{
  aux_range::AuxProducerNode* aux{};
  ItemsBufferNode* port{};
  void set(int count, int offset) const
  {
    if(aux)
    {
      aux->count = count;
      aux->offset = offset;
    }
    if(port)
    {
      port->count = count;
      port->offset = offset;
    }
  }
};

struct Steps
{
  bool skipped = false;
  std::string err;
  std::vector<std::array<uint8_t, 4>> shots;
};

// The raster `fs` fed with `items` by `feed`, rendered into a 16x16 sink. The
// producer gets `setup` before the pipeline is created, then `step(k)` before
// shot k, for each of `steps` shots.
template <typename Setup, typename Step>
Steps renderSteps(
    score::gfx::GraphicsApi api, Feed feed, const QString& fs, int steps, Setup setup,
    Step step)
{
  Steps r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    Producer prod;
    int raster = -1;
    if(feed == Feed::Port)
    {
      auto n = std::make_unique<ItemsBufferNode>();
      prod.port = n.get();
      setup(prod);
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-input-buffer-count.vs"), fs);
      if(producer < 0 || raster < 0 || !p.bufferIn(raster, 0))
      {
        r.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeBufferOut(producer, 0), p.bufferIn(raster, 0));
    }
    else
    {
      auto n = std::make_unique<aux_range::AuxProducerNode>();
      prod.aux = n.get();
      setup(prod);
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
      if(producer < 0 || raster < 0)
      {
        r.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    for(int k = 0; k < steps; k++)
    {
      step(k, prod);
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        r.err = "readback failed";
        return;
      }
      r.shots.push_back(img.center());
    }
  });
  return r;
}
}

TEST_CASE(
    "a raw raster's $BYTESIZE_ is the extent its producer publishes",
    "[gfx][auxiliary][extent][bytesize]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto feed = GENERATE(Feed::Nested, Feed::Matched, Feed::Port);
  const bool uniform = GENERATE(false, true);
  CAPTURE(backend_name(api), int(feed), uniform);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = writeTo(dir, "bytesize.fs", byteSizeRaster(feed, uniform));

  // 8, 24 then 8 items at byte 256 of the 4096-byte buffer, then the rest of
  // the buffer (a published size of 0): 240 items.
  constexpr int kOffset = 256;
  constexpr int counts[] = {8, 24, 8, 0};
  const auto r = renderSteps(
      api, feed, fs, 4,
      [&](const Producer& p) {
    if(p.aux)
      p.aux->uniform = uniform;
    if(p.port)
      p.port->uniform = uniform;
    p.set(counts[0], kOffset);
  }, [&](int k, const Producer& p) { p.set(counts[k], kOffset); });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = uniform ? nullptr : storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 4);

  CHECK(int(r.shots[0][0]) == 8);
  CHECK(int(r.shots[1][0]) == 24);
  CHECK(int(r.shots[2][0]) == 8);
  CHECK(int(r.shots[3][0]) == (4096 - kOffset) / 16);
}

TEST_CASE(
    "a CSF's $BYTESIZE_ of a port-fed block is the extent its producer publishes",
    "[gfx][csf][extent][bytesize]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool uniform = GENERATE(false, true);
  CAPTURE(backend_name(api), uniform);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  // One workgroup per vec4 the block holds; the first invocation writes the
  // workgroup count into every texel.
  const std::string block
      = uniform
            ? R"({ "NAME": "items", "TYPE": "uniform", "LAYOUT": [ { "NAME": "tint", "TYPE": "vec4" } ] })"
            : R"({ "NAME": "items", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] })";
  const QString cs = writeTo(dir, "bytesize.cs", R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    )_" + block + R"_(,
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "4", "HEIGHT": "4" }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "1D_BUFFER", "TARGET": "$BYTESIZE_items / 16" } } ]
}*/
void main()
{
  if(gl_GlobalInvocationID != uvec3(0u))
    return;
  const float n = float(gl_NumWorkGroups.x * gl_NumWorkGroups.y * gl_NumWorkGroups.z);
  for(int y = 0; y < 4; y++)
    for(int x = 0; x < 4; x++)
      imageStore(outputImage, ivec2(x, y), vec4(n / 255.0, 0.0, 0.0, 1.0));
}
)_");

  constexpr int kOffset = 256;
  constexpr int counts[] = {8, 24, 8, 0};
  Steps r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto n = std::make_unique<ItemsBufferNode>();
    auto* items = n.get();
    items->uniform = uniform;
    items->offset = kOffset;
    items->count = counts[0];
    const int producer = p.addNode(std::move(n));
    const int csf = p.addCsf(cs);
    if(producer < 0 || csf < 0 || !p.bufferIn(csf, 0))
    {
      r.err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeBufferOut(producer, 0), p.bufferIn(csf, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(csf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    for(int count : counts)
    {
      items->count = count;
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        r.err = "readback failed";
        return;
      }
      r.shots.push_back(img.center());
    }
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(std::string{backend_name(api)} + ": " + why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 4);

  CHECK(int(r.shots[0][0]) == 8);
  CHECK(int(r.shots[1][0]) == 24);
  CHECK(int(r.shots[2][0]) == 8);
  CHECK(int(r.shots[3][0]) == (4096 - kOffset) / 16);
}

TEST_CASE(
    "a raw raster follows an auxiliary range changed in place, without a new "
    "geometry",
    "[gfx][auxiliary][extent][inplace]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto feed = GENERATE(Feed::Nested, Feed::Matched);
  CAPTURE(backend_name(api), int(feed));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = writeTo(dir, "inplace.fs", firstAndLengthRaster(feed));

  // The producer writes each range into the geometry it already published:
  // the consumer gets no geometry change.
  struct Range
  {
    int count, offset;
  };
  constexpr Range ranges[] = {{8, 0}, {24, 0}, {24, 256}, {8, 256}};
  const auto r = renderSteps(
      api, feed, fs, 4,
      [&](const Producer& p) {
    p.aux->inPlace = true;
    p.set(ranges[0].count, ranges[0].offset);
  }, [&](int k, const Producer& p) { p.set(ranges[k].count, ranges[k].offset); });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 4);

  for(std::size_t k = 0; k < 4; k++)
  {
    CAPTURE(k);
    CHECK(int(r.shots[k][0]) == ranges[k].offset / 16 + 1);
    CHECK(int(r.shots[k][1]) == ranges[k].count);
  }
}

TEST_CASE(
    "a block fed through its port follows a range that goes to the end of the "
    "buffer",
    "[gfx][auxiliary][extent][toend]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto feed = GENERATE(Feed::Nested, Feed::Matched, Feed::Port);
  CAPTURE(backend_name(api), int(feed));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = writeTo(dir, "toend.fs", firstAndLengthRaster(feed));

  // 2 items at byte 256, then a published size of 0: the rest of the buffer,
  // 240 items. Nested and Matched are the geometry's counterparts.
  constexpr int kOffset = 256;
  constexpr int counts[] = {2, 0, 2};
  const auto r = renderSteps(
      api, feed, fs, 3, [&](const Producer& p) { p.set(counts[0], kOffset); },
      [&](int k, const Producer& p) { p.set(counts[k], kOffset); });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 3);

  CHECK(int(r.shots[0][1]) == 2);
  CHECK(int(r.shots[1][0]) == kOffset / 16 + 1);
  CHECK(int(r.shots[1][1]) == (4096 - kOffset) / 16);
  CHECK(int(r.shots[2][1]) == 2);
}

TEST_CASE(
    "a raw raster block whose geometry auxiliary goes away reads zeros",
    "[gfx][auxiliary][removed]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto feed = GENERATE(Feed::Nested, Feed::Matched);
  // A new geometry without `items`, or `items` erased from the geometry
  // already published.
  const bool inPlace = GENERATE(false, true);
  CAPTURE(backend_name(api), int(feed), inPlace);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = writeTo(dir, "removed.fs", firstAndLengthRaster(feed));

  constexpr bool published[] = {true, false, false, true};
  const auto r = renderSteps(
      api, feed, fs, 4,
      [&](const Producer& p) {
    p.aux->inPlace = inPlace;
    p.set(8, 0);
  }, [&](int k, const Producer& p) { p.aux->publishItems = published[k]; });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 4);

  CHECK(int(r.shots[0][3]) == 255);
  CHECK(int(r.shots[0][0]) == 1);
  // The zero-filled placeholder, not the producer's buffer, and still so on
  // the frames after.
  CHECK(int(r.shots[1][3]) == 255);
  CHECK(int(r.shots[1][0]) == 0);
  CHECK(int(r.shots[2][0]) == 0);
  // Published again. A nested AUXILIARY block adopts a buffer it does not
  // hold on a geometry change only, which an in-place producer never makes.
  if(!(feed == Feed::Nested && inPlace))
    CHECK(int(r.shots[3][0]) == 1);
}

TEST_CASE(
    "a CSF republishes a storage block adopted from an auxiliary at its range",
    "[gfx][csf][auxiliary][extent]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto feed = GENERATE(Feed::Nested, Feed::Matched);
  const bool inPlace = GENERATE(false, true);
  CAPTURE(backend_name(api), int(feed), inPlace);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  // `items` name-matches the producer's auxiliary, which the CSF republishes
  // under the same name on its output geometry.
  const QString cs = writeTo(dir, "adopt.cs", R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry", "ATTRIBUTES": [] },
    { "NAME": "items", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } } ]
}*/
void main()
{
}
)_");
  const QString fs = writeTo(dir, "adopted.fs", firstAndLengthRaster(feed));

  constexpr int kOffset = 256;
  constexpr int counts[] = {8, 24, 8};
  Steps r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto n = std::make_unique<aux_range::AuxProducerNode>();
    auto* items = n.get();
    items->inPlace = inPlace;
    items->offset = kOffset;
    items->count = counts[0];
    const int producer = p.addNode(std::move(n));
    const int csf = p.addCsf(cs);
    const int raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
    if(producer < 0 || csf < 0 || raster < 0)
    {
      r.err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(csf, 0));
    p.wire(p.geometryOut(csf, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    for(int count : counts)
    {
      items->count = count;
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        r.err = "readback failed";
        return;
      }
      r.shots.push_back(img.center());
    }
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(std::string{backend_name(api)} + ": " + why);
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.shots.size() == 3);

  for(std::size_t k = 0; k < 3; k++)
  {
    CAPTURE(k);
    // Drawn, from the producer's offset, with the extent it publishes now.
    CHECK(int(r.shots[k][3]) == 255);
    CHECK(int(r.shots[k][0]) == kOffset / 16 + 1);
    CHECK(int(r.shots[k][1]) == counts[k]);
  }
}

namespace
{
// A uniform block of one vec4. Red: its first component.
std::string uniformFragment(bool procedural)
{
  return R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ )_"
         + std::string(procedural ? "" : R"({ "TYPE": "vec4", "NAME": "position" })")
         + R"_( ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "counted" }, { "TYPE": "vec4", "NAME": "spare" } ],
  "INPUTS": [
    { "NAME": "items", "TYPE": "uniform", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "tint", "TYPE": "vec4" } ] }
  ],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none")_"
         + std::string(procedural ? R"(, "VERTEX_COUNT": 3, "TOPOLOGY": "triangles")" : "")
         + R"_( }
}*/
void main()
{
  counted = vec4(items.tint.x / 255.0, 0.0, 0.0, 1.0);
  spare = vec4(0.0);
}
)_";
}

// The range the raster's `items` uniform binding holds in the resource
// bindings of each pass that draws the shader; {-1, -1} when one does not bind
// the buffer the block borrowed.
struct BoundRange
{
  int offset = -1;
  int size = -1;
  bool operator==(const BoundRange&) const = default;
};

std::vector<BoundRange> itemsBindings(score::gfx::ISFNode& raster)
{
  std::vector<BoundRange> out;
  for(auto& [rl, renderer] : raster.renderedNodes)
  {
    auto* rrp = dynamic_cast<score::gfx::RenderedRawRasterPipelineNode*>(renderer);
    if(!rrp)
      continue;
    for(const auto& u : rrp->m_storage.ubos)
    {
      if(u.name != "items" || u.binding < 0)
        continue;
      for(auto& [edge, pass] : rrp->m_passes)
      {
        // The passes that copy the targets into each output edge (MRT blit
        // passes, without a process block) bind no block of the shader.
        if(!pass.processUBO)
          continue;
        BoundRange r;
        if(pass.p.srb)
          for(auto it = pass.p.srb->cbeginBindings(); it != pass.p.srb->cendBindings();
              ++it)
          {
            const auto* d
                = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
            if(d->binding == u.binding
               && d->type == QRhiShaderResourceBinding::UniformBuffer
               && d->u.ubuf.buf == u.buffer)
              r = {int(d->u.ubuf.offset), int(d->u.ubuf.maybeSize)};
          }
        out.push_back(r);
      }
    }
  }
  return out;
}
}

TEST_CASE(
    "a raw raster follows a uniform block published at an offset whose size "
    "changes in place",
    "[gfx][auxiliary][extent][uniform]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // Name-matched from the upstream geometry, or fed through a Buffer port.
  const bool port = GENERATE(false, true);
  CAPTURE(backend_name(api), port);
  constexpr int kOffset = 256;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString fs = dir.filePath("uniform-extent.fs");
  {
    QFile f{fs};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray::fromStdString(uniformFragment(port)));
  }

  Extent x;
  // Then with 24 items moved to kMoved: item 32.
  constexpr int kMoved = 512;
  std::array<uint8_t, 4> moved{};
  // The range `items` is bound at in each pass, after each of the four shots.
  std::array<std::vector<BoundRange>, 4> bound;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    int* count{};
    int* offset{};
    int raster = -1;
    if(port)
    {
      auto n = std::make_unique<ItemsBufferNode>();
      n->uniform = true;
      n->offset = kOffset;
      n->count = 24;
      count = &n->count;
      offset = &n->offset;
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-input-buffer-count.vs"), fs);
      if(producer < 0 || raster < 0 || !p.bufferIn(raster, 0))
      {
        x.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeBufferOut(producer, 0), p.bufferIn(raster, 0));
    }
    else
    {
      auto n = std::make_unique<aux_range::AuxProducerNode>();
      n->uniform = true;
      n->offset = kOffset;
      n->count = 24;
      count = &n->count;
      offset = &n->offset;
      const int producer = p.addNode(std::move(n));
      raster = p.addRaster(corpus("rr-aux-count.vs"), fs);
      if(producer < 0 || raster < 0)
      {
        x.err = "build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(producer, 0), p.geometryIn(raster, 0));
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      x.skipped = p.skipped();
      x.err = x.skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](int items, int at, std::array<uint8_t, 4>& into,
                          std::vector<BoundRange>& ranges) {
      *count = items;
      *offset = at;
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
        x.err = "readback failed";
      else
        into = img.center();
      ranges = itemsBindings(*p.isf(raster));
    };
    shot(24, kOffset, x.few, bound[0]);
    shot(40, kOffset, x.many, bound[1]);
    shot(24, kOffset, x.fewAgain, bound[2]);
    shot(24, kMoved, moved, bound[3]);
  });
  if(x.skipped)
    SKIP("backend unavailable");
  INFO("error=" << x.err);
  REQUIRE(x.err.empty());

  // A uniform block has no length to report: what shows is that it is read
  // from its offset whatever the extent published past it. Item 16.
  CHECK(int(x.few[0]) == kOffset / 16 + 1);
  CHECK(int(x.many[0]) == kOffset / 16 + 1);
  CHECK(int(x.fewAgain[0]) == kOffset / 16 + 1);
  // Moved, it is read from where it went: a binding that kept the range it
  // was first given reads item 16 still.
  CHECK(int(moved[0]) == kMoved / 16 + 1);

  // The extent is not seen by the shader: every pass binds the published
  // range, offset and size, after each change.
  const std::array<BoundRange, 4> want{
      BoundRange{kOffset, 24 * 16}, BoundRange{kOffset, 40 * 16},
      BoundRange{kOffset, 24 * 16}, BoundRange{kMoved, 24 * 16}};
  for(int k = 0; k < 4; k++)
  {
    CAPTURE(k);
    REQUIRE(!bound[k].empty());
    for(const auto& r : bound[k])
    {
      CHECK(r.offset == want[k].offset);
      CHECK(r.size == want[k].size);
    }
  }
}
