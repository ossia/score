#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/SimpleRenderedISFNode.hpp>
#include <Gfx/Graph/ISFVisitors.hpp>

#include <set>
#include <utility>

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>

namespace score::gfx
{

static const constexpr auto blit_vs = R"_(#version 450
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
  // OpenGL only: QRhi::isYUpInFramebuffer(). The single-output path draws the
  // ISF pass straight into the destination; this copy must not turn the
  // intermediate attachment over on the way there. Direct3D and Metal put the
  // framebuffer origin where Vulkan does, so like Vulkan they need nothing
  // here: clipSpaceCorrMatrix already carries the whole difference.
  v_texcoord.y = 1. - v_texcoord.y;
#endif
}
)_";

static const constexpr auto blit_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D blitTexture;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(blitTexture, v_texcoord); }
)_";

// The copy of a colour output that also carries the node's depth OUTPUT into
// the consumer's depth attachment, so that a reader's `_depth` companion sees
// it. Depth is never filtered: blitDepth has a nearest sampler.
static const constexpr auto blit_depth_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D blitTexture;
layout(binding = 4) uniform sampler2D blitDepth;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  fragColor = texture(blitTexture, v_texcoord);
  gl_FragDepth = texture(blitDepth, v_texcoord).r;
}
)_";

// Same copy, for an output declared with LAYERS > 1. The attachment is then a
// QRhiTexture created with newTextureArray, i.e. a VK_IMAGE_VIEW_TYPE_2D_ARRAY
// view, and binding it to the sampler2D above is a descriptor-type violation:
// Vulkan reports VUID-vkCmdDraw-viewType-07752 and OpenGL renders black,
// because a sampler2D uniform cannot address a GL_TEXTURE_2D_ARRAY object.
// (R1 in the 2026-09 review.) The preview shows layer 0, which is what a 2D
// consumer of a layered producer can meaningfully be given.
static const constexpr auto blit_array_fs = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2DArray blitTexture;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(blitTexture, vec3(v_texcoord, 0.)); }
)_";

SimpleRenderedISFNode::SimpleRenderedISFNode(const ISFNode& node) noexcept
    : score::gfx::NodeRenderer{node}
    , n{const_cast<ISFNode&>(node)}
{
}

bool SimpleRenderedISFNode::renderPassUnchanged(const Edge& edge) const noexcept
{
  (void)edge;
  return n.descriptor().run_once && !m_hasMRT && m_runOnceFrames >= 3;
}

void SimpleRenderedISFNode::followRunOnceInputs(const RenderList& renderer)
{
  uint64_t seen = 0xcbf29ce484222325ull;
  const auto mix = [&seen](uint64_t v) { seen = (seen ^ v) * 0x100000001b3ull; };
  const auto mixBuffer = [&](const auto& b) {
    if(!b.from_port || !b.buffer)
      return;
    mix(uint64_t(reinterpret_cast<uintptr_t>(b.buffer)));
    mix(uint64_t(b.offset));
    mix(uint64_t(b.size));
    mix(RenderList::bufferContentVersion(b.buffer));
  };
  // What the shader may write itself would start it again.
  for(const auto& ssbo : m_storage.ssbos)
    if(ssbo.access == "read_only")
      mixBuffer(ssbo);
  for(const auto& ubo : m_storage.ubos)
    mixBuffer(ubo);
  mix(inputPictureVersions(renderer));
  if(seen != m_runOnceBuffers)
  {
    m_runOnceBuffers = seen;
    m_runOnceFrames = 0;
  }
}

void SimpleRenderedISFNode::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  // Another texture, not the same one the render list hands again in every
  // frame to an input that takes its source's texture as it is.
  if(m_runOnceInputs.changed(input, tex, depthTex))
    m_runOnceFrames = 0;
  int sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    if(p->type == Types::Image)
    {
      sampler_idx++;
      // Skip the depth sampler that follows ports with SamplableDepth
      if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
        sampler_idx++;
    }
  }

  if(sampler_idx < (int)m_inputSamplers.size())
  {
    auto& sampl = m_inputSamplers[sampler_idx];
    if(score::gfx::retargetSampler(sampl, tex))
    {
      for(auto& [e, pass] : m_passes)
        if(pass.p.srb)
          score::gfx::replaceTexture(*pass.p.srb, sampl.sampler, tex);
    }

    // Update the depth sampler if the port has SamplableDepth
    if(depthTex
       && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
       && sampler_idx + 1 < (int)m_inputSamplers.size())
    {
      auto& depthSampl = m_inputSamplers[sampler_idx + 1];
      if(depthSampl.texture != depthTex)
      {
        depthSampl.texture = depthTex;
        for(auto& [e, pass] : m_passes)
          if(pass.p.srb)
            score::gfx::replaceTexture(*pass.p.srb, depthSampl.sampler, depthTex);
      }
    }
  }
}

void SimpleRenderedISFNode::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  score::gfx::updateInputSamplerFilter(m_inputSamplers, node, input, spec);
}

