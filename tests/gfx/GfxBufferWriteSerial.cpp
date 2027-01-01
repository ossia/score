// RenderList::bufferContentVersion, operation by operation.
//
// With a Qt whose QRhi tracks buffer writes (BufferWriteSerial.hpp:
// QRhiBuffer::writeSerial()), the version of a buffer moves when, and only
// when, something that may change its content is recorded: create(), an upload
// or a dynamic update once its batch is committed, a compute or a render pass
// that binds it for storing, a native copy into it (score::gfx::copyBuffer
// reports it, QRhi cannot see it). Reading it does not: a readback, a load
// binding, being the source of a copy, being a vertex buffer.
//
// With a Qt that has no such thing, the version is 0 until a writer reports
// (RenderList::noteBufferContent), and moves with the reports.
//
// The operations are recorded by a node in its runInitialPasses, on the frame's
// command buffer, as a producer would.
#include <score_test/Gfx.hpp>

#include <Gfx/Graph/BufferWriteSerial.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RhiComputeBarrier.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <string>

using namespace score::test::gfx;

namespace
{
QString corpus(const char* f)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR "/") + QString::fromUtf8(f);
}

const QString computeSrc = QStringLiteral(R"_(#version 450
layout(local_size_x = 1) in;
layout(std430, binding = 0) readonly buffer Src { uint v[]; } src;
layout(std430, binding = 1) buffer Dst { uint v[]; } dst;
void main() { dst.v[0] = src.v[0] + 1u; }
)_");

const QString vertexSrc = QStringLiteral(R"_(#version 450
layout(location = 0) in vec2 position;
out gl_PerVertex { vec4 gl_Position; };
void main() { gl_Position = vec4(position, 0.0, 1.0); }
)_");

const QString fragmentStoreSrc = QStringLiteral(R"_(#version 450
layout(location = 0) out vec4 fragColor;
layout(std430, binding = 0) buffer B { uint v[]; } b;
void main() { b.v[0] = 7u; fragColor = vec4(1.0); }
)_");

const QString fragmentLoadSrc = QStringLiteral(R"_(#version 450
layout(location = 0) out vec4 fragColor;
layout(std430, binding = 0) readonly buffer B { uint v[]; } b;
void main() { fragColor = vec4(float(b.v[0])); }
)_");

struct Probe
{
  bool ran{};
  bool tracked{};
  std::string error;
  // The version of a buffer at a named point.
  ossia::flat_map<std::string, uint64_t> v;
};

struct ProbeNode final : score::gfx::ProcessNode
{
  mutable Probe probe;
  ProbeNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct ProbeRenderer final : score::gfx::NodeRenderer
{
  const ProbeNode& self;
  std::vector<QRhiResource*> owned;

  explicit ProbeRenderer(const ProbeNode& n)
      : NodeRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }

