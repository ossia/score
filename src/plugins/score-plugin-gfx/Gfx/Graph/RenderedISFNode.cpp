#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderedISFNode.hpp>

#include <bit>
#include <iterator>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/ShaderCache.hpp>
#include <Gfx/Graph/ISFVisitors.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>
namespace score::gfx
{

// Per-pass FORMAT override takes precedence over the legacy FLOAT flag.
// Covers the handful of formats useful as intermediate render targets:
// rgba8 (default), rgba16f (common precision bump), rgba32f, r16f, r32f.
static QRhiTexture::Format passTextureFormat(const isf::pass& pass)
{
  if(pass.format.empty())
    return pass.float_storage ? QRhiTexture::RGBA32F : QRhiTexture::RGBA8;
  std::string f = pass.format;
  for(auto& c : f)
    c = (char)std::tolower((unsigned char)c);
  if(f == "rgba8")    return QRhiTexture::RGBA8;
  if(f == "rgba16f")  return QRhiTexture::RGBA16F;
  if(f == "rgba32f")  return QRhiTexture::RGBA32F;
  if(f == "r8")       return QRhiTexture::R8;
  if(f == "r16f")     return QRhiTexture::R16F;
  if(f == "r32f")     return QRhiTexture::R32F;
  qWarning() << "ISF pass FORMAT" << pass.format.c_str()
             << "not recognised — falling back to RGBA8";
  return QRhiTexture::RGBA8;
}

static bool isSingleChannel(QRhiTexture::Format f) noexcept
{
  return f == QRhiTexture::R8 || f == QRhiTexture::R16F || f == QRhiTexture::R32F;
}

static bool hasDepthAttachment(const TextureRenderTarget& rt) noexcept
{
  return rt.depthTexture || rt.depthRenderBuffer || rt.msDepthTexture;
}

RenderedISFNode::~RenderedISFNode() { }

isf::pipeline_state RenderedISFNode::lastPassState() const
{
  const auto& model = n.descriptor().passes;
  return model.empty()
             ? n.descriptor().default_state
             : mergeState(n.descriptor().default_state, model.back().override_state);
}

bool RenderedISFNode::lastPassCarriesDepth() const
{
  return n.requiresDepth && declaresDepthWrite(lastPassState());
}

int RenderedISFNode::blittedEdges() const noexcept
{
  const auto passCount = n.descriptor().passes.size();
  int count = 0;
  for(const auto& [edge, passes] : m_passes)
    count += passes.passes.size() > passCount;
  return count;
}
PassOutput RenderedISFNode::initPassSampler(
    ISFNode& n, const isf::pass& pass, int passIndex, RenderList& renderer,
    QSize mainTexSize, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;

  // Volumetric fragment passes: a pass targeting a 3D output (OUTPUTS entry
  // with DEPTH > 1) or carrying a Z expression requires per-slice color
  // attachments / 3D image storage that this node does not wire end-to-end.
  // The ISF parser rejects such shaders up-front (see isf.cpp parse_isf:
  // "fragment-mode ISF with PASSES targeting Z / 3D OUTPUTS"); reaching this
  // point with such a pass means the rejection drifted out of sync.
  if(!pass.z_expression.empty() || [&]{
       for(const auto& out : n.descriptor().outputs)
         if(out.name == pass.target && out.depth > 1) return true;
       return false;
     }())
  {
    qFatal(
        "RenderedISFNode: fragment PASSES with Z / 3D OUTPUTS reached the "
        "renderer; parse-time rejection in isf::parser::parse_isf() should "
        "have prevented this. Target: %s",
        pass.target.c_str());
  }

  // In all the other cases we create a custom render target
  const auto fmt = passTextureFormat(pass);
  const QSize texSize = (pass.width_expression.empty() && pass.height_expression.empty())
                            ? mainTexSize
                            : n.computeTextureSize(pass, mainTexSize, m_inputSamplers);

  // The same pass of an edge whose passes were just removed: its textures
  // carry the pass's history, which a rebuilt pass continues.
  if(auto kept = ossia::find_if(
         m_detachedPassOutputs,
         [&](const DetachedPassOutput& d) {
    return d.passIndex == passIndex && d.output.textures[0]->format() == fmt
           && d.output.textures[0]->pixelSize() == texSize
           && (d.output.textures[0] != d.output.textures[1]) == pass.persistent;
  });
     kept != m_detachedPassOutputs.end())
  {
    const PersistSampler out = kept->output;
    m_detachedPassOutputs.erase(kept);
    return out;
  }

  const auto filter = (pass.nearest_filter) ? QRhiSampler::Nearest : QRhiSampler::Linear;
  auto sampler = rhi.newSampler(
      filter, filter, QRhiSampler::None, QRhiSampler::Mirror, QRhiSampler::Mirror);
  sampler->setName("RenderedISFNode::initPassSamplers::sampler");
  sampler->create();

  // Upload a zero clear matching the texture format. Qt can convert, so we
  // pick a plausible source: float32 for floating-point formats, uint8 otherwise.
  const bool is_float_fmt
      = fmt == QRhiTexture::RGBA16F || fmt == QRhiTexture::RGBA32F
        || fmt == QRhiTexture::R16F || fmt == QRhiTexture::R32F;
  QImage clear_texture(
      texSize, is_float_fmt ? QImage::Format_RGBA32FPx4 : QImage::Format_ARGB32);
  clear_texture.fill(0);
  auto tex = rhi.newTexture(fmt, texSize, 1, QRhiTexture::RenderTarget);
  tex->setName("RenderedISFNode::initPassSamplers::tex");
  SCORE_ASSERT(tex->create());
  res.uploadTexture(tex, clear_texture);

  // Persistent texture means that frame N can access the output of this pass at frame N-1,
  // thus we need two textures, two render targets...

  if(pass.persistent)
  {
    auto tex2 = rhi.newTexture(fmt, texSize, 1, QRhiTexture::RenderTarget);
    tex2->setName("RenderedISFNode::initPassSamplers::tex2");
    SCORE_ASSERT(tex2->create());
    res.uploadTexture(tex2, clear_texture);

    return PersistSampler{sampler, tex, tex2};
  }
  else
  {
    return PersistSampler{sampler, tex, tex};
  }
}

static bool hasPersistentPass(const ossia::small_vector<PassOutput, 1>& passSamplers)
{
  return ossia::any_of(passSamplers, [](const PassOutput& out) {
    auto p = ossia::get_if<PersistSampler>(&out);
    return p && p->textures[0] != p->textures[1];
  });
}

static bool passIsSampled(const isf::descriptor& d, int pass) noexcept
{
  return pass >= (int)d.passes.size() || !d.passes[pass].target.empty();
}

std::vector<Sampler> RenderedISFNode::allSamplers(
    ossia::small_vector<PassOutput, 1>& passSamplers, int readerPass,
    int frameParity) const noexcept
{
  SCORE_ASSERT(frameParity == 0 || frameParity == 1);
  // Input ports and audio textures, in the order the shader declares them
  std::vector<Sampler> images;
  for(int i = 0; i < (int)m_inputSamplers.size(); i++)
    if(!ossia::contains(m_storageImageSamplers, i))
      images.push_back(m_inputSamplers[i]);
  std::vector<Sampler> samplers = samplersInInputOrder<Sampler>(
      n.descriptor(), images, m_audioSamplers);

  // Pass samplers. For a non-persistent pass both textures are the same one.
  for(int k = 0; k < (int)passSamplers.size(); k++)
  {
    if(!passIsSampled(n.descriptor(), k))
      continue;
    if(auto p = ossia::get_if<PersistSampler>(&passSamplers[k]))
    {
      if(p->sampler)
      {
        samplers.push_back(
            {p->sampler,
             p->textures[persistentTextureIndex(k, readerPass, frameParity)]});
      }
    }
  }

  return samplers;
}

RenderedISFNode::RenderedISFNode(const ISFNode& node) noexcept
    : score::gfx::NodeRenderer{node}
    , n{const_cast<ISFNode&>(node)}
{
}

void RenderedISFNode::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  int sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    if(p->type == Types::Image)
    {
      sampler_idx++;
      if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
        sampler_idx++;
    }
  }

  if(sampler_idx < (int)m_inputSamplers.size())
  {
    auto& sampl = m_inputSamplers[sampler_idx];
    if(score::gfx::retargetSampler(sampl, tex))
    {
      for(auto& [e, passes] : m_passes)
      {
        for(auto& pass : passes.passes)
          if(pass.p.srb)
            score::gfx::replaceTexture(*pass.p.srb, sampl.sampler, tex);
        for(auto& pass : passes.altPasses)
          if(pass.p.srb)
            score::gfx::replaceTexture(*pass.p.srb, sampl.sampler, tex);
      }
    }

    if(depthTex
       && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
       && sampler_idx + 1 < (int)m_inputSamplers.size())
    {
      auto& depthSampl = m_inputSamplers[sampler_idx + 1];
      if(depthSampl.texture != depthTex)
      {
        depthSampl.texture = depthTex;
        for(auto& [e, passes] : m_passes)
        {
          for(auto& pass : passes.passes)
            if(pass.p.srb)
              score::gfx::replaceTexture(*pass.p.srb, depthSampl.sampler, depthTex);
          for(auto& pass : passes.altPasses)
            if(pass.p.srb)
              score::gfx::replaceTexture(*pass.p.srb, depthSampl.sampler, depthTex);
        }
      }
    }
  }
}