QRhiTexture* SimpleRenderedISFNode::textureForOutput(const Port& output)
{
  if(!m_hasMRT)
    return nullptr;

  const auto& outputs = n.descriptor().outputs;
  const int index = outputDeclarationIndex(n.descriptor(), n, output);
  if(index < 0)
    return nullptr;

  if(outputs[index].type == "depth")
    return m_mrtRenderTarget.depthTexture;

  // Color output: index 0 = primary texture, 1+ = additional
  int colorIdx = 0;
  for(int j = 0; j < index; j++)
    if(outputs[j].type != "depth")
      colorIdx++;

  if(colorIdx == 0)
    return m_mrtRenderTarget.texture;
  if(colorIdx - 1 < (int)m_mrtRenderTarget.additionalColorTextures.size())
    return m_mrtRenderTarget.additionalColorTextures[colorIdx - 1];
  return nullptr;
}

std::vector<Sampler> SimpleRenderedISFNode::allSamplers() const noexcept
{
  // Input ports and audio textures, in the order the shader declares them
  std::vector<Sampler> images;
  images.reserve(m_inputSamplers.size());
  for(int i = 0; i < (int)m_inputSamplers.size(); i++)
    if(!ossia::contains(m_storageImageSamplers, i))
      images.push_back(m_inputSamplers[i]);

  return samplersInInputOrder<Sampler>(n.descriptor(), images, m_audioSamplers);
}

