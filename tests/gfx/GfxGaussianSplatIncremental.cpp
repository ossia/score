// The Splat renderer (GaussianSplatNode) must survive the incremental graph
// path the app uses, and draw.
//
// GfxContext builds the document's render lists incrementally: a renderer that
// joins a render list through Graph::reconcileAllRenderLists gets initState()
// and addOutputPass(), never init(), so GaussianSplatRenderer must create its
// uniform buffer in initState() too.
//
// A test node feeds one 256-byte raw splat (the Splat loader layout) to the
// Splat node; the Splat -> passthrough ISF edge is added through the
// incremental path. The splat is red and sits in front of the camera, so the
// centre is red. The ISF sits between Splat and the sink because the node
// drawing straight into the output gets an opaque clear, and the Splat's
// front-to-back "under" blend draws nothing over an opaque destination.
#include <score_test/Gfx.hpp>

#include <Threedim/Splat/GaussianSplatNode.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cmath>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
// `count` splats, all transparent but the last.
struct RawSplatSource final : score::gfx::Node
{
  const int count;
  explicit RawSplatSource(int count = 1)
      : count{count}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Buffer, {}});
  }

  struct Renderer final : score::gfx::NodeRenderer
  {
    const int count;
    explicit Renderer(const RawSplatSource& n)
        : NodeRenderer{n}
        , count{n.count}
    {
    }
    QRhiBuffer* buffer{};

    void initState(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
    {
      if(buffer)
        return;
      std::vector<float> splats(count * 64);
      for(int i = 0; i < count; ++i)
      {
        splats[i * 64 + 54] = -100.f;
        splats[i * 64 + 58] = 1.f;
      }
      float* const splat = splats.data() + (count - 1) * 64;
      splat[6] = (1.f - 0.5f) / 0.28209479177387814f;
      splat[7] = -0.5f / 0.28209479177387814f;
      splat[8] = -0.5f / 0.28209479177387814f;
      splat[54] = 8.f;
      splat[55] = splat[56] = splat[57] = std::log(0.4f);
      splat[58] = 1.f;
      buffer = r.state.rhi->newBuffer(
          QRhiBuffer::Immutable,
          QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer, count * 256);
      buffer->create();
      res.uploadStaticBuffer(buffer, 0, count * 256, splats.data());
    }
    void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
    {
      initState(r, res);
    }
    void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
        override
    {
    }
    void releaseState(score::gfx::RenderList& r) override
    {
      delete buffer;
      buffer = nullptr;
    }
    void release(score::gfx::RenderList& r) override { releaseState(r); }
    void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
    score::gfx::BufferView bufferForOutput(const score::gfx::Port&) override
    {
      return {.handle = buffer, .byte_offset = 0, .byte_size = buffer ? count * 256 : 0};
    }
  };

  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const noexcept override
  {
    return new Renderer{*this};
  }
};

struct Shot
{
  bool skipped{};
  std::string error;
  ReadbackImage img;
};
}

// `count` splats with at most `range` bytes of storage per binding (0: the
// device limit); `visible`: the last one, the only opaque one, is drawn.
static void checkSplat(int count, int64_t range, bool visible)
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  if(range > 0)
    qputenv("SCORE_GFX_MAX_STORAGE_BUFFER_SIZE", QByteArray::number(qlonglong(range)));
  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int src = p.addNode(std::make_unique<RawSplatSource>(count));
    auto splat = std::make_unique<score::gfx::GaussianSplatNode>();
    splat->position = {0.f, 0.f, 3.f};
    splat->center = {0.f, 0.f, 0.f};
    splat->fov = 60.f;
    splat->near = 0.01f;
    splat->far = 100.f;
    auto* splatNode = splat.get();
    const int display = p.addNode(std::move(splat));
    const int pass = p.addIsf(
        QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-passthrough-plain.fs"));
    const int sink = p.addSink({96, 96});
    if(src < 0 || display < 0 || pass < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeBufferOut(src, 0), splatNode->input[0]);
    p.wire(p.imageOut(pass, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(2);
    p.addEdgeIncremental(p.nodeImageOut(display, 0), p.imageIn(pass, 0));
    p.render(6);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  qunsetenv("SCORE_GFX_MAX_STORAGE_BUFFER_SIZE");
  if(s.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  REQUIRE(s.error.empty());

  const auto c = s.img.center();
  INFO("centre " << int(c[0]) << " " << int(c[1]) << " " << int(c[2]) << " " << int(c[3]));
  if(visible)
    CHECK(c[0] > 128);
  else
    CHECK(c[0] < 64);
  CHECK(c[1] < 64);
  CHECK(c[2] < 64);
}

TEST_CASE(
    "Splat renders when it joins the render list incrementally",
    "[gfx][threedim][splat][incremental]")
{
  checkSplat(1, 0, true);
}

TEST_CASE(
    "Splat reads a buffer larger than one storage binding in windows",
    "[gfx][threedim][splat]")
{
  // 256 splats of 256 bytes per window: the visible one is alone in the third.
  checkSplat(513, 256 * 256, true);
}

TEST_CASE(
    "Splat draws the splats whose compact form fits one storage binding",
    "[gfx][threedim][splat]")
{
  // 64 bytes each once compacted: 1024 fit, the visible one does not.
  checkSplat(1025, 256 * 256, false);
}