void RenderedISFNode::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  score::gfx::updateInputSamplerFilter(m_inputSamplers, node, input, spec);
}

std::pair<Pass, Pass> RenderedISFNode::createFinalPass(
    RenderList& renderer, ossia::small_vector<PassOutput, 1>& m_passSamplers,
    const TextureRenderTarget& renderTarget)
{
  std::pair<Pass, Pass> ret;

  static const constexpr auto vertex_shader = R"_(#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;

layout(binding = 3) uniform sampler2D y_tex;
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
  // OpenGL only: QRhi::isYUpInFramebuffer(). A shader with no persistent pass
  // draws straight into the destination render target -- this final copy from
  // the persistent attachment must not turn the image over on the way there,
  // or the same shader comes out mirrored purely because its last pass was
  // declared PERSISTENT. Direct3D and Metal put the framebuffer origin where
  // Vulkan does, so clipSpaceCorrMatrix already carries the whole difference
  // there. Identical guard, and identical reason, to the MRT copy in
  // SimpleRenderedISFNode.cpp.
  v_texcoord.y = 1. - v_texcoord.y;
#endif
}
)_";

  static const constexpr auto fragment_shader = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D y_tex;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main ()
{
  vec2 factor = textureSize(y_tex, 0) / renderer.renderSize;
  vec2 ifactor = renderer.renderSize / textureSize(y_tex, 0);
  fragColor = texture(y_tex, v_texcoord);
}
)_";

  static const constexpr auto fragment_shader_premultiply = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D y_tex;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main ()
{
  fragColor = texture(y_tex, v_texcoord);
  fragColor.rgb *= fragColor.a;
}
)_";

  // The same two copies, carrying the depth the last pass wrote into its own
  // target as well. Depth is never filtered: y_depth has a nearest sampler.
  static const constexpr auto fragment_shader_depth = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D y_tex;
layout(binding = 4) uniform sampler2D y_depth;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main ()
{
  fragColor = texture(y_tex, v_texcoord);
  gl_FragDepth = texture(y_depth, v_texcoord).r;
}
)_";

  static const constexpr auto fragment_shader_depth_premultiply = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D y_tex;
layout(binding = 4) uniform sampler2D y_depth;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main ()
{
  fragColor = texture(y_tex, v_texcoord);
  fragColor.rgb *= fragColor.a;
  gl_FragDepth = texture(y_depth, v_texcoord).r;
}
)_";

  const auto& desc = n.descriptor();
  bool declaresBlend = isf::declares_blend(desc.default_state);
  for(const auto& pass : desc.passes)
    declaresBlend |= isf::declares_blend(pass.override_state);
  const auto alpha = isf::resolve_alpha(desc);
  const auto composite
      = declaresBlend ? isf::composite_mode::over : isf::resolve_composite(desc);

  auto [vertexS, vertexError] = score::gfx::ShaderCache::get(
      renderer.state, vertex_shader, QShader::VertexStage);
  SCORE_ASSERT(vertexError.isEmpty());

  SCORE_ASSERT(!m_passSamplers.empty());
  auto last_sampler = ossia::get_if<PersistSampler>(&m_passSamplers.back());
  SCORE_ASSERT(last_sampler);
  SCORE_ASSERT(last_sampler->textures[0]);
  SCORE_ASSERT(last_sampler->textures[1]);

  // The blit comes after every pass: it shows what the persistent last pass
  // rendered this frame.
  const int lastPass = (int)m_passSamplers.size() - 1;
  const int blitPass = lastPass + 1;
  QRhiTexture* colour[2] = {
      last_sampler->textures[persistentTextureIndex(lastPass, blitPass, 0)],
      last_sampler->textures[persistentTextureIndex(lastPass, blitPass, 1)]};

  // The depth the last pass wrote into its own target, for each half of the
  // ping-pong: the copy writes it into the destination, so that the shader's
  // depth arrives as if the pass had drawn there.
  QRhiTexture* depth[2]{};
  if(lastPassCarriesDepth() && hasDepthAttachment(renderTarget))
  {
    for(int i = 0; i < 2; i++)
      if(auto rt = ossia::find_if(
             m_innerPassTargets,
             [tex = colour[i]](const TextureRenderTarget& t) { return t.texture == tex; });
         rt != m_innerPassTargets.end())
        depth[i] = rt->depthTexture;
    if(!depth[0] || !depth[1])
      depth[0] = depth[1] = nullptr;
  }
  const bool copyDepth = depth[0] != nullptr;

  const bool premultiply = isf::premultiplied_by_engine(alpha, composite);
  auto [fragmentS, fragmentError] = score::gfx::ShaderCache::get(
      renderer.state,
      copyDepth ? (premultiply ? fragment_shader_depth_premultiply : fragment_shader_depth)
                : (premultiply ? fragment_shader_premultiply : fragment_shader),
      QShader::FragmentStage);
  SCORE_ASSERT(fragmentError.isEmpty());

  SCORE_ASSERT(vertexS.isValid() && fragmentS.isValid());

  if(copyDepth)
  {
    if(!m_depthCopySampler)
    {
      m_depthCopySampler = renderer.state.rhi->newSampler(
          QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
      m_depthCopySampler->setName("RenderedISFNode::depthCopySampler");
      m_depthCopySampler->create();
    }
    const auto blend = blendFor(alpha, composite);
    Sampler samplers1[2] = {
        Sampler{last_sampler->sampler, colour[0]}, Sampler{m_depthCopySampler, depth[0]}};
    auto pip = score::gfx::buildPipelineWithState(
        renderer, renderer.defaultTriangle(), vertexS, fragmentS, renderTarget, nullptr,
        m_materialUBO, samplers1, {}, depthCopyState(lastPassState()), 0, false, 3,
        {&blend, 1});
    ret.first = Pass{renderTarget, pip, nullptr};
    ret.second = ret.first;

    Sampler samplers2[2] = {
        Sampler{last_sampler->sampler, colour[1]}, Sampler{m_depthCopySampler, depth[1]}};
    ret.second.p.srb = score::gfx::createDefaultBindings(
        renderer, ret.second.renderTarget, nullptr, m_materialUBO, samplers2);
  }
  else
  {
    Sampler samplers1[1] = {Sampler{last_sampler->sampler, colour[0]}};
    auto pip = score::gfx::buildPipeline(
        renderer, renderer.defaultTriangle(), vertexS, fragmentS, renderTarget, nullptr,
        m_materialUBO, samplers1, blendFor(alpha, composite));
    ret.first = Pass{renderTarget, pip, nullptr};
    ret.second = ret.first;

    Sampler samplers2[1] = {Sampler{last_sampler->sampler, colour[1]}};
    ret.second.p.srb = score::gfx::createDefaultBindings(
        renderer, ret.second.renderTarget, nullptr, m_materialUBO, samplers2);
  }

  return ret;
}

