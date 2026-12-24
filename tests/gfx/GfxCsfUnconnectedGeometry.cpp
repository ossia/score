// A compute shader whose geometry input has no cable. What it reads there is
// zero: the placeholders bound for the attributes and the auxiliary buffers
// held whatever their memory held before. A pass over its vertices or its
// instances does not run: it ran once, over the placeholder.
#include "IsfTestCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

#include <private/qrhi_p.h>

#include <memory>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr auto kOther = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "img", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8",
      "WIDTH": "4", "HEIGHT": "4" }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1],
                "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "img" } } ]
}*/
void main()
{
  imageStore(img, ivec2(gl_GlobalInvocationID.xy), vec4(0.0, 0.0, 1.0, 1.0));
}
)_";

// Red: the attribute is not zero. Green: the auxiliary, an array without a
// size, is not.
constexpr auto kReader = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only" }
      ],
      "AUXILIARY": [
        { "NAME": "stats", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "a", "TYPE": "uvec4[]" } ] }
      ] },
    { "NAME": "img", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8",
      "WIDTH": "4", "HEIGHT": "4" }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1],
                "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "img" } } ]
}*/
void main()
{
  bvec2 dirty = bvec2(
      floatBitsToUint(ISF_READ(geo, position)[0]) != uvec4(0u),
      geo_stats.a[0] != uvec4(0u));
  imageStore(img, ivec2(gl_GlobalInvocationID.xy), vec4(vec2(dirty), 0.0, 1.0));
}
)_";

QString write(const QTemporaryDir& dir, const char* name, const char* source)
{
  const QString path = dir.filePath(name);
  QFile f{path};
  if(f.open(QIODevice::WriteOnly))
    f.write(source);
  return path;
}

using Buffers = std::vector<std::unique_ptr<QRhiBuffer>>;

// Fills the memory small buffers are allocated from, and frees every second
// buffer: the ones returned keep the memory from going back to the driver.
Buffers dirtyMemory(QRhi& rhi)
{
  using B = QRhiBuffer;
  const std::vector<char> ones(256, '\x7f');
  Buffers buffers;
  QRhiCommandBuffer* cb{};
  REQUIRE(rhi.beginOffscreenFrame(&cb) == QRhi::FrameOpSuccess);
  auto* batch = rhi.nextResourceUpdateBatch();
  for(int i = 0; i < 512; i++)
    for(const int size : {16, 256})
    {
      buffers.emplace_back(
          rhi.newBuffer(B::Static, B::StorageBuffer | B::VertexBuffer, size));
      REQUIRE(buffers.back()->create());
      batch->uploadStaticBuffer(buffers.back().get(), 0, size, ones.data());
    }
  cb->resourceUpdate(batch);
  rhi.endOffscreenFrame();

  Buffers kept;
  for(std::size_t i = 0; i < buffers.size(); i++)
    if(i / 2 % 2)
      kept.push_back(std::move(buffers[i]));
  return kept;
}
}

TEST_CASE(
    "An unconnected geometry input of a compute shader reads as zero",
    "[gfx][csf][geometry]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  QTemporaryDir dir;
  const auto other = write(dir, "other.cs", kOther);
  const auto reader = write(dir, "reader.cs", kReader);

  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int first = p.addCsf(other);
    const int second = p.addCsf(reader);
    if(first < 0 || second < 0)
    {
      r.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(first, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.skip_reason = p.skipReason();
      r.error = p.error();
      return;
    }
    p.render(2);
    r.outputs.push_back(p.readback(sink));

    // The reader is created on memory that is not zero.
    const Buffers kept = dirtyMemory(*p.sink(sink)->renderState()->rhi);
    // QRhi frees a buffer once no frame in flight can use it.
    p.render(4);
    p.removeEdgeIncremental(p.imageOut(first, 0), p.sinkInput(sink));
    p.addEdgeIncremental(p.imageOut(second, 0), p.sinkInput(sink));
    p.render(3);
    r.outputs.push_back(p.readback(sink));
  });
  if(r.skipped)
    SKIP(r.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(r.error);
  REQUIRE(r.error.empty());

  REQUIRE(int(r.outputs.at(0).center()[2]) == 255);
  const auto c = r.outputs.at(1).center();
  INFO("not zero: attribute " << int(c[0]) << ", auxiliary " << int(c[1]));
  CHECK(int(c[0]) == 0);
  CHECK(int(c[1]) == 0);
  CHECK(int(c[2]) == 0);
  CHECK(int(c[3]) == 255);
}

// Pass 0 counts its runs, pass 1 shows whether there was one: green, or red.
namespace
{
constexpr auto kCounter = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry", @COUNT@
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "@ACCESS@" }
      ] },
    { "NAME": "runs", "TYPE": "storage", "ACCESS": "read_write",
      "LAYOUT": [ { "NAME": "n", "TYPE": "uint" } ] },
    { "NAME": "img", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8",
      "WIDTH": "4", "HEIGHT": "4" }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "@TYPE@"@TARGET@ } },
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "img" } }
  ]
}*/
void main()
{
  if(PASSINDEX == 0)
    atomicAdd(runs.n, 1u);
  else
    imageStore(img, ivec2(gl_GlobalInvocationID.xy),
        runs.n > 0u ? vec4(0.0, 1.0, 0.0, 1.0) : vec4(1.0, 0.0, 0.0, 1.0));
}
)_";
}