  template <typename T>
  T* keep(T* r)
  {
    owned.push_back(r);
    return r;
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& cb,
      QRhiResourceUpdateBatch*& res, score::gfx::Edge&) override
  {
    Probe& p = self.probe;
    if(p.ran)
      return;
    p.ran = true;
    using RL = score::gfx::RenderList;
    using B = QRhiShaderResourceBinding;
    QRhi& rhi = *renderer.state.rhi;
    if(!rhi.isFeatureSupported(QRhi::Compute))
    {
      p.error = "no compute";
      return;
    }
    const auto at = [&](const char* name, QRhiBuffer* b) {
      p.v[name] = RL::bufferContentVersion(b);
    };
    const auto storage = [&](const char* name) {
      auto* b = keep(rhi.newBuffer(
          QRhiBuffer::Static,
          QRhiBuffer::UsageFlags(score::gfx::compatibleBufferUsage(
              rhi, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer)),
          64));
      b->setName(name);
      at((std::string(name) + " before create").c_str(), b);
      if(!b->create())
        p.error = "buffer creation failed";
      return b;
    };
    const uint32_t words[16]{1, 2, 3, 4};

    QRhiBuffer* a = storage("a");
    QRhiBuffer* b = storage("b");
    QRhiBuffer* c = storage("c");
    QRhiBuffer* e = storage("e");
    p.tracked = RL::bufferWritesTracked(a);
    at("a created", a);
    at("b created", b);
    at("c created", c);
    at("e created", e);

    // What the caller queued so far.
    if(res)
      cb.resourceUpdate(res);
    res = rhi.nextResourceUpdateBatch();

    // Uploads: when the batch is committed.
    {
      auto* batch = rhi.nextResourceUpdateBatch();
      batch->uploadStaticBuffer(a, 0, sizeof(words), words);
      batch->uploadStaticBuffer(b, 0, sizeof(words), words);
      batch->uploadStaticBuffer(c, 0, sizeof(words), words);
      batch->uploadStaticBuffer(e, 0, sizeof(words), words);
      at("a upload queued", a);
      cb.resourceUpdate(batch);
      at("a uploaded", a);
      at("b uploaded", b);
      at("c uploaded", c);
      at("e uploaded", e);
    }

    // A dynamic update.
    QRhiBuffer* d
        = keep(rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    d->create();
    at("d created", d);
    {
      auto* batch = rhi.nextResourceUpdateBatch();
      batch->updateDynamicBuffer(d, 0, sizeof(words), words);
      cb.resourceUpdate(batch);
      at("d updated", d);
    }

    // A readback is a read.
    static QRhiBufferReadbackResult readback;
    readback = {};
    {
      auto* batch = rhi.nextResourceUpdateBatch();
      batch->readBackBuffer(a, 0, 16, &readback);
      cb.resourceUpdate(batch);
      at("a read back", a);
    }

    // A native copy: the destination is written, the source is read.
    cb.beginExternal();
    score::gfx::copyBuffer(rhi, cb, a, b, 16);
    cb.endExternal();
    at("a copied from", a);
    at("b copied into", b);

    // Compute: a load binding and a store binding, then a load-store binding.
    QShader compute = score::gfx::makeCompute(renderer.state, computeSrc);
    const auto computePass = [&](QRhiBuffer* src, QRhiBuffer* dst, bool loadStore) {
      auto* srb = keep(rhi.newShaderResourceBindings());
      srb->setBindings(
          {B::bufferLoad(0, B::ComputeStage, src),
           loadStore ? B::bufferLoadStore(1, B::ComputeStage, dst)
                     : B::bufferStore(1, B::ComputeStage, dst)});
      auto* pipeline = keep(rhi.newComputePipeline());
      pipeline->setShaderStage({QRhiShaderStage::Compute, compute});
      pipeline->setShaderResourceBindings(srb);
      if(!srb->create() || !pipeline->create())
      {
        p.error = "compute pipeline creation failed";
        return;
      }
      cb.beginComputePass();
      cb.setComputePipeline(pipeline);
      cb.setShaderResources(srb);
      cb.dispatch(1, 1, 1);
      cb.endComputePass();
    };
    computePass(a, b, false);
    at("a loaded by compute", a);
    at("b stored by compute", b);
    computePass(a, c, true);
    at("a loaded by compute again", a);
    at("c load-stored by compute", c);

    // A render pass: a fragment shader that reads the buffer, then one that
    // writes it. The vertex buffer is only read.
    QRhiBuffer* vb = keep(
        rhi.newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, 6 * sizeof(float)));
    vb->create();
    {
      const float tri[6]{-1.f, -1.f, 3.f, -1.f, -1.f, 3.f};
      auto* batch = rhi.nextResourceUpdateBatch();
      batch->uploadStaticBuffer(vb, 0, sizeof(tri), tri);
      cb.resourceUpdate(batch);
    }
    at("vb uploaded", vb);
    auto* tex = keep(rhi.newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1, QRhiTexture::RenderTarget));
    tex->create();
    auto* rt = keep(rhi.newTextureRenderTarget({QRhiColorAttachment(tex)}));
    auto* rp = keep(rt->newCompatibleRenderPassDescriptor());
    rt->setRenderPassDescriptor(rp);
    rt->create();
    const auto renderPass = [&](const QString& fragment, bool store) {
      auto [vs, fs] = score::gfx::makeShaders(renderer.state, vertexSrc, fragment);
      auto* srb = keep(rhi.newShaderResourceBindings());
      srb->setBindings(
          {store ? B::bufferLoadStore(0, B::FragmentStage, e)
                 : B::bufferLoad(0, B::FragmentStage, e)});
      auto* pipeline = keep(rhi.newGraphicsPipeline());
      pipeline->setShaderStages(
          {{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, fs}});
      QRhiVertexInputLayout layout;
      layout.setBindings({{2 * sizeof(float)}});
      layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
      pipeline->setVertexInputLayout(layout);
      pipeline->setShaderResourceBindings(srb);
      pipeline->setRenderPassDescriptor(rp);
      if(!srb->create() || !pipeline->create())
      {
        p.error = "graphics pipeline creation failed";
        return;
      }
      cb.beginPass(rt, Qt::black, {1.f, 0});
      cb.setGraphicsPipeline(pipeline);
      cb.setViewport(QRhiViewport(0, 0, 16, 16));
      cb.setShaderResources(srb);
      const QRhiCommandBuffer::VertexInput input{vb, 0};
      cb.setVertexInput(0, 1, &input);
      cb.draw(3);
      cb.endPass();
    };
    renderPass(fragmentLoadSrc, false);
    at("e loaded by a fragment shader", e);
    at("vb drawn from", vb);
    renderPass(fragmentStoreSrc, true);
    at("e stored by a fragment shader", e);

