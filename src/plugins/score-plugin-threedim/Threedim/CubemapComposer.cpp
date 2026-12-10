#include "CubemapComposer.hpp"

#include <Gfx/Graph/MipGeneration.hpp>
#include <Gfx/Graph/RowOrder.hpp>
#include <Gfx/Graph/ShaderCache.hpp>

#include <QDebug>

#include <algorithm>
#include <cmath>

namespace Threedim
{

// Full-screen triangle, as in CubemapLoader: clipSpaceCorrMatrix and the
// non-GL Y negation cancel, so v_texcoord is the face's (s, t), t downwards,
// on every backend.
static const constexpr auto composer_vs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 RENDERSIZE;
} renderer;

layout(location = 0) out vec2 v_texcoord;
out gl_PerVertex { vec4 gl_Position; };

void main()
{
  vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
  v_texcoord = pos;
  gl_Position = renderer.clipSpaceCorrMatrix * vec4(pos * 2.0 - 1.0, 0.0, 1.0);
#if defined(QSHADER_SPIRV) || defined(QSHADER_HLSL) || defined(QSHADER_MSL)
  gl_Position.y = -gl_Position.y;
#endif
}
)_";

// One face: the source image, top row at t = 0 like an uploaded face.
// Published 2D textures have the row order of a rendered one (RowOrder.hpp):
// bottom row first where QRhi::isYUpInNDC(), so those read v upside down.
static const constexpr auto composer_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 RENDERSIZE;
} renderer;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 2) uniform FaceParams {
  vec4 scale;   // xy: uv scale around the centre (fit)
  ivec4 flags;  // x: read v upside down, y: outside [0, 1] is black
} p;

layout(binding = 3) uniform sampler2D source;

void main()
{
  vec2 uv = (v_texcoord - 0.5) * p.scale.xy + 0.5;
  if(p.flags.y != 0 && (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))))
  {
    fragColor = vec4(0.0);
    return;
  }
  if(p.flags.x != 0)
    uv.y = 1.0 - uv.y;
  fragColor = texture(source, uv);
}
)_";

namespace
{
struct FaceParams
{
  float scale[4];
  int32_t flags[4];
};
}

CubemapComposer::~CubemapComposer()
{
  // Safety net when release(RenderList&) was skipped: QRhi collects the
  // deleteLater'd resources before the device goes away.
  releasePipeline(nullptr);
  releaseCube();
}

const halp::gpu_texture& CubemapComposer::face(int i) const noexcept
{
  switch(i)
  {
    case 0: return inputs.pos_x.texture;
    case 1: return inputs.neg_x.texture;
    case 2: return inputs.pos_y.texture;
    case 3: return inputs.neg_y.texture;
    case 4: return inputs.pos_z.texture;
    default: return inputs.neg_z.texture;
  }
}

void CubemapComposer::releaseCube()
{
  for(auto*& rt : m_faceRT)
    if(rt)
    {
      rt->deleteLater();
      rt = nullptr;
    }
  if(m_renderPass)
  {
    m_renderPass->deleteLater();
    m_renderPass = nullptr;
  }
  if(m_cube)
  {
    m_cube->deleteLater();
    m_cube = nullptr;
  }
  m_faceSize = 0;
  m_drawn = {};
  outputs.cubemap.texture.handle = nullptr;
}

void CubemapComposer::releasePipeline(score::gfx::RenderList* renderer)
{
  if(m_pipeline)
  {
    m_pipeline->deleteLater();
    m_pipeline = nullptr;
  }
  for(int i = 0; i < 6; i++)
  {
    if(m_srb[i])
    {
      m_srb[i]->deleteLater();
      m_srb[i] = nullptr;
    }
    m_srbSource[i] = nullptr;
  }
  for(auto** smp : {&m_sampler, &m_samplerMips})
    if(*smp)
    {
      (*smp)->deleteLater();
      *smp = nullptr;
    }
  if(m_ubo)
  {
    if(renderer)
      renderer->releaseBuffer(m_ubo);
    else
      m_ubo->deleteLater();
    m_ubo = nullptr;
  }
}

void CubemapComposer::publishScene()
{
  if(!m_sceneState)
    m_sceneState = std::make_shared<ossia::scene_state>();
  if(m_lastPublishedHandle == m_cube)
    return;
  m_sceneState->environment = {};
  m_sceneState->environment.skybox_texture.native_handle = m_cube;
  m_lastPublishedHandle = m_cube;
  m_sceneState->version = ++m_sceneVersion;
  outputs.scene_out.scene.state = m_sceneState;
  outputs.scene_out.dirty = ossia::scene_port::dirty_environment;
}

