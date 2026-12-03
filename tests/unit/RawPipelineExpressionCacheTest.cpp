// The integer expressions of the raw pipeline formats, asked through a
// RawPipelineExpressionCache as a renderer that asks every frame does: an
// expression is parsed and compiled each time it is evaluated, so its value
// is kept for as long as nothing it reads has changed.
//
// The evaluation itself is RawPipelineExpressionsTest.cpp, whose fixture this
// repeats: a descriptor, the node's ports and the byte sizes of its buffers.
#include <Gfx/Graph/RawPipelineExpressions.hpp>

#include <isf.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

using namespace score::gfx;

namespace
{
// A float control, an image, an integer control, a storage buffer of vec4
// elements after a 16-byte header, a uniform block; one AUXILIARY buffer of
// floats. MANUAL count and the output size are expressions.
const char* const kHeader = R"_(/*{
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "a" }, { "TYPE": "vec4", "NAME": "b" } ],
  "INPUTS": [
    { "NAME": "gain", "TYPE": "float", "DEFAULT": 1.0 },
    { "NAME": "tex", "TYPE": "image" },
    { "NAME": "steps", "TYPE": "long", "VALUES": [1, 2, 3, 4, 5, 6, 7], "DEFAULT": 1 },
    { "NAME": "items", "TYPE": "storage", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "head", "TYPE": "vec4" }, { "NAME": "data", "TYPE": "vec4[]" } ] },
    { "NAME": "params", "TYPE": "uniform",
      "LAYOUT": [ { "NAME": "k", "TYPE": "vec4" } ] }
  ],
  "AUXILIARY": [
    { "NAME": "weights", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "w", "TYPE": "float[]" } ] }
  ],
  "OUTPUTS": [
    { "NAME": "a", "WIDTH": "$COUNT_items * 2", "HEIGHT": "$steps + 1" },
    { "NAME": "b" }
  ],
  "EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": "$COUNT_weights" },
  "PIPELINE_STATE": { "VERTEX_COUNT": 3 }
}*/
void main() { a = vec4(1.0); b = vec4(1.0); }
)_";

isf::descriptor descriptor()
{
  return isf::parser{
      "void main() { gl_Position = vec4(0.0); }", kHeader, 450,
      isf::parser::ShaderType::RawRasterPipeline}
      .data();
}

// The node side: port 0 is the Geometry input, then one port per input in
// declaration order as walk_descriptor_inputs counts them. Only the two scalar
// ports carry a value the evaluator reads.
struct Fixture
{
  isf::descriptor desc = descriptor();
  float gain = 2.5f;
  int steps = 6;
  std::vector<Port> storage;
  std::vector<Port*> ports;
  std::vector<Sampler> samplers;
  int64_t itemsBytes = 0;
  int64_t paramsBytes = 0;
  int64_t weightsBytes = 0;

  Fixture()
  {
    int inlets = 1;
    int nsamplers = 0;
    int gainPort = -1, stepsPort = -1;
    walk_descriptor_inputs(
        desc, port_counts{1, 0, 0},
        [&](const isf::input& inp, const port_counts& cur, const port_counts& delta) {
          if(inp.name == "gain")
            gainPort = cur.inlets;
          if(inp.name == "steps")
            stepsPort = cur.inlets;
          inlets = cur.inlets + delta.inlets;
          nsamplers = cur.samplers + delta.samplers;
        });
    storage.resize(inlets);
    for(auto& p : storage)
      ports.push_back(&p);
    REQUIRE(gainPort > 0);
    REQUIRE(stepsPort > 0);
    storage[gainPort].value = &gain;
    storage[stepsPort].value = &steps;
    samplers.resize(nsamplers); // no texture bound: 1280 x 720 stands in
  }

  RawPipelineExpressionInputs inputs()
  {
    return RawPipelineExpressionInputs{
        .descriptor = desc,
        .inputs = ports,
        .firstPorts = port_counts{1, 0, 0},
        .inputSamplers = samplers,
        .bufferByteSize = [this](std::string_view name) -> int64_t {
          if(name == "items")
            return itemsBytes;
          if(name == "params")
            return paramsBytes;
          if(name == "weights")
            return weightsBytes;
          return 0;
        },
        .context = "test:"};
  }

  int eval(const std::string& expr, int fallback = -7)
  {
    return resolveRawPipelineIntExpression(inputs(), expr, fallback);
  }

  // The same through a cache, as a renderer that asks every frame does.
  RawPipelineExpressionCache cache;
  int cached(const std::string& expr, int fallback = -7)
  {
    auto in = inputs();
    in.cache = &cache;
    return resolveRawPipelineIntExpression(in, expr, fallback);
  }
};
}