TEST_CASE(
    "A pass over the elements of a geometry without any does not run",
    "[gfx][csf][geometry]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const QByteArray type = GENERATE("PER_VERTEX", "PER_INSTANCE");
  const bool target = GENERATE(true, false);
  // The count in the shader: none, so the elements are those of the input, or
  // one, which runs without an input.
  const bool counted = GENERATE(false, true);
  CAPTURE(backend_name(api), type.toStdString(), target, counted);

  QTemporaryDir dir;
  const auto counter = write(
      dir, "counter.cs",
      QByteArray{kCounter}
          .replace("@TYPE@", type)
          .replace("@TARGET@", target ? ", \"TARGET\": \"geo\"" : "")
          .replace("@ACCESS@", counted ? "write_only" : "read_only")
          .replace("@COUNT@", counted ? "\"VERTEX_COUNT\": \"1\"," : "")
          .constData());

  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int csf = p.addCsf(counter);
    if(csf < 0)
    {
      r.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(csf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.skip_reason = p.skipReason();
      r.error = p.error();
      return;
    }
    p.render(3);
    r.outputs.push_back(p.readback(sink));
  });
  if(r.skipped)
    SKIP(r.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(r.error);
  REQUIRE(r.error.empty());
  const auto c = r.outputs.at(0).center();
  INFO("ran " << (c[1] > 128) << ", did not " << (c[0] > 128));
  CHECK((c[1] > 128) == counted);
  CHECK((c[0] > 128) == !counted);
}

// Two geometry inputs, neither of them named by the pass: it runs over the first
// one that has elements. Its count of instances is 1 without a geometry, which
// is no element: that input was selected all the same, and the pass skipped.
// `wired`: neither (0), the first (1), the second (2), both (3).
TEST_CASE(
    "A pass without a TARGET runs over the first geometry that has elements",
    "[gfx][csf][geometry]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const QByteArray type = GENERATE("PER_VERTEX", "PER_INSTANCE");
  const int wired = GENERATE(0, 1, 2, 3);
  CAPTURE(backend_name(api), type.toStdString(), wired);

  const auto producer = [](const char* count) {
    return QByteArray{R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry", "VERTEX_COUNT": "@COUNT@",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX", "TARGET": "geo" } } ]
}*/
void main() { geo_position_out[gl_GlobalInvocationID.x] = vec4(1.0); }
)_"}.replace("@COUNT@", count);
  };
  // The invocations of pass 0 in one frame, in green: `n` is set to zero after
  // it was shown.
  constexpr auto counter = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "a", "TYPE": "geometry", "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only" } ] },
    { "NAME": "b", "TYPE": "geometry", "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only" } ] },
    { "NAME": "runs", "TYPE": "storage", "ACCESS": "read_write",
      "LAYOUT": [ { "NAME": "n", "TYPE": "uint" } ] },
    { "NAME": "img", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8",
      "WIDTH": "4", "HEIGHT": "4" }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "@TYPE@" } },
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "img" } },
    { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } }
  ]
}*/
void main()
{
  if(PASSINDEX == 0)
    atomicAdd(runs.n, 1u);
  else if(PASSINDEX == 1)
    imageStore(img, ivec2(gl_GlobalInvocationID.xy), vec4(0.0, float(runs.n) / 255.0, 0.0, 1.0));
  else
    runs.n = 0u;
}
)_";

  QTemporaryDir dir;
  const auto three = write(dir, "three.cs", producer("3").constData());
  const auto five = write(dir, "five.cs", producer("5").constData());
  const auto reader
      = write(dir, "reader.cs", QByteArray{counter}.replace("@TYPE@", type).constData());

  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int csf = p.addCsf(reader);
    const int a = wired & 1 ? p.addCsf(three) : 0;
    const int b = wired & 2 ? p.addCsf(five) : 0;
    if(csf < 0 || a < 0 || b < 0)
    {
      r.error = p.error();
      return;
    }
    if(wired & 1)
      p.wire(p.geometryOut(a, 0), p.geometryIn(csf, 0));
    if(wired & 2)
      p.wire(p.geometryOut(b, 0), p.geometryIn(csf, 1));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(csf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.skip_reason = p.skipReason();
      r.error = p.error();
      return;
    }
    p.render(4);
    r.outputs.push_back(p.readback(sink));
  });
  if(r.skipped)
    SKIP(r.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(r.error);
  REQUIRE(r.error.empty());
  const auto c = r.outputs.at(0).center();
  REQUIRE(int(c[3]) == 255);
  const int expected = wired == 0               ? 0
                       : type == "PER_INSTANCE" ? 1
                       : wired & 1              ? 3
                                                : 5;
  CHECK(int(c[1]) == expected);
}
