// The integer expressions of the raw pipeline formats (OUTPUTS WIDTH / HEIGHT,
// EXECUTION_MODEL COUNT, AUXILIARY sizes, VERTEX_COUNT / INSTANCE_COUNT),
// evaluated without a renderer: the evaluator reads a descriptor, the node's
// ports, its input samplers and the byte sizes of its buffers, all of which a
// test can hand it directly.
//
// What the expressions do on screen is tests/gfx/GfxRasterOutputSizeExpression,
// GfxRawRasterAuxCount, GfxRawRasterInputBufferCount and friends.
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
};
}

TEST_CASE("raw pipeline expression: literals and fallback", "[gfx][isf][expression]")
{
  Fixture n;
  CHECK(n.eval("") == -7);
  CHECK(n.eval("12") == 12);
  CHECK(n.eval("  12  ") == 12);
  // A literal is clamped to at least one; an expression that evaluates below
  // one gives one as well.
  CHECK(n.eval("0") == 1);
  CHECK(n.eval("3 - 5") == 1);
  CHECK(n.eval("6 * 7") == 42);
  // Not an expression at all: the fallback.
  CHECK(n.eval("6 * (") == -7);
  CHECK(n.eval("$nothing_by_that_name + 1") == -7);
}

TEST_CASE("raw pipeline expression: input sizes and scalars", "[gfx][isf][expression]")
{
  Fixture n;
  // No texture bound to `tex`: the stand-in size.
  CHECK(n.eval("$WIDTH") == 1280);
  CHECK(n.eval("$HEIGHT") == 720);
  CHECK(n.eval("$WIDTH_tex / 2") == 640);
  CHECK(n.eval("$DEPTH + $LAYERS") == 2);

  // Scalars come from the ports, past the Geometry input.
  CHECK(n.eval("$steps * 2") == 12);
  CHECK(n.eval("$gain * 4") == 10);
  n.steps = 3;
  CHECK(n.eval("$steps * 2") == 6);
}

TEST_CASE("raw pipeline expression: buffer counts", "[gfx][isf][expression]")
{
  Fixture n;
  // Nothing bound: one element, zero bytes.
  CHECK(n.eval("$COUNT_items") == 1);
  CHECK(n.eval("$BYTESIZE_items + 1") == 1);
  CHECK(n.eval("$COUNT_weights") == 1);
  CHECK(n.eval("$COUNT_params") == 1);

  // items: 16-byte header, 16-byte elements.
  n.itemsBytes = 16 + 24 * 16;
  CHECK(n.eval("$COUNT_items") == 24);
  CHECK(n.eval("$BYTESIZE_items") == 16 + 24 * 16);
  // A buffer no larger than the header still counts one element.
  n.itemsBytes = 16;
  CHECK(n.eval("$COUNT_items") == 1);

  // weights: float elements, no header.
  n.weightsBytes = 40;
  CHECK(n.eval("$COUNT_weights") == 10);

  // A uniform block is one instance whatever its size.
  n.paramsBytes = 256;
  CHECK(n.eval("$COUNT_params") == 1);
  CHECK(n.eval("$BYTESIZE_params") == 256);
}

TEST_CASE("raw pipeline expression: declared output size and MANUAL count", "[gfx][isf][expression]")
{
  Fixture n;
  CHECK(rawPipelineOutputSizeReadsBufferSizes(n.desc));

  n.itemsBytes = 16 + 100 * 16;
  n.weightsBytes = 5 * 4;
  const QSize sz = rawPipelineDeclaredOutputSize(n.inputs());
  CHECK(sz.width() == 200);
  CHECK(sz.height() == 7);
  CHECK(rawPipelineManualInvocationCount(n.inputs()) == 5);

  // No size function at all: every buffer counts one element.
  auto in = n.inputs();
  in.bufferByteSize = {};
  CHECK(rawPipelineDeclaredOutputSize(in).width() == 2);
  CHECK(rawPipelineManualInvocationCount(in) == 1);
}