void SimpleRenderedISFNode::initPass(
    const TextureRenderTarget& renderTarget, RenderList& renderer, Edge& edge,
    QRhiResourceUpdateBatch& res)
{
  auto& model_passes = n.descriptor().passes;
  SCORE_ASSERT(model_passes.size() == 1);

  QRhi& rhi = *renderer.state.rhi;

  QRhiBuffer* pubo{};
  pubo = rhi.newBuffer(
      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  pubo->setName("SimpleRenderedISFNode::initPass::pubo");
  pubo->create();

  // Allocate the storage resources (SSBOs and images) declared in the shader,
  // reusing the caller's `res` batch. A fresh rhi.nextResourceUpdateBatch() here
  // would leak a pool slot per addOutputPass call -- QRhi does not reclaim an
  // unreleased batch -- and the 64-slot pool empties after roughly 60 resize
  // cycles under X11 async resize, where each tick rebuilds the RenderList with
  // no intervening frame.
  ensureStorageResources(
      rhi, res, renderer, n.descriptor(), m_storage, renderer.state.renderSize,
      [this](const GraphicsStorageImage& e, QSize base) {
        isf::pass size;
        size.width_expression = e.width_expression;
        size.height_expression = e.height_expression;
        return n.computeTextureSize(size, base, m_inputSamplers);
      });
  bindUpstreamBuffers(renderer, n.input, m_storage);

  auto extraRhiBindings = buildExtraBindings(m_storage);

  // Compute effective pipeline state: global default + per-pass override.
  auto eff_state = mergeState(
      n.descriptor().default_state, model_passes[0].override_state);

  // Create the main pass
  try
  {
    auto [v, s] = score::gfx::makeShaders(
        renderer.state, n.m_vertexS, n.m_fragmentS, n.descriptor().multiview_count);
    const auto blends
        = outputBlends(n.descriptor(), renderTarget.colorAttachmentCount());
    auto pip = score::gfx::buildPipelineWithState(
        renderer, *m_mesh, v, s, renderTarget, pubo, m_materialUBO, allSamplers(),
        std::span<QRhiShaderResourceBinding>(
            extraRhiBindings.data(), (std::size_t)extraRhiBindings.size()),
        eff_state,
        n.descriptor().multiview_count, false, m_firstSamplerBinding,
        {blends.data(), (std::size_t)blends.size()});
    if(pip.pipeline)
    {
      m_passes.emplace_back(&edge, Pass{renderTarget, pip, pubo});
    }
    else
    {
      delete pubo;
    }
  }
  catch(...)
  {
    delete pubo;
  }
}

void SimpleRenderedISFNode::initMRTPass(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  const auto& outputs = n.descriptor().outputs;
  // Honour OUTPUTS.WIDTH / HEIGHT when declared, otherwise the renderer's
  // render size. First explicit pair wins and every attachment of the shared
  // pass takes it, which is what the RAW_RASTER twin does
  // (RenderedRawRasterPipelineNode::initMRTPass).
  m_declaredOutputSize = declaredOutputSize(renderer);
  const QSize sz = m_declaredOutputSize.isValid() ? m_declaredOutputSize
                                                  : renderer.state.renderSize;

  // Detect layered / multiview rendering needs.
  int maxLayers = 1;
  for(const auto& out : outputs)
    if(out.layers > maxLayers)
      maxLayers = out.layers;
  const int mvCount = n.descriptor().multiview_count;
  const bool wantMultiview
      = mvCount >= 2 && renderer.state.caps.multiview
        && !viewIndexNeedsPassIndexFallback(
            renderer.state.api, renderer.state.version, mvCount);
  if(wantMultiview && mvCount > maxLayers)
    maxLayers = mvCount;

  // Per-OUTPUT sample count: MSAA must be uniform across every colour attachment
  // of a render pass, so take the highest SAMPLES any OUTPUT requests, or the
  // renderer's count when no OUTPUT declares one. Clamped
  // later against QRhi::supportedSampleCounts() in createRenderTarget.
  //
  // The textures allocated below stay SINGLE-SAMPLE: they are the resolve
  // targets. createRenderTarget(mrtSamples) allocates multi-sample colour
  // renderbuffers internally and wires each texture as its resolve destination,
  // which Vulkan requires to be single-sample. Downstream shaders sample the
  // already-resolved textures.
  int mrtSamples = 0;
  for(const auto& out : outputs)
    mrtSamples = std::max(mrtSamples, out.samples);
  if(mrtSamples <= 0)
    mrtSamples = std::max(renderer.samples(), 1);

  // Create color and depth textures based on OUTPUTS declarations
  std::vector<QRhiTexture*> colorTextures;
  QRhiTexture* depthTex = nullptr;

  for(const auto& out : outputs)
  {
    if(out.type == "depth")
    {
      auto depthFmt = parseOutputFormat(out.format, QRhiTexture::D32F);
      QRhiTexture::Flags dflags = QRhiTexture::RenderTarget;
      if(maxLayers > 1)
      {
        dflags |= QRhiTexture::TextureArray;
        depthTex = rhi.newTextureArray(depthFmt, maxLayers, sz, 1, dflags);
      }
      else
      {
        depthTex = rhi.newTexture(depthFmt, sz, 1, dflags);
      }
      depthTex->setName(("SimpleRenderedISFNode::MRT::depth::" + out.name).c_str());
      SCORE_ASSERT(depthTex->create());
    }
    else
    {
      auto fmt = parseOutputFormat(out.format, QRhiTexture::RGBA8);
      // UsedAsTransferSource like createRenderTarget's outputs: a self-feedback
      // grab or a consumer copies the output (validation error on Vulkan
      // otherwise).
      QRhiTexture::Flags flags = QRhiTexture::RenderTarget | QRhiTexture::UsedWithLoadStore
                                 | QRhiTexture::UsedAsTransferSource;
      const int layers = std::max({1, out.layers, (wantMultiview ? mvCount : 1)});
      QRhiTexture* tex = nullptr;
      if(layers > 1)
      {
        flags |= QRhiTexture::TextureArray;
        tex = rhi.newTextureArray(fmt, layers, sz, 1, flags);
      }
      else
      {
        tex = rhi.newTexture(fmt, sz, 1, flags);
      }
      tex->setName(("SimpleRenderedISFNode::MRT::color::" + out.name).c_str());
      SCORE_ASSERT(tex->create());
      colorTextures.push_back(tex);
    }
  }

  // Depth-only shader: the only output is depth.
  if(colorTextures.empty() && depthTex)
  {
    // Build the RT AROUND the node-owned depth texture, which may be a
    // TextureArray when maxLayers > 1. Letting createDepthOnlyRenderTarget
    // allocate its own would leave textureForOutput() naming a texture nothing
    // renders into.
    m_mrtRenderTarget = createDepthOnlyRenderTarget(
        renderer.state, depthTex, mrtSamples, /*samplableDepth=*/true);
  }
  else if(wantMultiview && !colorTextures.empty())
  {
    // Attach ALL color textures so attachments == pipeline blend targets.
    m_mrtRenderTarget = createMultiViewRenderTarget(
        renderer.state,
        std::span<QRhiTexture* const>{colorTextures.data(), colorTextures.size()},
        mvCount, depthTex, mrtSamples);
  }
  else if(maxLayers > 1 && !colorTextures.empty())
  {
    // One target per pass, on its LAYER (0 by default).
    // Attach ALL color textures so attachments == pipeline blend targets.
    const auto layerTarget = [&](std::size_t pass) {
      const auto& passes = n.descriptor().passes;
      const int layer = isf::passes_draw_layers(n.descriptor())
                            ? std::max(passes[pass].layer, 0)
                            : 0;
      return createLayeredRenderTarget(
          renderer.state,
          std::span<QRhiTexture* const>{colorTextures.data(), colorTextures.size()},
          layer, depthTex, mrtSamples);
    };
    m_mrtRenderTarget = layerTarget(0);
    for(std::size_t i = 1; i < n.descriptor().passes.size(); i++)
      m_layerTargets.push_back(layerTarget(i));
  }
  else if(!colorTextures.empty())
  {
    m_mrtRenderTarget = createRenderTarget(
        renderer.state,
        std::span<QRhiTexture* const>{colorTextures.data(), colorTextures.size()},
        depthTex,
        mrtSamples);
  }
  else
  {
    return;
  }

  // Allocate the shader-declared storage resources (SSBOs and images) and borrow
  // any upstream buffers BEFORE building the extra bindings, exactly as the
  // non-MRT initPass does. buildExtraBindings only emits an SRB entry for a
  // storage resource whose GPU buffer or texture is already allocated, and on
  // Vulkan the SRB is the pipeline layout, so a missing binding makes
  // vkCreateGraphicsPipelines reject the pipeline the codegen declared.
  // ensureStorageResources is idempotent, so this runs once when the shared MRT
  // target is first built.
  ensureStorageResources(
      rhi, res, renderer, n.descriptor(), m_storage, renderer.state.renderSize,
      [this](const GraphicsStorageImage& e, QSize base) {
        isf::pass size;
        size.width_expression = e.width_expression;
        size.height_expression = e.height_expression;
        return n.computeTextureSize(size, base, m_inputSamplers);
      });
  bindUpstreamBuffers(renderer, n.input, m_storage);

  auto extraRhiBindings = buildExtraBindings(m_storage);

  const auto& passes = n.descriptor().passes;
  // The pass on the MRT target, then those on the other layers.
  for(int i = 0; i < 1 + (int)m_layerTargets.size(); i++)
  {
    const auto& target = i == 0 ? m_mrtRenderTarget : m_layerTargets[i - 1];
    if(!target.renderTarget)
      continue;

    QRhiBuffer* pubo = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
    pubo->setName("SimpleRenderedISFNode::initMRTPass::pubo");
    pubo->create();

    auto eff_state = mergeState(
        n.descriptor().default_state,
        passes.empty() ? isf::pipeline_state{} : passes[i].override_state);

    try
    {
      auto [v, s] = score::gfx::makeShaders(
          renderer.state, n.m_vertexS, n.m_fragmentS, n.descriptor().multiview_count);
      const auto blends
          = outputBlends(n.descriptor(), m_mrtRenderTarget.colorAttachmentCount(), true);
      auto pip = score::gfx::buildPipelineWithState(
          renderer, *m_mesh, v, s, target, pubo, m_materialUBO, allSamplers(),
          std::span<QRhiShaderResourceBinding>(
              extraRhiBindings.data(), (std::size_t)extraRhiBindings.size()),
          eff_state,
          wantMultiview ? mvCount : 0, false, m_firstSamplerBinding,
          {blends.data(), (std::size_t)blends.size()});
      if(pip.pipeline)
      {
        // Use nullptr edge — MRT passes are shared across all output edges
        m_passes.emplace_back(nullptr, Pass{target, pip, pubo});
        m_mrtPassIndices.push_back(i);
      }
      else
      {
        delete pubo;
      }
    }
    catch(...)
    {
      delete pubo;
    }
  }
}

void SimpleRenderedISFNode::releaseMRTTarget()
{
  for(auto& t : m_layerTargets)
  {
    // Their textures are m_mrtRenderTarget's.
    if(t.renderPass)
      t.renderPass->deleteLater();
    if(t.renderTarget)
      t.renderTarget->deleteLater();
  }
  m_layerTargets.clear();
  m_mrtPassIndices.clear();
  m_mrtRenderTarget.release();
}

QSize SimpleRenderedISFNode::declaredOutputSize(const RenderList& renderer) const
{
  // `$` expressions are evaluated like pass sizes, against the inputs
  // (shader board F13: they were skipped, and only a literal pair counted).
  for(const auto& out : n.descriptor().outputs)
  {
    isf::pass size;
    size.width_expression = !out.width_expression.empty() ? out.width_expression
                            : out.width > 0              ? std::to_string(out.width)
                                                         : std::string{};
    size.height_expression = !out.height_expression.empty() ? out.height_expression
                             : out.height > 0              ? std::to_string(out.height)
                                                           : std::string{};
    if(size.width_expression.empty() || size.height_expression.empty())
      continue;
    // $WIDTH / $HEIGHT are the render size's.
    const QSize sz
        = n.computeTextureSize(size, renderer.state.renderSize, m_inputSamplers);
    if(sz.width() > 0 && sz.height() > 0)
      return sz;
  }
  return {};
}

void SimpleRenderedISFNode::initMRTBlitPass(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge)
{
  QRhiTexture* srcTex = textureForOutput(*edge.source);
  if(!srcTex)
    return;

  auto rt = renderer.renderTargetForOutput(edge);
  if(!rt.renderTarget)
    return;

  // Pick the blit shader by the texture KIND, not by assuming 2D: a LAYERS > 1
  // output is a texture array and needs a sampler2DArray descriptor.
  const bool isArray = srcTex->flags().testFlag(QRhiTexture::TextureArray);

  // A colour output's copy carries the depth OUTPUT along, when the shader
  // writes it on every backend (it declares DEPTH_TEST and DEPTH_WRITE) and
  // the consumer has a depth attachment. A layered depth OUTPUT is not
  // carried: the copy shows layer 0 of the colour only.
  const auto mrtState = mergeState(
      n.descriptor().default_state,
      n.descriptor().passes.empty() ? isf::pipeline_state{}
                                    : n.descriptor().passes[0].override_state);
  QRhiTexture* depthTex = m_mrtRenderTarget.depthTexture;
  const bool copyDepth
      = srcTex != depthTex && depthTex && !isArray
        && !depthTex->flags().testFlag(QRhiTexture::TextureArray)
        && depthTex->sampleCount() <= 1 && declaresDepthWrite(mrtState)
        && (rt.depthTexture || rt.depthRenderBuffer || rt.msDepthTexture);

  auto [vertexS, fragmentS] = score::gfx::makeShaders(
      renderer.state, blit_vs,
      isArray ? blit_array_fs : copyDepth ? blit_depth_fs : blit_fs);

  QRhiSampler* sampler = renderer.state.rhi->newSampler(
      QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  sampler->setName("SimpleRenderedISFNode::MRT::blitSampler");
  sampler->create();
  m_blitSamplersByEdge[&edge] = sampler;

  QRhiGraphicsPipeline::TargetBlend blend = copyBlendFor(
      n.descriptor(), colorOutputDeclaration(n.descriptor(), n, *edge.source));
  if(rt.texture && !formatSupportsBlending(rt.texture->format()))
    blend = {};
  Pipeline pip;
  if(copyDepth)
  {
    if(!m_depthCopySampler)
    {
      m_depthCopySampler = renderer.state.rhi->newSampler(
          QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
      m_depthCopySampler->setName("SimpleRenderedISFNode::MRT::depthCopySampler");
      m_depthCopySampler->create();
    }
    pip = score::gfx::buildPipelineWithState(
        renderer, *m_mesh, vertexS, fragmentS, rt, nullptr, nullptr,
        std::array<Sampler, 2>{
            Sampler{sampler, srcTex}, Sampler{m_depthCopySampler, depthTex}},
        {}, depthCopyState(mrtState), 0, false, 3, {&blend, 1});
  }
  else
  {
    pip = score::gfx::buildPipeline(
        renderer, *m_mesh, vertexS, fragmentS, rt, nullptr, nullptr,
        std::array<Sampler, 1>{Sampler{sampler, srcTex}}, blend);
  }

  if(pip.pipeline)
  {
    m_passes.emplace_back(&edge, Pass{rt, pip, nullptr});
  }
  else
  {
    m_blitSamplersByEdge.erase(&edge);
    delete sampler;
  }
}

void SimpleRenderedISFNode::initMRTBlitPasses(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  // For each output port, create a blit pass for each downstream edge
  for(auto* output_port : n.output)
  {
    for(Edge* edge : output_port->edges)
    {
      initMRTBlitPass(renderer, res, *edge);
    }
  }
}

void SimpleRenderedISFNode::initState(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;

  // Create the mesh
  {
    m_mesh = this->n.descriptor().default_vertex_shader ? &renderer.defaultTriangle()
                                                        : &renderer.defaultQuad();

    if(m_meshBuffer.buffers.empty())
    {
      m_meshBuffer = renderer.initMeshBuffer(*m_mesh, res);
      SCORE_ASSERT(!m_meshBuffer.buffers.empty());
    }
  }

  // Create the material UBO and upload initial data
  m_materialSize = n.m_materialSize;
  if(m_materialSize > 0)
  {
    m_materialUBO
        = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, m_materialSize);
    m_materialUBO->setName("SimpleRenderedISFNode::init::m_materialUBO");
    SCORE_ASSERT(m_materialUBO->create());
    if(n.m_material_data)
      res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, n.m_material_data.get());
  }

  // Create the samplers
  SCORE_ASSERT(m_passes.empty());
  SCORE_ASSERT(m_inputSamplers.empty());
  SCORE_ASSERT(m_audioSamplers.empty());

  m_inputSamplers = initInputSamplers(this->n, renderer, n.input, &n.descriptor());
  m_storageImageSamplers = storageImageInputSamplers(n.descriptor(), n.input);
  warnStorageImageUnits(
      *renderer.state.rhi, "ISF", {&n.m_vertexS, &n.m_fragmentS});

  m_audioSamplers = initAudioTextures(renderer, n.m_audio_textures);

  // Pass-target samplers.
  //
  // The GLSL generator emits one `uniform sampler2D <target>` per distinct
  // pass target, for EVERY renderer. initInputSamplers walks input PORTS only,
  // so nothing on this path creates them, and two things break at once:
  //
  //   1. If the shader actually samples a target, the SPIR-V references a
  //      descriptor the pipeline layout never declared. Vulkan validation
  //      flags VUID-VkGraphicsPipelineCreateInfo-layout-07988 at pipeline
  //      creation and VUID-vkCmdDraw-None-08114 on the draw, and the process
  //      SEGVs inside the validation layer -- a shader takes the app down
  //      instead of failing to load.
  //   2. firstStorageBinding below counts only input + audio samplers, so any
  //      storage resource is ALSO bound one slot short per pass target.
  //
  // Deleting the declarations instead is not an option: shaders reference a
  // target in GLSL whose use the optimiser then strips from the SPIR-V, so
  // they need the declaration to compile but no descriptor at runtime.
  //
  // A single non-persistent pass has no defined contents to sample -- no
  // earlier pass, no frame history -- so bind the empty texture. That keeps
  // the pipeline valid and the result deterministic instead of undefined.
  {
    std::set<std::string> output_names;
    for(const auto& out : n.descriptor().outputs)
      output_names.insert(out.name);
    std::set<std::string> emitted;
    for(const std::string& target : n.descriptor().pass_targets)
    {
      if(output_names.count(target))
        continue;
      if(!emitted.insert(target).second)
        continue;
      auto* sampler = rhi.newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
      sampler->setName("SimpleRenderedISFNode::pass_target_sampler");
      SCORE_ASSERT(sampler->create());
      m_inputSamplers.push_back(
          {sampler, &renderer.emptyTexture(), &renderer.emptyTexture()});
    }
  }

  // Collect graphics-visible storage buffers and images declared in the
  // shader (storage_input with visibility=fragment/vertex/both, or
  // csf_image_input with non-compute visibility). The storage images take
  // the bindings from 3, the samplers follow, then the other storage
  // resources, as isf.cpp emits them.
  {
    m_firstSamplerBinding = 3 + graphicsStorageImageBindingCount(n.descriptor());
    const int firstStorageBinding = m_firstSamplerBinding + (int)allSamplers().size();
    m_firstStorageBinding = firstStorageBinding;
    collectGraphicsStorageResources(
        n.descriptor(), firstStorageBinding, m_storage, 0, 3);
  }

  // Count outputs to determine if we need MRT
  {
    const auto& outputs = n.descriptor().outputs;
    int colorCount = 0;
    bool hasDepth = false;
    bool hasLayered = false;
    for(const auto& out : outputs)
    {
      if(out.type == "depth")
        hasDepth = true;
      else
        colorCount++;
      if(out.layers > 1)
        hasLayered = true;
    }
    // MRT is needed for multiple color attachments, depth output, or layered
    // output (TextureArray). Multiview also requires the MRT path.
    m_hasMRT = colorCount > 1 || hasDepth || hasLayered
               || n.descriptor().multiview_count >= 2;
  }

  m_initialized = true;
}

void SimpleRenderedISFNode::addOutputPass(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(m_hasMRT)
  {
    // Create the shared MRT internal render target on first output edge.
    //
    // The existence test is the RT's own operator bool (texture OR
    // dummyColorTexture OR depthTexture), NOT `texture == nullptr`. A
    // depth-only shader goes through createDepthOnlyRenderTarget, which leaves
    // `texture` null forever, so testing `texture` would re-run initMRTPass
    // once per output edge: the second edge orphans the first depth texture
    // and render target (Vulkan reports them as unreleased at teardown, and
    // VMA aborts on it), runInitialPasses keeps drawing into m_passes[0] --
    // the FIRST allocation -- and textureForOutput hands consumers the SECOND,
    // which nothing rendered into: a black readback from a depth-only source
    // the moment it feeds more than one edge.
    if(!m_mrtRenderTarget)
    {
      initMRTPass(renderer, res);
    }

    // Create the blit pass for this single edge
    initMRTBlitPass(renderer, res, edge);
  }
  else
  {
    auto rt = renderer.renderTargetForOutput(edge);
    if(rt.renderTarget)
    {
      initPass(rt, renderer, edge, res);
    }
  }
}

void SimpleRenderedISFNode::removeOutputPass(RenderList& renderer, Edge& edge)
{
  // Find and erase the pass for this edge
  auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
  if(it != m_passes.end())
  {
    it->second.p.release();
    if(it->second.processUBO)
      it->second.processUBO->deleteLater();
    m_passes.erase(it);
  }

  if(m_hasMRT)
  {
    // Release the blit sampler for this edge
    auto sit = m_blitSamplersByEdge.find(&edge);
    if(sit != m_blitSamplersByEdge.end())
    {
      delete sit->second;
      m_blitSamplersByEdge.erase(sit);
    }

    // If no more blit passes remain (only the shared MRT pass with nullptr edge),
    // release MRT resources
    bool hasBlitPasses = false;
    for(auto& [e, pass] : m_passes)
    {
      if(e != nullptr)
      {
        hasBlitPasses = true;
        break;
      }
    }
    if(!hasBlitPasses)
    {
      // Only the shared MRT passes are left
      for(auto& [e, pass] : m_passes)
      {
        pass.p.release();
        if(pass.processUBO)
          pass.processUBO->deleteLater();
      }
      m_passes.clear();
      releaseMRTTarget();
    }
  }
}

bool SimpleRenderedISFNode::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(m_passes, [&](const auto& p) { return p.first == &edge; })
         != m_passes.end();
}

