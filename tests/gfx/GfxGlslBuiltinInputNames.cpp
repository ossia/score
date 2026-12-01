#include "IsfTestCommon.hpp"

#include <Gfx/Graph/ShaderCache.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

TEST_CASE(
    "OpenGL: a global with a GLSL built-in name is renamed from its declaration onward",
    "[gfx][isf][opengl]")
{
  const QByteArray src = R"_(float f(float x) { return step(0.5, x) + mix(0.0, 1.0, x); }
layout(std140, binding = 2) uniform material_t {
  float noise;
} isf_material_uniforms;
layout(binding = 3) uniform sampler2D mix;
float noise = isf_material_uniforms.noise;
float g(float step, float y) { float smoothstep = step; return smoothstep + y; }
void main() { isf_FragColor = vec4(noise) + texture(mix, vec2(0.)); }
)_";

  const QByteArray gl = score::gfx::renameReservedIdentifiers(src, score::gfx::OpenGL);
  INFO(gl.toStdString());
  CHECK(gl.contains("return step(0.5, x) + mix(0.0, 1.0, x);"));
  CHECK(gl.contains("  float isf_glsl_noise;\n"));
  CHECK(gl.contains("uniform sampler2D isf_glsl_mix;"));
  CHECK(gl.contains("float isf_glsl_noise = isf_material_uniforms.isf_glsl_noise;"));
  CHECK(gl.contains("float g(float step, float y) { float smoothstep = step;"));
  CHECK(gl.contains("vec4(isf_glsl_noise) + texture(isf_glsl_mix, vec2(0.))"));

  CHECK(score::gfx::renameReservedIdentifiers(src, score::gfx::Vulkan) == src);
}

TEST_CASE("Inputs named after GLSL built-ins reach the shader", "[gfx][isf][opengl]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  bool skipped = false;
  std::string err;
  ReadbackImage img;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int isf = p.addIsf(corpus("isf-glsl-builtin-input-names.fs"));
    if(isf < 0)
    {
      err = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(isf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(2);
    img = p.readback(sink);
    if(!img.valid())
      err = "empty readback";
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  const auto px = img.center();
  INFO("centre " << int(px[0]) << " " << int(px[1]) << " " << int(px[2]));
  CHECK(px[0] > 200);
  CHECK(px[1] < 40);
  CHECK(px[2] < 40);
}