std::pair<Pass, Pass> RenderedISFNode::createPass(
    RenderList& renderer, ossia::small_vector<PassOutput, 1>& passSamplers,
    PassOutput target, const isf::pass& modelPass, int passIndex)
{
  std::pair<Pass, Pass> ret;
  QRhi& rhi = *renderer.state.rhi;
  const bool lastPass = passIndex + 1 == (int)n.descriptor().passes.size();

  QRhiBuffer* pubo{};
  pubo = rhi.newBuffer(
      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  pubo->setName("RenderedISFNode::createPass::pubo");
  pubo->create();

  // Compute effective pipeline state: global default + per-pass override.
  const auto eff_state
      = mergeState(n.descriptor().default_state, modelPass.override_state);

  auto extraRhiBindings = buildExtraBindings(m_storage);
  const std::span<QRhiShaderResourceBinding> extras{
      extraRhiBindings.data(), (std::size_t)extraRhiBindings.size()};

  // A pass texture kept from a removed edge (initPassSampler) still has the
  // render target built on it.
  const auto keptInnerTarget = [this](QRhiTexture* tex) {
    return ossia::find_if(
        m_innerPassTargets, [tex](const TextureRenderTarget& rt) { return rt.texture == tex; });
  };

  // Create the main pass
  {
    // Render target for the pass
    bool createdRt{};
    bool innerTarget{};
    TextureRenderTarget renderTarget;
    if(auto rt = ossia::get_if<TextureRenderTarget>(&target))
    {
      // Final render target
      renderTarget = *rt;
    }
    else if(auto psampler = ossia::get_if<PersistSampler>(&target))
    {
      // Intermediary pass
      innerTarget = true;
      if(auto kept = keptInnerTarget(psampler->textures[0]);
         kept != m_innerPassTargets.end())
      {
        renderTarget = *kept;
      }
      else
      {
        // Depth attachment on the same terms as the node's final target: a
        // shader that writes gl_FragDepth needs one in every pass it runs in,
        // or Metal refuses the pipeline.
        // The last pass's own target, copied into the destination with its
        // depth (createFinalPass): that depth is sampled, so with MSAA it
        // needs the single-sample resolve a samplable depth gets.
        renderTarget = score::gfx::createRenderTarget(
            renderer.state, psampler->textures[0], renderer.samples(),
            n.requiresDepth, lastPass && lastPassCarriesDepth());
        m_innerPassTargets.push_back(renderTarget);
        // createRenderTarget returns a default-constructed (null) target when
        // the backend refuses one -- renderTargetFailed() releases what it made
        // and hands back {}. That happens when a driver will not give out the
        // multisample colour buffer, and naming a null texture crashes there.
        if(renderTarget.texture)
          renderTarget.texture->setName(
              "RenderedISFNode::createPass::renderTarget.texture");
        if(renderTarget.renderTarget)
          renderTarget.renderTarget->setName(
              "RenderedISFNode::createPass::renderTarget.renderTarget");
        createdRt = true;
      }
    }

    try
    {
      auto [v, s] = score::gfx::makeShaders(
          renderer.state, n.m_vertexS, n.m_fragmentS, n.descriptor().multiview_count);
      const auto mainSamplers = allSamplers(passSamplers, passIndex, 0);
      QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
      if(innerTarget)
        blends.push_back(QRhiGraphicsPipeline::TargetBlend{});
      else
        blends = outputBlends(n.descriptor(), renderTarget.colorAttachmentCount());
      auto pip = score::gfx::buildPipelineWithState(
          renderer, renderer.defaultTriangle(), v, s, renderTarget, pubo, m_materialUBO,
          mainSamplers,
          extras,
          eff_state,
          n.descriptor().multiview_count, false, m_firstSamplerBinding,
          {blends.data(), (std::size_t)blends.size()});

      ret.first = Pass{renderTarget, pip, pubo};
    }
    catch(...)
    {
      pubo->destroy();
      delete pubo;
      if(createdRt)
      {
        renderTarget.release();
        m_innerPassTargets.pop_back();
      }
      return {};
    }
  }

  // The alternate pass: the frame parity 1 half of the ping-pong (allSamplers).
  {
    auto psampler = ossia::get_if<PersistSampler>(&target);
    if(psampler && psampler->textures[1] != psampler->textures[0])
    {
      // This pass is a persistent pass, thus we need to alternate our render target
      // as we can't use a texture both as sampler and render target
      ret.second.processUBO = ret.first.processUBO;
      ret.second.p = ret.first.p;
      if(auto kept = keptInnerTarget(psampler->textures[1]);
         kept != m_innerPassTargets.end())
      {
        ret.second.renderTarget = *kept;
      }
      else
      {
        ret.second.renderTarget = score::gfx::createRenderTarget(
            renderer.state, psampler->textures[1], renderer.samples(),
            n.requiresDepth, lastPass && lastPassCarriesDepth());
        m_innerPassTargets.push_back(ret.second.renderTarget);
        // Same null-on-refusal contract as the intermediary pass above.
        if(ret.second.renderTarget.texture)
          ret.second.renderTarget.texture->setName(
              "RenderedISFNode::createPass::ret.second.renderTarget.texture");
        if(ret.second.renderTarget.renderTarget)
          ret.second.renderTarget.renderTarget->setName(
              "RenderedISFNode::createPass::ret.second.renderTarget.renderTarget");
      }

      ret.second.p.srb = score::gfx::createDefaultBindings(
          renderer, ret.second.renderTarget, pubo, m_materialUBO,
          allSamplers(passSamplers, passIndex, 1), extras, m_firstSamplerBinding);
    }
    else
    {
      // Same render target; the bindings only differ when some pass of the
      // shader is persistent.
      ret.second = ret.first;
      if(hasPersistentPass(passSamplers))
        ret.second.p.srb = score::gfx::createDefaultBindings(
            renderer, ret.second.renderTarget, pubo, m_materialUBO,
            allSamplers(passSamplers, passIndex, 1), extras, m_firstSamplerBinding);
    }
  }
  return ret;
}

void RenderedISFNode::initPasses(
    const TextureRenderTarget& rt, RenderList& renderer, Edge& edge, QSize mainTexSize,
    QRhiResourceUpdateBatch& res)
{
  Passes passes;

  auto& model_passes = n.descriptor().passes;
  SCORE_ASSERT(model_passes.size() > 0);

  // A non-persistent last pass renders straight into the provided render
  // target, unless its own size differs from it or its FORMAT keeps fewer
  // channels: it then takes an own target, blitted into the destination like
  // a persistent last pass (shader board F05). FLOAT, a four-channel FORMAT
  // and FILTER at the destination's size change nothing in the pixels of one
  // draw, which the blit would have converted to the destination's format
  // anyway; drawn into the destination, the pass also keeps its depth there.
  const auto& lastModel = model_passes.back();
  bool lastPassDirect = !lastModel.persistent;
  if(lastPassDirect)
  {
    const QSize rtSize = rt.texture ? rt.texture->pixelSize() : mainTexSize;
    const auto rtFormat = rt.texture ? rt.texture->format() : QRhiTexture::RGBA8;
    if(!lastModel.width_expression.empty() || !lastModel.height_expression.empty())
      lastPassDirect
          &= n.computeTextureSize(lastModel, mainTexSize, m_inputSamplers) == rtSize;
    if(const auto fmt = passTextureFormat(lastModel); isSingleChannel(fmt))
      lastPassDirect &= fmt == rtFormat;
  }
  // Such a last pass's depth reaches the destination through the copy
  // (createFinalPass), which needs a depth attachment there.
  if(!lastPassDirect && lastPassCarriesDepth() && !hasDepthAttachment(rt)
     && !m_warnedLastPassDepth)
  {
    m_warnedLastPassDepth = true;
    qWarning() << "ISF: the last pass renders into its own target (its size, a "
                  "single-channel FORMAT or PERSISTENT) and its destination has "
                  "no depth attachment: its depth does not reach it";
  }

  for(auto& pass : model_passes)
  {
    const bool last_pass = &pass == &model_passes.back();
    if(last_pass && lastPassDirect)
    {
      passes.samplers.push_back(rt);
    }
    else
    {
      auto sampler = initPassSampler(
          n, pass, int(&pass - model_passes.data()), renderer, mainTexSize, res);
      passes.samplers.push_back(sampler);
    }
  }

  // Lazily compute the storage-binding offset now that pass-samplers are
  // known. Each PersistSampler entry of a pass with a TARGET consumes one sampler
  // binding in the shader reflection (input_samplers + audio_samplers +
  // pass_samplers). Only do this once per node lifetime — m_firstStorageBinding
  // stays >= 0 on subsequent edges, but ensureStorageResources is idempotent
  // and must run so that any resize reallocates the buffers.
  if(m_firstStorageBinding < 0)
  {
    int passSamplerCount = 0;
    for(int k = 0; k < (int)passes.samplers.size(); k++)
      if(ossia::get_if<PersistSampler>(&passes.samplers[k])
         && passIsSampled(n.descriptor(), k))
        passSamplerCount++;

    m_firstSamplerBinding = 3 + graphicsStorageImageBindingCount(n.descriptor());
    const int firstStorageBinding
        = m_firstSamplerBinding
          + (int)(m_inputSamplers.size() - m_storageImageSamplers.size())
          + (int)m_audioSamplers.size() + passSamplerCount;
    m_firstStorageBinding = firstStorageBinding;
    collectGraphicsStorageResources(
        n.descriptor(), firstStorageBinding, m_storage, 0, 3);
  }

  // Ensure storage buffers/images exist. Safe to call per edge: it's idempotent
  // and resizes to match renderSize. Then borrow any upstream-provided UBOs /
  // read-only SSBOs (no SRB patch here — SRBs don't exist yet).
  ensureStorageResources(
      *renderer.state.rhi, res, renderer, n.descriptor(), m_storage,
      renderer.state.renderSize,
      [this](const GraphicsStorageImage& e, QSize base) {
        isf::pass size;
        size.width_expression = e.width_expression;
        size.height_expression = e.height_expression;
        return n.computeTextureSize(size, base, m_inputSamplers);
      });
  bindUpstreamBuffers(renderer, n.input, m_storage);

  for(std::size_t i = 0; i < passes.samplers.size(); i++)
  {
    auto& pass = passes.samplers[i];
    const auto [p1, p2]
        = createPass(renderer, passes.samplers, pass, model_passes[i], (int)i);
    if(p1.p.pipeline)
    {
      passes.passes.push_back(p1);
      passes.altPasses.push_back(p2);
    }
    else
    {
      int n = passes.passes.size();
      for(int i = 0; i < n; i++)
      {
        auto& pass = passes.passes[i];
        auto& altpass = passes.altPasses[i];

        if(pass.processUBO)
          pass.processUBO->deleteLater();

        if(auto p = ossia::get_if<PersistSampler>(&passes.samplers[i]))
          delete p->sampler;

        // Release altpass SRB only if it's a different object
        if(altpass.p.srb && altpass.p.srb != pass.p.srb)
        {
          altpass.p.srb->deleteLater();
        }
        altpass.p.srb = nullptr;

        // Release the main pass pipeline+srb
        pass.p.release();
      }

      return;
    }
  }

  SCORE_ASSERT(passes.passes.size() == passes.samplers.size());

  if(!lastPassDirect)
  {
    // We have to add a last pass that will blit on the output render target
    const auto [p1, p2] = createFinalPass(renderer, passes.samplers, rt);
    passes.samplers.push_back(rt);
    passes.passes.push_back(p1);
    passes.altPasses.push_back(p2);

    SCORE_ASSERT(passes.passes.size() >= 2);
  }

  m_passes.emplace_back(&edge, std::move(passes));
}

void RenderedISFNode::init(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);

  // Create the render passes for the COLOR (Types::Image) output port's edges.
  // Invariant: the color output is NOT necessarily n.output[0]. A write /
  // read_write storage_input declares a Types::Buffer OUTPUT port, and ISFNode
  // walks desc.inputs (appending those buffer output ports) BEFORE it appends
  // the implicit color output. So for a multipass shader that also uses a
  // storage buffer, output[0] is the (usually edge-less) buffer port and the
  // color output lands at output[1]. As in SimpleRenderedISFNode::init:
  // iterate every output port and restrict to Types::Image so buffer/geometry
  // outputs are ignored.
  for(auto* out_port : n.output)
  {
    if(out_port->type != Types::Image)
      continue;
    for(Edge* edge : out_port->edges)
      addOutputPass(renderer, *edge, res);
  }
}

