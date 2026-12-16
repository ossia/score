#include <score_test/Gfx.hpp>

#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/ShaderCache.hpp>
#include <Threedim/ModelDisplay/ModelDisplayNode.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_CASE(
    "the model display bounds shader bakes for every backend",
    "[gfx][threedim][model_display][shader]")
{
  struct Target
  {
    const char* name;
    score::gfx::GraphicsApi api;
    QShaderVersion version;
    QShader::Source source;
  };
  const Target targets[]{
      {"D3D11", score::gfx::D3D11, QShaderVersion(50), QShader::HlslShader},
      {"Metal", score::gfx::Metal, QShaderVersion(12), QShader::MslShader},
      {"Vulkan", score::gfx::Vulkan, QShaderVersion(100), QShader::SpirvShader},
      {"OpenGL", score::gfx::OpenGL, QShaderVersion(430), QShader::GlslShader},
  };
  const QByteArray src{score::gfx::model_display_bounds_shader};
  for(const auto& t : targets)
  {
    CAPTURE(t.name);
    const auto& [shader, err] = score::gfx::ShaderCache::get(
        t.api, t.version, src, QShader::ComputeStage);
    INFO("bake error: " << err.toStdString());
    REQUIRE(shader.isValid());
    CHECK(!shader.shader({t.source, t.version}).shader().isEmpty());
  }
}
