#include <Gfx/Graph/RawPipelineOutputBlit.hpp>

#include <Gfx/Graph/RenderList.hpp>

#include <array>

namespace score::gfx
{
namespace
{
const constexpr auto raw_blit_vs = R"_(#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;
layout(location = 0) out vec2 v_texcoord;

layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
  v_texcoord = texcoord;
  gl_Position = renderer.clipSpaceCorrMatrix * vec4(position.xy, 0.0, 1.);
#if !defined(QSHADER_SPIRV) && !defined(QSHADER_HLSL) && !defined(QSHADER_MSL)
  // Everything except Vulkan, measured rather than derived -- the same shape,
  // and for the same reason, as ISF_STORE_COORD in libisf's computeMacros.
  // The framebuffer origin does not predict this: Direct3D and Metal put it at
  // the top like Vulkan, yet the copy from the intermediate MRT attachment to
  // the output render target reaches the delivered picture mirrored on them
  // exactly as it does on OpenGL. Gating on OpenGL alone
  // (QRhi::isYUpInFramebuffer()) leaves D3D11 and D3D12 upside down:
  // GfxRawRasterMrtPattern reports green=10 where 245 is expected at row 2, on
  // every attachment, on both D3D backends, while OpenGL and Vulkan are green.
  //
  // The direct (single-output) raw-raster path does not go through this blit
  // and is correctly oriented on all four backends, so the correction belongs
  // here and nowhere else. SimpleRenderedISFNode.cpp's twin blit is NOT the
  // same case: the ISF vertex prelude carries isf_vertShaderApplyClipSpace, which
  // already flips for QSHADER_HLSL/QSHADER_MSL, and GfxMrtPattern -- the ISF
  // twin of this test, same closed form -- passes on both D3D backends.
  v_texcoord.y = 1. - v_texcoord.y;
#endif
}
)_";

const constexpr auto raw_blit_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D blitTexture;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(blitTexture, v_texcoord); }
)_";

// Layer 0 of an array source. A sampler2D bound to a VK_IMAGE_VIEW_TYPE_2D_ARRAY
// view is VUID-vkCmdDraw-viewType-07752.
const constexpr auto raw_blit_array_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2DArray blitTexture;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(blitTexture, vec3(v_texcoord, 0.0)); }
)_";

// The +Z face of a cube source. A sampler2D bound to a cube view is rejected
// by Metal's draw validation ("incorrect type of texture (MTLTextureTypeCube)")
// and by VUID-vkCmdDraw-viewType-07752. The direction is the inverse of the
// +Z row of the GL cube-map face table (4.6, Table 8.19): s = (x + 1) / 2,
// t = (1 - y) / 2.
const constexpr auto raw_blit_cube_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform samplerCube blitTexture;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  vec3 dir = vec3(2.0 * v_texcoord.x - 1.0, 1.0 - 2.0 * v_texcoord.y, 1.0);
  fragColor = texture(blitTexture, dir);
}
)_";
}

void RawPipelineOutputBlit::init(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  mesh = &renderer.defaultQuad();
  if(meshbufs.buffers.empty())
    meshbufs = renderer.initMeshBuffer(*mesh, res);
}

Pipeline RawPipelineOutputBlit::buildPipeline(
    RenderList& renderer, Edge& edge, QRhiTexture& src, const TextureRenderTarget& rt,
    QRhiGraphicsPipeline::TargetBlend blend)
{
  const bool srcIsArray = src.flags() & QRhiTexture::TextureArray;
  const bool srcIsCube = src.flags() & QRhiTexture::CubeMap;
  auto [vertexS, fragmentS] = score::gfx::makeShaders(
      renderer.state, raw_blit_vs,
      srcIsCube ? raw_blit_cube_fs : srcIsArray ? raw_blit_array_fs : raw_blit_fs);

  QRhiSampler* sampler = renderer.state.rhi->newSampler(
      QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  sampler->setName("RenderedRawRasterPipelineNode::MRT::blitSampler");
  // No pass for this edge, as when its pipeline cannot be built.
  if(!sampler->create())
  {
    delete sampler;
    return {};
  }
  samplersByEdge[&edge] = sampler;

  auto pip = score::gfx::buildPipeline(
      renderer, *mesh, vertexS, fragmentS, rt, nullptr, nullptr,
      std::array<Sampler, 1>{Sampler{sampler, &src}}, blend);

  if(!pip.pipeline)
  {
    samplersByEdge.erase(&edge);
    delete sampler;
  }
  return pip;
}

void RawPipelineOutputBlit::removeEdge(Edge& edge)
{
  auto sit = samplersByEdge.find(&edge);
  if(sit != samplersByEdge.end())
  {
    delete sit->second;
    samplersByEdge.erase(sit);
  }
}

void RawPipelineOutputBlit::deleteSamplers()
{
  for(auto& [edge, sampler] : samplersByEdge)
  {
    delete sampler;
  }
  samplersByEdge.clear();
}

void RawPipelineOutputBlit::retireSamplers()
{
  for(auto& [e, sampler] : samplersByEdge)
    sampler->deleteLater();
  samplersByEdge.clear();
}

void RawPipelineOutputBlit::draw(QRhiCommandBuffer& cb)
{
  mesh->draw(meshbufs, cb);
}
}