void CubemapComposer::clearScene()
{
  if(!m_sceneState)
    return;
  m_sceneState->environment = {};
  m_lastPublishedHandle = nullptr;
  m_sceneState->version = ++m_sceneVersion;
  outputs.scene_out.dirty = ossia::scene_port::dirty_environment;
}

bool CubemapComposer::createCube(
    score::gfx::RenderList& renderer, int size, QRhiTexture::Format fmt)
{
  auto& rhi = *renderer.state.rhi;
  releaseCube();

  m_cube = rhi.newTexture(
      fmt, QSize{size, size}, 1,
      QRhiTexture::CubeMap | QRhiTexture::RenderTarget | QRhiTexture::MipMapped
          | QRhiTexture::UsedWithGenerateMips);
  m_cube->setName("CubemapComposer::cube");
  if(!m_cube->create())
  {
    qWarning() << "CubemapComposer: cube texture creation failed at" << size;
    m_cube->deleteLater();
    m_cube = nullptr;
    return false;
  }

  for(int i = 0; i < 6; i++)
  {
    QRhiColorAttachment att(m_cube);
    att.setLayer(i);
    m_faceRT[i] = rhi.newTextureRenderTarget(QRhiTextureRenderTargetDescription{att});
    if(!m_renderPass)
      m_renderPass = m_faceRT[i]->newCompatibleRenderPassDescriptor();
    m_faceRT[i]->setRenderPassDescriptor(m_renderPass);
    if(!m_faceRT[i]->create())
    {
      qWarning() << "CubemapComposer: face render target creation failed" << i;
      releaseCube();
      return false;
    }
  }

  m_faceSize = size;
  m_format = fmt;
  outputs.cubemap.texture.handle = m_cube;
  return true;
}

bool CubemapComposer::createPipeline(score::gfx::RenderList& renderer)
{
  auto& rhi = *renderer.state.rhi;

  m_uboStride = rhi.ubufAligned(sizeof(FaceParams));
  m_ubo = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 6 * m_uboStride);
  m_ubo->setName("CubemapComposer::faces");
  m_ubo->create();

  m_sampler = rhi.newSampler(
      QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  m_sampler->setName("CubemapComposer::sampler");
  m_sampler->create();
  m_samplerMips = rhi.newSampler(
      QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  m_samplerMips->setName("CubemapComposer::samplerMips");
  m_samplerMips->create();

  for(int i = 0; i < 6; i++)
  {
    m_srb[i] = rhi.newShaderResourceBindings();
    m_srb[i]->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
             &renderer.outputUBO()),
         QRhiShaderResourceBinding::uniformBuffer(
             2, QRhiShaderResourceBinding::FragmentStage, m_ubo, i * m_uboStride,
             sizeof(FaceParams)),
         QRhiShaderResourceBinding::sampledTexture(
             3, QRhiShaderResourceBinding::FragmentStage, &renderer.emptyTexture(),
             m_sampler)});
    m_srb[i]->create();
    m_srbSource[i] = &renderer.emptyTexture();
  }

  auto [vs, vsErr]
      = score::gfx::ShaderCache::get(renderer.state, composer_vs, QShader::VertexStage);
  auto [fs, fsErr]
      = score::gfx::ShaderCache::get(renderer.state, composer_fs, QShader::FragmentStage);
  if(!vs.isValid() || !fs.isValid())
  {
    qWarning() << "CubemapComposer: shader compilation failed" << vsErr << fsErr;
    return false;
  }

  m_pipeline = rhi.newGraphicsPipeline();
  m_pipeline->setName("CubemapComposer::pipeline");
  m_pipeline->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, fs}});
  m_pipeline->setVertexInputLayout({});
  m_pipeline->setShaderResourceBindings(m_srb[0]);
  m_pipeline->setRenderPassDescriptor(m_renderPass);
  if(!m_pipeline->create())
  {
    qWarning() << "CubemapComposer: pipeline creation failed";
    return false;
  }
  return true;
}

void CubemapComposer::release(score::gfx::RenderList& r)
{
  releasePipeline(&r);
  releaseCube();
  clearScene();
  m_failedSize = 0;
}