TEST_CASE("raw pipeline expression: a cached value is kept until an input changes", "[gfx][isf][expression]")
{
  Fixture n;
  const std::string expr = "$steps * 2";
  CHECK(n.cached(expr) == 12);
  REQUIRE(n.cache.entries.size() == 1);
  // Nothing changed: the value is the one kept, not one evaluated again.
  // (Seen by writing another one in its place.)
  n.cache.entries[0].value = 99;
  CHECK(n.cached(expr) == 99);
  CHECK(n.cache.entries.size() == 1);

  // The control it reads changed: evaluated again.
  n.steps = 3;
  CHECK(n.cached(expr) == 6);
  CHECK(n.cached(expr) == n.eval(expr));
  CHECK(n.cache.entries.size() == 1);

  // A control it does not read is in the key too: evaluated again, to the
  // same value.
  n.cache.entries[0].value = 99;
  n.gain = 4.f;
  CHECK(n.cached(expr) == 6);

  // A literal never enters the cache.
  CHECK(n.cached("12") == 12);
  CHECK(n.cache.entries.size() == 1);
  // Nor an empty expression.
  CHECK(n.cached("") == -7);
  CHECK(n.cache.entries.size() == 1);
}

TEST_CASE("raw pipeline expression: a cached count follows the size of its buffer", "[gfx][isf][expression]")
{
  Fixture n;
  n.itemsBytes = 16 + 24 * 16;
  CHECK(n.cached("$COUNT_items") == 24);
  // The buffer grew: an expression that reads a buffer size is evaluated
  // again without anything else having changed.
  n.itemsBytes = 16 + 30 * 16;
  CHECK(n.cached("$COUNT_items") == 30);
  CHECK(n.cached("$BYTESIZE_items") == 16 + 30 * 16);

  // An expression that reads no buffer size keeps its value when one changes.
  CHECK(n.cached("$steps + 1") == 7);
  for(auto& e : n.cache.entries)
    if(e.expression == "$steps + 1")
      e.value = 99;
  n.itemsBytes = 16 + 31 * 16;
  CHECK(n.cached("$steps + 1") == 99);
  CHECK(n.cached("$COUNT_items") == 31);
}

TEST_CASE("raw pipeline expression: the cache tells expressions and fallbacks apart", "[gfx][isf][expression]")
{
  Fixture n;
  CHECK(n.cached("$steps * 2") == 12);
  CHECK(n.cached("$steps * 3") == 18);
  CHECK(n.cached("$steps * 2") == 12);
  // What does not evaluate gives the fallback of the call, each time.
  CHECK(n.cached("6 * (", 5) == 5);
  CHECK(n.cached("6 * (", 9) == 9);
  CHECK(n.cached("6 * (", 5) == 5);

  // The declared output size and the MANUAL count go through it as well.
  n.itemsBytes = 16 + 100 * 16;
  n.weightsBytes = 5 * 4;
  auto in = n.inputs();
  in.cache = &n.cache;
  CHECK(rawPipelineDeclaredOutputSize(in) == QSize(200, 7));
  CHECK(rawPipelineManualInvocationCount(in) == 5);
  n.weightsBytes = 9 * 4;
  auto later = n.inputs();
  later.cache = &n.cache;
  CHECK(rawPipelineManualInvocationCount(later) == 9);
  CHECK(rawPipelineDeclaredOutputSize(later) == QSize(200, 7));

  // More expressions than it holds: the oldest entries are replaced, the
  // values stay right.
  for(int i = 0; i < 2 * int(RawPipelineExpressionCache::maxEntries); i++)
    CHECK(n.cached("$steps + " + std::to_string(i + 2)) == 6 + i + 2);
  CHECK(n.cache.entries.size() == RawPipelineExpressionCache::maxEntries);
  CHECK(n.cached("$steps * 2") == 12);
}

TEST_CASE("raw pipeline expression: the key moves with what an expression reads", "[gfx][isf][expression]")
{
  Fixture n;
  const uint64_t base = rawPipelineExpressionKey(n.inputs(), true);
  CHECK(rawPipelineExpressionKey(n.inputs(), true) == base);

  n.steps = 2;
  const uint64_t steps = rawPipelineExpressionKey(n.inputs(), true);
  CHECK(steps != base);

  n.weightsBytes = 64;
  CHECK(rawPipelineExpressionKey(n.inputs(), true) != steps);
  // Buffer sizes left out: the key of an expression that reads none.
  const uint64_t noBuffers = rawPipelineExpressionKey(n.inputs(), false);
  n.weightsBytes = 128;
  CHECK(rawPipelineExpressionKey(n.inputs(), false) == noBuffers);

  auto in = n.inputs();
  in.outputSize = QSize{64, 32};
  const uint64_t sized = rawPipelineExpressionKey(in, false);
  CHECK(sized != noBuffers);
  in.renderSize = QSize{640, 480};
  CHECK(rawPipelineExpressionKey(in, false) != sized);
}
