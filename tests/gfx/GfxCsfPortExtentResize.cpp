// $COUNT_<name> of a read-only storage input fed by its Buffer cable follows
// the extent its producer publishes on the frame that extent changes. The
// bindings record the extent, but they are rebuilt after the REPEAT counts
// and geometry sizes are evaluated: on a resize frame those read the previous
// frame's extent while the dispatches bind the new range. The producer
// publishes 4 then 8 floats; a REPEAT of $COUNT_src counts its iterations
// into the red channel.
//
//   SCORE_TEST_API=vulkan ctest -R gfx_csf_port_extent_resize
#include "IsfTestCommon.hpp"

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <QFile>
#include <QTemporaryDir>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <string>
#include <vector>

using namespace score::test::gfx;

namespace
{
struct SsboNode final : score::gfx::ProcessNode
{
  quint32 size{16};
  SsboNode() { output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Buffer, {}}); }
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override;
};

struct SsboRenderer final : score::gfx::NodeRenderer
{
  const SsboNode& node;
  QRhiBuffer* ssbo{};
  explicit SsboRenderer(const SsboNode& n)
      : NodeRenderer{n}
      , node{n}
  {
  }
  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    ssbo = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 256);
    ssbo->setName("csf_port_extent_resize.ssbo");
    ssbo->create();
    std::vector<float> v(64, 1.f);
    res.uploadStaticBuffer(ssbo, 0, 256, v.data());
    m_initialized = true;
  }
  score::gfx::BufferView bufferForOutput(const score::gfx::Port&) override
  {
    return {.handle = ssbo, .byte_offset = 0, .byte_size = node.size, .owned = false};
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList& r) override
  {
    if(ssbo)
      r.releaseBuffer(ssbo);
    ssbo = nullptr;
    m_initialized = false;
  }
};

score::gfx::NodeRenderer* SsboNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new SsboRenderer{*this};
}

constexpr auto kCsf = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "src", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [
        { "NAME": "v", "TYPE": "float[]" } ] },
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "4", "HEIGHT": "4" },
    { "NAME": "state", "TYPE": "storage", "ACCESS": "read_write", "LAYOUT": [
        { "NAME": "n", "TYPE": "uint" } ] }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } },
    { "REPEAT": "$COUNT_src", "PASSES": [
      { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } }
    ] },
    { "LOCAL_SIZE": [4, 4, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } }
  ]
}*/
void main()
{
  if(PASSINDEX == 0)
  {
    state.n = 0u;
    return;
  }
  if(PASSINDEX == 1)
  {
    state.n += 1u;
    return;
  }
  imageStore(outputImage, ivec2(gl_GlobalInvocationID.xy), vec4(float(state.n) / 255.0, 0.0, 0.0, 1.0));
}
)_";

struct Shot
{
  bool skipped = false;
  std::string err;
  std::vector<int> counts;
};

// One readback per entry of `steps`: the producer's published bytes, then the
// frames rendered at that size.
Shot run(score::gfx::GraphicsApi api, const std::vector<std::pair<quint32, int>>& steps)
{
  Shot s;
  QTemporaryDir dir;
  const QString cs = dir.filePath("port-extent-resize.cs");
  {
    QFile f{cs};
    if(!dir.isValid() || !f.open(QIODevice::WriteOnly))
    {
      s.err = "cannot write the shader";
      return s;
    }
    f.write(kCsf);
  }
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto n = std::make_unique<SsboNode>();
    SsboNode* producer = n.get();
    const int prod = p.addNode(std::move(n));
    const int csf = p.addCsf(cs);
    if(prod < 0 || csf < 0)
    {
      s.err = "build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({4, 4});
    p.wire(p.nodeBufferOut(prod, 0), p.bufferIn(csf, 0));
    p.wire(p.imageOut(csf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.err = s.skipped ? std::string{} : p.error();
      return;
    }
    for(const auto& [bytes, frames] : steps)
    {
      producer->size = bytes;
      p.render(frames);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        s.err = "readback failed";
        return;
      }
      s.counts.push_back(int(img.center()[0]));
    }
  });
  return s;
}
}

TEST_CASE(
    "a REPEAT of $COUNT_ follows a port-fed block on the frame it resizes",
    "[gfx][csf][repeat][U42]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // 4 floats, then 8 for one frame, then 2 for one frame.
  const auto s = run(api, {{16, 3}, {32, 1}, {8, 1}});
  if(s.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.err);
  REQUIRE(s.err.empty());
  REQUIRE(s.counts.size() == 3);
  CHECK(s.counts[0] == 4);
  CHECK(s.counts[1] == 8);
  CHECK(s.counts[2] == 2);
}