void SimpleRenderedISFNode::releaseState(RenderList& r)
{
  if(!m_initialized)
    return;

  // "RUN_ONCE": what is built next has not been drawn into.
  m_runOnceFrames = 0;
  m_runOnceInputs.clear();
  m_runOnceMaterialIndex = -1;
  m_runOnceBuffers = 0;

  // Release all remaining passes
  {
    for(auto& texture : n.m_audio_textures)
    {
      auto it = texture.samplers.find(&r);
      if(it != texture.samplers.end())
      {
        if(auto tex = it->second.texture)
        {
          if(tex != &r.emptyTexture())
            tex->deleteLater();
        }
      }
    }

    for(auto& [edge, pass] : m_passes)
    {
      pass.p.release();

      if(pass.processUBO)
      {
        pass.processUBO->deleteLater();
      }
    }

    m_passes.clear();
  }

  for(auto sampler : m_inputSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  m_inputSamplers.clear();
  for(auto sampler : m_audioSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  m_audioSamplers.clear();
  for(auto& [edge, sampler] : m_blitSamplersByEdge)
  {
    delete sampler;
  }
  m_blitSamplersByEdge.clear();
  delete m_depthCopySampler;
  m_depthCopySampler = nullptr;

  delete m_materialUBO;
  m_materialUBO = nullptr;

  m_meshBuffer = {}; // Freed in RenderList

  // Release MRT render target (textures are owned by us)
  if(m_hasMRT)
  {
    releaseMRTTarget();
    m_hasMRT = false;
  }

  // Release storage resources (owned SSBOs + storage images).
  m_storage.release(r);
  m_lastMRTRenderFrame = -1;
  m_lastStorageDrawFrame = -1;

  m_initialized = false;
}

void SimpleRenderedISFNode::addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(edge.sink->type == Types::Image)
  {
    // Find upstream texture
    if(auto it = edge.source->node->renderedNodes.find(&renderer);
       it != edge.source->node->renderedNodes.end())
    {
      if(auto* tex = it->second->textureForOutput(*edge.source))
      {
        auto rt = renderer.renderTargetForInputPort(*edge.sink);
        updateInputTexture(*edge.sink, tex, rt.depthTexture);
      }
    }
  }
}

void SimpleRenderedISFNode::removeInputEdge(RenderList& renderer, Edge& edge)
{
  if(edge.sink->type == Types::Image)
  {
    // Ports declared with DEPTH: true have a second sampler binding for the
    // `_depth` companion. When the cable is removed, the upstream renderer
    // is often released immediately after — so the depth sampler's cached
    // QRhiTexture* becomes a dangling pointer. Pass an empty-texture
    // placeholder for the depth side too so the SRB never holds a freed
    // VkImageView. Without this, vkUpdateDescriptorSets / end-of-frame
    // pipeline barrier both crash on the stale handle.
    const bool hasDepthCompanion
        = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    QRhiTexture* depthFallback
        = hasDepthCompanion ? &renderer.emptyTexture() : nullptr;
    updateInputTexture(*edge.sink, &renderer.emptyTextureFor(*edge.sink), depthFallback);
  }
}

void SimpleRenderedISFNode::init(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);

  for(auto* out_port : n.output)
    for(auto* edge : out_port->edges)
      addOutputPass(renderer, *edge, res);
}

void SimpleRenderedISFNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  // (Once per frame, whatever the number of edges.)
  if(n.descriptor().run_once && m_runOnceFrame != renderer.frame)
  {
    m_runOnceFrame = renderer.frame;
    if(n.hasMaterialChanged(m_runOnceMaterialIndex))
      m_runOnceFrames = 0;
    else if(m_runOnceFrames < 3)
      m_runOnceFrames++;
    if(m_runOnceFrames < 3)
      m_runOnceRuns++;
  }
  n.standardUBO.passIndex = 0;
  advanceFrameIndex(n.standardUBO.frameIndex, m_frameIndexFrame, renderer.frame);
  std::copy_n(renderer.currentDate, 4, n.standardUBO.date);
  auto sz = renderer.renderSize(edge);
  n.standardUBO.renderSize[0] = sz.width();
  n.standardUBO.renderSize[1] = sz.height();

  // Update audio textures
  if(!n.m_audio_textures.empty() && !m_audioTex)
  {
    m_audioTex.emplace();
  }

  bool audioChanged = false;
  std::size_t audio_idx = 0;
  for(auto& audio : n.m_audio_textures)
  {
    if(std::optional<Sampler> sampl
       = m_audioTex->updateAudioTexture(audio, renderer, n.m_material_data.get(), res))
    {
      // Texture changed -> material changed
      audioChanged = true;

      auto& rhiSampler = (*sampl).sampler;
      auto& tex = (*sampl).texture;
      // Keep m_audioSamplers[i].texture in sync with the live GPU texture so
      // any later pipeline rebuild (e.g. rt_changed path in RenderList::render
      // triggering removeOutputPass + addOutputPass) uses the live binding
      // instead of the placeholder empty texture.
      if(audio_idx < m_audioSamplers.size())
        m_audioSamplers[audio_idx].texture = tex;

      for(auto& [e, pass] : m_passes)
      {
        score::gfx::replaceTexture(
            *pass.p.srb, rhiSampler, tex ? tex : &renderer.emptyTexture());
      }
    }
    ++audio_idx;
  }

  // OUTPUTS.WIDTH / HEIGHT may read inputs: the MRT target follows them.
  if(m_hasMRT && m_mrtRenderTarget && m_declaredOutputSize.isValid()
     && declaredOutputSize(renderer) != m_declaredOutputSize)
  {
    for(auto& [e, pass] : m_passes)
    {
      pass.p.release();
      if(pass.processUBO)
        pass.processUBO->deleteLater();
    }
    m_passes.clear();
    for(auto& [e, sampler] : m_blitSamplersByEdge)
      delete sampler;
    m_blitSamplersByEdge.clear();
    releaseMRTTarget();
    initMRTPass(renderer, res);
    initMRTBlitPasses(renderer, res);
  }

  // Update material
  if(m_materialUBO && m_materialSize > 0 && (materialChanged || audioChanged))
  {
    char* data = n.m_material_data.get();
    res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, data);
  }
  materialChanged = false;

  // Reset event ports now that the UBO has captured their pulse value.
  // If anything fired, force next frame's upload so the reset-to-zero
  // propagates out through the normally-gated upload path.
  if(n.resetEventPortsAfterFrame())
    materialChanged = true;

  // Re-bind upstream buffers (UBOs / read-only SSBOs sourced from upstream
  // ports). Cables can be added or replaced after init, so this must run
  // every frame. We pass each pass's SRB so that buffer swaps patch the
  // descriptor set in place; without this, uniform_input cables connected
  // post-init never reach the shader and the placeholder UBO stays bound
  // (zero-filled → degenerate matrices on the GPU).
  resizeCountedStorage(*renderer.state.rhi, res, n.input, n.descriptor(), m_storage);
  for(auto& [e, pass] : m_passes)
  {
    bindUpstreamBuffers(renderer, n.input, m_storage, pass.p.srb);
  }
  if(n.descriptor().run_once)
    followRunOnceInputs(renderer);

  // Update all the process UBOs
  std::size_t mrtPass = 0;
  for(auto& [e, pass] : m_passes)
  {
    n.standardUBO.passIndex = 0;
    if(!e && mrtPass < m_mrtPassIndices.size())
      n.standardUBO.passIndex = m_mrtPassIndices[mrtPass++];
    if(pass.processUBO)
      res.updateDynamicBuffer(
          pass.processUBO, 0, sizeof(ProcessUBO), &this->n.standardUBO);
  }
  n.standardUBO.passIndex = 0;
}

