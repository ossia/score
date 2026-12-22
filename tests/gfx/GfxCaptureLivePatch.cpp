// A full-resolution capture (Gfx::TextureCapture) next to a playing patch: the
// inputs cabled to the captured producer read what they read without it, and
// the capture reads the producer at its own size, depth included.
#include "GfxHalpNodes.hpp"

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Gfx.hpp>

#include <Crousti/CpuFilterNode.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/RowOrder.hpp>
#include <Gfx/Graph/VideoNode.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/TextureCapture.hpp>
#include <Video/ExternalInput.hpp>

#include <core/document/Document.hpp>

#include <halp/meta.hpp>
#include <halp/texture.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
}

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr int W = 320, H = 200;

//! 16-bit samples, a different one per pixel of a row, as a depth camera's.
uint16_t depthSample(int x, int y)
{
  return uint16_t(1000 + 173 * x + (y < H / 2 ? 0 : 7));
}

struct FakeCamera final : Video::ExternalInput
{
  std::vector<uint8_t> bytes;
  bool delivers{true};

  explicit FakeCamera(AVPixelFormat fmt)
  {
    width = W;
    height = H;
    pixel_format = fmt;
    color_space = AVCOL_SPC_RGB;
    color_range = AVCOL_RANGE_JPEG;
    color_primaries = AVCOL_PRI_BT709;
    color_trc = AVCOL_TRC_BT709;
    fps = 25.;
    realTime = true;
    for(int y = 0; y < H; y++)
      for(int x = 0; x < W; x++)
        if(fmt == AV_PIX_FMT_GRAY16LE)
        {
          const uint16_t v = depthSample(x, y);
          bytes.push_back(v & 0xff);
          bytes.push_back(v >> 8);
        }
        else
          bytes.insert(bytes.end(), {uint8_t(y < H / 2 ? 255 : 0), 0, 128, 255});
  }

  bool start() noexcept override { return true; }
  void stop() noexcept override { }
  AVFrame* dequeue_frame() noexcept override
  {
    auto* f = delivers ? av_frame_alloc() : nullptr;
    if(!f)
      return nullptr;
    f->format = pixel_format;
    f->width = width;
    f->height = height;
    f->color_range = color_range;
    f->color_primaries = color_primaries;
    f->color_trc = color_trc;
    f->colorspace = color_space;
    f->data[0] = bytes.data();
    f->linesize[0] = int(bytes.size()) / H;
    return f;
  }
  void release_frame(AVFrame* frame) noexcept override { av_frame_free(&frame); }
};

struct Seen
{
  void* handle{};
  int w{}, h{};
  bool operator==(const Seen&) const = default;
} g_seen;

//! Records the texture its input reads, and passes it on.
struct GpuInput
{
  halp_meta(name, "Capture live patch probe")
  halp_meta(c_name, "capture_live_patch_probe")
  halp_meta(category, "Test")
  halp_meta(uuid, "a2b0c6a4-3f0e-4c0f-8a55-7e1b0a9d4c11")

  struct
  {
    halp::gpu_texture_input<"In"> in;
  } inputs;
  struct
  {
    halp::gpu_texture_output<"Out"> out;
  } outputs;

  void operator()()
  {
    g_seen = {inputs.in.texture.handle, inputs.in.texture.width, inputs.in.texture.height};
    outputs.out.texture = inputs.in.texture;
  }
};

QString apiSettingName(score::gfx::GraphicsApi api)
{
  const Gfx::Settings::GraphicsApis apis{};
  switch(api)
  {
    case score::gfx::Vulkan:
      return apis.Vulkan;
    case score::gfx::Metal:
      return apis.Metal;
    case score::gfx::D3D11:
      return apis.D3D11;
    case score::gfx::D3D12:
      return apis.D3D12;
    default:
      return apis.OpenGL;
  }
}

struct Patch
{
  score::Document* doc{};
  Gfx::GfxContext& g;
  HalpProcesses procs;
  score::gfx::CameraNode* cameraNode{};
  std::vector<int32_t> ids;