void CubemapComposer::runInitialPasses(
    score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
    QRhiResourceUpdateBatch*& res, score::gfx::Edge& edge)
{
  auto& rhi = *renderer.state.rhi;

  QRhiTexture* src[6]{};
  QSize srcSize[6];
  int largest = 0;
  for(int i = 0; i < 6; i++)
  {
    const auto& t = face(i);
    src[i] = static_cast<QRhiTexture*>(t.handle);
    if(src[i])
    {
      srcSize[i] = src[i]->pixelSize();
      largest = std::max({largest, srcSize[i].width(), srcSize[i].height()});
    }
  }

  int size = inputs.face_size.value > 0 ? inputs.face_size.value : largest;
  // No face and no size: nothing to make a cube of. The one made of the
  // faces there were stays, as its consumers are bound to it: it is drawn
  // black below, and is not the skybox of the scene any more.
  const bool empty = size <= 0;
  if(empty)
  {
    if(!m_cube)
      return;
    size = m_faceSize;
  }
  if(const int maxSz = rhi.resourceLimit(QRhi::TextureSizeMax); maxSz > 0)
    size = std::min(size, maxSz);
  size = std::min(size, 8192);

  const auto fmt = inputs.precision.value == CubemapPrecision::RGBA16F
                       ? QRhiTexture::RGBA16F
                       : QRhiTexture::RGBA8;
  // What failed is tried again with another size or format, not at every
  // frame. The scene has no skybox meanwhile: the cube it had is gone, or
  // was not drawn.
  if(size == m_failedSize && fmt == m_failedFormat)
    return;
  if(!m_cube || size != m_faceSize || fmt != m_format)
  {
    // The render pass descriptor belongs to the cube's targets: the pipeline
    // is rebuilt with them.
    releasePipeline(&renderer);
    if(!createCube(renderer, size, fmt))
    {
      m_failedSize = size;
      m_failedFormat = fmt;
      clearScene();
      return;
    }
  }
  if(!m_pipeline && !createPipeline(renderer))
  {
    releasePipeline(&renderer);
    m_failedSize = size;
    m_failedFormat = fmt;
    clearScene();
    return;
  }
  // What failed before may work now that something else was made
  m_failedSize = 0;
  if(!empty)
    publishScene();
  else if(m_lastPublishedHandle)
    clearScene();

  const int fit = (int)inputs.fit.value;
  if(!inputs.live.value)
  {
    bool same = m_drawn.fit == fit;
    for(int i = 0; same && i < 6; i++)
      same = m_drawn.faces[i] == src[i] && m_drawn.sizes[i] == srcSize[i];
    if(same)
      return;
  }

  const bool flipV = score::gfx::uploadReversesRows(rhi);
  for(int i = 0; i < 6; i++)
  {
    QRhiTexture* tex = src[i] ? src[i] : &renderer.emptyTexture();
    if(m_srbSource[i] != tex)
    {
      m_srb[i]->setBindings(
          {QRhiShaderResourceBinding::uniformBuffer(
               0,
               QRhiShaderResourceBinding::VertexStage
                   | QRhiShaderResourceBinding::FragmentStage,
               &renderer.outputUBO()),
           QRhiShaderResourceBinding::uniformBuffer(
               2, QRhiShaderResourceBinding::FragmentStage, m_ubo, i * m_uboStride,
               sizeof(FaceParams)),
           QRhiShaderResourceBinding::sampledTexture(
               3, QRhiShaderResourceBinding::FragmentStage, tex,
               tex->flags().testFlag(QRhiTexture::MipMapped) ? m_samplerMips
                                                             : m_sampler)});
      m_srb[i]->create();
      m_srbSource[i] = tex;
    }

    FaceParams fp{{1.f, 1.f, 0.f, 0.f}, {flipV ? 1 : 0, 0, 0, 0}};
    if(src[i] && srcSize[i].height() > 0 && fit != (int)CubemapFaceFit::Stretch)
    {
      // uv = (t - 0.5) * scale + 0.5. Crop keeps the centre square of the
      // source; Fit shows all of it, black around.
      const float a = float(srcSize[i].width()) / float(srcSize[i].height());
      const bool wide = a > 1.f;
      if(fit == (int)CubemapFaceFit::Crop)
      {
        fp.scale[0] = wide ? 1.f / a : 1.f;
        fp.scale[1] = wide ? 1.f : a;
      }
      else
      {
        fp.scale[0] = wide ? 1.f : 1.f / a;
        fp.scale[1] = wide ? a : 1.f;
        fp.flags[1] = 1;
      }
    }
    res->updateDynamicBuffer(m_ubo, i * m_uboStride, sizeof(FaceParams), &fp);
  }
  commands.resourceUpdate(res);
  res = rhi.nextResourceUpdateBatch();

  for(int i = 0; i < 6; i++)
  {
    commands.beginPass(m_faceRT[i], Qt::black, {1.0f, 0}, nullptr);
    if(src[i])
    {
      commands.setGraphicsPipeline(m_pipeline);
      commands.setViewport(QRhiViewport(0, 0, m_faceSize, m_faceSize));
      commands.setShaderResources(m_srb[i]);
      commands.draw(3);
    }
    commands.endPass();
  }
  score::gfx::generateMipsIfAny(*res, m_cube);

  m_drawn.fit = fit;
  for(int i = 0; i < 6; i++)
  {
    m_drawn.faces[i] = src[i];
    m_drawn.sizes[i] = srcSize[i];
  }
}

}