void SimpleRenderedISFNode::release(RenderList& r)
{
  releaseState(r);
}

void SimpleRenderedISFNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
    Edge& edge)
{
  if(!m_hasMRT || m_passes.empty())
    return;

  // Only render once per frame even if multiple downstream nodes trigger us.
  // update() runs once per sink, so the guard is keyed on the frame counter.
  if(m_lastMRTRenderFrame == renderer.frame)
    return;
  m_lastMRTRenderFrame = renderer.frame;

  // MRT: render into our internal multi-attachment render target, or one
  // layer of it after the other
  for(auto& [e, pass] : m_passes)
  {
    if(e)
      continue;

    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);

    // The depth clear has to follow the shader's DECLARED compare. A fixed 0.0
    // is the reverse-Z far plane and admits nothing under `less`, so under it a
    // DEPTH_COMPARE: less shader has every fragment fail the depth test.
    cb.beginPass(
        pass.renderTarget.renderTarget, Qt::transparent,
        {depthClearForState(n.descriptor().default_state), 0}, updateBatch);
    updateBatch = nullptr;

    cb.setGraphicsPipeline(pass.p.pipeline);
    cb.setShaderResources(pass.p.srb);

    auto* tex = pass.renderTarget.texture ? pass.renderTarget.texture
                : pass.renderTarget.depthTexture;
    if(tex)
    {
      cb.setViewport(QRhiViewport(
          0, 0, tex->pixelSize().width(), tex->pixelSize().height()));
    }

    drawMeshWithOptionalIndirect(*m_mesh, this->m_meshBuffer, cb);

    cb.endPass();
  }

  // Persistent SSBO ping-pong: swap current and previous for next frame.
  swapPersistentSSBOsState(m_storage);
  for(auto& [e, pass] : m_passes)
    if(!e && pass.p.srb)
      reapplyStorageBindings(m_storage, *pass.p.srb);
}