void RenderedISFNode::initState(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;

  // Create the mesh
  {
    m_mesh = this->n.descriptor().default_vertex_shader ? &renderer.defaultTriangle()
                                                        : &renderer.defaultQuad();
    if(m_meshBuffer.buffers.empty())
    {
      m_meshBuffer = renderer.initMeshBuffer(*m_mesh, res);
    }
  }

  // Create the material UBO
  m_materialSize = n.m_materialSize;
  if(m_materialSize > 0)
  {
    m_materialUBO
        = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, m_materialSize);
    m_materialUBO->setName("RenderedISFNode::init::m_materialUBO");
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

  m_initialized = true;
}

void RenderedISFNode::addOutputPass(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  auto rt = renderer.renderTargetForOutput(edge);
  if(rt.renderTarget)
  {
    initPasses(rt, renderer, edge, renderer.renderSize(&edge), res);
  }
}

void RenderedISFNode::addInputEdge(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(edge.sink->type == Types::Image)
  {
    // Find upstream texture through the upstream renderer's textureForOutput().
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

void RenderedISFNode::removeInputEdge(RenderList& renderer, Edge& edge)
{
  if(edge.sink && edge.sink->type == Types::Image)
  {
    // Swap image-sampler bindings to empty-texture placeholders so the SRB
    // never holds pointers to the just-released upstream renderer's
    // textures. Mirrors SimpleRenderedISFNode::removeInputEdge — same
    // dangling VkImageView / end-of-frame barrier crash applies to the
    // multi-pass ISF renderer whenever a cable is cut at runtime. Include
    // the depth companion when the port declared DEPTH: true.
    const bool hasDepthCompanion
        = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    QRhiTexture* depthFallback
        = hasDepthCompanion ? &renderer.emptyTexture() : nullptr;
    updateInputTexture(*edge.sink, &renderer.emptyTextureFor(*edge.sink), depthFallback);
  }
}

void RenderedISFNode::removeOutputPass(RenderList& renderer, Edge& edge)
{
  auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
  if(it != m_passes.end())
  {
    auto& [passes, altPasses, passSamplers] = it->second;

    std::size_t num = passes.size();
    for(std::size_t i = 0; i < num; i++)
    {
      auto& pass = passes[i];
      auto& altpass = altPasses[i];
      auto& sampler = passSamplers[i];

      if(pass.p.srb != altpass.p.srb)
      {
        altpass.p.srb->deleteLater();
      }

      pass.p.release();

      if(pass.processUBO)
        pass.processUBO->deleteLater();

      if(auto p = ossia::get_if<PersistSampler>(&sampler))
      {
        // The main and alternate sets swap every frame: the one in `passes`
        // is the one the next frame draws, into textures[0] when unswapped.
        PersistSampler kept = *p;
        if(pass.renderTarget.texture == p->textures[1])
          std::swap(kept.textures[0], kept.textures[1]);
        m_detachedPassOutputs.push_back({int(i), kept});
      }
    }

    m_passes.erase(it);
  }
}

bool RenderedISFNode::passSizesChanged(RenderList& renderer)
{
  const auto& model_passes = n.descriptor().passes;
  for(auto& [edge, p] : m_passes)
  {
    const QSize mainTexSize = renderer.renderSize(edge);
    for(std::size_t i = 0; i < p.samplers.size() && i < model_passes.size(); i++)
    {
      const auto& pass = model_passes[i];
      if(pass.width_expression.empty() && pass.height_expression.empty())
        continue;
      QRhiTexture* tex{};
      if(auto* persist = ossia::get_if<PersistSampler>(&p.samplers[i]))
        tex = persist->textures[0];
      else if(auto* rt = ossia::get_if<TextureRenderTarget>(&p.samplers[i]))
        tex = rt->texture;
      if(tex
         && tex->pixelSize()
                != n.computeTextureSize(pass, mainTexSize, m_inputSamplers))
        return true;
    }
  }
  return false;
}

void RenderedISFNode::releaseDetachedPassOutputs() noexcept
{
  for(auto& [passIndex, output] : m_detachedPassOutputs)
  {
    delete output.sampler;
    for(QRhiTexture* tex : output.textures)
    {
      if(auto rt = ossia::find_if(
             m_innerPassTargets,
             [tex](const TextureRenderTarget& t) { return t.texture == tex; });
         rt != m_innerPassTargets.end())
      {
        rt->release();
        m_innerPassTargets.erase(rt);
      }
    }
  }
  m_detachedPassOutputs.clear();
}

bool RenderedISFNode::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(m_passes, [&](const auto& p) { return p.first == &edge; })
         != m_passes.end();
}

void RenderedISFNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  // Whatever was to take the removed passes' textures over has been built by
  // now: the frame is drawing.
  releaseDetachedPassOutputs();

  // Pipeline creation may have legitimately failed and cleaned up.
  if(m_passes.empty())
    return;

  // A pass sized by an expression over an input is rebuilt when the input
  // changes its size.
  if(materialChanged && passSizesChanged(renderer))
  {
    std::vector<Edge*> edges;
    for(auto& [e, p] : m_passes)
      edges.push_back(e);
    for(Edge* e : edges)
    {
      removeOutputPass(renderer, *e);
      addOutputPass(renderer, *e, res);
    }
    if(m_passes.empty())
      return;
  }

  // passIndex is set per-pass in the processUBO update loop below, so it
  // needs no value here.
  advanceFrameIndex(n.standardUBO.frameIndex, m_frameIndexFrame, renderer.frame);
  std::copy_n(renderer.currentDate, 4, n.standardUBO.date);

  // Update audio textures
  bool audioChanged = false;
  std::size_t audio_idx = 0;
  for(auto& audio : n.m_audio_textures)
  {
    if(std::optional<Sampler> sampl
       = m_audioTex.updateAudioTexture(audio, renderer, n.m_material_data.get(), res))
    {
      // Audio texture changed, this means the material needs update
      audioChanged = true;

      auto& rhiSampler = (*sampl).sampler;
      auto& tex = (*sampl).texture;
      // Keep m_audioSamplers[i].texture in sync with the live GPU texture so
      // any later pipeline rebuild (rt_changed path in RenderList::render
      // calling removeOutputPass + addOutputPass) uses the live binding
      // instead of the placeholder empty texture.
      if(audio_idx < m_audioSamplers.size())
        m_audioSamplers[audio_idx].texture = tex;

      for(auto& [e, p] : m_passes)
      {
        for(auto& pass : p.passes)
          score::gfx::replaceTexture(
              *pass.p.srb, rhiSampler, tex ? tex : &renderer.emptyTexture());
        for(auto& pass : p.altPasses)
          score::gfx::replaceTexture(
              *pass.p.srb, rhiSampler, tex ? tex : &renderer.emptyTexture());
      }
    }
    ++audio_idx;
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

  // Re-bind upstream UBOs / read-only SSBOs on every pass's SRB. Cables can
  // be added or replaced after init, so this runs every frame. Both the main
  // and alt chains hold independent descriptor sets referencing the same
  // storage resources; both must be patched. bindUpstreamBuffers is
  // idempotent when the pointer already matches.
  resizeCountedStorage(*renderer.state.rhi, res, n.input, n.descriptor(), m_storage);
  for(auto& [e, p] : m_passes)
  {
    for(auto& pass : p.passes)
      if(pass.p.srb)
        bindUpstreamBuffers(renderer, n.input, m_storage, pass.p.srb);
    for(auto& pass : p.altPasses)
      if(pass.p.srb)
        bindUpstreamBuffers(renderer, n.input, m_storage, pass.p.srb);
  }

  // Update all the process UBOs

  for(auto& [e, p] : m_passes)
  {
    SCORE_ASSERT(p.samplers.size() == p.passes.size());
    for(int i = 0, N = p.passes.size(); i < N; i++)
    {
      auto& pass = p.passes[i];
      auto& passoutput = p.samplers[i];
      if(pass.processUBO)
      {
        n.standardUBO.passIndex = i;
        if(i < N - 1)
        {
          // renderSize is size of the pass output
          auto persist = ossia::get_if<PersistSampler>(&passoutput);
          SCORE_ASSERT(persist);
          SCORE_ASSERT(persist->textures[0]);
          const auto sz = persist->textures[0]->pixelSize();
          n.standardUBO.renderSize[0] = sz.width();
          n.standardUBO.renderSize[1] = sz.height();
        }
        else
        {
          // Last pass, it's a normal render target
          auto rt = ossia::get_if<TextureRenderTarget>(&passoutput);
          SCORE_ASSERT(rt);
          SCORE_ASSERT(rt->texture);
          const auto sz = rt->texture->pixelSize();
          n.standardUBO.renderSize[0] = sz.width();
          n.standardUBO.renderSize[1] = sz.height();
        }

        res.updateDynamicBuffer(
            pass.processUBO, 0, sizeof(ProcessUBO), &this->n.standardUBO);
      }
    }
  }
}

void RenderedISFNode::release(RenderList& r)
{
  releaseState(r);
}

void RenderedISFNode::releaseState(RenderList& r)
{
  if(!m_initialized)
    return;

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

    for(auto& [edge, allPasses] : m_passes)
    {
      auto& [passes, altPasses, passSamplers] = allPasses;

      std::size_t num = passes.size();
      for(std::size_t i = 0; i < num; i++)
      {
        auto& pass = passes[i];
        auto& altpass = altPasses[i];
        auto& sampler = passSamplers[i];

        if(pass.p.srb != altpass.p.srb)
        {
          altpass.p.srb->deleteLater();
        }

        pass.p.release();

        if(pass.processUBO)
          pass.processUBO->deleteLater();

        if(auto p = ossia::get_if<PersistSampler>(&sampler))
        {
          delete p->sampler;
        }
      }
    }

    m_passes.clear();
  }

  releaseDetachedPassOutputs();

  for(auto rt : m_innerPassTargets)
    rt.release();
  m_innerPassTargets.clear();

  delete m_depthCopySampler;
  m_depthCopySampler = nullptr;

  for(auto sampler : m_inputSamplers)
  {
    delete sampler.sampler;
  }
  m_inputSamplers.clear();
  for(auto sampler : m_audioSamplers)
  {
    delete sampler.sampler;
  }
  m_audioSamplers.clear();

  delete m_materialUBO;
  m_materialUBO = nullptr;

  m_meshBuffer = {};

  // Release storage resources (owned SSBOs + storage images).
  m_storage.release(r);
  m_firstStorageBinding = -1;
  m_lastStorageSwapFrame = -1;

  m_initialized = false;
}

void RenderedISFNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
    Edge& edge)
{
  // TODO !! shared passes ?
  // If we have multiple output we likely want the same "state" across all outputs
  // but that does not work if we have e.g. particle compute shaders: each output
  // will make the particles move (or we are duplicating all the particle data)

  // Even with a single output if a node renders to two "edges"..

  // Pipeline creation may have failed and left m_passes empty (same case
  // update() guards against) — don't index [0].
  if(this->m_passes.empty())
    return;

  // Check if we just have one pass (thus nothing to render here).
  if(this->m_passes[0].second.passes.size() == 1)
    return;

  auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
  // Maybe the shader could not be created
  if(it == this->m_passes.end())
    return;

  auto& [passes, altPasses, _] = it->second;

  // Draw the passes
  for(auto it = passes.begin(), end = passes.end() - 1; it != end; ++it)
  {
    auto& pass = *it;
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);
    // TODO : combine all the uniforms..

    auto rt = pass.renderTarget.renderTarget;
    auto pipeline = pass.p.pipeline;
    auto srb = pass.p.srb;
    auto texture = pass.renderTarget.texture;

    // updateBatch ownership transfers to QRhi on beginPass; per-pass state
    // (pipeline/srb/processUBO/renderTarget) is owned by m_passes and released
    // in releaseState() / removeOutputPass(). Nothing to free here.
    // Depth clear follows the shader's declared compare; see
    // depthClearForState(). A fixed 0.0 is the reverse-Z far plane and would
    // reject every fragment under `less`. Merge the pass override the same way
    // createPass() does, so a pass that redeclares the compare gets the clear
    // that goes with it.
    const auto passIdx
        = static_cast<std::size_t>(std::distance(passes.begin(), it));
    const auto& modelPasses = n.descriptor().passes;
    const auto passState
        = passIdx < modelPasses.size()
              ? mergeState(
                    n.descriptor().default_state,
                    modelPasses[passIdx].override_state)
              : n.descriptor().default_state;
    cb.beginPass(rt, Qt::transparent, {depthClearForState(passState), 0}, updateBatch);
    updateBatch = nullptr;
    {
      cb.setGraphicsPipeline(pipeline);
      cb.setShaderResources(srb);

      if(texture)
      {
        cb.setViewport(QRhiViewport(
            0, 0, texture->pixelSize().width(), texture->pixelSize().height()));
      }
      else
      {
        const auto sz = renderer.state.renderSize;
        cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));
      }

      SCORE_ASSERT(!this->m_meshBuffer.buffers.empty());
      SCORE_ASSERT(this->m_meshBuffer.buffers[0].handle->usage().testFlag(
          QRhiBuffer::VertexBuffer));
      m_mesh->draw(m_meshBuffer, cb);
    }
    cb.endPass();

    // Not the last pass: we have to use another resource batch
    updateBatch = renderer.state.rhi->nextResourceUpdateBatch();
  }
}