  explicit Patch(score::Document& d)
      : doc{&d}
      , g{d.context().plugin<Gfx::DocumentPlugin>().context}
  {
  }
  ~Patch()
  {
    for(auto id : ids)
      g.unregister_node(id);
    g.updateGraph();
  }

  int32_t add(std::unique_ptr<score::gfx::Node> n)
  {
    ids.push_back(g.register_node(std::move(n)));
    return ids.back();
  }
  int32_t camera(std::shared_ptr<FakeCamera> cam)
  {
    auto n = std::make_unique<score::gfx::CameraNode>(std::move(cam), QString{});
    cameraNode = n.get();
    return add(std::move(n));
  }
  int32_t sink(QSize size)
  {
    auto n = std::make_unique<score::gfx::BackgroundNode>();
    n->shared_readback = std::make_shared<QRhiReadbackResult>();
    n->setSize(size);
    return add(std::move(n));
  }
  void wire(std::initializer_list<std::pair<Gfx::port_index, Gfx::port_index>> cables)
  {
    auto& exec = doc->context().plugin<Gfx::DocumentPlugin>().exec;
    ossia::audio_tick_state st{};
    exec.startTick(st);
    for(auto& [a, b] : cables)
      exec.setEdge(a, b, Process::CableType::ImmediateGlutton);
    exec.endTick(st);
    g.updateGraph();
  }
  void pump(int frames)
  {
    for(int i = 0; i < frames; i++)
    {
      QCoreApplication::processEvents();
      if(cameraNode)
        cameraNode->process(score::gfx::Message{});
      g.updateGraph();
      for(auto* out : g.outputs())
      {
        out->render();
        if(auto rs = out->renderState(); rs && rs->rhi)
          rs->rhi->finish();
      }
    }
  }
};

struct Frame
{
  std::vector<float> rgba;
  int w{}, h{};
  bool got{};
  float red(int x, int y) const { return rgba[(std::size_t(y) * w + x) * 4]; }
};

Frame capture(Patch& p, Gfx::TextureCapture& cap)
{
  Frame f;
  const auto before = cap.frames();
  cap.request();
  for(int i = 0; i < 30 && cap.frames() == before; i++)
    p.pump(1);
  f.got = cap.take(f.rgba, f.w, f.h);
  return f;
}

int32_t addShader(Patch& p, const QTemporaryDir& dir, const char* name, const char* src)
{
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QString::fromUtf8(name));
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(src);
  }
  auto built = make_isf_node(path);
  INFO(built.error);
  REQUIRE(built.node);
  return p.add(std::move(built.node));
}

//! Runs `f` in a document on each backend.
void onEachBackend(const std::function<void(Patch&)>& f)
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  std::string skip;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    std::string probed;
    if(api == score::gfx::Null || !probe_api(api, probed))
    {
      skip = std::string(backend_name(api)) + " unavailable";
      return;
    }
    auto& settings = ctx.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    settings.setGraphicsApi(apiSettingName(api));
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Patch p{*doc};
    f(p);
  });
  if(!skip.empty())
    SKIP(skip);
}
}

TEST_CASE(
    "a capture of a camera leaves the texture of a connected GPU input alone",
    "[gfx][capture][avnd][gui]")
{
  onEachBackend([](Patch& p) {
    g_seen = {};
    const auto cam = p.camera(std::make_shared<FakeCamera>(AV_PIX_FMT_RGBA));
    const auto probe = p.add(p.procs.make<GpuInput>(p.doc->context()));
    const auto sink = p.sink({64, 48});
    p.wire({{{cam, 0}, {probe, 0}}, {{probe, 0}, {sink, 0}}});
    p.pump(4);
    const Seen before = g_seen;
    REQUIRE(before.handle);
    REQUIRE(QSize(before.w, before.h) != QSize(W, H));
    {
      Gfx::TextureCapture cap{p.g, Gfx::port_index{cam, 0}};
      for(int i = 0; i < 3; i++)
      {
        const Frame f = capture(p, cap);
        REQUIRE(f.got);
        CHECK(f.w == W);
        CHECK(f.h == H);
        CHECK(std::abs(f.red(W / 2, 10) - 1.f) < 0.01f);
        CHECK(std::abs(f.red(W / 2, H - 10)) < 0.01f);
        CHECK(g_seen == before);
      }
    }
    p.pump(3);
    CHECK(g_seen == before);
  });
}

