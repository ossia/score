// A CPU texture input declaring source_size() reads its producer's texture at
// the producer's size, texel for texel, when the formats match.
#include <score_test/Gfx.hpp>
#include <score_test/Document.hpp>

#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Gfx/Graph/VideoNode.hpp>
#include <Video/ExternalInput.hpp>

#include <halp/controls.hpp>
#include <halp/meta.hpp>
#include <halp/texture.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <cstring>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
constexpr int PW = 7, PH = 3;

struct FloatProducer
{
  halp_meta(name, "Float producer")
  halp_meta(c_name, "test_source_size_float_producer")
  halp_meta(category, "Test")
  halp_meta(uuid, "5a7e2d14-c0b9-4f63-81a2-d94e6f3b7c58")
  struct
  {
  } inputs;
  struct
  {
    halp::texture_output<"Out", halp::rgba32f_texture> image;
  } outputs;
  void operator()()
  {
    outputs.image.create(PW, PH);
    float* px = outputs.image.texture.bytes;
    for(int y = 0; y < PH; y++)
      for(int x = 0; x < PW; x++)
      {
        float* p = px + (y * PW + x) * 4;
        p[0] = 1000.f + x;
        p[1] = -2000.f - y;
        p[2] = 0.125f * (x + y);
        p[3] = (x + y) % 2 ? 1.f : 0.f;
      }
    outputs.image.upload();
  }
};

struct ByteProducer
{
  halp_meta(name, "Byte producer")
  halp_meta(c_name, "test_source_size_byte_producer")
  halp_meta(category, "Test")
  halp_meta(uuid, "b81f4c37-2e6d-4a95-9c10-6e3a7d52f0b9")
  struct
  {
  } inputs;
  struct
  {
    halp::texture_output<"Out"> image;
  } outputs;
  void operator()()
  {
    outputs.image.create(PW, PH);
    std::memset(outputs.image.texture.bytes, 200, PW * PH * 4);
    outputs.image.upload();
  }
};

struct SinkSizedByteProducer
{
  halp_meta(name, "Sink-sized byte producer")
  halp_meta(c_name, "test_source_size_sink_sized_byte_producer")
  halp_meta(category, "Test")
  halp_meta(uuid, "e6b30d92-15c8-4a7f-b2e4-9d1c3a58f706")
  struct
  {
  } inputs;
  struct
  {
    halp::texture_output<"Out"> image;
  } outputs;
  void operator()()
  {
    outputs.image.create(32, 32);
    std::memset(outputs.image.texture.bytes, 200, 32 * 32 * 4);
    outputs.image.upload();
  }
};

struct SourceSizeInput : halp::texture_input<"In", halp::rgba32f_texture>
{
  static constexpr bool source_size() { return true; }
  bool resampled{};
};

struct SourceSizeConsumer
{
  halp_meta(name, "Source size consumer")
  halp_meta(c_name, "test_source_size_consumer")
  halp_meta(category, "Test")
  halp_meta(uuid, "0e9c6b52-74a1-4d38-b2f5-a81c3e6d9f07")
  struct
  {
    SourceSizeInput image;
  } inputs;
  struct
  {
    halp::texture_output<"Out"> image;
  } outputs;
  int width{}, height{};
  bool resampled{};
  std::vector<float> texels;
  void operator()()
  {
    const auto& t = inputs.image.texture;
    if(t.bytes)
    {
      width = t.width;
      height = t.height;
      resampled = inputs.image.resampled;
      texels.assign(t.bytes, t.bytes + std::size_t(t.width) * t.height * 4);
    }
    outputs.image.create(4, 4);
    std::memset(outputs.image.texture.bytes, 255, 4 * 4 * 4);
    outputs.image.upload();
  }
};

struct DynamicInput : halp::texture_input<"In", halp::custom_variable_texture>
{
  bool resampled{};
};

