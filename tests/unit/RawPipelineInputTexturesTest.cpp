// Which slot of RawPipelineInputTextures::inputSamplers an input port of a raw
// pipeline node starts at, without a renderer: the numbering has to be the one
// initInputSamplers gives the samplers, which makes a depth sampler only for a
// port that has a render target of its own.
#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/RawPipelineBindings.hpp>
#include <Gfx/Graph/RawPipelineInputTextures.hpp>

#include <catch2/catch_test_macros.hpp>

#include <isf.hpp>

#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace score::gfx;

namespace
{
struct PortsOnly final : ProcessNode
{
  NodeRenderer* createRenderer(RenderList&) const noexcept override { return nullptr; }

  Port* add(Types type, Flag flags = {})
  {
    input.push_back(new Port{this, {}, type, flags});
    return input.back();
  }
};
}

TEST_CASE("raw pipeline input samplers: slots per port", "[gfx][isf][samplers]")
{
  PortsOnly n;
  CHECK(RawPipelineInputTextures::samplerSlotsOfPort(*n.add(Types::Geometry)) == 0);
  CHECK(RawPipelineInputTextures::samplerSlotsOfPort(*n.add(Types::Float)) == 0);
  CHECK(RawPipelineInputTextures::samplerSlotsOfPort(*n.add(Types::Image)) == 1);
  // A render target with samplable depth: the colour, then the depth.
  CHECK(
      RawPipelineInputTextures::samplerSlotsOfPort(
          *n.add(Types::Image, Flag::SamplableDepth))
      == 2);
  // An input that takes its source's texture as it is has no depth sampler,
  // whatever it declares.
  CHECK(
      RawPipelineInputTextures::samplerSlotsOfPort(
          *n.add(Types::Image, Flag::GrabsFromSource | Flag::SamplableDepth))
      == 1);
  CHECK(
      RawPipelineInputTextures::samplerSlotsOfPort(
          *n.add(Types::Image, Flag::GrabsFromSource))
      == 1);
}

TEST_CASE("raw pipeline input samplers: the slot a port starts at", "[gfx][isf][samplers]")
{
  PortsOnly n;
  n.add(Types::Geometry);
  auto* withDepth = n.add(Types::Image, Flag::SamplableDepth);
  n.add(Types::Float);
  auto* grabbedWithDepth = n.add(Types::Image, Flag::GrabsFromSource | Flag::SamplableDepth);
  auto* afterGrabbed = n.add(Types::Image);
  auto* last = n.add(Types::Image, Flag::GrabsFromSource);

  CHECK(RawPipelineInputTextures::samplerIndexOfPort(n, *withDepth) == 0);
  CHECK(RawPipelineInputTextures::samplerIndexOfPort(n, *grabbedWithDepth) == 2);
  // One slot after the grabbed input, not two: counting a depth sampler it
  // does not have would point every later port at its neighbour's sampler.
  CHECK(RawPipelineInputTextures::samplerIndexOfPort(n, *afterGrabbed) == 3);
  CHECK(RawPipelineInputTextures::samplerIndexOfPort(n, *last) == 4);

  // A port that is not the node's: one past the last slot.
  Port other{nullptr, {}, Types::Image, {}};
  CHECK(RawPipelineInputTextures::samplerIndexOfPort(n, other) == 5);
}

// -----------------------------------------------------------------------------
// The bindings of a ray tracing pipeline: what the generated stages declare
// and what the renderer's walk of the same descriptor counts.
namespace
{
isf::parser parse(const std::string& source)
{
  return isf::parser{source, isf::parser::ShaderType::RawRaytracePipeline};
}

// A header with `keys` after MODE, then `body`.
std::string shader(const std::string& keys, const std::string& body)
{
  return "/*{\n  \"MODE\": \"RAW_RAYTRACE_PIPELINE\"" + (keys.empty() ? "" : ",\n" + keys)
         + "\n}*/\n" + body;
}

const std::string raygenOnly = "#pragma stage raygen\nvoid main() {}\n";

// The declarations with a binding, as "<binding> <declaration head>", in the
// order the stage declares them.
std::vector<std::pair<int, std::string>> bindings(const std::string& glsl)
{
  std::vector<std::pair<int, std::string>> res;
  static const std::regex re{R"(^layout\(.*binding = (\d+).*$)"};
  std::istringstream in{glsl};
  for(std::string line; std::getline(in, line);)
  {
    std::smatch m;
    if(std::regex_match(line, m, re))
      res.emplace_back(std::stoi(m[1]), line);
  }
  return res;
}
}