TEST_CASE(
    "a camera that delivered no frame yet has nothing to capture",
    "[gfx][capture][video][gui]")
{
  onEachBackend([](Patch& p) {
    auto input = std::make_shared<FakeCamera>(AV_PIX_FMT_RGBA);
    input->delivers = false;
    const auto cam = p.camera(input);
    Gfx::TextureCapture cap{p.g, Gfx::port_index{cam, 0}};
    cap.request();
    p.pump(6);
    CHECK(cap.state() == Gfx::TextureCapture::State::Waiting);
    CHECK(!cap.reason().isEmpty());
    CHECK(cap.frames() == 0);

    // The request is answered by the first frame
    input->delivers = true;
    p.pump(6);
    CHECK(cap.state() == Gfx::TextureCapture::State::Capturing);
    CHECK(cap.frames() == 1);
    Frame f;
    REQUIRE(cap.take(f.rgba, f.w, f.h));
    CHECK(f.w == W);
    CHECK(f.h == H);
    CHECK(std::abs(f.red(W / 2, 10) - 1.f) < 0.01f);
  });
}

TEST_CASE("a depth texture is captured with its values", "[gfx][capture][depth][gui]")
{
  onEachBackend([](Patch& p) {
    QTemporaryDir dir;
    const auto shader = addShader(p, dir, "depth.fs", R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [],
  "OUTPUTS": [
    { "NAME": "color", "TYPE": "color", "WIDTH": 80, "HEIGHT": 40 },
    { "NAME": "depth", "TYPE": "depth", "FORMAT": "d32f", "WIDTH": 80, "HEIGHT": 40 }
  ],
  "PIPELINE_STATE": { "DEPTH_TEST": true, "DEPTH_WRITE": true, "DEPTH_COMPARE": "always" }
}*/
void main()
{
  gl_FragDepth = 0.95 + 0.05 * isf_FragNormCoord.x;
  color = vec4(1.);
}
)");

    // Read back on the shared output of the previews, then in the patch
    const bool live = GENERATE(false, true);
    CAPTURE(live);
    if(live)
    {
      const auto sink = p.sink({64, 48});
      p.wire({{{shader, 0}, {sink, 0}}});
      p.pump(3);
    }
    Gfx::TextureCapture cap{p.g, Gfx::port_index{shader, 1}};
    const Frame f = capture(p, cap);
    INFO(cap.reason().toStdString());
    REQUIRE(f.got);
    REQUIRE(f.w == 80);
    REQUIRE(f.h == 40);
    float worst = 0.f;
    for(int y = 0; y < f.h; y++)
      for(int x = 0; x < f.w; x++)
        worst = std::max(
            worst, std::abs(f.red(x, y) - (0.95f + 0.05f * (x + 0.5f) / f.w)));
    CHECK(worst < 1e-5f);
  });
}

TEST_CASE(
    "a camera of 16-bit samples is captured with their precision",
    "[gfx][capture][depth][video][gui]")
{
  onEachBackend([](Patch& p) {
    const auto cam = p.camera(std::make_shared<FakeCamera>(AV_PIX_FMT_GRAY16LE));
    Gfx::TextureCapture cap{p.g, Gfx::port_index{cam, 0}};
    p.pump(3);
    const Frame f = capture(p, cap);
    REQUIRE(f.got);
    REQUIRE(f.w == W);
    REQUIRE(f.h == H);
    // GRAY16 has its white at 0xFF00
    float worst = 0.f;
    for(int y = 0; y < H; y++)
      for(int x = 0; x < W; x++)
        worst = std::max(worst, std::abs(f.red(x, y) * 65280.f - depthSample(x, y)));
    CHECK(worst < 0.5f);
  });
}

