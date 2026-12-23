// The OUTPUTS of a raw raster pipeline (and of a fragment shader), which it draws
// into textures of its own:
//
// - an INPUT the shader writes (a storage buffer, a storage image) has an
//   outlet, created before those of OUTPUTS: each outlet still gives its own
//   picture, and a pipeline drawing into its consumer's target keeps drawing
//   once its passes were rebuilt;
// - they are drawn once per frame, whatever the number of cables that leave the
//   pipeline, with this frame's inputs and the previous frame's feedback;
// - that draw sees the pulse of an event input, and RENDERSIZE is the size of
//   the pipeline's own targets, whoever asks first;
// - a loop keeps its picture when a control makes the targets again;
// - a loop closed while playing and the PERSISTENT storage image of a fragment
//   shader start black, not with what was in the memory;
// - without OUTPUTS there is no texture, and a STATIC input fed by the pipeline
//   is black, which is warned about.
#include <score_test/Gfx.hpp>

#include "GfxLogCapture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace score::test::gfx;

namespace
{
QString shader(const char* file)
{
  return QStringLiteral(GFX_TEST_RASTER_OUTPUTS_DIR) + QStringLiteral("/") + file;
}

int addRaster(GfxPipeline& p, const char* file)
{
  return p.addRaster(shader("fullscreen.vs"), shader(file));
}

using Rgb = std::array<int, 3>;
Rgb pixel(const ReadbackImage& img, int x, int y)
{
  if(!img.valid())
    return {-1, -1, -1};
  const auto px = img.at(x, y);
  return {px[0], px[1], px[2]};
}

bool near(const Rgb& a, const Rgb& b, int tol = 1)
{
  for(int i = 0; i < 3; i++)
    if(std::abs(a[i] - b[i]) > tol)
      return false;
  return true;
}

//! The first control of a raw raster, Mode
int modeInput(const score::gfx::ISFNode& node)
{
  for(int i = 0; i < (int)node.input.size(); i++)
    if(node.input[i]->type == score::gfx::Types::Int)
      return i;
  return -1;
}

struct Outcome
{
  bool skipped{};
  std::string error;
};

bool create(GfxPipeline& p, score::gfx::GraphicsApi api, Outcome& out)
{
  if(p.create(api))
    return true;
  out.skipped = p.skipped();
  out.error = out.skipped ? std::string{} : p.error();
  return false;
}

void require(const Outcome& out, score::gfx::GraphicsApi api)
{
  if(out.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << out.error);
  REQUIRE(out.error.empty());
}
}

TEST_CASE(
    "the OUTPUTS of a shader that writes a storage INPUT keep their outlets",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The storage image's outlet is an image outlet, the storage buffer's is not.
  const auto [file, first]
      = GENERATE(
          std::pair{"storage-outputs.fs", 0}, std::pair{"image-outputs.fs", 1},
          std::pair{"isf-image-outputs.fs", 1});
  CAPTURE(backend_name(api), file);

  Outcome out;
  std::array<Rgb, 3> got{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = std::string_view{file}.starts_with("isf-")
                           ? p.addIsf(shader(file))
                           : addRaster(p, file);
    if(raster < 0)
    {
      out.error = p.error();
      return;
    }
    std::array<int, 3> sinks{};
    for(int i = 0; i < 3; i++)
    {
      sinks[i] = p.addSink({16, 16});
      p.wire(p.imageOut(raster, first + i), p.sinkInput(sinks[i]));
    }
    if(!create(p, api, out))
      return;
    p.render(3);
    for(int i = 0; i < 3; i++)
      got[i] = pixel(p.readback(sinks[i]), 8, 8);
  });
  require(out, api);

  CAPTURE(got[0], got[1], got[2]);
  CHECK(near(got[0], {255, 0, 0}));
  CHECK(got[1][0] > 20);
  CHECK(got[1][0] < 235);
  CHECK(near(got[2], {0, 255, 0}));
}