    // A write QRhi cannot see, reported.
    RL::noteNativeBufferWrite(a);
    at("a native write noted", a);

    // The producers' reports.
    RL::setExplicitBufferReports(true);
    RL::noteBufferContent(c);
    at("c content noted", c);
    RL::noteBufferWritten(c);
    at("c write noted", c);
    RL::setExplicitBufferReports(false);
    RL::noteBufferContent(c);
    RL::noteBufferWritten(c);
    at("c noted with the reports off", c);
    RL::setExplicitBufferReports(true);
    // A native write on a buffer that has a version now.
    RL::noteNativeBufferWrite(c);
    at("c native write noted", c);

    // A new native object.
    b->create();
    at("b created again", b);
  }

  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList&) override
  {
    for(auto* r : owned)
    {
      if(r->resourceType() == QRhiResource::Buffer)
        score::gfx::RenderList::forgetBufferContent(static_cast<QRhiBuffer*>(r));
      r->deleteLater();
    }
    owned.clear();
    m_initialized = false;
  }
};

score::gfx::NodeRenderer*
ProbeNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new ProbeRenderer{*this};
}
}

TEST_CASE(
    "buffer content version: moves with every write recorded, and with nothing else",
    "[gfx][buffer-writes]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Probe probe;
  bool skipped = false;
  std::string err;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<ProbeNode>();
    auto* raw = node.get();
    const int src = p.addNode(std::move(node));
    const int raster
        = p.addRaster(corpus("rr-sinkdepth-greater.vs"), corpus("rr-sinkdepth-greater.fs"));
    if(src < 0 || raster < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(src, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    probe = raw->probe;
  });
  if(skipped)
    SKIP("backend unavailable");
  if(probe.error == "no compute")
    SKIP("no compute shaders on this backend");
  INFO("error: " << err << " / " << probe.error);
  REQUIRE(err.empty());
  REQUIRE(probe.ran);
  REQUIRE(probe.error.empty());

  const auto v = [&](const char* name) {
    INFO("point: " << name);
    const auto it = probe.v.find(name);
    REQUIRE(it != probe.v.end());
    return it->second;
  };
  CAPTURE(probe.tracked, score::gfx::qrhiHasBufferWriteSerial<>);
  CHECK(probe.tracked == score::gfx::qrhiHasBufferWriteSerial<>);

  if(probe.tracked)
  {
    // Nothing before create(), something after, and never the same value for
    // two buffers.
    CHECK(v("a before create") == 0);
    CHECK(v("a created") != 0);
    CHECK(v("b created") != 0);
    CHECK(v("a created") != v("b created"));
    CHECK(v("b created") != v("c created"));
    CHECK(v("c created") != v("e created"));

    // An upload counts when its batch is committed.
    CHECK(v("a upload queued") == v("a created"));
    CHECK(v("a uploaded") > v("a created"));
    CHECK(v("b uploaded") > v("b created"));
    CHECK(v("d created") != 0);
    CHECK(v("d updated") > v("d created"));

    // Reads.
    CHECK(v("a read back") == v("a uploaded"));
    CHECK(v("a copied from") == v("a uploaded"));
    CHECK(v("a loaded by compute") == v("a uploaded"));
    CHECK(v("a loaded by compute again") == v("a uploaded"));
    CHECK(v("e loaded by a fragment shader") == v("e uploaded"));
    CHECK(v("vb drawn from") == v("vb uploaded"));

    // Writes.
    CHECK(v("b copied into") > v("b uploaded"));
    CHECK(v("b stored by compute") > v("b copied into"));
    CHECK(v("c load-stored by compute") > v("c uploaded"));
    CHECK(v("e stored by a fragment shader") > v("e uploaded"));
    CHECK(v("a native write noted") > v("a uploaded"));
    CHECK(v("b created again") > v("b stored by compute"));

    // QRhi has seen everything: the producers' reports change nothing.
    CHECK(v("c content noted") == v("c load-stored by compute"));
    CHECK(v("c write noted") == v("c load-stored by compute"));
    CHECK(v("c noted with the reports off") == v("c load-stored by compute"));
    CHECK(v("c native write noted") > v("c load-stored by compute"));
  }
  else
  {
    // Nothing is known of a buffer until a producer reports.
    for(const char* name :
        {"a created", "a uploaded", "b uploaded", "d updated", "a read back",
         "b copied into", "b stored by compute", "c load-stored by compute",
         "e stored by a fragment shader", "a native write noted", "b created again"})
      CHECK(v(name) == 0);
    CHECK(v("c content noted") != 0);
    CHECK(v("c write noted") > v("c content noted"));
    CHECK(v("c noted with the reports off") == v("c write noted"));
    // score's own native writes are reported whatever the switch.
    CHECK(v("c native write noted") > v("c write noted"));
  }
}