TEST_CASE(
    "a capture says why it cannot read a texture", "[gfx][capture][isf][csf][gui]")
{
  onEachBackend([](Patch& p) {
    using State = Gfx::TextureCapture::State;
    QTemporaryDir dir;

    SECTION("rendered at the size of an output, and shown on none")
    {
      const auto shader = addShader(p, dir, "unsized.fs", R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [],
  "OUTPUTS": [ { "NAME": "a", "TYPE": "color" }, { "NAME": "b", "TYPE": "color" } ]
}*/
void main() { a = vec4(0.25, 0., 0., 1.); b = vec4(0.75, 0., 0., 1.); }
)");
      Gfx::TextureCapture cap{p.g, Gfx::port_index{shader, 1}};
      cap.request();
      p.pump(4);
      CHECK(cap.state() == State::Unavailable);
      CHECK(!cap.reason().isEmpty());
      CHECK(cap.frames() == 0);

      const auto sink = p.sink({64, 48});
      p.wire({{{shader, 0}, {sink, 0}}});
      p.pump(6);
      CHECK(cap.state() == State::Capturing);
      Frame f;
      REQUIRE(cap.take(f.rgba, f.w, f.h));
      CHECK(QSize(f.w, f.h) == QSize(64, 48));
      CHECK(std::abs(f.red(3, 3) - 0.75f) < 0.01f);
    }

    const char* image = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "img", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "%1", "WIDTH": "16", "HEIGHT": "16"%2 }
  ],
  "PASSES": [ { "LOCAL_SIZE": [4, 4, %3], "EXECUTION_MODEL": { "TYPE": "%4_IMAGE", "TARGET": "img" } } ]
}*/
void main() { imageStore(img, %5(gl_GlobalInvocationID.xy%6), %7(1)); }
)";
    auto check = [&](const QString& src) {
      const auto shader = addShader(p, dir, "image.cs", src.toUtf8().constData());
      Gfx::TextureCapture cap{p.g, Gfx::port_index{shader, 0}};
      cap.request();
      p.pump(4);
      CHECK(cap.state() == State::Unavailable);
      CHECK(!cap.reason().isEmpty());
      CHECK(cap.frames() == 0);
    };
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    SECTION("integers")
    {
      check(QString::fromUtf8(image).arg("r32ui", "", "1", "2D", "ivec2", "", "uvec4"));
    }
#endif
    SECTION("a volume")
    {
      check(QString::fromUtf8(image).arg(
          "rgba8", ", \"DEPTH\": \"16\"", "4", "3D", "ivec3", "z", "vec4"));
    }
  });
}

TEST_CASE(
    "a capture says which frame of the camera it read", "[gfx][capture][video][gui]")
{
  onEachBackend([](Patch& p) {
    auto input = std::make_shared<FakeCamera>(AV_PIX_FMT_RGBA);
    const auto cam = p.camera(input);
    Gfx::TextureCapture cap{p.g, Gfx::port_index{cam, 0}};
    CHECK(!cap.producerFrames());
    p.pump(3);
    REQUIRE(capture(p, cap).got);
    REQUIRE(cap.producerFrames());

    // The camera stalls: the same frame, rendered again
    input->delivers = false;
    p.pump(2);
    REQUIRE(capture(p, cap).got);
    const auto stalled = cap.producerFrames();
    REQUIRE(stalled);
    REQUIRE(capture(p, cap).got);
    CHECK(cap.producerFrames() == stalled);

    input->delivers = true;
    p.pump(1);
    // Not read live: still the frame of the image taken
    CHECK(cap.producerFrames() == stalled);
    REQUIRE(capture(p, cap).got);
    REQUIRE(cap.producerFrames());
    CHECK(*cap.producerFrames() > *stalled);
  });
}