struct DynamicConsumer
{
  halp_meta(name, "Dynamic format consumer")
  halp_meta(c_name, "test_dynamic_format_consumer")
  halp_meta(category, "Test")
  halp_meta(uuid, "4c2e8a17-93b5-4f06-a1d8-57e0b6c3f294")
  struct
  {
    DynamicInput image;
  } inputs;
  struct
  {
    halp::texture_output<"Out"> image;
  } outputs;
  int width{}, height{};
  bool resampled{};
  bool rgba32f{};
  std::vector<float> texels;
  void operator()()
  {
    const auto& t = inputs.image.texture;
    if(t.bytes)
    {
      width = t.width;
      height = t.height;
      resampled = inputs.image.resampled;
      rgba32f = t.format == halp::custom_variable_texture::RGBA32F;
      if(rgba32f)
      {
        const auto* f = reinterpret_cast<const float*>(t.bytes);
        texels.assign(f, f + std::size_t(t.width) * t.height * 4);
      }
    }
    outputs.image.create(4, 4);
    std::memset(outputs.image.texture.bytes, 255, 4 * 4 * 4);
    outputs.image.upload();
  }
};

struct Result
{
  bool skipped{};
  std::string error;
  int width{}, height{};
  bool resampled{};
  std::vector<float> texels;
};

struct IsfProducer
{
};

constexpr int CW = 48, CH = 20;
struct Camera final : Video::ExternalInput
{
  std::vector<uint8_t> bytes = std::vector<uint8_t>(CW * CH * 4, 200);
  Camera()
  {
    width = CW;
    height = CH;
    pixel_format = AV_PIX_FMT_RGBA;
    color_space = AVCOL_SPC_RGB;
    color_range = AVCOL_RANGE_JPEG;
    color_primaries = AVCOL_PRI_BT709;
    color_trc = AVCOL_TRC_BT709;
    fps = 25.;
    realTime = true;
  }
  bool start() noexcept override { return true; }
  void stop() noexcept override { }
  AVFrame* dequeue_frame() noexcept override
  {
    auto* f = av_frame_alloc();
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
    f->linesize[0] = CW * 4;
    return f;
  }
  void release_frame(AVFrame* frame) noexcept override { av_frame_free(&frame); }
};
struct CameraProducer
{
};

struct Inlet
{
  std::optional<ossia::render_target_spec> settings;
  int cables{1};
};

template <typename Producer, typename Consumer = SourceSizeConsumer>
Result run(score::gfx::GraphicsApi api, const Inlet& inlet = {})
{
  Result res;
  std::vector<std::unique_ptr<Process::ProcessModel>> models;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      res.error = "no document";
      return;
    }
    auto add = [&]<typename T>(GfxPipeline& p) {
      const int id = int(models.size()) + 1;
      auto model = std::make_unique<oscr::ProcessModel<T>>(
          TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{id}, doc->context(),
          nullptr);
      auto& m = *model;
      models.push_back(std::move(model));
      return p.addNode(std::unique_ptr<score::gfx::Node>{
          new oscr::GfxNode<T>{m, {}, Gfx::exec_controls{}, id, doc->context()}});
    };
    GfxPipeline p;
    const int cons = add.template operator()<Consumer>(p);
    if constexpr(std::is_same_v<Producer, IsfProducer>)
    {
      const int prod = p.addIsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-solid-green.fs"));
      if(prod < 0)
      {
        res.error = p.error();
        return;
      }
      p.wire(p.imageOut(prod, 0), p.node(cons)->input[0]);
    }
    else
      for(int i = 0; i < inlet.cables; i++)
      {
        int prod = -1;
        if constexpr(std::is_same_v<Producer, CameraProducer>)
          prod = p.addNode(std::make_unique<score::gfx::CameraNode>(
              std::make_shared<Camera>(), QString{}));
        else
          prod = add.template operator()<Producer>(p);
        p.wire(p.nodeImageOut(prod, 0), p.node(cons)->input[0]);
      }
    if(inlet.settings)
      setRenderTargetSpec(*p.node(cons), 0, *inlet.settings);
    const int sink = p.addSink({32, 32});
    p.wire(p.nodeImageOut(cons, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      res.skipped = p.skipped();
      res.error = res.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    for(auto& [rl, r] : p.node(cons)->renderedNodes)
      if(r)
      {
        auto& s = *static_cast<oscr::GfxRenderer<Consumer>*>(r)->state;
        res.width = s.width;
        res.height = s.height;
        res.resampled = s.resampled;
        res.texels = s.texels;
      }
  });
  return res;
}

#define SRC_REQUIRE_LIVE(o)      \
  if((o).skipped)                \
    SKIP("backend unavailable"); \
  INFO("error=" << (o).error);   \
  REQUIRE((o).error.empty())
}