TEST_CASE(
    "a raw raster that writes a storage INPUT still draws once its passes are rebuilt",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Outcome out;
  Rgb before{}, after{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = addRaster(p, "storage-single.fs");
    if(raster < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(3);
    before = pixel(p.readback(sink), 8, 8);

    // Any other value makes the passes again, back to triangles for the picture.
    const int mode = modeInput(*p.isf(raster));
    if(mode < 0)
    {
      out.error = "no Mode control";
      return;
    }
    setControl(*p.isf(raster), mode, ossia::value{1});
    p.render(2);
    setControl(*p.isf(raster), mode, ossia::value{0});
    p.render(2);
    after = pixel(p.readback(sink), 8, 8);
  });
  require(out, api);

  CAPTURE(before, after);
  CHECK(near(before, {0, 255, 0}));
  CHECK(near(after, {0, 255, 0}));
}

namespace
{
//! The levels counted.fs draws, after each of the frames rendered one by one
struct Frame
{
  int shown;    //!< the frame it was drawn in
  int feedback; //!< what it read from its feedback input
  int upstream; //!< what it read from its upstream input
  int draws;
};
std::string describe(const std::vector<Frame>& frames)
{
  std::string s;
  for(const auto& f : frames)
    s += "(" + std::to_string(f.shown) + " " + std::to_string(f.feedback) + " "
         + std::to_string(f.upstream) + ", " + std::to_string(f.draws) + ") ";
  return s;
}

enum class Loop
{
  None,       //!< two cables to one consumer
  Pass,       //!< raster -(delayed)-> pass -> raster
  Self,       //!< raster -(delayed)-> raster
  SelfStatic  //!< the same, through an input that samples the texture itself
};
const char* name(Loop l)
{
  switch(l)
  {
    case Loop::None:
      return "no loop";
    case Loop::Pass:
      return "loop through a pass";
    case Loop::Self:
      return "loop into itself";
    case Loop::SelfStatic:
      return "loop into itself, STATIC input";
  }
  return "";
}

// One raster pipeline whose two OUTPUTS go to one consumer, so that they are
// asked for twice per frame, and once more by the cable that closes the loop.
void wireLoop(GfxPipeline& p, Loop loop, int raster, int pass)
{
  if(loop == Loop::Pass)
  {
    p.wireFeedback(p.imageOut(raster, 0), p.imageIn(pass, 0));
    p.wire(p.imageOut(pass, 0), p.imageIn(raster, 0));
  }
  else if(loop != Loop::None)
    p.wireFeedback(p.imageOut(raster, 0), p.imageIn(raster, 0));
}

Outcome countDraws(
    score::gfx::GraphicsApi api, Loop loop, bool withUpstream, std::vector<Frame>& frames)
{
  Outcome out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster
        = addRaster(p, loop == Loop::SelfStatic ? "counted-static.fs" : "counted.fs");
    const int pass = loop == Loop::Pass ? p.addIsf(shader("carry.fs")) : 0;
    const int upstream = withUpstream ? p.addIsf(shader("frame.fs")) : 0;
    const int pair = p.addIsf(shader("pair.fs"));
    if(raster < 0 || pass < 0 || upstream < 0 || pair < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    wireLoop(p, loop, raster, pass);
    if(withUpstream)
      p.wire(p.imageOut(upstream, 0), p.imageIn(raster, 1));
    p.wire(p.imageOut(raster, 0), p.imageIn(pair, 0));
    p.wire(p.imageOut(raster, 1), p.imageIn(pair, 1));
    p.wire(p.imageOut(pair, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    for(int f = 0; f < 8; f++)
    {
      p.render(1);
      const auto img = p.readback(sink);
      const Rgb shown = pixel(img, 3, 8), draws = pixel(img, 12, 8);
      frames.push_back({shown[0] / 8, shown[1] / 8, shown[2] / 8, draws[0] / 4});
    }
  });
  return out;
}
}

TEST_CASE(
    "a raw raster with OUTPUTS draws once per frame, however many cables leave it",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto [loop, withUpstream] = GENERATE(
      std::pair{Loop::None, true}, std::pair{Loop::Pass, true},
      std::pair{Loop::Self, false}, std::pair{Loop::Self, true},
      std::pair{Loop::SelfStatic, true});
  CAPTURE(backend_name(api), name(loop));

  std::vector<Frame> frames;
  const Outcome out = countDraws(api, loop, withUpstream, frames);
  require(out, api);

  INFO("(shown feedback upstream, draws) per frame: " << describe(frames));
  REQUIRE(frames.size() == 8);
  if(loop == Loop::None)
    CHECK(frames[0].draws == 1);
  for(std::size_t i = 2; i < frames.size(); i++)
  {
    INFO("frame " << i);
    CHECK(frames[i].draws == frames[i - 1].draws + 1);
    CHECK(frames[i].shown == frames[i - 1].shown + 1);
    // This frame's picture of what feeds it, the previous one of the loop.
    if(withUpstream)
      CHECK(frames[i].upstream == frames[i].shown);
    if(loop != Loop::None)
      CHECK(frames[i].feedback == frames[i].shown - 1);
  }
}

namespace
{
enum class Fan
{
  Inputs,    //!< two cables to two inputs of one consumer
  Consumers, //!< each output to consumers of its own
  Sinks      //!< two outputs of the graph, each with a renderer of the node
};
const char* name(Fan f)
{
  switch(f)
  {
    case Fan::Inputs:
      return "one consumer, several inputs";
    case Fan::Consumers:
      return "several consumers";
    case Fan::Sinks:
      return "two sinks";
  }
  return "";
}

// (shown, draws) of `producer` at each sink, for each of the frames rendered one
// by one: what its outputs `shown` and `draws` hold.
Outcome countFan(
    score::gfx::GraphicsApi api, Fan fan, bool raster, const char* file,
    std::pair<int, int> outputs,
    std::vector<std::vector<std::pair<int, int>>>& frames)
{
  Outcome out;
  const auto [first, last] = outputs;
  score::test::run_in_gui_app([&, first, last](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int producer = raster ? addRaster(p, file) : p.addIsf(shader(file));
    std::vector<int> sinks;
    const auto shownBy = [&](int left, int leftOut, int right, int rightOut) {
      const int pair = p.addIsf(shader("pair.fs"));
      sinks.push_back(p.addSink({16, 16}));
      p.wire(p.imageOut(left, leftOut), p.imageIn(pair, 0));
      p.wire(p.imageOut(right, rightOut), p.imageIn(pair, 1));
      p.wire(p.imageOut(pair, 0), p.sinkInput(sinks.back()));
    };
    if(producer < 0)
    {
      out.error = p.error();
      return;
    }
    if(fan == Fan::Consumers)
    {
      const int a = p.addIsf(shader("carry.fs")), b = p.addIsf(shader("carry.fs"));
      p.wire(p.imageOut(producer, first), p.imageIn(a, 0));
      p.wire(p.imageOut(producer, last), p.imageIn(b, 0));
      shownBy(a, 0, b, 0);
    }
    else
    {
      shownBy(producer, first, producer, last);
      if(fan == Fan::Sinks)
        shownBy(producer, first, producer, last);
    }
    if(!create(p, api, out))
      return;
    for(int f = 0; f < 8; f++)
    {
      p.render(1);
      frames.emplace_back();
      for(int sink : sinks)
      {
        const auto img = p.readback(sink);
        frames.back().push_back(
            {pixel(img, 3, 8)[0] / 8, pixel(img, 12, 8)[0] / 4});
      }
    }
  });
  return out;
}
}

TEST_CASE(
    "a raw raster with OUTPUTS runs its passes once per frame for all its consumers",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto fan = GENERATE(Fan::Inputs, Fan::Consumers, Fan::Sinks);
  const auto [file, passes] = GENERATE(
      std::pair{"counted.fs", 1}, std::pair{"counted-manual.fs", 3},
      std::pair{"counted-persistent.fs", 1});
  CAPTURE(backend_name(api), name(fan), file);

  std::vector<std::vector<std::pair<int, int>>> frames;
  // The outlet of the storage image comes before those of OUTPUTS.
  const bool persistent = std::string_view{file} == "counted-persistent.fs";
  const Outcome out = countFan(
      api, fan, true, file, persistent ? std::pair{1, 2} : std::pair{0, 1}, frames);
  require(out, api);

  REQUIRE(frames.size() == 8);
  for(std::size_t i = 1; i < frames.size(); i++)
    for(std::size_t s = 0; s < frames[i].size(); s++)
    {
      INFO("frame " << i << " sink " << s);
      CHECK(frames[i][s].second == frames[i - 1][s].second + passes);
      if(persistent)
        CHECK(frames[i][s].first == frames[i - 1][s].first + 1);
    }
}

TEST_CASE(
    "a raw raster with OUTPUTS that only a delayed cable leaves draws in every frame",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Outcome out;
  std::vector<int> shown;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = addRaster(p, "counted.fs");
    const int pass = p.addIsf(shader("carry.fs"));
    if(raster < 0 || pass < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wireFeedback(p.imageOut(raster, 0), p.imageIn(pass, 0));
    p.wire(p.imageOut(pass, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    for(int f = 0; f < 5; f++)
    {
      p.render(1);
      shown.push_back(pixel(p.readback(sink), 8, 8)[0] / 8);
    }
  });
  require(out, api);

  CAPTURE(shown);
  REQUIRE(shown.size() == 5);
  for(std::size_t i = 2; i < shown.size(); i++)
    CHECK(shown[i] == shown[i - 1] + 1);
}

TEST_CASE(
    "a STATIC input fed by a raw raster without OUTPUTS is warned about, once",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto [source, consumer, expected] = GENERATE(
      std::tuple{"storage-single.fs", "carry-static.fs", 1},
      std::tuple{"storage-single.fs", "carry.fs", 0},
      std::tuple{"counted.fs", "carry-static.fs", 0});
  CAPTURE(backend_name(api), source, consumer);

  Outcome out;
  int warnings = 0;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    LogCapture log;
    GfxPipeline p;
    const int raster = addRaster(p, source);
    const int pass = p.addIsf(shader(consumer));
    if(raster < 0 || pass < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.imageIn(pass, 0));
    p.wire(p.imageOut(pass, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(4);
    warnings = log.count({u"RawRaster", u"STATIC"});
  });
  require(out, api);
  CHECK(warnings == expected);
}

TEST_CASE(
    "a raw raster with OUTPUTS draws with each event once and with its own size",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto loop = GENERATE(Loop::None, Loop::Pass, Loop::Self);
  CAPTURE(backend_name(api), name(loop));

  Outcome out;
  Rgb size{}, before{}, after{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = addRaster(p, "pulse.fs");
    const int pass = loop == Loop::Pass ? p.addIsf(shader("carry.fs")) : 0;
    const int upstream = p.addIsf(shader("frame.fs"));
    const int pair = p.addIsf(shader("pair.fs"));
    if(raster < 0 || pass < 0 || upstream < 0 || pair < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    wireLoop(p, loop, raster, pass);
    p.wire(p.imageOut(upstream, 0), p.imageIn(raster, 1));
    p.wire(p.imageOut(raster, 0), p.imageIn(pair, 0));
    p.wire(p.imageOut(raster, 1), p.imageIn(pair, 1));
    p.wire(p.imageOut(pair, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(3);
    before = pixel(p.readback(sink), 12, 8);

    auto& node = *p.isf(raster);
    const auto event = std::ranges::find_if(node.input, [&](const auto* in) {
      return in->value == node.m_event_ports.at(0);
    });
    for(int i = 0; i < 3; i++)
    {
      setControl(node, int(event - node.input.begin()), ossia::impulse{});
      p.render(2);
    }
    const auto img = p.readback(sink);
    size = pixel(img, 3, 8);
    after = pixel(img, 12, 8);
  });
  require(out, api);

  CAPTURE(size, before, after);
  CHECK(near(size, {1, 1, 0}, 0));
  CHECK(after[0] - before[0] == 3 * 4);
}

TEST_CASE(
    "a loop through a raw raster keeps its picture when the targets are made again",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Outcome out;
  Rgb last{}, kept{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = addRaster(p, "counted.fs");
    const int pass = p.addIsf(shader("carry.fs"));
    if(raster < 0 || pass < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    wireLoop(p, Loop::Pass, raster, pass);
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(5);
    last = pixel(p.readback(sink), 8, 8);
    // Blending, the control after Mode, makes the passes again and leaves an
    // opaque picture as it is.
    auto& node = *p.isf(raster);
    setControl(node, modeInput(node) + 1, ossia::value{true});
    p.render(1);
    kept = pixel(p.readback(sink), 8, 8);
  });
  require(out, api);
  CAPTURE(last, kept);
  CHECK(last[0] > 0);
  CHECK(kept[1] >= last[0]);
}

TEST_CASE(
    "a loop closed while playing starts black or with the previous picture", "[gfx][raw_raster][outputs][incremental]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto loop = GENERATE(Loop::Pass, Loop::Self);
  CAPTURE(backend_name(api), name(loop));

  Outcome out;
  std::vector<Frame> frames;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    using Process::CableType;
    GfxPipeline p;
    const int raster = addRaster(p, "counted.fs");
    const int pass = p.addIsf(shader("carry.fs"));
    const int upstream = p.addIsf(shader("frame.fs"));
    const int pair = p.addIsf(shader("pair.fs"));
    if(raster < 0 || pass < 0 || upstream < 0 || pair < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(upstream, 0), p.imageIn(raster, 1));
    p.wire(p.imageOut(raster, 0), p.imageIn(pair, 0));
    p.wire(p.imageOut(raster, 1), p.imageIn(pair, 1));
    p.wire(p.imageOut(pair, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(3);
    if(loop == Loop::Self)
      p.addEdgeIncremental(
          p.imageOut(raster, 0), p.imageIn(raster, 0), CableType::DelayedGlutton);
    else
    {
      p.addEdgeIncremental(
          p.imageOut(raster, 0), p.imageIn(pass, 0), CableType::DelayedGlutton);
      p.addEdgeIncremental(
          p.imageOut(pass, 0), p.imageIn(raster, 0), CableType::ImmediateGlutton);
    }
    for(int f = 0; f < 4; f++)
    {
      p.render(1);
      const auto img = p.readback(sink);
      const Rgb shown = pixel(img, 3, 8), draws = pixel(img, 12, 8);
      frames.push_back({shown[0] / 8, shown[1] / 8, shown[2] / 8, draws[0] / 4});
    }
  });
  require(out, api);

  INFO("(shown feedback upstream, draws) per frame: " << describe(frames));
  REQUIRE(frames.size() == 4);
  // Black, or the picture of the frame before: not what was in the memory.
  CHECK((frames[0].feedback == 0 || frames[0].feedback == frames[0].shown - 1));
  for(std::size_t i = 1; i < frames.size(); i++)
    CHECK(frames[i].feedback == frames[i - 1].shown);
}

TEST_CASE(
    "a PERSISTENT storage image starts black, also when a resize makes it again",
    "[gfx][isf][persistent]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Outcome out;
  std::vector<std::pair<int, int>> litPixels; // in the first and the third frame
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int node = p.addIsf(shader("isf-image-history.fs"));
    if(node < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({64, 64});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    const auto lit = [&] {
      const auto img = p.readback(sink);
      if(!img.valid())
        return -1;
      int n = 0;
      for(int y = 0; y < img.height; y++)
        for(int x = 0; x < img.width; x++)
          n += img.at(x, y)[0] != 0;
      return n;
    };
    // The memory of the white images of one size is there for a later one.
    for(const int size : {64, 48, 64, 48, 64})
    {
      p.resizeSink(sink, {size, size});
      p.render(1);
      const int first = lit();
      p.render(2);
      litPixels.emplace_back(first, lit());
    }
  });
  require(out, api);

  REQUIRE(litPixels.size() == 5);
  for(std::size_t i = 0; i < litPixels.size(); i++)
  {
    const int side = i % 2 ? 48 : 64;
    CAPTURE(i);
    CHECK(litPixels[i].first == 0);
    CHECK(litPixels[i].second == side * side);
  }
}