QRhiGraphicsPipeline::CompareOp
SimpleRenderedISFNode::depthCompare() const noexcept
{
  // The pipeline is built from pass 0's merged state, so the sink must be
  // cleared for that compare, not for the descriptor default.
  const auto& passes = n.descriptor().passes;
  const auto state = mergeState(
      n.descriptor().default_state,
      passes.empty() ? isf::pipeline_state{} : passes[0].override_state);
  return state.depth_compare ? toCompareOp(*state.depth_compare)
                             : QRhiGraphicsPipeline::Greater;
}

bool SimpleRenderedISFNode::followsRenderSize() const noexcept
{
  // The storage images are allocated at the render size. The MRT target needs
  // no re-init: it goes with the last of the output passes.
  return ossia::any_of(m_storage.images, [](const auto& img) { return img.owned; });
}

void SimpleRenderedISFNode::swapPersistentStorage(const RenderList& renderer)
{
  if(m_lastStorageDrawFrame == renderer.frame)
    return;
  // Nothing to exchange before the first draw.
  if(std::exchange(m_lastStorageDrawFrame, renderer.frame) < 0)
    return;
  swapPersistentSSBOsState(m_storage);
  // Every edge's SRB: patching only this edge's would leave the others
  // reading the stale half.
  for(auto& [e, p] : m_passes)
    if(p.p.srb)
      reapplyStorageBindings(m_storage, *p.p.srb);
}