TEST_CASE("ray tracing stages: the renderer counts the bindings the stages declare", "[gfx][isf][rt]")
{
  // The stages bind every INPUTS resource whose VISIBILITY is not "none"; the
  // renderer builds its descriptor set layout from its own walk of the same
  // descriptor. A resource one side counts and the other does not ("compute",
  // which the raster stages skip) would shift every binding after it.
  auto p = parse(shader(
      R"_("INPUTS": [
    { "NAME": "tex", "TYPE": "image" },
    { "NAME": "work", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba32f", "VISIBILITY": "compute" },
    { "NAME": "a", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] },
    { "NAME": "b", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "none", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] },
    { "NAME": "c", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "compute", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] },
    { "NAME": "d", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] } ])_",
      raygenOnly));
  const auto declared = bindings(p.raytrace_stages()[0]);
  const auto bindingOf = [&](const std::string& what) {
    for(const auto& [b, line] : declared)
      if(line.find(what) != std::string::npos)
        return b;
    return -1;
  };
  REQUIRE(bindingOf("buffer a_buf") >= 0);
  REQUIRE(bindingOf("buffer c_buf") >= 0);
  REQUIRE(bindingOf("buffer d_buf") >= 0);
  REQUIRE(bindingOf(" work;") >= 0);
  REQUIRE(bindingOf("sampler2D tex;") >= 0);

  const auto& desc = p.data();
  const auto slots
      = score::gfx::computeRawPipelineSlots(desc, 1, isf::raytrace_visibility);
  score::gfx::GraphicsStorageResources res;
  score::gfx::collectGraphicsStorageResources(
      desc, slots.firstStorage, res, 1, score::gfx::RawPipelineSlots::firstImage,
      isf::raytrace_visibility);

  CHECK(slots.firstSampler == bindingOf("sampler2D tex;"));
  REQUIRE(res.images.size() == 1);
  CHECK(res.images[0].binding == bindingOf(" work;"));
  REQUIRE(res.ssbos.size() == 3);
  CHECK(res.ssbos[0].name == "a");
  CHECK(res.ssbos[0].binding == bindingOf("buffer a_buf"));
  CHECK(res.ssbos[1].name == "c");
  CHECK(res.ssbos[1].binding == bindingOf("buffer c_buf"));
  CHECK(res.ssbos[2].name == "d");
  CHECK(res.ssbos[2].binding == bindingOf("buffer d_buf"));
}

TEST_CASE("a storage image adopted from a geometry is given up when the geometry is", "[gfx][isf]")
{
  // The texture belongs to whoever published it. A ray tracing node goes on
  // tracing (an empty scene) once its geometry cable is removed: what it
  // binds then must not be the texture of a producer that may be gone.
  int theirs{}, ours{};
  auto* adopted = reinterpret_cast<QRhiTexture*>(&theirs);
  auto* own = reinterpret_cast<QRhiTexture*>(&ours);

  const auto store = [&] {
    score::gfx::GraphicsStorageResources res;
    score::gfx::GraphicsStorageImage a;
    a.name = "published";
    a.access = "read_only";
    a.binding = 3;
    a.texture = adopted;
    a.owned = false;
    score::gfx::GraphicsStorageImage b;
    b.name = "working";
    b.access = "read_write";
    b.binding = 4;
    b.texture = own;
    b.owned = true;
    res.images = {a, b};
    return res;
  };

  ossia::geometry publishes;
  publishes.auxiliary_textures.push_back({"published", adopted, nullptr});
  ossia::geometry other;
  other.auxiliary_textures.push_back({"something_else", adopted, nullptr});
  ossia::geometry emptied;
  emptied.auxiliary_textures.push_back({"published", nullptr, nullptr});

  // Still published: nothing changes.
  {
    auto res = store();
    CHECK_FALSE(score::gfx::forgetUpstreamImages(res, &publishes));
    CHECK(res.images[0].texture == adopted);
    CHECK_FALSE(res.images[0].owned);
  }
  // No geometry, a geometry that no longer has the name, or has it without a
  // texture: the image is this node's again, to be created.
  const ossia::geometry* const cases[]{nullptr, &other, &emptied};
  for(const ossia::geometry* g : cases)
  {
    auto res = store();
    CHECK(score::gfx::forgetUpstreamImages(res, g));
    CHECK(res.images[0].texture == nullptr);
    CHECK(res.images[0].owned);
    // What the node owns is not touched.
    CHECK(res.images[1].texture == own);
    CHECK(res.images[1].owned);
    // And asking again finds nothing to give up.
    CHECK_FALSE(score::gfx::forgetUpstreamImages(res, g));
  }
}