QRhiGraphicsPipeline::CompareOp RenderedISFNode::depthCompare() const noexcept
{
  // runRenderPass draws passes.back().
  const auto& model = n.descriptor().passes;
  const auto state = model.empty()
                         ? n.descriptor().default_state
                         : mergeState(
                               n.descriptor().default_state,
                               model.back().override_state);
  return state.depth_compare ? toCompareOp(*state.depth_compare)
                             : QRhiGraphicsPipeline::Greater;
}

void RenderedISFNode::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge)
{
  auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
  // Maybe the shader could not be created
  if(it == this->m_passes.end())
    return;
  auto& [passes, altPasses, _] = it->second;

  // Draw the last pass
  const auto& pass = passes.back();
  {
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);
    // TODO : combine all the uniforms..

    auto pipeline = pass.p.pipeline;
    auto srb = pass.p.srb;
    auto texture = pass.renderTarget.texture;

    // No allocations in this scope: this function records draw calls into a
    // command buffer already opened by RenderList::render(). updateBatch is
    // managed by the caller; per-pass state lives in m_passes and is released
    // in releaseState() / removeOutputPass().
    {
      cb.setGraphicsPipeline(pipeline);
      cb.setShaderResources(srb);

      if(texture)
      {
        cb.setViewport(QRhiViewport(
            0, 0, texture->pixelSize().width(), texture->pixelSize().height()));
      }
      else
      {
        const auto sz = renderer.state.renderSize;
        cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));
      }

      m_mesh->draw(m_meshBuffer, cb);
    }
  }

  using namespace std;
  swap(passes, altPasses);

  // Persistent-storage ping-pong. Mutate the shared state exactly once per
  // frame, then re-apply bindings to every SRB across every edge/chain so
  // each draw next frame sees the swapped pointers. Patching only one SRB
  // would leave others referencing stale buffers and read wrong data.
  if(m_lastStorageSwapFrame != renderer.frame)
  {
    m_lastStorageSwapFrame = renderer.frame;
    swapPersistentSSBOsState(m_storage);
    for(auto& [e, p] : m_passes)
    {
      const std::size_t num = p.passes.size();
      for(std::size_t i = 0; i < num; i++)
      {
        auto* mainSrb = p.passes[i].p.srb;
        if(mainSrb)
          reapplyStorageBindings(m_storage, *mainSrb);
        // altPass's SRB aliases the main one for non-persistent passes; skip
        // the second reapply in that case — replaceBuffer is idempotent but
        // srb->create() is not free.
        auto* altSrb = p.altPasses[i].p.srb;
        if(altSrb && altSrb != mainSrb)
          reapplyStorageBindings(m_storage, *altSrb);
      }
    }
  }
}