void SimpleRenderedISFNode::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge)
{
  // MRT nodes render to their internal target in runInitialPasses,
  // then blit the appropriate texture here.
  if(m_hasMRT)
  {
    // Find which output port this edge comes from, and get the texture
    QRhiTexture* srcTex = textureForOutput(*edge.source);
    if(!srcTex)
      return;

    // Find the blit pass for this edge
    auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
    if(it == this->m_passes.end())
      return;

    auto& pass = it->second;
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);

    // Update the sampler to point to the correct MRT texture
    // (The SRB was created with the first color texture, update if needed)

    cb.setGraphicsPipeline(pass.p.pipeline);
    cb.setShaderResources(pass.p.srb);

    auto* tex = pass.renderTarget.texture;
    cb.setViewport(QRhiViewport(
        0, 0, tex->pixelSize().width(), tex->pixelSize().height()));

    m_mesh->draw(this->m_meshBuffer, cb);
    return;
  }

  auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
  // Maybe the shader could not be created
  if(it == this->m_passes.end())
    return;

  swapPersistentStorage(renderer);

  auto& pass = it->second;

  // Draw the last pass
  {
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);
    // TODO : combine all the uniforms..

    auto pipeline = pass.p.pipeline;
    auto srb = pass.p.srb;
    auto texture = pass.renderTarget.texture;

    // TODO need to free stuff
    {
      cb.setGraphicsPipeline(pipeline);
      cb.setShaderResources(srb);
      if(texture)
      {
        cb.setViewport(QRhiViewport(
            0, 0, texture->pixelSize().width(), texture->pixelSize().height()));
      }

      drawMeshWithOptionalIndirect(*m_mesh, this->m_meshBuffer, cb);
    }
  }
}

SimpleRenderedISFNode::~SimpleRenderedISFNode() { }

}