TEST_CASE(
    "a source_size input reads a float producer at its size, texel for texel",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = run<FloatProducer>(api);
  SRC_REQUIRE_LIVE(r);
  CHECK_FALSE(r.resampled);
  REQUIRE(r.width == PW);
  REQUIRE(r.height == PH);
  REQUIRE(r.texels.size() == std::size_t(PW * PH * 4));
  for(int y = 0; y < PH; y++)
    for(int x = 0; x < PW; x++)
    {
      const float* p = r.texels.data() + (y * PW + x) * 4;
      INFO(x << "," << y);
      CHECK(p[0] == 1000.f + x);
      CHECK(p[1] == -2000.f - y);
      CHECK(p[2] == 0.125f * (x + y));
      CHECK(p[3] == ((x + y) % 2 ? 1.f : 0.f));
    }
}

TEST_CASE(
    "a source_size input of another format reads a resampled copy and says so",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = run<ByteProducer>(api);
  SRC_REQUIRE_LIVE(r);
  CHECK(r.resampled);
  CHECK(r.width > 0);
}

TEST_CASE(
    "a source_size input a shader draws into is not resampled",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = run<IsfProducer>(api);
  SRC_REQUIRE_LIVE(r);
  CHECK_FALSE(r.resampled);
  CHECK(r.width > 0);
}

TEST_CASE(
    "a dynamic-format input reads its producer as it is",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto direct = run<FloatProducer, DynamicConsumer>(api);
  SRC_REQUIRE_LIVE(direct);
  CHECK_FALSE(direct.resampled);
  CHECK(direct.width == PW);
  CHECK(direct.height == PH);
  REQUIRE(direct.texels.size() == std::size_t(PW * PH * 4));
  CHECK(direct.texels[(1 * PW + 2) * 4] == 1002.f);
}

TEST_CASE(
    "a source_size input of another format at its own size is not resampled",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = run<SinkSizedByteProducer>(api);
  SRC_REQUIRE_LIVE(r);
  CHECK(r.width == 32);
  CHECK_FALSE(r.resampled);
}

TEST_CASE(
    "a dynamic-format input reads a camera at the camera's size",
    "[gfx][avnd][readback][video]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = run<CameraProducer, DynamicConsumer>(api);
  SRC_REQUIRE_LIVE(r);
  CHECK(r.width == CW);
  CHECK(r.height == CH);
  CHECK_FALSE(r.resampled);
}

TEST_CASE(
    "an input says that a camera reaches it resampled", "[gfx][avnd][readback][video]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // The input is RGBA32F, the camera's frame is not
  const auto fixed = run<CameraProducer>(api);
  SRC_REQUIRE_LIVE(fixed);
  CHECK(fixed.width == 32);
  CHECK(fixed.resampled);

  Inlet sized;
  sized.settings.emplace().size = ossia::texture_size{64, 64};
  const auto dynamic = run<CameraProducer, DynamicConsumer>(api, sized);
  SRC_REQUIRE_LIVE(dynamic);
  CHECK(dynamic.width == 64);
  CHECK(dynamic.resampled);

  sized.settings->size = ossia::texture_size{CW, CH};
  const auto same = run<CameraProducer, DynamicConsumer>(api, sized);
  SRC_REQUIRE_LIVE(same);
  CHECK(same.width == CW);
  CHECK_FALSE(same.resampled);
}

TEST_CASE(
    "settings on the inlet do not hide that its source is resampled",
    "[gfx][avnd][readback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Inlet inlet;
  auto& s = inlet.settings.emplace();
  s.size = ossia::texture_size{64, 64};
  s.format = ossia::texture_format::RGBA32F;
  s.format_set = true;
  const auto r = run<FloatProducer>(api, inlet);
  SRC_REQUIRE_LIVE(r);
  CHECK(r.width == 64);
  CHECK(r.resampled);
}

TEST_CASE(
    "two cables into an input are drawn together, not resampled",
    "[gfx][avnd][readback][video]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Inlet inlet;
  inlet.cables = 2;
  const auto r = run<CameraProducer, DynamicConsumer>(api, inlet);
  SRC_REQUIRE_LIVE(r);
  CHECK(r.width == 32);
  CHECK_FALSE(r.resampled);
}