AudioTextureUpload::AudioTextureUpload()
    : m_fft{128}
    , m_fftSize{128}
{
}

std::size_t AudioTextureUpload::fftSize(std::size_t samples) noexcept
{
  return std::bit_ceil(std::max<std::size_t>(samples, 2));
}

ossia::fft_complex*
AudioTextureUpload::executeFFT(const float* samples, std::size_t count)
{
  const std::size_t n = fftSize(count);
  if(n != m_fftSize)
  {
    m_fft.reset(n);
    m_fftSize = n;
  }
  m_fftInput.assign(n, 0.f);
  std::copy_n(samples, count, m_fftInput.data());
  return m_fft.execute(m_fftInput.data(), n);
}

// An audio input's MAX caps its texture width (shader board U40): a waveform
// is resampled to that many samples, a spectrum averages its bins into that
// many. A smaller natural width is kept as is.
static int audioTextureWidth(int natural, int max) noexcept
{
  return max > 0 ? std::max(1, std::min(natural, max)) : std::max(1, natural);
}

// Linear resampling of n values onto m (m <= n), at the m bucket centres.
static void resampleLinear(const float* in, int n, float* out, int m) noexcept
{
  if(m == n)
  {
    std::copy_n(in, n, out);
    return;
  }
  const double step = double(n) / m;
  for(int i = 0; i < m; i++)
  {
    const double x = std::clamp((i + 0.5) * step - 0.5, 0., double(n - 1));
    const int i0 = int(x);
    const int i1 = std::min(i0 + 1, n - 1);
    const float t = float(x - i0);
    out[i] = in[i0] * (1.f - t) + in[i1] * t;
  }
}

// n spectrum bins averaged into m (m <= n) contiguous groups.
static void averageBins(const float* in, int n, float* out, int m) noexcept
{
  if(m == n)
  {
    std::copy_n(in, n, out);
    return;
  }
  for(int i = 0; i < m; i++)
  {
    const int b0 = int(int64_t(i) * n / m);
    const int b1 = std::max(b0 + 1, int(int64_t(i + 1) * n / m));
    float sum = 0.f;
    for(int b = b0; b < b1; b++)
      sum += in[b];
    out[i] = sum / float(b1 - b0);
  }
}

void AudioTextureUpload::process(
    AudioTexture& audio, QRhiResourceUpdateBatch& res, QRhiTexture* rhiTexture)
{
  switch(audio.mode)
  {
    case AudioTexture::Mode::Waveform:
      processTemporal(audio, res, rhiTexture);
      break;
    case AudioTexture::Mode::FFT:
      processSpectral(audio, res, rhiTexture);
      break;
    case AudioTexture::Mode::Histogram:
      processHistogram(audio, res, rhiTexture);
      break;
  }
}

void AudioTextureUpload::processTemporal(
    AudioTexture& audio, QRhiResourceUpdateBatch& res, QRhiTexture* rhiTexture)
{
  if(audio.channels <= 0)
    return;
  const int samples = int(audio.data.size()) / audio.channels;
  const int width = rhiTexture->pixelSize().width();
  if(width > samples || width <= 0)
    return;
  const std::size_t count = std::size_t(width) * audio.channels;
  if(m_scratchpad.size() < count)
    m_scratchpad.resize(count);
  for(int c = 0; c < audio.channels; c++)
    resampleLinear(
        audio.data.data() + std::size_t(c) * samples, samples,
        m_scratchpad.data() + std::size_t(c) * width, width);
  for(std::size_t i = 0; i < count; i++)
    m_scratchpad[i] = 0.5f + m_scratchpad[i] / 2.f;

  // Texture layout is samples x channels (width x height).
  QRhiTextureSubresourceUploadDescription subdesc(
      m_scratchpad.data(), count * sizeof(float));
  subdesc.setSourceSize(QSize(width, audio.channels));
  QRhiTextureUploadEntry entry{0, 0, subdesc};
  QRhiTextureUploadDescription desc{entry};
  res.uploadTexture(rhiTexture, desc);
}