TEST_CASE(
    "buffer content version: a buffer at the address of a dead one starts unknown",
    "[gfx][buffer-writes]")
{
  // A producer vouched for a buffer (RenderList::noteBufferContent), and the
  // buffer was freed by other means than RenderList::releaseBuffer, without
  // RenderList::forgetBufferContent. The allocator gives its address to a new
  // buffer that nobody vouches for: that one is unknown (0), it does not show
  // what was said of the object that lived there before.
  //
  // With a Qt whose QRhi tracks buffer writes nothing is kept by address, and
  // this holds by construction.
  using RL = score::gfx::RenderList;
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  bool skipped = false, tracked = false, reused = false;
  std::string err;
  uint64_t noted = 0, inherited = 0, written = 0, vouched = 0;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<ProbeNode>();
    auto* raw = node.get();
    // The probe's own operations are not what is looked at here.
    raw->probe.ran = true;
    const int src = p.addNode(std::move(node));
    const int raster
        = p.addRaster(corpus("rr-sinkdepth-greater.vs"), corpus("rr-sinkdepth-greater.fs"));
    if(src < 0 || raster < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(src, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(1);
    if(raw->renderedNodes.empty())
    {
      err = "no renderer";
      return;
    }
    QRhi& rhi = *raw->renderedNodes.begin()->first->state.rhi;
    const auto make = [&] {
      auto* b = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer, 256);
      b->create();
      return b;
    };

    QRhiBuffer* dead = make();
    tracked = RL::bufferWritesTracked(dead);
    RL::noteBufferContent(dead);
    noted = RL::bufferContentVersion(dead);
    delete dead;

    // The allocator hands a freed block back to the next request of its size;
    // a few tries in case it does not at once.
    std::vector<QRhiBuffer*> made;
    QRhiBuffer* again = nullptr;
    for(int i = 0; i < 64 && !again; i++)
    {
      made.push_back(make());
      if(made.back() == dead)
        again = made.back();
    }
    if(again)
    {
      reused = true;
      if(!tracked)
      {
        inherited = RL::bufferContentVersion(again);
        // A write in place by a node that does not own it: still nobody
        // vouches for it.
        RL::noteBufferWritten(again);
        written = RL::bufferContentVersion(again);
      }
      RL::noteBufferContent(again);
      vouched = RL::bufferContentVersion(again);
    }
    for(auto* b : made)
    {
      RL::forgetBufferContent(b);
      delete b;
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error: " << err);
  REQUIRE(err.empty());
  if(!reused)
    SKIP("the allocator did not give the freed address to a new buffer");
  CAPTURE(tracked, noted, inherited, written, vouched);
  CHECK(noted != 0);
  CHECK(inherited == 0);
  CHECK(written == 0);
  CHECK(vouched != 0);
  CHECK(vouched != noted);
}