void AudioTextureUpload::processHistogram(
    AudioTexture& audio, QRhiResourceUpdateBatch& res, QRhiTexture* rhiTexture)
{
  // Size of the audio input buffer
  std::size_t audioInputBufferSize = audio.data.size() / audio.channels;

  // Effective size of the FFT data we want to use (skips DC and nyquist bins;
  // this also matches the texture width picked in updateAudioTexture).
  if(audioInputBufferSize < 4)
    return;
  std::size_t fftSize = AudioTextureUpload::fftSize(audioInputBufferSize) / 2 - 2;
  if(fftSize == 0)
    return;
  const std::size_t width
      = std::min<std::size_t>(fftSize, std::max(1, rhiTexture->pixelSize().width()));
  auto& history = m_histograms[&audio];
  if(history.size() != 240 * width)
    history.assign(240 * width, 0.f);

  // 1. Rotate the history by one row
  std::rotate(history.begin(), history.end() - width, history.end());

  {
    const float dbmax = 0.f;
    const float dbmin = -100.f;
    const float byte_norm = 255.f / (dbmax - dbmin);
    const float norm
        = 2.f / std::max<std::size_t>(audioInputBufferSize / 2 - 2, 1);

    // Histogram treats channel 0 as the source — it's a scrolling
    // spectrogram display and summing / interleaving channels would blur
    // the visualisation.
    const int i = 0;
    {
      const float* inputData = audio.data.data() + i * audioInputBufferSize;
      if(m_scratchpad.size() < audioInputBufferSize)
        m_scratchpad.resize(audioInputBufferSize);
      float* windowed = m_scratchpad.data();
      double current_window_value = 0.;

      // Basic triangular window function on the audio buffer
      double window_increment = 1. / (audioInputBufferSize / 2);
      for(int s = 0; s < (int)(audioInputBufferSize / 2); s++)
      {
        windowed[s] = inputData[s] * current_window_value;
        current_window_value += window_increment;
      }
      for(int s = (int)(audioInputBufferSize / 2); s < (int)audioInputBufferSize; s++)
      {
        current_window_value -= window_increment;
        windowed[s] = inputData[s] * current_window_value;
      }

      // Compute fft. Spectrum is in CCs format — index 0 is DC, the last
      // coefficient is nyquist. Skip both.
      auto spectrum = executeFFT(windowed, audioInputBufferSize);

      m_binRow.resize(fftSize);
      float* outputSpectrum = m_binRow.data();

      // Fill all fftSize slots of the new row: bounds of k=1..fftSize-1 would
      // leave the last two pixels holding a 240-frame-old row's data.
      for(std::size_t k = 0; k < fftSize; k++)
      {
        const std::size_t bin = k + 1; // bins 1..fftSize (skip DC at 0)
        const float float_magnitude
            = std::sqrt(
                  spectrum[bin][0] * spectrum[bin][0]
                  + spectrum[bin][1] * spectrum[bin][1])
              * norm;
        const float float_db = 20.f * std::log10(std::max(float_magnitude, 1e-10f));

        const float magnitude_byte = (float_db - dbmin) * byte_norm;

        // R32F texture with values scaled to [0; 1]
        outputSpectrum[k] = std::clamp(magnitude_byte, 0.f, 255.f) / 255.f;
      }
      averageBins(outputSpectrum, (int)fftSize, history.data(), (int)width);
    }
  }
  // Copy it. setSourceSize makes the row pitch explicit, as processSpectral
  // also does.
  QRhiTextureSubresourceUploadDescription subdesc(
      history.data(), history.size() * sizeof(float));
  subdesc.setSourceSize(QSize((int)width, 240));
  QRhiTextureUploadEntry entry{0, 0, subdesc};
  QRhiTextureUploadDescription desc{entry};
  res.uploadTexture(rhiTexture, desc);
}

void AudioTextureUpload::processSpectral(
    AudioTexture& audio, QRhiResourceUpdateBatch& res, QRhiTexture* rhiTexture)
{
  std::size_t audioBufferSize = audio.data.size() / audio.channels;
  std::size_t fftSize = AudioTextureUpload::fftSize(audioBufferSize) / 2;
  const std::size_t width
      = std::min<std::size_t>(fftSize, std::max(1, rhiTexture->pixelSize().width()));
  std::size_t outputSize = width * audio.channels;

  if(m_scratchpad.size() < outputSize)
    m_scratchpad.resize(outputSize);
  m_binRow.resize(fftSize);

  const float norm = 1. / (2. * audioBufferSize);
  for(int i = 0; i < audio.channels; i++)
  {
    const float* inputData = audio.data.data() + i * audioBufferSize;
    auto spectrum = executeFFT(inputData, audioBufferSize);

    float* outputSpectrum = m_binRow.data();
    for(std::size_t k = 0; k < fftSize; k++)
    {
      outputSpectrum[k]
          = 1.
            * std::sqrt(
                spectrum[k][0] * spectrum[k][0] + spectrum[k][1] * spectrum[k][1])
            * norm;
    }
    averageBins(
        outputSpectrum, (int)fftSize, m_scratchpad.data() + i * width, (int)width);
  }

  // Copy it
  QRhiTextureSubresourceUploadDescription subdesc(
      m_scratchpad.data(), outputSize * sizeof(float));
  subdesc.setSourceSize(QSize(width, audio.channels));

  QRhiTextureUploadEntry entry{0, 0, subdesc};
  QRhiTextureUploadDescription desc{entry};
  res.uploadTexture(rhiTexture, desc);
}

std::optional<Sampler> AudioTextureUpload::updateAudioTexture(
    AudioTexture& audio, RenderList& renderer, char* materialData,
    QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  bool textureChanged = false;
  auto it = audio.samplers.find(&renderer);
  if(it == audio.samplers.end())
  {
    return {};
  }

  auto& rhiSampler = it->second.sampler;
  auto& rhiTexture = it->second.texture;

  // The texture the shader wants for the current (mode, samples, channels)
  // triple. Comparing `curSz.w * curSz.h` against `audio.data.size()` only
  // holds for Waveform, whose W=samples x H=channels layout has
  // pixel_count == raw_sample_count; FFT has half the pixels and Histogram
  // hard-codes H at 240, so both would read as "size changed" every frame and
  // force a destroy+recreate plus a full SRB rebuild in the caller.
  const bool has_data = audio.channels > 0 && !audio.data.empty();
  int samples = 0;
  QSize desired{1, 1};
  if(has_data)
  {
    samples = int(audio.data.size()) / audio.channels;
    switch(audio.mode)
    {
      case AudioTexture::Mode::Waveform:
        desired = {audioTextureWidth(samples, audio.fixedSize), audio.channels};
        break;
      case AudioTexture::Mode::FFT:
        desired = {
            audioTextureWidth(int(fftSize(samples)) / 2, audio.fixedSize),
            audio.channels};
        break;
      case AudioTexture::Mode::Histogram:
        // Histogram is a scrolling spectrogram: rows = frames of FFT history.
        desired = {audioTextureWidth(int(fftSize(samples)) / 2 - 2, audio.fixedSize), 240};
        break;
    }
  }

  const QSize curSz = rhiTexture ? rhiTexture->pixelSize() : QSize{};
  if(curSz != desired || !rhiTexture)
  {
    if(has_data)
    {
      if(rhiTexture)
      {
        // destroy()+create() on the same QRhiTexture wrapper swaps the
        // native handle (VkImage / ID3D12Resource / MTLTexture). Flag
        // the change so the caller re-runs replaceTexture to refresh
        // the SRB's descriptor set binding.
        rhiTexture->destroy();
        rhiTexture->setPixelSize(desired);
        rhiTexture->create();
        textureChanged = true;
      }
      else
      {
        rhiTexture = rhi.newTexture(
            QRhiTexture::R32F, desired, 1, QRhiTexture::Flag{});
        rhiTexture->setName("AudioTextureUpload::rhiTexture");
        auto created = rhiTexture->create();
        SCORE_ASSERT(created);
        textureChanged = true;
      }
    }
    else
    {
      if(rhiTexture)
      {
        // Audio went quiet: drop the texture and fall back to the
        // RenderList's shared emptyTexture via the caller. Never resize
        // the stored rhiTexture in place -- if that pointer aliased
        // `&renderer.emptyTexture()`, a resize would destroy the shared
        // empty texture used by every unbound sampler in every node on this
        // RenderList.
        rhiTexture->destroy();
        rhiTexture->deleteLater();
        rhiTexture = nullptr;
        textureChanged = true;
      }
      // else: stays nullptr; caller already bound emptyTexture on a
      // previous pass. No need to re-fire replaceTexture.
    }
  }

  if(rhiTexture)
  {
    auto sz = rhiTexture->pixelSize();
    auto& uploaded = m_uploadedFrame.try_emplace(&audio, -1).first->second;
    if(sz.width() * sz.height() > 1 && uploaded != renderer.frame)
    {
      uploaded = renderer.frame;
      this->process(audio, res, rhiTexture);
    }
  }

  if(textureChanged)
    return it->second;
  else
    return {};
}

}
