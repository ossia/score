#include <Gfx/Graph/CameraMath.hpp>
#include <Gfx/Graph/MipGeneration.hpp>
#include <Gfx/Graph/CustomMesh.hpp>
#include <cstring>
#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/ReadbackStats.hpp>
#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/RenderedRawRasterPipelineNode.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/SSBO.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/VertexFallbackPool.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/math/math_expression.hpp>

#include <boost/algorithm/string/replace.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>

namespace score::gfx
{
std::atomic<uint64_t>& iterationAttachmentAllocations() noexcept
{
  static std::atomic<uint64_t> n{0};
  return n;
}

namespace
{
//! The MSL form of a shader, whose native binding map says which Metal buffer
//! index each SRB binding actually landed on.
std::optional<QShaderKey> mslKey(const QShader& s) noexcept
{
  for(const auto& k : s.availableShaders())
    if(k.source() == QShader::MslShader)
      return k;
  return std::nullopt;
}

//! Where Qt starts placing vertex buffers in Metal's per-stage buffer table.
//!
//! Mirrors QMetalGraphicsPipelineData::vertexBufferOrigin from the SDK patch
//! qt-patches/qtbase/0001-rhi-metal-vertex-buffer-origin-from-native-buffers:
//! the highest native buffer index the vertex stage occupies, plus the two
//! occupants that are not SRB entries -- the argument buffer holding
//! textures/samplers, and the buffer-size buffer SPIRV-Cross emits for storage
//! buffers -- both of which arrive as native indices in extraBufferBindings.
//!
//! An SRB numbers every resource in one space; only buffers land in that table,
//! and SPIRV-Cross compacts them per stage, so neither the highest SRB binding
//! number nor the count of buffer bindings predicts the origin.
//!
//! Returns -1 when the shader carries no native map, i.e. the mapping is 1:1
//! and Qt's own fallback (maxBinding + 1) applies.
int metalVertexBufferOrigin(
    const QRhiShaderResourceBindings& srb, const QShader& vs) noexcept
{
  const auto key = mslKey(vs);
  if(!key)
    return -1;

  const auto map = vs.nativeResourceBindingMap(*key);
  if(map.isEmpty())
    return -1;

  int top = -1;
  for(auto it = srb.cbeginBindings(), end = srb.cendBindings(); it != end; ++it)
  {
    // Same reinterpret_cast as Utils.cpp's replace*(): the payload lives in a
    // private nested ::Data and the class is a thin wrapper around it.
    const auto* d = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
    switch(d->type)
    {
      case QRhiShaderResourceBinding::UniformBuffer:
      case QRhiShaderResourceBinding::BufferLoad:
      case QRhiShaderResourceBinding::BufferStore:
      case QRhiShaderResourceBinding::BufferLoadStore:
        break;
      default:
        continue;
    }
    if(!d->stage.testFlag(QRhiShaderResourceBinding::VertexStage))
      continue;
    const auto nat = map.constFind(d->binding);
    if(nat != map.constEnd())
      top = std::max(top, nat->first);
  }

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  for(int native : vs.nativeShaderInfo(*key).extraBufferBindings)
    top = std::max(top, native);
#endif

  return top + 1;
}

//! What actually sits in the vertex stage's buffer table, so a refusal names
//! the occupants rather than only their count.
void dumpMetalBufferTable(
    const QRhiShaderResourceBindings& srb, const QShader& vs) noexcept
{
  const auto key = mslKey(vs);
  if(!key)
  {
    qWarning() << "  metal-slot: no MSL variant in this shader";
    return;
  }

  const auto map = vs.nativeResourceBindingMap(*key);
  qWarning() << "  metal-map entries:" << map.size();
  for(auto it = srb.cbeginBindings(), end = srb.cendBindings(); it != end; ++it)
  {
    const auto* d = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
    if(!d->stage.testFlag(QRhiShaderResourceBinding::VertexStage))
      continue;
    const auto nat = map.constFind(d->binding);
    if(nat == map.constEnd())
      continue;
    qWarning() << "  metal-slot" << nat->first << ": srb binding" << d->binding
               << "type" << int(d->type);
  }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  const auto extras = vs.nativeShaderInfo(*key).extraBufferBindings;
  for(auto it = extras.cbegin(); it != extras.cend(); ++it)
    qWarning() << "  metal-slot" << it.value() << ": extra kind" << it.key();
#endif
}

//! Metal shares one 31-entry buffer table per stage between shader resources
//! and vertex buffers, so the vertex buffers start past whatever the resources
//! occupy. Placing one past slot 30 is a hard assertion inside Metal
//! (`buffer index (33) must be < 31`), not a Qt warning, so this refuses the
//! pipeline instead.
bool checkMetalBufferBudget(
    QRhi& rhi, const QRhiShaderResourceBindings& srb,
    const QRhiGraphicsPipeline& ps, const QShader& vs,
    const isf::descriptor& desc) noexcept
{
  if(rhi.backend() != QRhi::Metal)
    return true;

  const auto& layout = ps.vertexInputLayout();
  const int vtx = int(std::distance(layout.cbeginBindings(), layout.cendBindings()));

  int origin = metalVertexBufferOrigin(srb, vs);
  if(origin < 0)
  {
    int maxBinding = -1;
    for(auto it = srb.cbeginBindings(), end = srb.cendBindings(); it != end; ++it)
    {
      const auto* d
          = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
      maxBinding = std::max(maxBinding, d->binding);
    }
    origin = maxBinding + 1;
  }

  const int top = origin + vtx;
  if(top <= 31)
    return true;

  qWarning() << "RawRaster: this shader places its last vertex buffer at Metal"
             << "slot" << (top - 1) << "but the table holds 31 (slots 0-30);"
             << "vertex buffers start at" << origin << "and there are" << vtx
             << "of them. Skipping the pipeline."
             << QString::fromStdString(desc.description);
  dumpMetalBufferTable(srb, vs);
  return false;
}

std::string executionModelType(const isf::descriptor& desc)
{
  std::string et = desc.execution_model.type;
  for(auto& c : et)
    c = (char)std::toupper((unsigned char)c);
  return et;
}

void applyMeshCaps(
    MeshBuffers& mb, const RenderState& state, int multiview,
    bool pipelineBindsTextures) noexcept
{
  mb.baseInstanceSupported = state.caps.baseInstance;
  mb.gpuIndirectSupported
      = state.caps.drawIndirect && !indirectDrawBreaksMultiView(state.api, multiview);
  mb.gpuIndirectMultiSupported = state.caps.drawIndirectMulti;
  mb.gpuIndirectCountSupported
      = state.caps.drawIndirectCount
        && drawIndirectCountUsable(state.api, multiview, pipelineBindsTextures);
}

void warnUnresolvedVertexInputs(
    const QShader& vs, const ossia::geometry& geom, const isf::descriptor& desc)
{
  for(const auto& var : vs.description().inputVariables())
  {
    const std::string_view name(var.name.constData(), var.name.size());
    const isf::vertex_input* entry = nullptr;
    for(const auto& vi : desc.vertex_inputs)
    {
      if(vi.name == name)
      {
        entry = &vi;
        break;
      }
    }
    if(entry && !entry->required)
      continue;
    const std::string_view sem
        = (entry && !entry->semantic.empty()) ? std::string_view(entry->semantic)
                                              : name;
    if(findGeometryAttribute(geom, name, sem))
      continue;
    qWarning().noquote()
        << "RawRaster: required VERTEX_INPUT" << QString::fromUtf8(var.name)
        << "has no matching attribute on the upstream geometry; the draw is skipped."
        << QString::fromStdString(desc.description);
  }
}

}


static const constexpr auto rrp_layer_vs = R"_(#version 450
out gl_PerVertex { vec4 gl_Position; };
void main()
{
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)_";

static const constexpr auto rrp_layer_composite_fs = R"_(#version 450
layout(binding = 0) uniform sampler2D layerColor;
layout(location = 0) out vec4 fragColor;
void main() { fragColor = texelFetch(layerColor, ivec2(gl_FragCoord.xy), 0); }
)_";

static QString rrpLayerClearFs(const isf::layer_state& l)
{
  QString decls, body;
  for(int i = 0; i < int(l.targets.size()); i++)
  {
    const auto& c = l.targets[i].clear;
    decls += QStringLiteral("layout(location = %1) out vec4 o%1;\n").arg(i);
    body += QStringLiteral("  o%1 = vec4(%2, %3, %4, %5);\n")
                .arg(i)
                .arg(double(c[0]), 0, 'g', 9)
                .arg(double(c[1]), 0, 'g', 9)
                .arg(double(c[2]), 0, 'g', 9)
                .arg(double(c[3]), 0, 'g', 9);
  }
  return QStringLiteral("#version 450\n%1void main()\n{\n%2}\n").arg(decls, body);
}

void RenderedRawRasterPipelineNode::LayerTargets::release()
{
  clearTargets.release();
  resolve.release();
  resolveDepth.release();
  for(QRhiResource* r : std::initializer_list<QRhiResource*>{
          readDepthTarget, readDepthPass, resumeTarget, resumePass, renderTarget,
          renderPass, depthPlaceholder, sampler})
    if(r)
      r->deleteLater();
  for(QRhiTexture* t : targets)
    if(t)
      t->deleteLater();
  *this = {};
}

void RenderedRawRasterPipelineNode::releaseLayerTargets(Edge* edge)
{
  auto it = m_layers.find(edge);
  if(it == m_layers.end())
    return;
  it->second.release();
  m_layers.erase(it);
}

void RenderedRawRasterPipelineNode::releaseLayerTargets()
{
  for(auto& [e, t] : m_layers)
    t.release();
  m_layers.clear();
}

TextureRenderTarget RenderedRawRasterPipelineNode::initLayerTargets(
    RenderList& renderer, const TextureRenderTarget& inlet, Edge& edge,
    QRhiResourceUpdateBatch& res)
{
  releaseLayerTargets(&edge);

  QRhi& rhi = *renderer.state.rhi;
  const auto& desc = n.descriptor();
  const auto& l = desc.layer;

  const bool multisample = inlet.colorRenderBuffer != nullptr;
  const bool lastInSink = !edge.sink->edges.empty() && edge.sink->edges.back() == &edge;
  const bool resumable
      = inlet.texture && inlet.renderTarget && inlet.colorAttachmentCount() == 1
        && inlet.renderLayer < 0 && inlet.multiViewCount < 2 && !inlet.depthRenderBuffer
        && inlet.texture->sampleCount() <= 1
        && !(inlet.texture->flags() & (QRhiTexture::TextureArray | QRhiTexture::CubeMap))
        && (!inlet.depthTexture || inlet.depthTexture->sampleCount() <= 1)
        && (multisample ? lastInSink : !inlet.msDepthTexture);
  if(!resumable)
  {
    if(!std::exchange(m_warnedLayerFallback, true))
      qWarning() << "RawRaster: LAYER needs a 2D consumer target with single-sample "
                    "depth, and to be its last cable when it is multisampled; drawing "
                    "its first target directly into it"
                 << QString::fromStdString(desc.description.substr(0, 80));
    return {};
  }

  const QSize size = inlet.texture->pixelSize();
  LayerTargets lt;
  auto fail = [&](const char* what) {
    qWarning() << "RawRaster: LAYER could not create" << what;
    lt.release();
    return TextureRenderTarget{};
  };

  QVarLengthArray<QRhiColorAttachment, 8> attachments;
  for(const auto& t : l.targets)
  {
    auto format = parseOutputFormat(t.format, QRhiTexture::RGBA16F);
    if(!rhi.isTextureFormatSupported(format))
    {
      qWarning() << "RawRaster: LAYER target" << t.name.c_str() << "format"
                 << t.format.c_str() << "is not supported, using rgba16f";
      format = rhi.isTextureFormatSupported(QRhiTexture::RGBA16F) ? QRhiTexture::RGBA16F
                                                                  : QRhiTexture::RGBA8;
    }
    auto* tex = rhi.newTexture(format, size, 1, QRhiTexture::RenderTarget);
    tex->setName(QByteArray("RawRaster::layer::") + t.name.c_str());
    lt.targets.push_back(tex);
    if(!tex->create())
      return fail("a target");
    attachments.push_back(QRhiColorAttachment{tex});
  }

  {
    QRhiTextureRenderTargetDescription rtd;
    rtd.setColorAttachments(attachments.begin(), attachments.end());
    if(inlet.depthTexture)
      rtd.setDepthTexture(inlet.depthTexture);
    lt.renderTarget = rhi.newTextureRenderTarget(
        rtd, QRhiTextureRenderTarget::PreserveDepthStencilContents);
    lt.renderTarget->setName("RawRaster::layer::renderTarget");
    lt.renderPass = lt.renderTarget->newCompatibleRenderPassDescriptor();
    lt.renderTarget->setRenderPassDescriptor(lt.renderPass);
    if(!lt.renderTarget->create())
      return fail("its render target");
  }

  {
    QRhiTextureRenderTargetDescription rtd;
    rtd.setColorAttachments({QRhiColorAttachment{inlet.texture}});
    if(inlet.depthTexture)
      rtd.setDepthTexture(inlet.depthTexture);
    lt.resumeTarget = rhi.newTextureRenderTarget(
        rtd, QRhiTextureRenderTarget::PreserveColorContents
                 | QRhiTextureRenderTarget::PreserveDepthStencilContents);
    lt.resumeTarget->setName("RawRaster::layer::resumeTarget");
    lt.resumePass = lt.resumeTarget->newCompatibleRenderPassDescriptor();
    lt.resumeTarget->setRenderPassDescriptor(lt.resumePass);
    if(!lt.resumeTarget->create())
      return fail("the consumer's resume target");
  }

  if(l.resolve.declared && !l.resolve.depth_input.empty())
  {
    if(inlet.depthTexture)
    {
      QRhiTextureRenderTargetDescription rtd;
      rtd.setColorAttachments({QRhiColorAttachment{inlet.texture}});
      lt.readDepthTarget = rhi.newTextureRenderTarget(
          rtd, QRhiTextureRenderTarget::PreserveColorContents);
      lt.readDepthTarget->setName("RawRaster::layer::readDepthTarget");
      lt.readDepthPass = lt.readDepthTarget->newCompatibleRenderPassDescriptor();
      lt.readDepthTarget->setRenderPassDescriptor(lt.readDepthPass);
      if(!lt.readDepthTarget->create())
        return fail("the consumer's colour target");
      lt.depthInput = inlet.depthTexture;
    }
    else
    {
      lt.depthPlaceholder = rhi.newTexture(QRhiTexture::RGBA8, QSize(1, 1));
      lt.depthPlaceholder->setName("RawRaster::layer::depthPlaceholder");
      if(!lt.depthPlaceholder->create())
        return fail("its depth placeholder");
      QImage farthest(1, 1, QImage::Format_RGBA8888);
      farthest.fill(
          isf::depth_nearer_is_greater(desc) ? QColor(0, 0, 0, 0)
                                             : QColor(255, 255, 255, 255));
      res.uploadTexture(lt.depthPlaceholder, farthest);
      lt.depthInput = lt.depthPlaceholder;
    }
  }

  lt.sampler = rhi.newSampler(
      QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  lt.sampler->setName("RawRaster::layer::sampler");
  if(!lt.sampler->create())
    return fail("its sampler");

  const auto& c0 = l.targets.front().clear;
  lt.clear = QColor::fromRgbF(c0[0], c0[1], c0[2], c0[3]);

  TextureRenderTarget ret;
  ret.texture = lt.targets.front();
  for(std::size_t i = 1; i < lt.targets.size(); i++)
    ret.additionalColorTextures.push_back(lt.targets[i]);
  ret.depthTexture = inlet.depthTexture;
  ret.renderTarget = lt.renderTarget;
  ret.renderPass = lt.renderPass;
  m_layers[&edge] = std::move(lt);
  return ret;
}

void RenderedRawRasterPipelineNode::initLayerResolve(
    RenderList& renderer, LayerTargets& lt, QRhiBuffer* processUBO)
{
  QRhi& rhi = *renderer.state.rhi;
  const auto& desc = n.descriptor();
  const auto& l = desc.layer;
  const auto stage = QRhiShaderResourceBinding::FragmentStage;

  enum class Kind
  {
    Clear,
    Colour,
    Depth
  };
  auto build = [&](const QString& fs, Kind kind,
                   std::span<const QRhiShaderResourceBinding> bindings,
                   QRhiRenderPassDescriptor* rpd,
                   QRhiGraphicsPipeline::TargetBlend blend) -> Pipeline {
    auto [vs, ps] = score::gfx::makeShaders(renderer.state, rrp_layer_vs, fs);
    auto* srb = rhi.newShaderResourceBindings();
    srb->setBindings(bindings.begin(), bindings.end());
    srb->setName("RawRaster::layer::srb");
    if(!srb->create())
    {
      delete srb;
      return {};
    }

    auto* pip = rhi.newGraphicsPipeline();
    pip->setName("RawRaster::layer::pipeline");
    pip->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, ps}});
    pip->setVertexInputLayout({});
    pip->setShaderResourceBindings(srb);
    pip->setRenderPassDescriptor(rpd);
    pip->setSampleCount(1);
    pip->setCullMode(QRhiGraphicsPipeline::None);
    switch(kind)
    {
      case Kind::Clear: {
        QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 8> blends(
            qsizetype(lt.targets.size()));
        pip->setTargetBlends(blends.begin(), blends.end());
        pip->setDepthTest(false);
        pip->setDepthWrite(false);
        break;
      }
      case Kind::Colour:
        pip->setTargetBlends({blend});
        pip->setDepthTest(false);
        pip->setDepthWrite(false);
        break;
      case Kind::Depth: {
        QRhiGraphicsPipeline::TargetBlend noColor;
        noColor.colorWrite = {};
        pip->setTargetBlends({noColor});
        pip->setDepthTest(true);
        pip->setDepthWrite(true);
        pip->setDepthOp(depthCompare());
        break;
      }
    }
    if(!pip->create())
    {
      delete pip;
      delete srb;
      return {};
    }
    return Pipeline{pip, srb};
  };

  // description() returns a copy: the attachment pointer must not outlive it.
  const auto resumeDesc = lt.resumeTarget->description();
  const auto* dst = resumeDesc.colorAttachmentAt(0);
  const bool dstBlends
      = !(dst && dst->texture() && !formatSupportsBlending(dst->texture()->format()));

  try
  {
    if(std::any_of(l.targets.begin(), l.targets.end(), [&](const isf::layer_target& t) {
         return t.clear != l.targets.front().clear;
       }))
      lt.clearTargets = build(rrpLayerClearFs(l), Kind::Clear, {}, lt.renderPass, {});

    if(!l.resolve.declared)
    {
      const QRhiShaderResourceBinding b[]{QRhiShaderResourceBinding::sampledTexture(
          0, stage, lt.targets.front(), lt.sampler)};
      lt.resolve = build(
          QString::fromLatin1(rrp_layer_composite_fs), Kind::Colour, b, lt.resumePass,
          dstBlends ? copyBlendFor(desc, nullptr) : QRhiGraphicsPipeline::TargetBlend{});
    }
    else
    {
      const auto& r = l.resolve;
      QVarLengthArray<QRhiShaderResourceBinding, 12> b;
      // Resolve pipelines render single-sampled (MSAA_SAMPLES, U24).
      b.push_back(QRhiShaderResourceBinding::uniformBuffer(0, stage, &renderer.outputUBO(1)));
      b.push_back(QRhiShaderResourceBinding::uniformBuffer(1, stage, processUBO));
      if(m_uniforms.material)
        b.push_back(QRhiShaderResourceBinding::uniformBuffer(2, stage, m_uniforms.material));
      int binding = 3;
      for(auto* tex : lt.targets)
        b.push_back(
            QRhiShaderResourceBinding::sampledTexture(binding++, stage, tex, lt.sampler));
      if(lt.depthInput)
        b.push_back(QRhiShaderResourceBinding::sampledTexture(
            binding++, stage, lt.depthInput, lt.sampler));

      QRhiGraphicsPipeline::TargetBlend blend;
      if(r.blend)
        blend = toTargetBlend(*r.blend);
      else
        blend = blendFor(
            isf::resolve_alpha(desc), r.composite != isf::composite_mode::unspecified
                                          ? r.composite
                                          : isf::resolve_composite(desc));
      if(!dstBlends)
        blend = {};

      const QString fs = QString::fromStdString(r.fragment);
      lt.resolve = build(
          fs, Kind::Colour, {b.data(), std::size_t(b.size())},
          lt.readDepthPass ? lt.readDepthPass : lt.resumePass, blend);
      if(r.depth_write && lt.resumeTarget->description().depthTexture())
        lt.resolveDepth
            = build(fs, Kind::Depth, {b.data(), std::size_t(b.size())}, lt.resumePass, {});
    }
  }
  catch(const std::exception& e)
  {
    qWarning() << "RawRaster: LAYER resolve shaders:" << e.what();
  }
  if(!lt.resolve.pipeline)
    qWarning() << "RawRaster: LAYER resolve pipeline not created";
}

void RenderedRawRasterPipelineNode::applyLayerState(
    QRhiGraphicsPipeline& ps, bool depthAvailable, bool internal) const
{
  const auto& desc = n.descriptor();
  const auto& l = desc.layer;
  ps.setDepthTest(l.depth_test && depthAvailable);
  ps.setDepthWrite(false);
  ps.setDepthOp(depthCompare());

  QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 8> blends(
      ps.cbeginTargetBlends(), ps.cendTargetBlends());
  const qsizetype count = internal ? qsizetype(l.targets.size()) : 1;
  while(blends.size() < count)
    blends.push_back({});
  blends.resize(count);
  const auto alpha = isf::resolve_alpha(desc);
  for(qsizetype i = 0; i < count; i++)
  {
    const auto& t = l.targets[i];
    if(t.blend)
      blends[i] = toTargetBlend(*t.blend);
    else if(t.composite != isf::composite_mode::unspecified)
      blends[i] = blendFor(alpha, t.composite);
    else if(!isf::declares_blend(desc.default_state))
      blends[i] = blendFor(alpha, isf::composite_mode::over);
    if(internal
       && !formatSupportsBlending(parseOutputFormat(t.format, QRhiTexture::RGBA16F)))
      blends[i].enable = false;
  }
  ps.setTargetBlends(blends.begin(), blends.end());
}

RenderedRawRasterPipelineNode::RenderedRawRasterPipelineNode(
    const ISFNode& node) noexcept
    : score::gfx::NodeRenderer{node}
    , n{const_cast<ISFNode&>(node)}
{
}

void RenderedRawRasterPipelineNode::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  score::gfx::updateInputSamplerFilter(m_tex.inputSamplers, node, input, spec);
}

void RenderedRawRasterPipelineNode::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  // A "RUN_ONCE" shader reads this texture: its passes run again, when it is
  // another texture (the render list points a STATIC, 3D, array or cube input
  // at its source's texture in every frame).
  if(m_runOnceInputs.changed(input, tex, depthTex))
    m_runOnceFrames = 0;

  // Find which image-type sampler index this port corresponds to
  const int sampler_idx = RawPipelineInputTextures::samplerIndexOfPort(node, input);

  // The replaceTexture match key must be the sampler actually in the SRB
  // binding: allSamplers() substitutes m_tex.inputSamplerOverrides[i] when a
  // per-bucket override is present. Same applies to the geometry-buffer
  // sampler rebind further down.
  auto srbKey = [&](int i) -> QRhiSampler* {
    if(ossia::valid_index(i, m_tex.inputSamplerOverrides)
       && m_tex.inputSamplerOverrides[i])
      return m_tex.inputSamplerOverrides[i];
    return m_tex.inputSamplers[i].sampler;
  };

  if(sampler_idx < (int)m_tex.inputSamplers.size())
  {
    auto& sampl = m_tex.inputSamplers[sampler_idx];
    if(score::gfx::retargetSampler(sampl, tex))
    {
      auto* key = srbKey(sampler_idx);
      // The per-invocation SRB pool too (PER_LAYER / PER_MIP / MANUAL
      // COUNT>1 clone the main SRB). QRhi generation-tracking only covers
      // rebuilding the same object, and this swaps to a different
      // QRhiTexture*.
      forEachSrb([&](QRhiShaderResourceBindings& srb) {
        score::gfx::replaceTexture(srb, key, tex);
      });
    }

    if(depthTex
       && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
       && sampler_idx + 1 < (int)m_tex.inputSamplers.size())
    {
      auto& depthSampl = m_tex.inputSamplers[sampler_idx + 1];
      if(depthSampl.texture != depthTex)
      {
        depthSampl.texture = depthTex;
        auto* depthKey = srbKey(sampler_idx + 1);
        forEachSrb([&](QRhiShaderResourceBindings& srb) {
          score::gfx::replaceTexture(srb, depthKey, depthTex);
        });
      }
    }
  }
}

QRhiTexture* RenderedRawRasterPipelineNode::textureForOutput(const Port& output)
{
  if(!m_hasMRT)
    return nullptr;

  const auto& outputs = n.descriptor().outputs;
  const int index = outputDeclarationIndex(n.descriptor(), n, output);
  if(index < 0)
    return nullptr;

  // Depth outputs expose the depth attachment directly: a multi-layer
  // Texture2DArray under EXECUTION_MODEL PER_LAYER, a plain 2D depth
  // texture otherwise. Downstream wires it through
  // SceneResourceRoute(ShadowMapArray) into scene_state.
  if(outputs[index].type == "depth")
    return m_mrtRenderTarget.depthTexture;

  // Color output: index 0 = primary texture, 1+ = additional
  int colorIdx = 0;
  for(int j = 0; j < index; j++)
    if(outputs[j].type != "depth")
      colorIdx++;

  // CUBEMAP + MULTIVIEW shim: the public handle is the CubeMap,
  // not the shadow TextureArray that we actually render into.
  // Consumers bind this as samplerCube; the array-then-copy step is
  // internal.
  if(colorIdx == m_cubeCopyOutputIdx && m_cubeCopyCube)
    return m_cubeCopyCube;

  if(colorIdx == 0)
    return m_mrtRenderTarget.texture;
  if(colorIdx - 1 < (int)m_mrtRenderTarget.additionalColorTextures.size())
    return m_mrtRenderTarget.additionalColorTextures[colorIdx - 1];
  return nullptr;
}

static bool
rasterOutputPremultipliedByEngine(const isf::descriptor& desc, int attachment) noexcept
{
  if(isf::declares_blend(desc.default_state))
    return false;
  if(desc.outputs.empty())
    return attachment == 0 && !desc.fragment_outputs.empty()
           && isf::premultiplied_by_engine(
               isf::resolve_alpha(desc), isf::resolve_composite(desc));
  int colorIndex = 0;
  for(const auto& out : desc.outputs)
  {
    if(out.type == "depth")
      continue;
    if(colorIndex++ == attachment)
      return isf::premultiplied_by_engine(
          isf::resolve_alpha(desc, &out), isf::resolve_composite(desc, &out));
  }
  return false;
}

static QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> rasterSeedBlends(
    const isf::descriptor& desc, const QRhiGraphicsPipeline::TargetBlend& custom,
    int colorAttachmentCount, bool ownTargets)
{
  if(!custom.enable)
    return outputBlends(desc, colorAttachmentCount, ownTargets);
  QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
  for(int i = 0; i < std::max(1, colorAttachmentCount); i++)
  {
    auto b = custom;
    if(rasterOutputPremultipliedByEngine(desc, i))
    {
      if(b.srcColor == QRhiGraphicsPipeline::SrcAlpha)
        b.srcColor = QRhiGraphicsPipeline::One;
      else if(
          b.srcColor != QRhiGraphicsPipeline::Zero
          || b.dstColor == QRhiGraphicsPipeline::SrcColor
          || b.dstColor == QRhiGraphicsPipeline::OneMinusSrcColor)
      {
        static std::atomic_bool warned{false};
        if(!warned.exchange(true))
          qWarning() << "RawRaster: ALPHA straight with COMPOSITE multiply/screen "
                        "premultiplies the colour output before the custom blend; "
                        "blend factors other than a SrcAlpha source see rgb * a.";
      }
    }
    blends.push_back(b);
  }
  return blends;
}

// The generated vertex epilogue mirrors Y on D3D and Metal, and on Vulkan for a
// pass rendering cube faces, which reverses window-space winding and so inverts
// which faces a given FrontFace culls. ModelDisplayNode compensates the same
// mirror the same way; without it a culled model shows its far faces through
// its near ones, which reads as an inverted depth test rather than as a winding
// bug. Swapped under CULL_MODE none too: FrontFace also decides gl_FrontFacing,
// which a two-sided material reads to flip its normal.
static void compensateEpilogueMirror(
    QRhiGraphicsPipeline& ps, score::gfx::GraphicsApi api, const isf::descriptor& desc)
{
  bool mirrored = false;
  switch(api)
  {
    case score::gfx::D3D11:
    case score::gfx::D3D12:
    case score::gfx::Metal:
      mirrored = true;
      break;
    case score::gfx::Vulkan:
      mirrored = isf::renders_cube_faces(desc);
      break;
    default:
      break;
  }
  if(mirrored)
    ps.setFrontFace(
        ps.frontFace() == QRhiGraphicsPipeline::CCW ? QRhiGraphicsPipeline::CW
                                                    : QRhiGraphicsPipeline::CCW);
}



static int topologyFamily(QRhiGraphicsPipeline::Topology t) noexcept
{
  switch(t)
  {
    case QRhiGraphicsPipeline::Points:
      return 0;
    case QRhiGraphicsPipeline::Lines:
    case QRhiGraphicsPipeline::LineStrip:
      return 1;
    case QRhiGraphicsPipeline::Triangles:
    case QRhiGraphicsPipeline::TriangleStrip:
    case QRhiGraphicsPipeline::TriangleFan:
      return 2;
    default:
      return 3;
  }
}

void RenderedRawRasterPipelineNode::warnModeOverridesGeometry(
    std::optional<QRhiGraphicsPipeline::Topology> geometry,
    QRhiGraphicsPipeline::Topology drawn)
{
  if(!geometry || topologyFamily(*geometry) != 2)
    return;
  const int family = topologyFamily(drawn);
  if(family == 2 || std::exchange(m_warnedModeTopology, family) == family)
    return;
  qWarning().noquote()
      << QStringLiteral(
             "RawRaster: the Mode control draws %1 but the cabled geometry is "
             "Triangles; set Mode to Triangles or Geometry, or declare PIPELINE_STATE "
             "TOPOLOGY in the shader")
             .arg(family == 0 ? "Points" : "Lines")
      << QString::fromStdString(n.descriptor().description.substr(0, 80));
}

namespace
{
// The blend fields of the material UBO are the raw values of the blend
// controls, which a cable or an OSC message can set to anything: QRhi asserts
// on (and in release, reaches Q_UNREACHABLE for) a factor or op it doesn't
// know. Out-of-range values fall back to the defaults of the blend controls.
template <typename Material>
QRhiGraphicsPipeline::TargetBlend materialBlend(const Material& mat) noexcept
{
  using P = QRhiGraphicsPipeline;
  auto factor = [](P::BlendFactor f, P::BlendFactor def) {
    const int v = int(f);
    if(v >= int(P::Zero) && v <= int(P::OneMinusSrc1Alpha))
      return f;
    qWarning("RawRaster: blend factor %d out of range, using the default", v);
    return def;
  };
  auto op = [](P::BlendOp o) {
    const int v = int(o);
    if(v >= int(P::Add) && v <= int(P::Max))
      return o;
    qWarning("RawRaster: blend op %d out of range, using Add", v);
    return P::Add;
  };
  P::TargetBlend b;
  b.enable = mat.enable_blend;
  b.srcColor = factor(mat.src_color, P::One);
  b.dstColor = factor(mat.dst_color, P::Zero);
  b.opColor = op(mat.op_color);
  b.srcAlpha = factor(mat.src_alpha, P::One);
  b.dstAlpha = factor(mat.dst_alpha, P::Zero);
  b.opAlpha = op(mat.op_alpha);
  return b;
}
}

void RenderedRawRasterPipelineNode::applyModeTopology(
    QRhiGraphicsPipeline& ps, int mode,
    std::optional<QRhiGraphicsPipeline::Topology> geometry)
{
  switch(mode)
  {
    default:
    case 0:
      setSupportedTopology(ps, QRhiGraphicsPipeline::Triangles);
      break;
    case 1:
      setSupportedTopology(ps, QRhiGraphicsPipeline::Points);
      break;
    case 2:
      setSupportedTopology(ps, QRhiGraphicsPipeline::Lines);
      break;
    case 3:
      setSupportedTopology(ps, geometry.value_or(QRhiGraphicsPipeline::Triangles));
      return;
  }
  warnModeOverridesGeometry(geometry, ps.topology());
}

void RenderedRawRasterPipelineNode::applyPointQuads(
    const RenderList& renderer, QRhiGraphicsPipeline& ps, FallbackBindingPlan& plan)
{
  const auto api = renderer.state.api;
  if((api != GraphicsApi::D3D11 && api != GraphicsApi::D3D12)
     || !isf::raw_raster_point_quads(n.descriptor()))
    return;

  // The generated HLSL vertex stage expands every point into a quad, so the
  // draw must give it 6 vertices per point and the point in the instance
  // index. That is only possible for a plain vertex list or a procedural
  // draw of one instance; anything else keeps the 1-pixel points Direct3D
  // rasterizes, each displaced by the corner offset of vertex 0.
  bool drawable = false;
  if(const auto vc = declaredVertexCount())
    drawable = declaredInstanceCount().value_or(1u) == 1u;
  else if(auto* cm = dynamic_cast<const CustomMesh*>(m_mesh))
    drawable = cm->drawsAsPlainVertexList();
  if(!drawable)
  {
    if(!std::exchange(m_warnedPointQuads, true))
      qWarning().noquote()
          << "RawRaster: points are drawn 1 pixel wide on Direct3D for instanced, "
             "indexed or indirect geometry; gl_PointSize applies to a plain point list"
          << QString::fromStdString(n.descriptor().description.substr(0, 80));
    return;
  }

  // Every binding steps per instance, one point per instance. A binding that
  // already stepped per instance (the REQUIRED:false fallback constants, or
  // the per-instance data of a single instance) must keep reading its first
  // element: give it a step rate no draw reaches.
  const auto layout = ps.vertexInputLayout();
  std::vector<QRhiVertexInputBinding> bindings;
  for(auto it = layout.cbeginBindings(); it != layout.cendBindings(); ++it)
  {
    if(it->classification() == QRhiVertexInputBinding::PerVertex)
      bindings.emplace_back(it->stride(), QRhiVertexInputBinding::PerInstance, 1);
    else
      bindings.emplace_back(
          it->stride(), QRhiVertexInputBinding::PerInstance, 0x7fffffffu);
  }
  QRhiVertexInputLayout quads;
  quads.setBindings(bindings.begin(), bindings.end());
  quads.setAttributes(layout.cbeginAttributes(), layout.cendAttributes());
  ps.setVertexInputLayout(quads);
  setSupportedTopology(ps, QRhiGraphicsPipeline::Triangles);
  // A point is never culled; the quad must not be either, whatever winding
  // the epilogue's mirror compensation selects.
  ps.setCullMode(QRhiGraphicsPipeline::None);
  plan.point_quads = true;
}

bool RenderedRawRasterPipelineNode::refusesBackend(const RenderList& renderer)
{
  // MSL has clip distances but no cull distances, and SPIRV-Cross emits a
  // vertex function that does not compile. Say so once instead of the
  // compiler's errors on every pipeline build; nothing is drawn.
  const auto& desc = n.descriptor();
  if(renderer.state.api == GraphicsApi::Metal && desc.cull_distances > 0)
  {
    if(!m_backendRefusalLogged)
    {
      m_backendRefusalLogged = true;
      qWarning().noquote()
          << "RawRaster: CULL_DISTANCES has no Metal equivalent; this shader is not"
             " drawn on Metal. Cull in the vertex shader instead (move the"
             " primitive out of the clip volume)."
          << QString::fromStdString(desc.description);
    }
    return true;
  }
  return false;
}

void RenderedRawRasterPipelineNode::requestIndirectCommandBuffers(
    QRhiGraphicsPipeline& ps, const QRhi& rhi, const QShader& vs, const QShader& fs)
{
  // Metal's count rung needs indirect command buffers, which need the
  // pipeline flag and refuse a pipeline that binds textures: see
  // drawIndirectCountUsable(). The mesh caps follow what this pipeline does.
  m_drawBindsTextures = shadersBindTextures({&vs, &fs});
  ps.setFlags(ps.flags() | indirectDrawPipelineFlags(rhi));
}

// Configures and creates the graphics pipeline of a draw pass: state from the
// descriptor or the material controls, vertex inputs matched to the mesh,
// shader stages, and the render pass it will draw into. Returns null when the
// pass cannot be built (vertex inputs the geometry does not provide, Metal's
// buffer budget, an emptied mesh, a failed create); the caller then releases
// `bindings` and the process UBO.
QRhiGraphicsPipeline* RenderedRawRasterPipelineNode::buildGraphicsPipeline(
    RenderList& renderer, QRhiResourceUpdateBatch& res, const QShader& v,
    const QShader& s, QRhiShaderResourceBindings& bindings,
    const PipelineChangingMaterial& mat, const GraphicsPipelineRequest& req,
    FallbackBindingPlan& fallbackPlan)
{
  auto& rhi = *renderer.state.rhi;
  auto ps = rhi.newGraphicsPipeline();
  ps->setName(req.name);
  SCORE_ASSERT(ps);

  ps->setSampleCount(req.samples);

  // Multiview: activate the matching view count on the pipeline so that
  // `gl_ViewIndex` in the shader actually picks up the per-view state
  // (mat4[] viewProjection etc., emitted by the ISF layer). Must match
  // the color attachment's setMultiViewCount set in
  // createMultiViewRenderTarget.
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  if(req.multiViewCount > 0)
    ps->setMultiViewCount(req.multiViewCount);
#endif

  // preparePipeline sets the vertex-input layout from the mesh's
  // attributes. Skip for procedural draws (VERTEX_INPUTS: [] +
  // VERTEX_COUNT): the pipeline has no vertex bindings and the draw uses
  // gl_VertexIndex.
  std::optional<QRhiGraphicsPipeline::Topology> geometryTopology;
  if(m_mesh && m_mesh->hasGeometry())
  {
    m_mesh->preparePipeline(*ps);
    geometryTopology = ps->topology();
  }

  // Compute effective pipeline state: the descriptor's PIPELINE_STATE (if
  // any) wins over the legacy material-UBO-driven blend. When no state is
  // declared (empty pipeline_state) we keep the legacy behaviour: blending
  // driven by the material's runtime-editable blend UI + hardcoded depth
  // test/write.
  const auto& desc = n.m_descriptor;
  const bool hasDescriptorState = stateAffectsPipeline(desc.default_state);

  QRhiGraphicsPipeline::TargetBlend customBlend = materialBlend(mat);

  const auto& target = req.target;
  const bool depthAvailable = req.iteratedDepth || (target.depthTexture != nullptr)
                              || (target.depthRenderBuffer != nullptr)
                              || (target.msDepthTexture != nullptr);

  // Seed the blend (the runtime blend UI when enabled, else the
  // ALPHA-derived "over") on every attachment first so that a partial
  // PIPELINE_STATE declaration (e.g. just CULL_MODE) keeps it;
  // applyPipelineState only overrides blend when BLEND was explicitly
  // declared.
  const auto seedBlends
      = rasterSeedBlends(desc, customBlend, req.colorCount, req.sharedTarget);
  ps->setTargetBlends(seedBlends.begin(), seedBlends.end());

  if(hasDescriptorState)
  {
    // New path: pipeline_state drives blend/depth/cull/stencil.
    ps->setDepthTest(true);
    ps->setDepthWrite(true);
    // Reverse-Z project rule (applyPipelineState overrides only if the
    // shader explicitly declares depth_compare).
    ps->setDepthOp(QRhiGraphicsPipeline::Greater);

    applyPipelineState(
        rhi, *ps, desc.default_state, req.colorCount, depthAvailable,
        /*wantsDepthByDefault=*/true);
  }
  else
  {
    // Legacy path: blend from the runtime UI or ALPHA, depth hardcoded on.
    //
    // Depth only when this target actually has a depth attachment: Metal's
    // API validation aborts on a depth-enabled draw with a nil
    // depthAttachment (the modern branch above gets this from
    // applyPipelineState's depthAvailable; this legacy branch has no such
    // call, so ask directly).
    ps->setDepthTest(depthAvailable);
    ps->setDepthWrite(depthAvailable);
    // Reverse-Z project rule.
    ps->setDepthOp(QRhiGraphicsPipeline::Greater);
  }

  if(req.layer)
    applyLayerState(
        *ps,
        target.depthTexture || target.depthRenderBuffer || target.msDepthTexture,
        req.internalLayer);

  // The material 'mode' control seeds the topology, but an EXPLICITLY
  // declared PIPELINE_STATE TOPOLOGY wins -- same precedence rule as
  // blend ("applyPipelineState only overrides blend when BLEND was
  // explicitly declared"). Running the switch below unconditionally would
  // clobber every declared TOPOLOGY -- a RAW_RASTER shader with
  // PIPELINE_STATE {TOPOLOGY: points} would draw triangles
  // (tests/gfx/GfxPointCloudCount.cpp).
  if(!desc.default_state.topology.has_value())
  {
    applyModeTopology(*ps, mat.mode, geometryTopology);
  }

  // Remap vertex inputs by semantic, honouring explicit SEMANTIC overrides
  // declared on VERTEX_INPUTS. Skipped for procedural draws.
  //
  // The fallback-aware overload resolves "REQUIRED: false" inputs missing
  // from upstream geometry to a shared PerInstance identity buffer from the
  // RenderList's pool; with no opt-ins the plan is empty and costs nothing.
  if(m_mesh)
  {
    if(auto* geom = m_mesh->semanticGeometry())
    {
      if(!remapPipelineVertexInputs(
             *ps, v, *geom, n.descriptor(),
             rhi, renderer.vertexFallbackPool(), res, fallbackPlan))
      {
        if(req.sharedTarget)
          qWarning() << "RawRaster::initMRTPass: remapPipelineVertexInputs FAILED";
        warnUnresolvedVertexInputs(v, *geom, n.descriptor());
        delete ps;
        return nullptr;
      }
    }
  }

  applyPointQuads(renderer, *ps, fallbackPlan);

  if(!checkMetalBufferBudget(rhi, bindings, *ps, v, n.descriptor()))
  {
    delete ps;
    return nullptr;
  }

  ps->setShaderStages({{QRhiShaderStage::Vertex, v}, {QRhiShaderStage::Fragment, s}});
  requestIndirectCommandBuffers(*ps, rhi, v, s);
  dropStencilWithoutAttachment(*ps, target.hasStencil(), desc.description);

  ps->setShaderResourceBindings(&bindings);

  SCORE_ASSERT(req.renderPass);
  ps->setRenderPassDescriptor(req.renderPass);

  compensateEpilogueMirror(*ps, renderer.state.api, n.descriptor());

  // A mesh whose geometry was filtered away has an empty vertex-input layout,
  // which cannot satisfy a vertex shader that declares inputs
  // (VUID-VkGraphicsPipelineCreateInfo-Input-07904), and there is nothing to
  // draw. Drop the pass; it is rebuilt when geometry comes back.
  const bool meshEmpty = m_mesh && !m_mesh->hasGeometry();
  if(meshEmpty || !ps->create())
  {
    if(!meshEmpty)
      qDebug() << (req.sharedTarget ? "Warning! MRT Pipeline not created"
                                    : "Warning! Pipeline not created");
    delete ps;
    return nullptr;
  }
  return ps;
}

void RenderedRawRasterPipelineNode::initPass(
    const TextureRenderTarget& inletTarget, RenderList& renderer,
    QRhiResourceUpdateBatch& res, Edge& edge)
{
  auto& model_passes = n.descriptor().passes;
  SCORE_ASSERT(model_passes.size() == 1);

  QRhi& rhi = *renderer.state.rhi;

  TextureRenderTarget renderTarget = inletTarget;
  bool internalLayer = false;
  if(n.descriptor().layer.enabled())
  {
    if(auto layer = initLayerTargets(renderer, inletTarget, edge, res))
    {
      renderTarget = std::move(layer);
      internalLayer = true;
    }
  }
  struct LayerCleanup
  {
    RenderedRawRasterPipelineNode& self;
    Edge& edge;
    bool active;
    ~LayerCleanup()
    {
      if(active && !self.hasOutputPassForEdge(edge))
        self.releaseLayerTargets(&edge);
    }
  } layerCleanup{*this, edge, internalLayer};

  if(refusesBackend(renderer) || m_uniformsFailed)
    return;

  QRhiBuffer* pubo{};
  pubo = rhi.newBuffer(
      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  pubo->setName("RenderedRawRasterPipelineNode::initPass::pubo");
  pubo->create();

  // Create the main pass
  try
  {
    auto [v, s] = score::gfx::makeShaders(
        renderer.state, n.m_vertexS, n.m_fragmentS, n.descriptor().multiview_count);

    auto& mat
        = *reinterpret_cast<PipelineChangingMaterial*>(m_prevPipelineChangingMaterial);

    auto samplers = allSamplers();
    auto additionalBindings = buildRawPipelineBindings(
        rhi, res, renderer.state.renderSize, m_slots, (int)samplers.size(), m_storage,
        m_aux, m_tex, m_uniforms.model,
        QRhiShaderResourceBinding::StageFlag::VertexStage
            | QRhiShaderResourceBinding::StageFlag::FragmentStage);

    auto bindings = createDefaultBindings(
        renderer, renderTarget, pubo, m_uniforms.material, samplers,
        std::span<QRhiShaderResourceBinding>(
            additionalBindings.data(), additionalBindings.size()),
        m_slots.firstSampler);

    // Use the actual RT sample count whenever queryable — never assume
    // renderer.samples() — so the pipeline matches the render target it
    // will be bound to. They can differ if an RT was degraded for
    // samplable-depth + MSAA combos. -1 means the RT didn't carry enough
    // information (placeholder), in which case we trust renderer.samples().
    const int rtSamples = renderTarget.sampleCount();
    const int pipelineSamples = (rtSamples > 0) ? rtSamples : renderer.samples();
    if(rtSamples > 0 && rtSamples != renderer.samples())
    {
      qWarning() << "RawRaster::initPass: RT sampleCount=" << rtSamples
                 << "differs from renderer.samples()=" << renderer.samples();
    }

    FallbackBindingPlan fallbackPlan;
    auto* ps = buildGraphicsPipeline(
        renderer, res, v, s, *bindings, mat,
        {.name = "RenderedRawRasterPipelineNode::initPass::ps",
         .target = renderTarget,
         .renderPass = renderTarget.renderPass,
         .colorCount = renderTarget.colorAttachmentCount(),
         .samples = pipelineSamples,
         .sharedTarget = false,
         .multiViewCount = 0,
         .layer = n.m_descriptor.layer.enabled(),
         .internalLayer = internalLayer},
        fallbackPlan);
    if(!ps)
    {
      delete bindings;
      bindings = nullptr;
    }

    Pipeline pip = {ps, bindings};
    if(pip.pipeline)
    {
      Pass pass{renderTarget, pip, pubo};
      pass.p.plan = std::move(fallbackPlan);
      m_passes.emplace_back(&edge, std::move(pass));
      if(internalLayer)
        if(auto it = m_layers.find(&edge); it != m_layers.end())
          initLayerResolve(renderer, it->second, pubo);
    }
    else
    {
      // The Pass owns both when it is stored; when it is not, both leak.
      delete bindings;
      delete pubo;
    }
  }
  catch(...)
  {
    delete pubo;
  }
}

void RenderedRawRasterPipelineNode::initMRTPass(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  const auto& outputs = n.descriptor().outputs;

  // "RUN_ONCE": the targets created below have nothing in them yet, whoever
  // asked for them (removeOutputPass releases them with the last consumer
  // pass, e.g. when the consumer's own target is rebuilt after a resize).
  m_runOnceFrames = 0;
  m_mrtDrawn = false;
  m_mrtDrawnFrame = -1;

  // Tear down state left by a previous init pass. update() releases
  // m_mrtRenderTarget but not our private per-mip / per-face RT pool or the
  // CUBEMAP+MULTIVIEW shim's cube handle, and an m_mipRTs entry pointing at a
  // freed shadow array crashes NVIDIA's driver inside CmdBeginRenderPass.
  for(auto& e : m_mipRTs)
  {
    if(e.renderTarget)
      e.renderTarget->deleteLater();
    if(e.renderPass)
      e.renderPass->deleteLater();
    if(e.depth)
      e.depth->deleteLater();
    for(auto* t : e.scratch)
      t->deleteLater();
    for(auto* rb : e.msaa)
      rb->deleteLater();
  }
  m_mipRTs.clear();
  m_mipCount = 0;
  m_perLayerDrawn = kLayersUnknown;
  m_perMipViews = 1;

  // PerLayer resources. Both paths keep their per-layer render targets in
  // m_mipRTs (cleared above); the depth path's entries alias the OUTPUT depth
  // array through setDepthLayer and own no depth texture of their own, so
  // entry.depth is null for them. Only the shared placeholder colour is ours.
  if(m_perLayerDummyColor)
  {
    m_perLayerDummyColor->deleteLater();
    m_perLayerDummyColor = nullptr;
  }
  m_perLayerOutputIndex = -1;
  m_perLayerViews = 0;
  m_perLayerIsDepth = false;

  if(m_cubeCopyCube)
  {
    m_cubeCopyCube->deleteLater();
    m_cubeCopyCube = nullptr;
  }
  // m_cubeCopyShadowArray is a pointer into m_mrtRenderTarget's
  // attachments; it's freed by m_mrtRenderTarget.release() in update().
  m_cubeCopyShadowArray = nullptr;
  m_cubeCopyOutputIdx = -1;

  // Per-invocation UBO+SRB pool — rebuilt below against the fresh
  // main SRB once the pipeline is re-created. Leaking these across
  // re-inits would point old SRBs at freed buffers (same failure
  // mode as the stale mip RTs above).
  m_invocations.release();

  // A shader the backend cannot run draws nothing (refusesBackend warns):
  // allocate none of its targets, and publish none for consumers to read
  // uninitialised.
  if(refusesBackend(renderer) || m_uniformsFailed)
    return;

  // Honour OUTPUTS.WIDTH / HEIGHT when declared, otherwise the renderer's
  // render size. A RAW_RASTER_PIPELINE shader has one shared render pass, so
  // every attachment ends up at the size of the first explicitly sized OUTPUT.
  // Unsized outputs inherit it; differing explicit sizes are a shader-author
  // error and are not diagnosed here.
  m_declaredOutputSize = declaredOutputSize();
  QSize sz = m_declaredOutputSize.isValid() ? m_declaredOutputSize
                                            : renderer.state.renderSize;

  // A cube face is square, and every attachment of the pass follows it: the
  // depth attachment, and any other colour output, at the non-square render
  // size would leave the pass with attachments of different sizes.
  {
    const std::string et = executionModelType(n.descriptor());
    const bool hasCube
        = et == "PER_CUBE_FACE"
          || std::any_of(outputs.begin(), outputs.end(), [](const auto& o) {
               return o.is_cubemap;
             });
    if(hasCube)
    {
      const int edge = std::min(sz.width(), sz.height());
      sz = QSize(edge, edge);
    }
  }
  sz = clampToTextureSizeMax(*renderer.state.rhi, sz, "output size");

  // EXECUTION_MODEL resolution. Matters before allocation because
  // PER_MIP forces a MipMapped flag on the target output's texture,
  // PER_CUBE_FACE forces a CubeMap flag. Manual / Single have no
  // effect on allocation — they only influence the render loop in
  // runInitialPasses().
  {
    const auto& em = n.descriptor().execution_model;
    const std::string et = executionModelType(n.descriptor());
    m_executionMode = parseRawPipelineExecutionMode(n.descriptor());

    m_perMipOutputIndex = -1;
    m_perCubeFaceOutputIndex = -1;
    m_perLayerOutputIndex = -1;
    m_perLayerViews = 0;
    m_perLayerIsDepth = false;
    const bool needsTarget = m_executionMode == ExecutionMode::PerMip
                             || m_executionMode == ExecutionMode::PerCubeFace
                             || m_executionMode == ExecutionMode::PerLayer;
    if(needsTarget && !em.target.empty())
    {
      // PER_MIP and PER_CUBE_FACE apply to colour outputs only: depth
      // attachments have no mip chain here and cube depth would need its own
      // path. PER_LAYER takes either, so it walks the raw outputs[] to include
      // depth entries while the other two keep the colour-only walk.
      if(m_executionMode == ExecutionMode::PerLayer)
      {
        for(int i = 0; i < (int)outputs.size(); ++i)
        {
          if(outputs[i].name == em.target)
          {
            m_perLayerOutputIndex = i;
            m_perLayerIsDepth = (outputs[i].type == "depth");
            break;
          }
        }
      }
      else
      {
        int colorIdx = 0;
        for(const auto& out : outputs)
        {
          if(out.type == "depth")
            continue;
          if(out.name == em.target)
          {
            if(m_executionMode == ExecutionMode::PerMip)
              m_perMipOutputIndex = colorIdx;
            else
              m_perCubeFaceOutputIndex = colorIdx;
            break;
          }
          ++colorIdx;
        }
      }
      const bool resolved
          = (m_executionMode == ExecutionMode::PerMip
             && m_perMipOutputIndex >= 0)
            || (m_executionMode == ExecutionMode::PerCubeFace
                && m_perCubeFaceOutputIndex >= 0)
            || (m_executionMode == ExecutionMode::PerLayer
                && m_perLayerOutputIndex >= 0);
      if(!resolved)
      {
        qWarning() << "RawRaster EXECUTION_MODEL=" << et.c_str()
                   << ": TARGET" << QString::fromStdString(em.target)
                   << "not found among outputs — falling back to SINGLE";
        m_executionMode = ExecutionMode::Single;
      }
    }

    // PER_CUBE_FACE + MULTIVIEW on the same shader is redundant:
    // multiview already amplifies one draw into 6 face writes, so
    // iterating per face would collapse back to the same 6 writes.
    // Warn and disable the per-face loop — the cube-copy shim
    // (CUBEMAP + MULTIVIEW) handles everything downstream.
    //
    // ... but only while multiview actually amplifies anything. Where the view
    // index has been lowered to PASSINDEX there is no amplification left, and
    // the explicit per-face loop is the ONLY thing that writes the other five
    // faces, so it is kept there.
    const bool mvLowered = viewIndexNeedsPassIndexFallback(
        renderer.state.api, renderer.state.version,
        n.descriptor().multiview_count);
    if(m_executionMode == ExecutionMode::PerCubeFace
       && n.descriptor().multiview_count >= 2 && !mvLowered)
    {
      qWarning()
          << "RawRaster EXECUTION_MODEL=PER_CUBE_FACE + MULTIVIEW:"
          << n.descriptor().multiview_count
          << "is redundant. Multiview already amplifies one draw to"
             " N faces; PER_CUBE_FACE is for the explicit 6-pass path"
             " without multiview. Disabling PER_CUBE_FACE.";
      m_executionMode = ExecutionMode::Single;
      m_perCubeFaceOutputIndex = -1;
    }

    // MULTIVIEW:N with no EXECUTION_MODEL at all is the common shape -- the
    // shader just declares MULTIVIEW and lets one draw fan out over the layers
    // (syn-cube-six-colors, syn-camera-array-faces). When the view index is
    // lowered, that fan-out is gone and nothing replaces it: the node writes
    // layer 0 and leaves the rest at their clear colour, which reads back as
    // "four of six faces missing" rather than as a disabled feature.
    //
    // Promote such a node to the explicit loop that the lowering assumes:
    // PER_CUBE_FACE for a cube output, PER_LAYER for a plain layered one.
    // Both already exist, already build one render target per layer, and
    // already stamp the invocation index into ProcessUBO::passIndex, which is
    // what the lowered shader reads.
    const int mvDecl = n.descriptor().multiview_count;
    if(mvLowered && mvDecl >= 2 && m_executionMode == ExecutionMode::Single)
    {
      int colorIdx = 0;
      for(int i = 0; i < (int)outputs.size(); ++i)
      {
        const auto& out = outputs[i];
        if(out.type == "depth")
          continue;
        if(out.is_cubemap)
        {
          m_executionMode = ExecutionMode::PerCubeFace;
          m_perCubeFaceOutputIndex = colorIdx;
          break;
        }
        if(out.layers >= mvDecl)
        {
          m_executionMode = ExecutionMode::PerLayer;
          m_perLayerOutputIndex = i;
          m_perLayerIsDepth = false;
          // The loop replaces the views: it runs once per view, not once per
          // layer of the output (shader board R39).
          m_perLayerViews = mvDecl;
          break;
        }
        ++colorIdx;
      }
    }

    // PER_MIP + lowered MULTIVIEW: the view index is a uniform now, so the
    // views have to be iterated explicitly, inside every mip level. Without
    // this each level was drawn once, into layer 0, with the view index
    // reading PASSINDEX = the level: the GGX prefilter wrote face <mip> into
    // face 0 of mip <mip> and left the five other faces black on D3D11 and
    // D3D12 (no specular image-based lighting on any PBR tier there).
    m_perMipViews = 1;
    if(mvLowered && mvDecl >= 2 && m_executionMode == ExecutionMode::PerMip
       && m_perMipOutputIndex >= 0)
    {
      int colorIdx = 0;
      for(const auto& out : outputs)
      {
        if(out.type == "depth")
          continue;
        if(colorIdx == m_perMipOutputIndex)
        {
          const int layers = out.is_cubemap
                                 ? 6
                                 : std::min(
                                     out.layers,
                                     renderer.state.rhi->resourceLimit(
                                         QRhi::TextureArraySizeMax));
          if(layers >= 2)
            m_perMipViews = std::min(mvDecl, layers);
          break;
        }
        ++colorIdx;
      }
    }
  }

  // Layered / multiview detection, same shape as SimpleRenderedISFNode:
  // LAYERS: N on any OUTPUT gives an N-layer texture array; MULTIVIEW: N on the
  // descriptor makes one draw write N views, and requires caps.multiview.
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
  maxLayers = clampToLimit(
      *renderer.state.rhi, QRhi::TextureArraySizeMax, maxLayers, "layer count");

  // MSAA uniform across colour attachments — pick the max SAMPLES declared
  // by any OUTPUT and apply it to the render pass; with none declared, the
  // renderer's own count. Allocated textures stay
  // single-sample and serve as MSAA resolve targets (see SimpleRenderedISF
  // initMRTPass for the full rationale).
  int mrtSamples = 0;
  for(const auto& out : outputs)
    mrtSamples = std::max(mrtSamples, out.samples);
  if(mrtSamples <= 0)
    mrtSamples = std::max(renderer.samples(), 1);
  if(mrtSamples > 1 && !renderer.state.caps.multisampleTexture)
  {
    qWarning() << "RenderedRawRasterPipelineNode: samples=" << mrtSamples
               << "needs a multisample depth texture, which this backend cannot"
               << "create — rendering with samples=1.";
    mrtSamples = 1;
  }

  // Allocate colour + depth textures per declared OUTPUT. Unknown / empty
  // FORMAT falls back to RGBA8 (colour) or D32F (depth). `type: "depth"`
  // skips the standard depth-renderbuffer path and uses this texture as
  // the depth attachment — required for shadow-map passes that want to
  // sample the depth array downstream.
  std::vector<QRhiTexture*> colorTextures;
  QRhiTexture* depthTex = nullptr;

  // Resolve the colour-attachment index of the PER_MIP / PER_CUBE_FACE
  // target up-front (walk order matches the colorTextures[] we're
  // about to build) so the allocation pass can OR in the matching
  // flag only for that texture.
  const int perMipColorIdx
      = (m_executionMode == ExecutionMode::PerMip) ? m_perMipOutputIndex
                                                   : -1;
  const int perCubeFaceColorIdx
      = (m_executionMode == ExecutionMode::PerCubeFace)
            ? m_perCubeFaceOutputIndex
            : -1;
  int colorAllocIdx = 0;
  // Reset the cube-copy shim state; (re)assigned below when an output
  // with CUBEMAP:true + MULTIVIEW:N is encountered.
  m_cubeCopyOutputIdx = -1;
  m_cubeCopyShadowArray = nullptr;
  m_cubeCopyCube = nullptr;

  for(const auto& out : outputs)
  {
    if(out.type == "depth")
    {
      auto depthFmt = score::gfx::parseOutputFormat(out.format, QRhiTexture::D32F);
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
      depthTex->setName(
          ("RenderedRawRasterPipelineNode::MRT::depth::" + out.name).c_str());
      SCORE_ASSERT(depthTex->create());
    }
    else
    {
      auto fmt = score::gfx::parseOutputFormat(out.format, QRhiTexture::RGBA8);
      // UsedAsTransferSource like createRenderTarget's outputs: a consumer
      // may copy or read the output back (validation error on Vulkan
      // otherwise).
      QRhiTexture::Flags flags = QRhiTexture::RenderTarget
                                 | QRhiTexture::UsedWithLoadStore
                                 | QRhiTexture::UsedAsTransferSource;
      const int layers = clampToLimit(
          rhi, QRhi::TextureArraySizeMax,
          std::max({1, out.layers, (wantMultiview ? mvCount : 1),
                    (out.is_cubemap ? 6 : 1)}),
          "layer count");
      // PER_MIP: flag the target output so QRhi allocates the full mip
      // chain. Downstream consumers that care about the mips (prefilter
      // sampling keyed on roughness) need them, and the per-mip render
      // targets built below attach individual levels.
      if(colorAllocIdx == perMipColorIdx)
        flags |= QRhiTexture::MipMapped;

      // GENERATE_MIPS: MipMapped allocation + UsedWithGenerateMips flag
      // so QRhi's generateMips() can filter the base level into the
      // sub-mips at end-of-frame. Orthogonal to PER_MIP (which provides
      // shader-authored per-mip content) — we just need the storage
      // shape + the capability bit.
      if(out.generate_mips)
        flags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
      QRhiTexture* tex = nullptr;

      // CUBEMAP + MULTIVIEW: QRhi forbids multiview on a cube texture, so render
      // into a UsedAsTransferSource 2D TextureArray, which multiview accepts,
      // and stamp a CubeMap alongside for downstream sampling; each array layer
      // is copied into the matching face once the pass ends. Only one output
      // gets the cube-copy treatment.
      const bool wantCubeCopy
          = out.is_cubemap && wantMultiview && m_cubeCopyOutputIdx < 0;

      // PER_CUBE_FACE target: allocate as a real CubeMap (6 implicit
      // layers). setLayer(face) per per-face render target drives each
      // loop iteration. Mutually exclusive with the multiview-cube-copy
      // shim above: PER_CUBE_FACE is an explicit opt-in to the 6-pass
      // behaviour; multiview would collapse the 6 passes back into 1.
      const bool useCubeDirect
          = (colorAllocIdx == perCubeFaceColorIdx)
            || (out.is_cubemap && !wantMultiview);

      if(wantCubeCopy)
      {
        // Cube faces must be square: CUBE_COMPATIBLE images require
        // extent.width == extent.height. Force the face to min(w, h) for
        // non-square render targets and size the shadow array to match, so the
        // multiview draw writes the full face.
        const int face_edge = std::min(sz.width(), sz.height());
        const QSize cubeSz(face_edge, face_edge);

        // The rendered-to shadow array. Multiview-compatible shape, square
        // (matches the cube). UsedAsTransferSource so it can be a
        // copyTexture source.
        QRhiTexture::Flags arrayFlags = flags | QRhiTexture::TextureArray
                                        | QRhiTexture::UsedAsTransferSource;
        tex = rhi.newTextureArray(fmt, 6, cubeSz, 1, arrayFlags);
        tex->setName(
            ("RRPNode::MRT::cubeCopyArray::" + out.name).c_str());
        SCORE_ASSERT(tex->create());
        m_cubeCopyShadowArray = tex;

        // The downstream-visible cube. Same format, no RenderTarget flag -- it
        // is only ever copied into. MipMapped is forwarded so a prefilter chain
        // can be generated downstream, and UsedWithGenerateMips lets the
        // end-of-frame generateMips() reach it; the shadow array is never
        // sampled downstream and needs neither.
        QRhiTexture::Flags cubeFlags = QRhiTexture::CubeMap;
        if(flags & QRhiTexture::MipMapped)
          cubeFlags |= QRhiTexture::MipMapped;
        if(out.generate_mips)
          cubeFlags |= QRhiTexture::UsedWithGenerateMips;
        QRhiTexture* cube = rhi.newTexture(fmt, cubeSz, 1, cubeFlags);
        cube->setName(
            ("RRPNode::MRT::cubeCopyCube::" + out.name).c_str());
        SCORE_ASSERT(cube->create());
        m_cubeCopyCube = cube;
        m_cubeCopyOutputIdx = colorAllocIdx;
      }
      else if(useCubeDirect)
      {
        flags |= QRhiTexture::CubeMap;
        // Square, for the same reason the cube-copy path above is: a cube
        // texture is only complete when all six faces share one square size,
        // and GL reports every FBO an incomplete one is attached to as
        // GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT (Vulkan accepts the non-square
        // allocation).
        const int face_edge = std::min(sz.width(), sz.height());
        // QRhi: a cubemap is allocated via newTexture (not newTextureArray)
        // — its 6 faces are implicit when the CubeMap flag is set. A cube
        // array (multiple cubes) would need newTextureArray + CubeMap, but
        // we only cover single-cube here.
        tex = rhi.newTexture(fmt, QSize(face_edge, face_edge), 1, flags);
      }
      else if(layers > 1)
      {
        flags |= QRhiTexture::TextureArray;
        tex = rhi.newTextureArray(fmt, layers, sz, 1, flags);
      }
      else
      {
        tex = rhi.newTexture(fmt, sz, 1, flags);
      }

      if(!wantCubeCopy)
      {
        tex->setName(
            ("RRPNode::MRT::color::" + out.name).c_str());
        SCORE_ASSERT(tex->create());
      }
      colorTextures.push_back(tex);
      ++colorAllocIdx;
    }
  }

  // Render-target variant picked from the shape of the declared outputs.
  // Raw Raster always ships with depth test/write (3D geometry invariant),
  // so on the common colour-only path we still synthesise a depth target
  // if the shader didn't declare one explicitly.
  if(colorTextures.empty() && depthTex)
  {
    // Depth-only shader (e.g. shadow_cascades.frag). Build the RT AROUND the
    // node-owned depth texture (possibly a TextureArray) instead of letting
    // the helper allocate one and then deleting it while the render pass
    // still references it (use-after-free + never-rendered output texture).
    m_mrtRenderTarget = createDepthOnlyRenderTarget(
        renderer.state, depthTex, mrtSamples, /*samplableDepth=*/true);
  }
  else if(wantMultiview && !colorTextures.empty())
  {
    // Allocate depth for the multiview RT if the shader didn't declare
    // one — createMultiViewRenderTarget expects a matching layered depth
    // or nullptr. Layered depth is cheaper and Vulkan-correct for MV.
    if(!depthTex)
    {
      depthTex = rhi.newTextureArray(
          QRhiTexture::D32F, mvCount, sz, 1,
          QRhiTexture::RenderTarget | QRhiTexture::TextureArray);
      depthTex->setName(
          "RenderedRawRasterPipelineNode::MRT::depthTextureArray (D32F)");
      SCORE_ASSERT(depthTex->create());
    }
    // Attach ALL color textures so attachments == pipeline blend targets.
    m_mrtRenderTarget = createMultiViewRenderTarget(
        renderer.state,
        std::span<QRhiTexture* const>{colorTextures.data(), colorTextures.size()},
        mvCount, depthTex, mrtSamples);
  }
  else if(maxLayers > 1 && !colorTextures.empty())
  {
    // Layered but not multiview — render to layer 0 by default; downstream
    // per-pass LAYER selection (once PASSES loop lands) will pick others.
    // Attach ALL color textures so attachments == pipeline blend targets.
    m_mrtRenderTarget = createLayeredRenderTarget(
        renderer.state,
        std::span<QRhiTexture* const>{colorTextures.data(), colorTextures.size()},
        0, depthTex, mrtSamples);
  }
  else if(!colorTextures.empty())
  {
    // Plain MRT path — single-sample 2D textures, renderbuffer depth if
    // the shader didn't ask for a samplable depth OUTPUT.
    if(depthTex)
    {
      m_mrtRenderTarget = createRenderTarget(
          renderer.state,
          std::span<QRhiTexture* const>{
              colorTextures.data(), colorTextures.size()},
          depthTex, mrtSamples);
    }
    else
    {
      m_mrtRenderTarget.texture = colorTextures[0];
      for(std::size_t i = 1; i < colorTextures.size(); i++)
        m_mrtRenderTarget.additionalColorTextures.push_back(colorTextures[i]);

      // A declared SAMPLES (or the renderer's MSAA) renders into multisample
      // colour buffers that resolve into the output textures; the attachments
      // were single-sampled whatever SAMPLES said (found with shader board U24).
      QList<QRhiColorAttachment> attachments;
      for(auto* tex : colorTextures)
      {
        if(mrtSamples <= 1)
        {
          attachments.append(QRhiColorAttachment(tex));
          continue;
        }
        auto* rb = rhi.newRenderBuffer(
            QRhiRenderBuffer::Color, tex->pixelSize(), mrtSamples, {}, tex->format());
        rb->setName("RenderedRawRasterPipelineNode::MRT::colorRB");
        if(!m_mrtRenderTarget.colorRenderBuffer)
          m_mrtRenderTarget.colorRenderBuffer = rb;
        else
          m_mrtRenderTarget.additionalColorRenderBuffers.push_back(rb);
        SCORE_ASSERT(rb->create());
        QRhiColorAttachment att(rb);
        att.setResolveTexture(tex);
        attachments.append(att);
      }

      QRhiTextureRenderTargetDescription desc;
      desc.setColorAttachments(attachments.begin(), attachments.end());

      // Reverse-Z project rule: D32F float depth. D24 + reverse-Z is strictly
      // worse than standard-Z. Stencil dropped (unused elsewhere).
      // Sample count must match the colour attachments above, or
      // renderTarget->create() fails.
      m_mrtRenderTarget.depthTexture = rhi.newTexture(
          QRhiTexture::D32F, sz, std::max(mrtSamples, 1),
          QRhiTexture::RenderTarget);
      m_mrtRenderTarget.depthTexture->setName(
          "RenderedRawRasterPipelineNode::MRT::depthTexture (D32F)");
      SCORE_ASSERT(m_mrtRenderTarget.depthTexture->create());
      desc.setDepthTexture(m_mrtRenderTarget.depthTexture);

      auto* renderTarget = rhi.newTextureRenderTarget(desc);
      renderTarget->setName("RenderedRawRasterPipelineNode::MRT::renderTarget");
      SCORE_ASSERT(renderTarget);

      auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
      renderPass->setName("RenderedRawRasterPipelineNode::MRT::renderPass");
      SCORE_ASSERT(renderPass);

      renderTarget->setRenderPassDescriptor(renderPass);
      SCORE_ASSERT(renderTarget->create());

      m_mrtRenderTarget.renderTarget = renderTarget;
      m_mrtRenderTarget.renderPass = renderPass;
    }
  }
  else
  {
    return;
  }

  // Transient attachments shared by the iterations of one size, per
  // attachment index (two attachments of one pass never share).
  struct SharedColor
  {
    int attachment;
    QSize size;
    QRhiTexture::Format format;
    QRhiTexture* texture;
  };
  struct SharedMsaa
  {
    int attachment;
    QSize size;
    QRhiTexture::Format format;
    QRhiRenderBuffer* buffer;
  };
  std::vector<SharedColor> sharedStandIns;
  std::vector<SharedMsaa> sharedMsaa;
  std::vector<std::pair<QSize, QRhiTexture*>> sharedDepth;
  std::vector<char> standInWarned(colorTextures.size(), 0);

  // The colour attachments of one PER_MIP / PER_CUBE_FACE / PER_LAYER
  // iteration: every colour output, at its own location, so the shader's
  // outputs and their blend entries keep their identity (shader board R18 /
  // R31: only the target was attached, and blend entry 0 applied to it). The
  // target gets the iterated subresource; another output the same layer or
  // level when its shape allows it, itself when its size matches, else a
  // scratch texture whose writes are discarded, with a warning. A multiview
  // iteration keeps the target alone: every attachment would need the view
  // count.
  auto iterationColors = [&](int targetIdx, const QRhiColorAttachment& target,
                             QSize size, int level, int layer,
                             std::vector<QRhiTexture*>& scratch) {
    QList<QRhiColorAttachment> out;
    if(wantMultiview)
    {
      out.append(target);
      return out;
    }
    for(int c = 0; c < (int)colorTextures.size(); c++)
    {
      if(c == targetIdx)
      {
        out.append(target);
        continue;
      }
      QRhiTexture* tex = colorTextures[c];
      const bool cube = tex->flags().testFlag(QRhiTexture::CubeMap);
      const bool array = tex->flags().testFlag(QRhiTexture::TextureArray);
      const int layers = cube ? 6 : array ? tex->arraySize() : 1;
      const QSize base = tex->pixelSize();
      QRhiColorAttachment att(tex);
      if(layer >= 0 && (cube || array) && layer < layers && base == size)
      {
        att.setLayer(layer);
        out.append(att);
      }
      else if(
          level > 0 && !cube && !array && tex->flags().testFlag(QRhiTexture::MipMapped)
          && level < rhi.mipLevelsForSize(base)
          && QSize(std::max(1, base.width() >> level), std::max(1, base.height() >> level))
                 == size)
      {
        att.setLevel(level);
        out.append(att);
      }
      else if(!cube && !array && level <= 0 && base == size)
      {
        out.append(att);
      }
      else
      {
        // One stand-in per output and size serves every iteration of that
        // size; the first iteration's entry owns it.
        QRhiTexture* stand{};
        for(const auto& s : sharedStandIns)
          if(s.attachment == c && s.size == size && s.format == tex->format())
            stand = s.texture;
        if(!stand)
        {
          stand = rhi.newTexture(tex->format(), size, 1, QRhiTexture::RenderTarget);
          stand->setName("RRPNode::MRT::iterationScratch");
          SCORE_ASSERT(stand->create());
          scratch.push_back(stand);
          sharedStandIns.push_back({c, size, tex->format(), stand});
        }
        out.append(QRhiColorAttachment(stand));
        if(c < (int)standInWarned.size() && !std::exchange(standInWarned[c], char(1)))
          qWarning().noquote()
              << "RawRaster EXECUTION_MODEL: colour output" << c
              << "does not match the iterated target's size or shape; its"
                 " writes are discarded in those iterations.";
      }
    }
    return out;
  };

  // The sample count of the iterations: the target's SAMPLES (or the
  // renderer's MSAA), as for a single pass. Each attachment then renders into
  // a multisample colour buffer that resolves into its level / layer / face
  // (shader board R31: the iterations were single-sampled whatever SAMPLES
  // said). Multiview iterations stay single-sampled.
  const int iterSamples = wantMultiview ? 1 : std::max(mrtSamples, 1);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  const bool resolvesIntoLevels
      = rhi.backend() != QRhi::D3D11 && rhi.backend() != QRhi::D3D12;
#else
  const bool resolvesIntoLevels = rhi.backend() != QRhi::D3D11;
#endif
  auto multisample = [&](QList<QRhiColorAttachment>& colors, QSize size,
                         std::vector<QRhiRenderBuffer*>& rbs,
                         std::vector<QRhiTexture*>& scratch,
                         std::vector<MipRT::ResolveCopy>& copies) {
    if(iterSamples <= 1)
      return;
    for(int c = 0; c < (int)colors.size(); c++)
    {
      auto& att = colors[c];
      QRhiTexture* tex = att.texture();
      if(!tex)
        continue;
      // The iterations are passes one after the other, each clearing its
      // attachments: one multisample buffer per attachment and size serves
      // them all (they were one per iteration: 6 x outputs for a cube). The
      // first iteration's entry owns it.
      QRhiRenderBuffer* rb{};
      for(const auto& s : sharedMsaa)
        if(s.attachment == c && s.size == size && s.format == tex->format())
          rb = s.buffer;
      if(!rb)
      {
        rb = rhi.newRenderBuffer(
            QRhiRenderBuffer::Color, size, iterSamples, {}, tex->format());
        rb->setName("RRPNode::MRT::iterationMSAA");
        SCORE_ASSERT(rb->create());
        iterationAttachmentAllocations()++;
        rbs.push_back(rb);
        sharedMsaa.push_back({c, size, tex->format(), rb});
      }
      QRhiColorAttachment ms(rb);
      if(att.level() > 0 && !resolvesIntoLevels)
      {
        auto* resolved = rhi.newTexture(tex->format(), size, 1, QRhiTexture::RenderTarget);
        resolved->setName("RRPNode::MRT::iterationResolve");
        SCORE_ASSERT(resolved->create());
        iterationAttachmentAllocations()++;
        scratch.push_back(resolved);
        copies.push_back({resolved, tex, att.level(), att.layer()});
        ms.setResolveTexture(resolved);
      }
      else
      {
        ms.setResolveTexture(tex);
        ms.setResolveLayer(att.layer());
        ms.setResolveLevel(att.level());
      }
      att = ms;
    }
  };

  // The depth of one iteration. The depth OUTPUT the shader declares is
  // attached by the iterations whose size and shape it matches: level 0 of a
  // PER_MIP target the size of a 2D depth output, layer i of a PER_LAYER
  // colour target for a depth array of as many layers (shader board R31: every
  // iteration drew into a scratch depth and the published one was never
  // written). Any other iteration gets a scratch depth, of the published
  // depth's format so every iteration's render pass stays compatible with the
  // pipeline's. Returns the scratch texture, which the entry owns, or null.
  const QRhiTexture::Format iterDepthFormat
      = (!wantMultiview && depthTex) ? depthTex->format() : QRhiTexture::D32F;
  bool publishedDepthAttached = false;
  auto iterationDepth = [&](QRhiTextureRenderTargetDescription& desc, QSize size,
                            int level, int layer, int layerCount,
                            const std::string& name) -> QRhiTexture* {
    if(!wantMultiview && depthTex && depthTex->pixelSize() == size && level <= 0
       && std::max(1, depthTex->sampleCount()) == iterSamples
       && !depthTex->flags().testFlag(QRhiTexture::CubeMap))
    {
      const bool array = depthTex->flags().testFlag(QRhiTexture::TextureArray);
      if(!array && layer < 0)
      {
        desc.setDepthTexture(depthTex);
        publishedDepthAttached = true;
        return nullptr;
      }
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      // Below 6.12 there is no setDepthLayer: a layered iteration falls
      // through to a scratch depth, as the per-layer path below does.
      if(array && layer >= 0 && depthTex->arraySize() == layerCount)
      {
        desc.setDepthTexture(depthTex);
        desc.setDepthLayer(layer);
        publishedDepthAttached = true;
        return nullptr;
      }
#endif
    }
    // One scratch depth per size serves every iteration of that size; the
    // first iteration's entry owns it.
    for(const auto& [s, tex] : sharedDepth)
      if(s == size)
      {
        desc.setDepthTexture(tex);
        return nullptr;
      }
    auto* scratch = rhi.newTexture(
        iterDepthFormat, size, iterSamples, QRhiTexture::RenderTarget);
    scratch->setName(name.c_str());
    SCORE_ASSERT(scratch->create());
    iterationAttachmentAllocations()++;
    sharedDepth.emplace_back(size, scratch);
    desc.setDepthTexture(scratch);
    return scratch;
  };

  // PER_CUBE_FACE: one render target per cube face, each attaching the same
  // cube texture via setLayer(i). Structurally the PER_MIP path with a CubeMap
  // target; m_mipRTs is reused as storage, its index meaning face here and mip
  // level there. Mutually exclusive with PER_MIP.
  if(m_executionMode == ExecutionMode::PerCubeFace
     && m_perCubeFaceOutputIndex >= 0 && !colorTextures.empty())
  {
    QRhiTexture* targetTex
        = (m_perCubeFaceOutputIndex == 0)
              ? m_mrtRenderTarget.texture
              : (m_perCubeFaceOutputIndex - 1
                         < (int)m_mrtRenderTarget.additionalColorTextures.size()
                     ? m_mrtRenderTarget.additionalColorTextures
                           [m_perCubeFaceOutputIndex - 1]
                     : nullptr);

    if(targetTex)
    {
      m_mipCount = 6;  // m_mipCount stores invocation count for the loop
      m_mipRTs.reserve(6);
      const QSize faceSize = targetTex->pixelSize();

      for(int face = 0; face < 6; ++face)
      {
        QRhiColorAttachment color(targetTex);
        color.setLayer(face);
        // No multiview here: PER_CUBE_FACE opts into per-pass cube
        // rendering explicitly. Multiview + cubemap is forbidden by
        // QRhi anyway.

        std::vector<QRhiTexture*> scratch;
        std::vector<QRhiRenderBuffer*> msaa;
        auto colors = iterationColors(
            m_perCubeFaceOutputIndex, color, faceSize, -1, face, scratch);
        std::vector<MipRT::ResolveCopy> copies;
        multisample(colors, faceSize, msaa, scratch, copies);
        QRhiTextureRenderTargetDescription faceDesc;
        faceDesc.setColorAttachments(colors.begin(), colors.end());
        QRhiTexture* faceDepth = iterationDepth(
            faceDesc, faceSize, -1, face, 6,
            "RRPNode::MRT::perCubeFaceDepth::" + std::to_string(face));

        auto* faceRT = rhi.newTextureRenderTarget(faceDesc);
        faceRT->setName(
            ("RRPNode::MRT::perCubeFaceRT::"
             + std::to_string(face))
                .c_str());
        auto* faceRP = faceRT->newCompatibleRenderPassDescriptor();
        faceRP->setName(
            ("RRPNode::MRT::perCubeFaceRP::"
             + std::to_string(face))
                .c_str());
        faceRT->setRenderPassDescriptor(faceRP);
        SCORE_ASSERT(faceRT->create());

        MipRT entry;
        entry.renderTarget = faceRT;
        entry.renderPass = faceRP;
        entry.depth = faceDepth;
        entry.colorCount = (int)colors.size();
        entry.scratch = std::move(scratch);
        entry.msaa = std::move(msaa);
        entry.resolveCopies = std::move(copies);
        entry.samples = iterSamples;
        m_mipRTs.push_back(std::move(entry));
      }
    }
    else
    {
      qWarning() << "RawRaster EXECUTION_MODEL=PER_CUBE_FACE: could not "
                    "resolve target texture — falling back to SINGLE";
      m_executionMode = ExecutionMode::Single;
    }
  }

  // PER_MIP: one render target per mip level of the target output, attached via
  // setLevel(i); runInitialPasses iterates them in order and injects the mip
  // index as ProcessUBO.passIndex. Multiview propagates: with MULTIVIEW:6 each
  // mip's attachment also carries setMultiViewCount(6). Depth is a per-mip
  // single-sample D32F so the render-pass contract is the same at every level.
  if(m_executionMode == ExecutionMode::PerMip && m_perMipOutputIndex >= 0
     && !colorTextures.empty())
  {
    QRhiTexture* targetTex
        = (m_perMipOutputIndex == 0)
              ? m_mrtRenderTarget.texture
              : (m_perMipOutputIndex - 1
                         < (int)m_mrtRenderTarget.additionalColorTextures.size()
                     ? m_mrtRenderTarget.additionalColorTextures
                           [m_perMipOutputIndex - 1]
                     : nullptr);

    if(targetTex)
    {
      QSize baseSize = targetTex->pixelSize();
      // MAX, not min. Qt allocates the chain from the LARGER dimension --
      // mipLevelsForSize is floor(log2(max(w, h))) + 1 --
      // so deriving the number of passes from the smaller one leaves the tail
      // of a rectangular target unwritten: a 128x8 PER_MIP output has 8 levels
      // allocated, and deriving 4 from min(w, h) would leave levels 4..7
      // holding whatever the freshly allocated texture came up with.
      //
      // The per-mip viewport below already clamps each axis independently, so
      // the extra passes are well-defined once they run.
      const int mipCount = rhi.mipLevelsForSize(baseSize);
      m_mipCount = mipCount;
      const int views = m_perMipViews;
      m_mipRTs.reserve(mipCount * views);

      for(int rtIndex = 0; rtIndex < mipCount * views; ++rtIndex)
      {
        const int i = rtIndex / views;
        const int view = rtIndex % views;
        QSize mipSize(
            std::max(1, baseSize.width() >> i),
            std::max(1, baseSize.height() >> i));

        QRhiColorAttachment color(targetTex);
        color.setLevel(i);
        if(views > 1)
          color.setLayer(view);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        if(wantMultiview)
          color.setMultiViewCount(mvCount);
#endif

        // Depth must match the multiview shape: a plain 2D depth attachment
        // against a multiview colour attachment fails QRhi's render-pass compat
        // check. Each mip gets its own depth so the attachment size matches the
        // colour attachment's mip-i size.
        QRhiTexture* mipDepth = nullptr;
        if(wantMultiview)
        {
          mipDepth = rhi.newTextureArray(
              QRhiTexture::D32F, mvCount, mipSize, 1,
              QRhiTexture::RenderTarget | QRhiTexture::TextureArray);
        }
        if(mipDepth)
        {
          mipDepth->setName(
              ("RenderedRawRasterPipelineNode::MRT::perMipDepth::"
               + std::to_string(rtIndex))
                  .c_str());
          SCORE_ASSERT(mipDepth->create());
        }

        std::vector<QRhiTexture*> scratch;
        std::vector<QRhiRenderBuffer*> msaa;
        auto colors = iterationColors(
            m_perMipOutputIndex, color, mipSize, i, views > 1 ? view : -1, scratch);
        std::vector<MipRT::ResolveCopy> copies;
        multisample(colors, mipSize, msaa, scratch, copies);
        QRhiTextureRenderTargetDescription mipDesc;
        mipDesc.setColorAttachments(colors.begin(), colors.end());
        if(mipDepth)
          mipDesc.setDepthTexture(mipDepth);
        else
          mipDepth = iterationDepth(
              mipDesc, mipSize, i, views > 1 ? view : -1, views,
              "RenderedRawRasterPipelineNode::MRT::perMipDepth::"
                  + std::to_string(rtIndex));

        auto* mipRT = rhi.newTextureRenderTarget(mipDesc);
        mipRT->setName(
            ("RenderedRawRasterPipelineNode::MRT::perMipRT::"
             + std::to_string(rtIndex))
                .c_str());
        auto* mipRP = mipRT->newCompatibleRenderPassDescriptor();
        mipRP->setName(
            ("RenderedRawRasterPipelineNode::MRT::perMipRP::"
             + std::to_string(rtIndex))
                .c_str());
        mipRT->setRenderPassDescriptor(mipRP);
        const bool multiviewLevel = wantMultiview && i > 0;
        if(multiviewLevel)
          takeOpenGLErrors(rhi);
        SCORE_ASSERT(mipRT->create());
        // Mesa refuses several views of a mip level above 0 (llvmpipe 25.2.8:
        // GL_INVALID_OPERATION). The depth of the target alone makes a
        // complete framebuffer, so nothing else fails: the level stays empty.
        if(multiviewLevel && takeOpenGLErrors(rhi))
        {
          static std::atomic_flag said;
          if(!said.test_and_set())
            qWarning().nospace()
                << "RawRaster EXECUTION_MODEL=PER_MIP + MULTIVIEW: this OpenGL "
                   "driver cannot draw several views into mip level "
                << i
                << ". The levels above 0 stay empty, for this shader and any other "
                   "of that kind (prefiltered environments: no blurred "
                   "reflections). SCORE_GFX_DISABLE_MULTIVIEW=1 draws the views "
                   "one by one.";
        }

        MipRT entry;
        entry.renderTarget = mipRT;
        entry.renderPass = mipRP;
        entry.depth = mipDepth;
        entry.colorCount = (int)colors.size();
        entry.scratch = std::move(scratch);
        entry.msaa = std::move(msaa);
        entry.resolveCopies = std::move(copies);
        entry.samples = iterSamples;
        m_mipRTs.push_back(std::move(entry));
      }
    }
    else
    {
      qWarning() << "RawRaster EXECUTION_MODEL=PER_MIP: could not resolve "
                    "target texture — falling back to SINGLE";
      m_executionMode = ExecutionMode::Single;
    }
  }

  // PER_LAYER: one render target per layer of the target output's TextureArray;
  // runInitialPasses iterates them in order and injects the layer index as
  // ProcessUBO.passIndex. Drives shadow_cascades.
  //
  // A COLOR target works like PER_CUBE_FACE with a variable layer count:
  // m_mipRTs holds N entries bound via setLayer(i), with a per-layer 2D D32F
  // depth so attachment shapes stay consistent.
  //
  // A DEPTH target works the same way from Qt 6.12, which added
  // QRhiTextureRenderTargetDescription::setDepthLayer: each layer gets its own
  // render target attaching layer i of the OUTPUT depth array directly.
  //
  // Rendering to a scratch 2D D32F and copyTexture()-ing it into layer i is
  // not an option on any backend: QRhi::copyTexture is colour-only --
  // qrhivulkan.cpp:4782 and :4792 set VK_IMAGE_ASPECT_COLOR_BIT
  // unconditionally (VUID-vkCmdCopyImage-aspectMask-00142/00143), and the GL
  // path attaches the source to GL_COLOR_ATTACHMENT0 -- so the depth array
  // comes back cleared.
  if(m_executionMode == ExecutionMode::PerLayer && m_perLayerOutputIndex >= 0)
  {
    const auto& targetOut = outputs[m_perLayerOutputIndex];
    int layerCount = std::clamp(
        targetOut.layers, 1,
        std::max(1, renderer.state.rhi->resourceLimit(QRhi::TextureArraySizeMax)));
    if(m_perLayerViews > 0)
      layerCount = std::min(layerCount, m_perLayerViews);

    if(m_perLayerIsDepth)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      // depthTex is the OUTPUT array (allocated as Texture2DArray earlier when
      // maxLayers > 1). Each layer gets a render target that attaches it
      // directly, so the pass writes the real destination and nothing is
      // copied anywhere.
      if(depthTex && layerCount > 1)
      {
        // Mirror createDepthOnlyRenderTarget's attachment shape, since the
        // pipeline is built against the render pass that helper produced and
        // must stay compatible with these. It attaches a dummy RGBA8 colour
        // alongside the depth, required by GLES and harmless elsewhere.
        //
        // SIZED TO THE RENDER EXTENT, NOT 1x1: the Vulkan backend derives the
        // framebuffer and renderArea from the FIRST colour attachment whenever
        // colorAttCount > 0 (qrhivulkan.cpp:8619-8620, :8782-8783) and only
        // falls back to the depth texture's size at colorAttCount == 0, so a
        // 1x1 dummy clamps every cascade to one pixel. The same constraint is
        // written into createDepthOnlyRenderTarget (Utils.cpp:1586-1590). One
        // texture is shared by all N targets: it is never written or read.
        m_perLayerDummyColor = rhi.newTexture(
            QRhiTexture::RGBA8, sz, 1, QRhiTexture::RenderTarget);
        m_perLayerDummyColor->setName(
            ("RRPNode::MRT::perLayerDummyColor::" + targetOut.name).c_str());
        SCORE_ASSERT(m_perLayerDummyColor->create());

        m_mipRTs.reserve(layerCount);
        for(int layer = 0; layer < layerCount; ++layer)
        {
          QRhiTextureRenderTargetDescription layerDesc;
          {
            QRhiColorAttachment color0(m_perLayerDummyColor);
            layerDesc.setColorAttachments({color0});
          }
          layerDesc.setDepthTexture(depthTex);
          layerDesc.setDepthLayer(layer);

          auto* layerRT = rhi.newTextureRenderTarget(layerDesc);
          layerRT->setName(
              ("RRPNode::MRT::perLayerDepthRT::" + std::to_string(layer))
                  .c_str());
          auto* layerRP = layerRT->newCompatibleRenderPassDescriptor();
          layerRP->setName(
              ("RRPNode::MRT::perLayerDepthRP::" + std::to_string(layer))
                  .c_str());
          layerRT->setRenderPassDescriptor(layerRP);
          SCORE_ASSERT(layerRT->create());

          MipRT entry;
          entry.renderTarget = layerRT;
          entry.renderPass = layerRP;
          // The depth is the OUTPUT array, owned by m_mrtRenderTarget: this
          // entry only points at one of its layers and must not free it.
          entry.depth = nullptr;
          m_mipRTs.push_back(entry);
        }

        m_mipCount = layerCount;  // reuse for invocation count
      }
      else
      {
        qDebug()
            << "RawRaster EXECUTION_MODEL=PER_LAYER: depth target"
            << QString::fromStdString(targetOut.name)
            << "needs LAYERS > 1 — falling back to SINGLE";
        m_executionMode = ExecutionMode::Single;
      }
#else
      // Below Qt 6.12 there is no per-layer depth attachment, and no working
      // substitute: copyTexture is colour-only, so a scratch-then-copy shim
      // leaves the cascade array cleared and the shadows gone. Refuse the mode
      // out loud instead. Releases target Qt 6.12+.
      qWarning()
          << "RawRaster EXECUTION_MODEL=PER_LAYER: depth target"
          << QString::fromStdString(targetOut.name)
          << "requires Qt 6.12 or newer (QRhiTextureRenderTargetDescription::"
             "setDepthLayer); this build is"
          << QT_VERSION_STR
          << "- the per-layer depth cascade is DISABLED for this node. "
             "Cascaded shadows will not render.";
      m_executionMode = ExecutionMode::Single;
#endif
    }
    else
    {
      // Color path. Resolve the colour-attachment index from the raw
      // outputs[] index (depth entries don't take a colour slot).
      int colorIdx = 0;
      for(int j = 0; j < m_perLayerOutputIndex; ++j)
        if(outputs[j].type != "depth")
          ++colorIdx;

      QRhiTexture* targetTex
          = (colorIdx == 0)
                ? m_mrtRenderTarget.texture
                : (colorIdx - 1
                           < (int)m_mrtRenderTarget.additionalColorTextures.size()
                       ? m_mrtRenderTarget.additionalColorTextures[colorIdx - 1]
                       : nullptr);

      if(targetTex && layerCount > 1)
      {
        const QSize layerSize = targetTex->pixelSize();
        m_mipCount = layerCount;
        m_mipRTs.reserve(layerCount);

        for(int layer = 0; layer < layerCount; ++layer)
        {
          QRhiColorAttachment color(targetTex);
          color.setLayer(layer);

          // Per-layer 2D depth — same rationale as PER_CUBE_FACE: depth
          // attachment size must match the colour attachment, and a
          // layered depth here would force multi-view shape against a
          // single-layer colour binding.

          std::vector<QRhiTexture*> scratch;
          std::vector<QRhiRenderBuffer*> msaa;
          auto colors
              = iterationColors(colorIdx, color, layerSize, -1, layer, scratch);
          std::vector<MipRT::ResolveCopy> copies;
          multisample(colors, layerSize, msaa, scratch, copies);
          QRhiTextureRenderTargetDescription layerDesc;
          layerDesc.setColorAttachments(colors.begin(), colors.end());
          QRhiTexture* layerDepth = iterationDepth(
              layerDesc, layerSize, -1, layer, layerCount,
              "RRPNode::MRT::perLayerDepth::" + std::to_string(layer));

          auto* layerRT = rhi.newTextureRenderTarget(layerDesc);
          layerRT->setName(
              ("RRPNode::MRT::perLayerRT::" + std::to_string(layer))
                  .c_str());
          auto* layerRP = layerRT->newCompatibleRenderPassDescriptor();
          layerRP->setName(
              ("RRPNode::MRT::perLayerRP::" + std::to_string(layer))
                  .c_str());
          layerRT->setRenderPassDescriptor(layerRP);
          SCORE_ASSERT(layerRT->create());

          MipRT entry;
          entry.renderTarget = layerRT;
          entry.renderPass = layerRP;
          entry.depth = layerDepth;
          entry.colorCount = (int)colors.size();
          entry.scratch = std::move(scratch);
          entry.msaa = std::move(msaa);
          entry.resolveCopies = std::move(copies);
          entry.samples = iterSamples;
          m_mipRTs.push_back(std::move(entry));
        }
      }
      else
      {
        qDebug()
            << "RawRaster EXECUTION_MODEL=PER_LAYER: colour target"
            << QString::fromStdString(targetOut.name)
            << "needs LAYERS > 1 and a resolved texture — falling back"
               " to SINGLE";
        m_executionMode = ExecutionMode::Single;
      }
    }
  }

  if(m_executionMode != ExecutionMode::Single && !m_perLayerIsDepth && !wantMultiview
     && depthTex && !m_mipRTs.empty() && !publishedDepthAttached)
    qWarning().noquote()
        << "RawRaster EXECUTION_MODEL: the depth output matches no iteration's"
           " size, shape and sample count; it is not written.";

  QRhiBuffer* pubo = rhi.newBuffer(
      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  pubo->setName("RenderedRawRasterPipelineNode::initMRTPass::pubo");
  pubo->create();

  try
  {
    auto [v, s] = score::gfx::makeShaders(
        renderer.state, n.m_vertexS, n.m_fragmentS, n.descriptor().multiview_count);

    auto& mat
        = *reinterpret_cast<PipelineChangingMaterial*>(m_prevPipelineChangingMaterial);

    auto samplers = allSamplers();
    auto additionalBindings = buildRawPipelineBindings(
        rhi, res, renderer.state.renderSize, m_slots, (int)samplers.size(), m_storage,
        m_aux, m_tex, m_uniforms.model,
        QRhiShaderResourceBinding::StageFlag::VertexStage
            | QRhiShaderResourceBinding::StageFlag::FragmentStage);

    // PerMip / PerCubeFace / PerLayer-colour draw exclusively into the
    // per-iteration RTs in m_mipRTs, so the pipeline must be built against
    // their render pass (every colour output, at the iterations' sample
    // count) to satisfy QRhi's compatibility check.
    QRhiRenderPassDescriptor* pipelineRP = m_mrtRenderTarget.renderPass;
    int pipelineColorCount = m_mrtRenderTarget.colorAttachmentCount();
    int pipelineSamples = m_mrtRenderTarget.sampleCount() > 0
                              ? m_mrtRenderTarget.sampleCount()
                              : renderer.samples();
    const bool iterated = m_executionMode != ExecutionMode::Single
                          && !m_mipRTs.empty() && m_mipRTs[0].renderPass;
    if(iterated)
    {
      pipelineRP = m_mipRTs[0].renderPass;
      pipelineColorCount = m_mipRTs[0].colorCount;
      pipelineSamples = m_mipRTs[0].samples;
    }
    // MSAA_SAMPLES is the count the pipeline renders at, not the MRT
    // target's when the iterations render single-sampled (U24).
    auto bindings = createDefaultBindings(
        renderer, m_mrtRenderTarget, pubo, m_uniforms.material, samplers,
        std::span<QRhiShaderResourceBinding>(
            additionalBindings.data(), additionalBindings.size()),
        m_slots.firstSampler, pipelineSamples);

    FallbackBindingPlan fallbackPlan;
    auto* ps = buildGraphicsPipeline(
        renderer, res, v, s, *bindings, mat,
        {.name = "RenderedRawRasterPipelineNode::initMRTPass::ps",
         .target = m_mrtRenderTarget,
         .renderPass = pipelineRP,
         .colorCount = pipelineColorCount,
         .samples = pipelineSamples,
         .sharedTarget = true,
         .multiViewCount = wantMultiview ? mvCount : 0,
         .layer = false,
         .internalLayer = false,
         .iteratedDepth = iterated},
        fallbackPlan);
    if(!ps)
    {
      delete bindings;
      bindings = nullptr;
    }

    Pipeline pip = {ps, bindings};
    if(pip.pipeline)
    {
      // nullptr edge — MRT passes are shared across all output edges
      Pass pass{m_mrtRenderTarget, pip, pubo};
      pass.p.plan = std::move(fallbackPlan);
      m_passes.emplace_back(nullptr, std::move(pass));
    }
    else
    {
      // The Pass owns both when it is stored; when it is not, both leak.
      delete bindings;
      delete pubo;
    }
  }
  catch(...)
  {
    delete pubo;
  }
}

void RenderedRawRasterPipelineNode::initMRTBlitPass(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge)
{
  QRhiTexture* srcTex = textureForOutput(*edge.source);
  if(!srcTex)
    return;

  auto rt = renderer.renderTargetForOutput(edge);
  if(!rt.renderTarget)
    return;

  const auto& mat
      = *reinterpret_cast<const PipelineChangingMaterial*>(m_prevPipelineChangingMaterial);
  QRhiGraphicsPipeline::TargetBlend blend
      = mat.enable_blend
            ? blendFor(isf::alpha_mode::premultiplied, isf::composite_mode::over)
            : copyBlendFor(
                  n.descriptor(), colorOutputDeclaration(n.descriptor(), n, *edge.source));
  if(rt.texture && !formatSupportsBlending(rt.texture->format()))
    blend = {};

  if(auto pip = m_blit.buildPipeline(renderer, edge, *srcTex, rt, blend); pip.pipeline)
    m_passes.emplace_back(&edge, Pass{rt, pip, nullptr});
}

void RenderedRawRasterPipelineNode::initMRTBlitPasses(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  for(auto* output_port : n.output)
  {
    for(Edge* edge : output_port->edges)
    {
      initMRTBlitPass(renderer, res, *edge);
    }
  }
}

void RenderedRawRasterPipelineNode::initState(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  m_pipelineRhi = &rhi;
  dropCameraInletGeometry();

  {
    if(geometry.meshes)
    {
      std::tie(m_mesh, m_meshbufs)
          = renderer.acquireMesh(drawGeometry(), res, m_mesh, m_meshbufs);
      m_pipelineLayout = m_mesh->pipelineLayout;
      applyMeshCaps(
          m_meshbufs, renderer.state, n.descriptor().multiview_count,
          m_drawBindsTextures);
    }
    else
    {
      if(m_mesh)
      {
        if(m_meshbufs.buffers.empty())
        {
          m_meshbufs = renderer.initMeshBuffer(*m_mesh, res);
          applyMeshCaps(
              m_meshbufs, renderer.state, n.descriptor().multiview_count,
              m_drawBindsTextures);
        }
      }
    }
  }

  // Without them no pass is built (initPass, initMRTPass): the node draws
  // nothing.
  m_uniformsFailed = !m_uniforms.init(
      rhi, res, n.m_materialSize, n.m_material_data.get(),
      "RenderedRawRasterPipelineNode::init::m_materialUBO",
      "RenderedRawRasterPipelineNode::init::m_modelUBO");
  if(m_uniformsFailed)
    qWarning() << "RawRaster: a uniform buffer of the node could not be created: "
                  "nothing is drawn.";

  SCORE_ASSERT(m_passes.empty());
  SCORE_ASSERT(m_tex.inputSamplers.empty());
  SCORE_ASSERT(m_tex.audioSamplers.empty());

  m_tex.inputSamplers = initInputSamplers(this->n, renderer, n.input, &n.descriptor());
  m_tex.storageImageSamplers = storageImageInputSamplers(
      n.descriptor(), n.input, n.descriptor().mode == isf::descriptor::RawRaster ? 1 : 0);
  warnStorageImageUnits(rhi, "raw raster", {&n.m_vertexS, &n.m_fragmentS});

  // Build the auxiliary-texture binding table and seed the initial texture
  // pointers from the incoming geometry, recording a (sampler_idx, name) pair
  // for every image-style INPUT a geometry aux texture might serve. update()
  // re-runs the lookup on geometry change, so rebuilt or grown channel arrays
  // flow through without a cable.
  bindAuxTexturesInit(renderer);

  m_tex.audioSamplers = initAudioTextures(renderer, n.m_audio_textures);

  {
    const auto& desc = n.descriptor();
    // Emptied here and filled further down (m_aux.init): the expressions
    // evaluated in between see no auxiliary buffer.
    m_aux.buffers.clear();
    m_aux.buffers.reserve(desc.auxiliary.size() + desc.inputs.size());

    // Top-level AUXILIARY textures: a sampler and a shape-matched placeholder
    // each; the upstream resolution happens in rebindAuxTextures().
    m_tex.initAuxiliaryTextures(
        desc, renderer, res,
        [this](const std::string& expr, int fallback) {
          return resolveIntExpression(expr, fallback);
        },
        "RRP_aux_tex_sampler::");

    // INPUTS storage_input / uniform_input have a matching score input port
    // from ISFNode's isf_input_port_vis; record its index so update() can
    // re-pull the upstream buffer when it changes.
    //
    // walk_descriptor_inputs() advances the cumulative port_counts in lockstep
    // with isf_input_port_vis (see ISFVisitors.hpp). For RawRaster the cursor
    // starts at 1: port 0 is the mandatory Geometry input.
    //
    // GLSL emits desc.inputs before top-level AUXILIARY, so AuxiliarySSBOs are
    // pushed in that order; reversing shifts every binding index by
    // desc.auxiliary.size() and Vulkan rejects the pipeline.
    const bool isRawRaster = (desc.mode == isf::descriptor::RawRaster);
    const port_counts startPC{isRawRaster ? 1 : 0, 0, 0};
    // INPUTS storage_input / csf_image_input / uniform_input go through
    // IsfBindingsBuilder's m_storage path (allocateStorageResources +
    // buildExtraBindings) so the SRB binding type matches what
    // isf_emit_graphics_storage emits in GLSL. An indirect_draw storage_input
    // is special-cased at runtime and has no SRB binding.

    // Init m_storage from desc.inputs (storage_input + csf_image_input
    // + uniform_input), in the GLSL emission order of isf.cpp: storage
    // images first from binding 3 (INPUTS, then AUXILIARY), then samplers,
    // then INPUTS storage in declaration order via isf_emit_graphics_storage,
    // then AUXILIARY storage, then AUXILIARY textures, then model UBO.
    if(m_slots.firstStorage < 0)
    {
      m_slots = computeRawPipelineSlots(desc, (int)allSamplers().size());
      collectGraphicsStorageResources(
          desc, m_slots.firstStorage, m_storage, startPC.inlets,
          RawPipelineSlots::firstImage);
    }
    ensureStorageResources(
        *renderer.state.rhi, res, renderer, desc, m_storage,
        renderer.state.renderSize,
        [this, &rhi = *renderer.state.rhi](const GraphicsStorageImage& e, QSize base) {
      return clampToTextureSizeMax(
          rhi,
          QSize{
              e.width_expression.empty()
                  ? base.width()
                  : resolveIntExpression(e.width_expression, base.width()),
              e.height_expression.empty()
                  ? base.height()
                  : resolveIntExpression(e.height_expression, base.height())},
          "storage image size");
    });
    bindUpstreamBuffers(renderer, n.input, m_storage);
    // Read-only csf_image_input adopts the matching upstream auxiliary_texture
    // by name -- the storage image an upstream CSF or RawRaster published into
    // its out_geo -- and the helper frees the auto-allocated placeholder. The
    // SRB does not exist at init time; it is patched in update(). INPUTS
    // storage_input / uniform_input name-match against the geometry's
    // auxiliary_buffers the same way, which is how ScenePreprocessor publishes
    // scene_lights, per_draws, scene_counts, camera and env into
    // flattened-scene shaders.
    if(geometry.meshes && !geometry.meshes->meshes.empty())
    {
      bindUpstreamImagesFromGeometry(m_storage, geometry.meshes->meshes[0]);
      bindUpstreamBuffersFromGeometry(
          *renderer.state.rhi, res, m_storage, geometry.meshes->meshes[0]);
    }

    // Top-level AUXILIARY entries have no score input port; they are resolved
    // by name from the upstream geometry's auxiliary list. is_uniform picks
    // std140 UBO over std430 SSBO, and downstream allocation and SRB-build
    // sites dispatch on the flag AuxiliarySSBO already carries. Persistent
    // entries own a ping-pong pair, SSBO only -- the parser treats
    // UBO + persistent as a no-op, so this branch is gated on !is_uniform.
    //
    // GLSL emits these after all INPUTS bindings, so they are pushed after the
    // INPUTS loop to keep binding slots aligned.
    //
    // Sized from the shader's own LAYOUT, so an unresolved aux still gets a
    // placeholder covering every member it reads.
    m_aux.init(
        desc, rhi, res, geometry,
        [this](const std::string& expr, int fallback) {
          return resolveIntExpression(expr, fallback);
        },
        renderer.state.caps.maxStorageBufferSize);
  }

  // MRT is needed for anything the single-target path cannot express: several
  // colour attachments, an explicit depth output, layered or cubemap output, a
  // colour FORMAT other than the consumer's RGBA8 or a declared SAMPLES count,
  // or multiview -- the last because its render target has a different shape
  // from a swapchain RT.
  {
    const auto& outputs = n.descriptor().outputs;
    int colorCount = 0;
    bool hasDepth = false;
    bool hasLayered = false;
    bool hasCubemap = false;
    bool hasColorOverride = false;
    bool hasExplicitSize = false;
    for(const auto& out : outputs)
    {
      if(out.width > 0 || out.height > 0 || !out.width_expression.empty()
         || !out.height_expression.empty())
        hasExplicitSize = true;
      if(out.type == "depth")
        hasDepth = true;
      else
      {
        ++colorCount;
        if(parseOutputFormat(out.format, QRhiTexture::RGBA8) != QRhiTexture::RGBA8
           || out.samples > 0)
          hasColorOverride = true;
      }
      if(out.layers > 1)
        hasLayered = true;
      if(out.is_cubemap)
        hasCubemap = true;
    }
    // EXECUTION_MODEL=PER_MIP is a term too. Every OTHER attachment shape that
    // needs per-invocation control -- cubemap, layered, multiview -- implies
    // one of the flags above, but PER_MIP does not: a single-colour PER_MIP
    // shader has colorCount==1 and nothing else set, and on the single-target
    // path the render target is the SINK's and textureForOutput() returns
    // nullptr outright, so the per-mip machinery (MipMapped allocation, one RT
    // per level, m_mipCount invocations) in initMRTPass is never reached.
    // Behaviour is selected by pass semantics, not by colour-attachment count
    // alone. m_executionMode is resolved inside initMRTPass, i.e. after this,
    // so read the descriptor directly. MANUAL is in the same position: its
    // invocation loop lives in the MRT path, so a single-output MANUAL shader
    // on the single-target path would silently run once.
    bool perMip = false;
    bool manual = false;
    {
      const std::string et = executionModelType(n.descriptor());
      perMip = (et == "PER_MIP");
      manual = (et == "MANUAL");
    }
    // GENERATE_MIPS too: on the direct path the node draws into its
    // consumer's render target, which has no mip chain (shader board R32).
    bool generateMips = false;
    for(const auto& out : n.descriptor().outputs)
      generateMips |= out.generate_mips && out.type != "depth";
    m_hasMRT = colorCount > 1 || hasDepth || hasLayered || hasCubemap
               || hasColorOverride || hasExplicitSize || perMip || manual
               || generateMips || n.descriptor().multiview_count >= 2;
  }

  if(m_hasMRT)
  {
    m_blit.init(renderer, res);
  }

  m_initialized = true;
}

void RenderedRawRasterPipelineNode::addOutputPass(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  // Procedural draws (VERTEX_INPUTS: [] + VERTEX_COUNT) have no
  // upstream geometry; m_mesh stays null and the draw call doesn't
  // fetch vertex attributes. Don't block MRT setup on the absence
  // of a mesh in that case.
  if(!m_mesh && !isProceduralDraw())
    return;

  if(m_hasMRT)
  {
    // operator bool, not `texture == nullptr`: a depth-only RAW_RASTER shader
    // (shadow_cascades.frag and friends) has no colour attachment at all, so
    // testing `texture` re-runs initMRTPass on every output edge and orphans
    // the previous allocation. Same predicate bug as SimpleRenderedISFNode's,
    // which is measured by RenderTargets-07.
    if(!m_mrtRenderTarget)
    {
      initMRTPass(renderer, res);
    }

    initMRTBlitPass(renderer, res, edge);
  }
  else
  {
    auto rt = renderer.renderTargetForOutput(edge);
    if(rt.renderTarget)
    {
      initPass(rt, renderer, res, edge);
    }
  }
}

void RenderedRawRasterPipelineNode::removeOutputPass(RenderList& renderer, Edge& edge)
{
  releaseLayerTargets(&edge);
  auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
  if(it != m_passes.end())
  {
    releaseDerivedPipelines(it->second.p.pipeline);
    it->second.p.release();
    if(it->second.processUBO)
      it->second.processUBO->deleteLater();
    m_passes.erase(it);
  }

  if(m_hasMRT)
  {
    m_blit.removeEdge(edge);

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
      auto mrtIt = ossia::find_if(m_passes, [](auto& p) { return p.first == nullptr; });
      if(mrtIt != m_passes.end())
      {
        releaseDerivedPipelines(mrtIt->second.p.pipeline);
        mrtIt->second.p.release();
        if(mrtIt->second.processUBO)
          mrtIt->second.processUBO->deleteLater();
        m_passes.erase(mrtIt);
      }
      m_mrtRenderTarget.release();
    }
  }
}

bool RenderedRawRasterPipelineNode::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(m_passes, [&](const auto& p) { return p.first == &edge; })
         != m_passes.end();
}

void RenderedRawRasterPipelineNode::releaseState(RenderList& r)
{
  if(!m_initialized)
    return;

  m_expressionCache.clear();
  m_countClamp.release();
  m_meshbufs.clampedIndirectBuffer = nullptr;

  {
    releaseAudioTextures(r, n.m_audio_textures);

    for(auto& [edge, pass] : m_passes)
    {
      releaseDerivedPipelines(pass.p.pipeline);
      pass.p.release();

      if(pass.processUBO)
      {
        pass.processUBO->deleteLater();
      }
    }

    m_passes.clear();
  }
  releaseLayerTargets();

  m_tex.releaseSamplers();
  m_blit.deleteSamplers();

  m_uniforms.release();

  m_blit.meshbufs = {}; // Freed in RenderList

  m_aux.release(*r.state.rhi);

  m_cameraInlet.release();

  // INPUTS storage trio (storage_input/csf_image_input/uniform_input)
  // — owned by m_storage; release frees the underlying QRhiBuffer/Texture.
  m_storage.release(r);
  m_slots.firstStorage = -1;

  m_tex.releaseAuxiliaryTextures();

  // Release per-mip / per-cube-face render targets. The underlying
  // colour texture is owned by m_mrtRenderTarget and freed via its
  // release() below — we only drop the per-iteration RT wrappers +
  // per-iteration depth textures that we alloc'd here.
  for(auto& e : m_mipRTs)
  {
    if(e.renderTarget)
      e.renderTarget->deleteLater();
    if(e.renderPass)
      e.renderPass->deleteLater();
    if(e.depth)
      e.depth->deleteLater();
    for(auto* t : e.scratch)
      t->deleteLater();
    for(auto* rb : e.msaa)
      rb->deleteLater();
  }
  m_mipRTs.clear();
  m_mipCount = 0;
  m_perLayerDrawn = kLayersUnknown;
  m_perMipViews = 1;
  m_perMipOutputIndex = -1;
  m_perCubeFaceOutputIndex = -1;

  // PerLayer state — same shape as the init-time cleanup in update(). Both
  // paths keep their per-layer render targets in m_mipRTs (cleared above); the
  // depth path's entries alias layers of the OUTPUT depth array and own no
  // depth of their own. Only the shared placeholder colour is ours.
  if(m_perLayerDummyColor)
  {
    m_perLayerDummyColor->deleteLater();
    m_perLayerDummyColor = nullptr;
  }
  m_perLayerOutputIndex = -1;
  m_perLayerViews = 0;
  m_perLayerIsDepth = false;

  m_executionMode = ExecutionMode::Single;

  // CUBEMAP + MULTIVIEW shim textures. The shadow TextureArray is
  // slotted into m_mrtRenderTarget's colour attachment slot, so
  // m_mrtRenderTarget.release() below handles it. The cube, however,
  // lives outside m_mrtRenderTarget (it's the public output handle)
  // and must be deleteLater'd here.
  if(m_cubeCopyCube)
  {
    m_cubeCopyCube->deleteLater();
    m_cubeCopyCube = nullptr;
  }
  m_cubeCopyShadowArray = nullptr;  // owned via m_mrtRenderTarget
  m_cubeCopyOutputIdx = -1;

  // Per-invocation UBO + SRB pool (PerMip / PerCubeFace / Manual).
  m_invocations.release();

  // Release MRT render target (textures are owned by us)
  if(m_hasMRT)
  {
    m_mrtRenderTarget.release();
    m_hasMRT = false;
  }

  releasePointDraws();
  m_mesh = nullptr;
  m_meshbufs = {};
  m_blit.mesh = nullptr;

  m_mrtDrawn = false;
  m_mrtDrawnFrame = -1;
  m_persistentSwapFrame = -1;
  m_countClampedFrame = -1;

  m_runOnceFrames = 0;
  m_runOnceLastFrame = -1;
  m_runOnceInputs.clear();
  m_runOnceMaterialIndex = -1;
  m_runOnceSeen = 0;

  m_initialized = false;
}

void RenderedRawRasterPipelineNode::addInputEdge(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(edge.sink->type == Types::Image)
  {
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

void RenderedRawRasterPipelineNode::removeInputEdge(RenderList& renderer, Edge& edge)
{
  // Evict the cached per-(port, source) geometry first (base class): without
  // it the departed producer's spec lingers in m_portGeometries. Same
  // failure class as RenderedCSFNode::removeInputEdge.
  NodeRenderer::removeInputEdge(renderer, edge);
  if(edge.sink->type == Types::Image)
  {
    // See SimpleRenderedISFNode::removeInputEdge — same dangling-depth-
    // sampler issue applies here when DEPTH: true inputs get disconnected.
    const bool hasDepthCompanion
        = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    QRhiTexture* depthFallback
        = hasDepthCompanion ? &renderer.emptyTexture() : nullptr;
    updateInputTexture(*edge.sink, &renderer.emptyTextureFor(*edge.sink), depthFallback);
  }
  else if(edge.sink->type == Types::Geometry && edge.sink->edges.size() <= 1)
  {
    // The LAST geometry feed of this port is going away (called before edge
    // destruction, so the departing edge is still in the list). For a
    // GPU-produced mesh the vertex/index buffers the acquired CustomMesh
    // binds are owned by the departing producer's renderer and die with it
    // -- keeping the mesh meant vkCmdBindVertexBuffers on freed buffers
    // (tests/gfx/GfxGeometryProducerRemoval.cpp). Drop the cached
    // spec and the acquired mesh; the draw path already handles a null
    // m_mesh ("m_mesh stays null and the draw call doesn't run") and the
    // pass is rebuilt when geometry comes back.
    this->geometry = {};
    m_mesh = nullptr;
    m_meshbufs = {};
    this->geometryChanged = true;
  }
}

void RenderedRawRasterPipelineNode::init(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);

  // Procedural shaders (gl_VertexIndex + VERTEX_COUNT) don't need an
  // upstream geometry cable — still wire their output passes.
  if(!m_mesh && !isProceduralDraw())
    return;

  for(auto* out_port : n.output)
    for(auto* edge : out_port->edges)
      addOutputPass(renderer, *edge, res);
}

bool RenderedRawRasterPipelineNode::updateMaterials(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  bool mustRecreatePasses = false;
  const bool audioChanged = m_tex.updateAudioTextures(
      m_audioTex, n.m_audio_textures, renderer, n.m_material_data.get(), res,
      [&](QRhiSampler* rhiSampler, QRhiTexture* tex) {
        forEachSrb([&](QRhiShaderResourceBindings& srb) {
          score::gfx::replaceTexture(
              srb, rhiSampler, tex ? tex : &renderer.emptyTexture());
        });
      });

  if(m_uniforms.hasMaterial() && (materialChanged || audioChanged)
     && m_pulseDrawnFrame != renderer.frame)
  {
    char* data = n.m_material_data.get();
    SCORE_ASSERT(m_uniforms.materialSize >= size_of_pipeline_material);
    if(std::memcmp(data, this->m_prevPipelineChangingMaterial, size_of_pipeline_material)
       != 0)
    {
      mustRecreatePasses = true;
      std::copy_n(data, size_of_pipeline_material, this->m_prevPipelineChangingMaterial);
    }
    m_uniforms.uploadMaterial(res, data);
  }
  materialChanged = false;
  return mustRecreatePasses;
}

template <typename F>
bool RenderedRawRasterPipelineNode::refreshStorageBuffers(F&& refresh)
{
  // The bind helpers skip an entry whose pointer is unchanged, so a per-SRB
  // call would only reach the first SRB: diff against the previous pointers
  // and patch every SRB from that.
  // A pointer and its published range (U42): a producer that publishes more
  // of the buffer it published before changes the size alone.
  struct Bound
  {
    QRhiBuffer* buffer{};
    int64_t offset{};
    int64_t size{};
  };
  ossia::small_vector<Bound, 8> prevSsbos, prevUbos;
  for(const auto& e : m_storage.ssbos)
    prevSsbos.push_back({e.buffer, e.offset, e.size});
  for(const auto& e : m_storage.ubos)
    prevUbos.push_back({e.buffer, e.offset, e.size});

  refresh();

  const auto moved = [](const auto& e, const Bound& prev) {
    return e.buffer != prev.buffer || e.offset != prev.offset
           || (!e.owned && e.size != prev.size);
  };
  // What $BYTESIZE_ reports for a borrowed block: its published size, or with
  // a size of 0 the end of its buffer from its offset. Compared without
  // reading the previous buffer, which may already be retired.
  const auto resized = [](const auto& e, const Bound& prev) {
    return !e.owned
           && (e.size != prev.size
               || (e.size == 0 && (e.buffer != prev.buffer || e.offset != prev.offset)));
  };
  bool changed = false;
  bool extentChanged = false;
  for(std::size_t i = 0; i < m_storage.ssbos.size(); ++i)
  {
    changed |= moved(m_storage.ssbos[i], prevSsbos[i]);
    extentChanged |= resized(m_storage.ssbos[i], prevSsbos[i]);
  }
  for(std::size_t i = 0; i < m_storage.ubos.size(); ++i)
  {
    changed |= moved(m_storage.ubos[i], prevUbos[i]);
    extentChanged |= resized(m_storage.ubos[i], prevUbos[i]);
  }
  if(!changed)
    return false;

  const auto patch = [&](QRhiShaderResourceBindings* srb) {
    if(!srb)
      return;
    const auto rebind = [&](const auto& e, bool uniform) {
      replaceBuffer(
          *srb, e.binding, e.buffer,
          e.owned ? BufferRange{}
                  : bindableRange(e.buffer, e.offset, e.size, e.name.c_str(), uniform));
    };
    for(std::size_t i = 0; i < m_storage.ssbos.size(); ++i)
    {
      const auto& e = m_storage.ssbos[i];
      if(moved(e, prevSsbos[i]) && e.buffer && e.binding >= 0)
        rebind(e, false);
    }
    for(std::size_t i = 0; i < m_storage.ubos.size(); ++i)
    {
      const auto& e = m_storage.ubos[i];
      if(moved(e, prevUbos[i]) && e.buffer && e.binding >= 0)
        rebind(e, true);
    }
  };
  forEachSrb([&](QRhiShaderResourceBindings& srb) { patch(&srb); });
  return extentChanged;
}

bool RenderedRawRasterPipelineNode::bindGeometryBuffersToAllSrbs(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  // Without a mesh, nothing is published: the blocks borrowed from the
  // previous geometry stop reading its buffers.
  static const ossia::geometry noGeometry{};
  const ossia::geometry& mesh = geometry.meshes && !geometry.meshes->meshes.empty()
                                    ? geometry.meshes->meshes[0]
                                    : noGeometry;
  return refreshStorageBuffers([&] {
    bindUpstreamBuffersFromGeometry(*renderer.state.rhi, res, m_storage, mesh, nullptr);
  });
}

bool RenderedRawRasterPipelineNode::refreshAuxiliaryBuffers(
    RenderList& renderer, QRhiResourceUpdateBatch& res, bool geometryChanged)
{
  const ossia::geometry* mesh = geometry.meshes && !geometry.meshes->meshes.empty()
                                    ? &geometry.meshes->meshes[0]
                                    : nullptr;
  const bool sizeFeedsOutputs = outputSizeReadsBufferSizes();
  bool mustRecreatePasses = false;
  // Another buffer, or a CPU upload: on a geometry change, as producers that
  // make one flag it.
  if(geometryChanged && mesh
     && m_aux.rematch(renderer, res, *mesh, sizeFeedsOutputs))
    mustRecreatePasses = true;
  // The range of a borrowed buffer, and a name no longer published: every
  // frame.
  if(m_aux.follow(renderer, res, mesh, sizeFeedsOutputs, renderer.state.renderSize))
    mustRecreatePasses = true;

  // A buffer or range the SRBs only have to bind, in every one that holds it.
  // Also when the passes are rebuilt: update() can return before it rebuilds
  // them, and no SRB may keep a buffer the entry no longer holds.
  for(const int i : m_aux.rangeChanged)
  {
    const auto& aux = m_aux.buffers[i];
    if(!aux.buffer || aux.binding < 0)
      continue;
    const auto range = aux.owned ? BufferRange{}
                                 : bindableRange(
                                       aux.buffer, aux.offset, aux.size,
                                       aux.name.c_str(), aux.is_uniform);
    forEachSrb([&](QRhiShaderResourceBindings& srb) {
      replaceBuffer(srb, aux.binding, aux.buffer, range);
    });
  }
  m_aux.rangeChanged.clear();
  return mustRecreatePasses;
}

void RenderedRawRasterPipelineNode::dropCameraInletGeometry()
{
  RawPipelineCameraInlet::dropGeometryOfPort(*this, n.cameraInput());
}

void RenderedRawRasterPipelineNode::updateCameraInlet(
    RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize)
{
  auto cam = ossia::find_if(m_aux.buffers, [](const AuxiliarySSBO& aux) {
    return aux.name == "camera" && aux.is_uniform;
  });
  if(cam == m_aux.buffers.end() || cam->binding < 0)
    return;

  // update() runs once per output edge; the scene walk and the upload are
  // per frame, the SRB patch below is per call since a pass rebuilt by a
  // later edge binds the geometry's buffer again.
  m_cameraInlet.update(
      renderer, res, renderSize, cam->declared_size, "RRP_camera_inlet",
      [&](RawPipelineCameraInlet::Scenes& scenes) {
        if(const int port = n.cameraInput(); port >= 0)
          forEachSceneOnPort(
              port, [&](const ossia::scene_spec& s) { scenes.push_back(s); });
      });
  if(!m_cameraInlet.buffer)
    return;

  QRhiBuffer* const want = m_cameraInlet.active ? m_cameraInlet.buffer : cam->buffer;
  if(!want)
    return;
  const auto patch = [&](QRhiShaderResourceBindings* srb) {
    if(!srb)
      return;
    for(auto it = srb->cbeginBindings(); it != srb->cendBindings(); ++it)
    {
      const auto* d = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
      if(d->binding != cam->binding
         || d->type != QRhiShaderResourceBinding::Type::UniformBuffer)
        continue;
      QRhiBuffer* const cur = d->u.ubuf.buf;
      if(cur != want && (cur == cam->buffer || cur == m_cameraInlet.buffer))
        replaceBuffer(*srb, cam->binding, want);
      return;
    }
  };
  forEachSrb([&](QRhiShaderResourceBindings& srb) { patch(&srb); });
}

void RenderedRawRasterPipelineNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  dropCameraInletGeometry();

  // "RUN_ONCE": new geometry or new control values start the passes again.
  if(this->geometryChanged || n.hasMaterialChanged(m_runOnceMaterialIndex))
    m_runOnceFrames = 0;

  // The pulse of an event input was drawn: its zero is uploaded in the next
  // frame, as another upload in the same one would replace the pulse.
  if(m_pulseDrawnFrame >= 0 && m_pulseDrawnFrame != renderer.frame)
  {
    m_pulseDrawnFrame = -1;
    this->materialChanged = true;
  }

  // Update node materials: must run before any early return.
  bool mustRecreatePasses = updateMaterials(renderer, res, edge);
  bool recreateDueToMaterial = mustRecreatePasses;

  // Refresh upstream-bound storage_input / uniform_input buffers from input
  // ports, then patch every SRB that already exists.
  // extentChanged: a block's size, which $BYTESIZE_ / $COUNT_ read, changed.
  bool extentChanged = resizeCountedStorage(
      *renderer.state.rhi, res, n.input, n.descriptor(), m_storage);
  extentChanged |= refreshStorageBuffers(
      [&] { bindUpstreamBuffers(renderer, n.input, m_storage); });
  // Same for read-only csf_image_input: adopt the matching upstream
  // auxiliary_texture. Called per frame so a producer that swaps its
  // QRhiTexture on resize or rebuild flows through. The helper is idempotent
  // and patches every SRB it is given, so one call per pass refreshes them all
  // while the upstream lookup happens on the first iteration only.
  if(geometry.meshes && !geometry.meshes->meshes.empty())
  {
    // Per-pass refresh of the name-matched-from-geometry bindings (SSBO, UBO,
    // storage image). bindUpstream*FromGeometry are idempotent and patch each
    // SRB unconditionally.
    // The per-invocation SRB pool is included (PER_LAYER / PER_MIP / MANUAL
    // COUNT>1 clone the main SRB): invocations 1..N-1 own separate SRBs and
    // must pick up the same geometry-published buffer/image swaps, otherwise
    // they keep the stale (possibly deleteLater'd) upstream handle -> UAF or
    // garbage on all layers/mips but the first when upstream reallocs.
    forEachSrb([&](QRhiShaderResourceBindings& srb) {
      bindUpstreamImagesFromGeometry(m_storage, geometry.meshes->meshes[0], &srb);
    });
  }
  extentChanged |= bindGeometryBuffersToAllSrbs(renderer, res);

  // Update the geometry (sync with ModelDisplayNode)

  const bool geometryChanged = this->geometryChanged;
  if(this->geometryChanged)
  {
    if(geometry.meshes)
    {
      const Mesh* prevMesh = m_mesh;
      std::tie(m_mesh, m_meshbufs)
          = renderer.acquireMesh(drawGeometry(), res, m_mesh, m_meshbufs);
      applyMeshCaps(
          m_meshbufs, renderer.state, n.descriptor().multiview_count,
          m_drawBindsTextures);

      this->meshChangedIndex = this->m_mesh->dirtyGeometryIndex;

      // Check for standalone indirect draw buffer from Buffer input ports.
      // Not Qt-gated: without GPU indirect draw (Qt < 6.12, or a backend
      // lacking it) runInitialPasses reads the buffer back and the CPU rung
      // issues its commands; skipping this would draw g.instances instead.
      if(!m_meshbufs.useIndirectDraw)
      {
        for(auto* port : n.input)
        {
          if(port->type == Types::Buffer && !port->edges.empty())
          {
            auto bv = renderer.bufferForInput(*port->edges.front());
            // Count AND STRIDE, exactly as CustomMesh::init() and its reload
            // path compute them. Setting the buffer and the flag without them
            // is not a degradation, it is an abort:
            // MeshBuffers::indirectDrawStride defaults to 0 (Mesh.hpp:53) and
            // QRhi asserts `stride >= sizeof(QRhi[Indexed]IndirectDrawCommand)`
            // inside drawIndirect / drawIndexedIndirect, so the process dies
            // the first time this path draws:
            //
            //   ASSERT: "stride >= sizeof(QRhiIndirectDrawCommand)"
            //     qrhi.cpp:11573, from CustomMesh::drawSingleMesh
            //
            // See the same note on CustomMesh's asynchronous-producer reload
            // path. A standalone indirect buffer is one arriving through a
            // Buffer INPUT PORT rather than travelling with the geometry, so
            // the geometry-side handling does not cover it.
            if(bv.usage == BufferView::Usage::IndirectDraw)
            {
              m_meshbufs.enableIndirectDraw(
                  bv.handle, false, bv.byte_size, quint32(bv.byte_offset));
              break;
            }
            else if(bv.usage == BufferView::Usage::IndirectDrawIndexed)
            {
              m_meshbufs.enableIndirectDraw(
                  bv.handle, true, bv.byte_size, quint32(bv.byte_offset));
              break;
            }
          }
        }
      }

      // Only recreate passes when the mesh object changed, or its vertex layout
      // or topology did (below). When the same mesh is reused with updated
      // buffer contents (e.g. feedback ping-pong), the existing pipeline is
      // still valid — acquireMesh already updated the buffers in place.
      if(m_mesh != prevMesh || m_passes.empty())
        mustRecreatePasses = true;
    }
    else
    {
      // Geometry removed: the buffers of the mesh can be its producer's, as
      // in removeInputEdge.
      m_mesh = nullptr;
      m_meshbufs = {};
      mustRecreatePasses = true;
    }
    this->geometryChanged = false;

    // Re-resolve image-input samplers against the geometry's aux
    // textures. Growing a channel's texture array on ScenePreprocessor
    // republishes the geometry with a new QRhiTexture*; picking that up
    // here keeps the SRB bound to the live array instead of the deleted
    // one. A sampler change forces pass recreation so the SRB rebinds.
    if(rebindAuxTextures(renderer))
      mustRecreatePasses = true;
  }

  // Top-level AUXILIARY blocks, every frame: a producer can publish another
  // range of the same buffer without a new geometry.
  if(refreshAuxiliaryBuffers(renderer, res, geometryChanged))
    mustRecreatePasses = true;
  // OUTPUTS.WIDTH / HEIGHT read a block's extent: the targets follow it.
  if(extentChanged && outputSizeReadsBufferSizes())
    mustRecreatePasses = true;

  bool recreateDueToGeometry = mustRecreatePasses && !recreateDueToMaterial;

  const bool procedural = isProceduralDraw();
  if(!m_mesh && !procedural)
  {
    return;
  }

  // FIXME is that neeeded?
  // FIXME also not handling geometry_filter dirty geom so far
  // Procedural draws never have a mesh — skip the dirty check.
  bool meshDirty = m_mesh && m_mesh->hasGeometryChanged(meshChangedIndex);
  if(meshDirty)
  {
    mustRecreatePasses = true;
  }
  // Another geometry in the same mesh object, or one that another consumer of
  // the mesh was the first to load.
  if(m_mesh && std::exchange(m_pipelineLayout, m_mesh->pipelineLayout) != m_mesh->pipelineLayout)
    mustRecreatePasses = true;
  if(std::exchange(m_tex.auxSamplerChanged, false))
    mustRecreatePasses = true;
  // OUTPUTS.WIDTH / HEIGHT may read inputs: the target follows them.
  if(m_hasMRT && m_declaredOutputSize.isValid()
     && declaredOutputSize() != m_declaredOutputSize)
    mustRecreatePasses = true;

  if(mustRecreatePasses)
  {
    for(auto& pass : m_passes)
    {
      releaseDerivedPipelines(pass.second.p.pipeline);
      pass.second.p.release();
      if(pass.second.processUBO)
        pass.second.processUBO->deleteLater();
    }
    m_passes.clear();
    releaseLayerTargets();

    m_blit.retireSamplers();

    if(m_hasMRT)
    {
      m_mrtRenderTarget.release();
      initMRTPass(renderer, res);
      initMRTBlitPasses(renderer, res);
    }
    else
    {
      // Every outlet, as in init(): the picture's is not the first one when
      // the shader writes a storage INPUT.
      for(auto* output : n.output)
        for(Edge* edge : output->edges)
          if(auto rt = renderer.renderTargetForOutput(*edge); rt.renderTarget)
            initPass(rt, renderer, res, *edge);
    }

    // Passes were just rebuilt, so their SRBs reference the current m_storage
    // entries -- which, for name-matched-from-geometry buffers, may still hold
    // the 16-byte zero placeholder ensureStorageResources allocated: the
    // per-pass refresh loop below is gated on m_passes being non-empty, and on
    // a fresh RenderList the first frame ran initState with m_passes empty.
    // Re-fire bindUpstream*FromGeometry on the new SRBs so they pick up the
    // live geometry buffers and textures on this frame rather than the next.
    if(geometry.meshes && !geometry.meshes->meshes.empty())
    {
      forEachSrb([&](QRhiShaderResourceBindings& srb) {
        bindUpstreamImagesFromGeometry(
            m_storage, geometry.meshes->meshes[0], &srb);
      });
      bindGeometryBuffersToAllSrbs(renderer, res);

      // Re-run rebindAuxTextures here. It is idempotent, short-circuiting when
      // the slot's cached texture matches the upstream's current one. On true,
      // hot-patch the existing SRBs with replaceTexture instead of another
      // mustRecreatePasses cycle: the pipeline layout is unchanged.
      if(rebindAuxTextures(renderer))
      {
        // The replaceTexture match key must be the sampler actually in the SRB
        // binding. allSamplers() substitutes m_tex.inputSamplerOverrides[i] when
        // ScenePreprocessor publishes a per-bucket sampler_handle, so each
        // material's wrap/filter survives; replaceTexture matches by sampler
        // pointer (Utils.cpp), and passing the original sampler as the key when
        // the SRB holds the override silently no-ops.
        const auto srb_key = [&](std::size_t i) -> QRhiSampler* {
          if(i < m_tex.inputSamplerOverrides.size() && m_tex.inputSamplerOverrides[i])
            return m_tex.inputSamplerOverrides[i];
          return m_tex.inputSamplers[i].sampler;
        };
        forEachSrb([&](QRhiShaderResourceBindings& srb) {
          for(std::size_t i = 0; i < m_tex.inputSamplers.size(); ++i)
          {
            auto& s = m_tex.inputSamplers[i];
            if(s.texture && s.sampler)
              score::gfx::replaceTexture(srb, srb_key(i), s.texture);
          }
        });
      }
    }
  }

  // The draw commands or the pipelines are others than those it ran for.
  if(geometryChanged || mustRecreatePasses)
    m_countClampedFrame = -1;
  updatePointDraws(renderer, res, geometryChanged || mustRecreatePasses);

  // The node's own targets have one size, whoever asks for the picture.
  QSize sz = renderer.renderSize(edge);
  if(m_hasMRT)
    if(auto* tex = m_mrtRenderTarget.texture ? m_mrtRenderTarget.texture
                                             : m_mrtRenderTarget.depthTexture)
      sz = tex->pixelSize();

  updateCameraInlet(renderer, res, sz);

  // "RUN_ONCE": passes rebuilt have targets with nothing in them yet. What
  // else the passes read or who is given what they draw: a buffer of another
  // producer replaced or written since (its writers say so), the model
  // transform, the mesh contents, and the sinks of the outputs.
  if(n.descriptor().run_once && !m_hasMRT && !m_runOnceWarned)
  {
    // Drawn into its consumer's target, cleared by the render list in every
    // frame: there is nothing to keep.
    m_runOnceWarned = true;
    qWarning() << "RawRaster: \"RUN_ONCE\" is ignored: the shader draws into its "
                  "consumer's target (declare an OUTPUT with a size, a format or "
                  "an EXECUTION_MODEL to give it its own)";
  }
  if(!m_hasMRT && !m_grabWarned && edge && edge->sink
     && (edge->sink->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
  {
    m_grabWarned = true;
    qWarning() << "RawRaster: an input that samples the texture of its source "
                  "(\"STATIC\", an array, a cube, a volume) is black: the shader draws "
                  "into its consumer's target and has no texture (declare an OUTPUT "
                  "with a size, a format or an EXECUTION_MODEL to give it its own)";
  }
  if(n.descriptor().run_once && m_hasMRT)
  {
    if(mustRecreatePasses || meshDirty)
      m_runOnceFrames = 0;
    uint64_t seen = 0xcbf29ce484222325ull;
    const auto mix = [&seen](uint64_t v) { seen = (seen ^ v) * 0x100000001b3ull; };
    const auto mixBuffer = [&](const QRhiBuffer* b, int64_t offset, int64_t size) {
      mix(uint64_t(reinterpret_cast<uintptr_t>(b)));
      mix(uint64_t(offset));
      mix(uint64_t(size));
      // What stands for a buffer that is not connected is never written.
      if(b && b != m_storage.sentinelBuffer && b != m_storage.sentinelUniformBuffer)
        mix(renderer.bufferContentStamp(b));
    };
    // A buffer of another producer, whatever this shader's access to it: its
    // writers are that producer too.
    for(const auto& sb : m_storage.ssbos)
      if(!sb.owned)
        mixBuffer(sb.buffer, sb.offset, sb.size);
    // The AUXILIARY blocks the geometry publishes: borrowed from their
    // producer, or uploaded from bytes it carries on the CPU.
    for(const auto& aux : m_aux.buffers)
    {
      if(!aux.owned)
        mixBuffer(aux.buffer, aux.offset, aux.size);
      else if(aux.cpu_source)
        mix(aux.cpu_hash);
    }
    for(const auto& ub : m_storage.ubos)
      mixBuffer(ub.buffer, ub.offset, ub.size);
    // An input texture drawn again where it is, by a shader that does not do
    // so in every frame or by a video.
    mix(inputPictureVersions(renderer));
    for(float f : m_uniforms.modelTransform.matrix)
    {
      uint32_t bits;
      std::memcpy(&bits, &f, sizeof(bits));
      mix(bits);
    }
    for(auto* out : n.output)
      for(auto* out_edge : out->edges)
      {
        mix(uint64_t(reinterpret_cast<uintptr_t>(out_edge)));
        const NodeRenderer* sink = nullptr;
        if(out_edge->sink && out_edge->sink->node)
          if(auto it = out_edge->sink->node->renderedNodes.find(&renderer);
             it != out_edge->sink->node->renderedNodes.end())
            sink = it->second;
        mix(uint64_t(reinterpret_cast<uintptr_t>(sink)));
      }
    if(seen != m_runOnceSeen)
    {
      m_runOnceSeen = seen;
      m_runOnceFrames = 0;
    }
  }

  const bool firstUpdateOfFrame = m_uniforms.beginFrame(n.standardUBO, renderer, sz);
  if(firstUpdateOfFrame)
    forgetSlotsWrittenByShader(renderer.registry(), m_storage, m_aux);

  if(!m_hasMRT || firstUpdateOfFrame || mustRecreatePasses)
  {
    // Update all the process UBOs (blit passes have nullptr processUBO)
    for(auto& [e, pass] : m_passes)
    {
      if(!pass.processUBO)
        continue;
      res.updateDynamicBuffer(
          pass.processUBO, 0, sizeof(ProcessUBO), &this->n.standardUBO);
    }

    m_uniforms.uploadModel(res);
  }

  // Persistent AUXILIARY ping-pong: swap buffer/prev_buffer pointers, then
  // patch every pipeline's SRB so binding slots reference the post-swap
  // buffers. Done at the end of update() so the pass that renders this
  // frame already reads the previous frame's writes via `<name>_prev`.
  //
  // Not in a frame nothing is drawn in, whose `<name>_prev` would be the result
  // before the last one in the next. An update() after the first one can be
  // the one that finds out: a loop asks before the inputs are there.
  const bool swapPersistent
      = m_persistentSwapFrame != renderer.frame && drawsThisFrame(renderer);
  if(swapPersistent)
    m_persistentSwapFrame = renderer.frame;
  if(m_aux.swapPersistent(swapPersistent, n.standardUBO.frameIndex))
  {
    // The per-invocation SRB pool (PerMip / PerCubeFace / Manual
    // EXECUTION_MODELs) shares the same persistent aux bindings as
    // pass.p.srb: left out, invocation 0 reads post-swap data while
    // invocations 1..N-1 read the pre-swap (now `prev_buffer`-backed) buffers.
    // No trailing create(): replaceBuffer's updateResources() fast path
    // already refreshes the backend descriptor state.
    forEachSrb([&](QRhiShaderResourceBindings& srb) {
      for(const auto& aux : m_aux.buffers)
      {
        if(!aux.persistent || aux.binding < 0 || aux.prev_binding < 0)
          continue;
        score::gfx::replaceBuffer(srb, aux.prev_binding, aux.prev_buffer);
        score::gfx::replaceBuffer(srb, aux.binding, aux.buffer);
      }
    });
  }

  // The same for the PERSISTENT storage INPUTS.
  if(swapPersistent && n.standardUBO.frameIndex >= 1
     && (ossia::any_of(m_storage.ssbos, [](const auto& e) { return e.persistent; })
         || ossia::any_of(m_storage.images, [](const auto& e) { return e.persistent; })))
  {
    swapPersistentSSBOsState(m_storage);
    forEachSrb([&](QRhiShaderResourceBindings& srb) {
      reapplyStorageBindings(m_storage, srb);
    });
  }

  // The vertex fallback buffers are bound PerInstance step_rate=1,
  // which advances one element per instance instead of broadcasting, so
  // the pooled buffer must hold one copy of the constant per instance of
  // this draw. The pool replicates up to its own floor on acquire; here
  // is where the instance count this frame is actually known, so grow
  // past the floor when the draw needs it. The pool resizes the same
  // QRhiBuffer object, so the plans' cached handles stay valid and no
  // pipeline is rebuilt -- a vertex input layout fixes stride and
  // classification, not buffer length.
  // INSTANCE_COUNT without VERTEX_COUNT multiplies the mesh draws (shader
  // board R21); a procedural draw takes both counts itself.
  m_meshbufs.instanceMultiplier
      = declaredVertexCount() ? 1u : std::max(1u, declaredInstanceCount().value_or(1u));
  {
    bool anyFallback = false;
    for(const auto& [e, pass] : m_passes)
      if(!pass.p.plan.slots.empty())
      {
        anyFallback = true;
        break;
      }

    if(anyFallback)
    {
      uint32_t instances = 1;
      if(const auto ic = declaredInstanceCount())
        instances = std::max(instances, *ic);
      if(geometry.meshes)
      {
        for(const auto& mesh : geometry.meshes->meshes)
        {
          instances = std::max(instances, (uint32_t)mesh.instances);
          for(const auto& cmd : mesh.cpu_draw_commands)
            instances = std::max(
                instances, (uint32_t)cmd.first_instance + (uint32_t)cmd.instance_count);
        }
      }
      // GPU-driven indirect draws keep their instance count in a buffer
      // the host never reads; those are covered by the pool's floor only.
      for(const auto& cmd : m_meshbufs.cpuDrawCommands)
        instances = std::max(
            instances, (uint32_t)cmd.first_instance + (uint32_t)cmd.instance_count);
      instances *= m_meshbufs.instanceMultiplier;

      auto& pool = renderer.vertexFallbackPool();
      for(auto& [e, pass] : m_passes)
        for(const auto& slot : pass.p.plan.slots)
          pool.ensureInstances(
              *renderer.state.rhi, res, slot.buffer, instances);
    }
  }
}

void RenderedRawRasterPipelineNode::release(RenderList& r)
{
  releaseState(r);
}

void RenderedRawRasterPipelineNode::bindAuxTexturesInit(RenderList& renderer)
{
  m_tex.initGeometryBindings(n.descriptor());

  // Seed initial texture pointers from whatever geometry was already
  // published at init() time (typically none — the real lookup happens
  // on the first update()'s geometryChanged branch).
  rebindAuxTextures(renderer);
}

QRhiTexture*
RenderedRawRasterPipelineNode::portTexture(RenderList& renderer, int sampler_idx) const
{
  return RawPipelineInputTextures::portTexture(renderer, node, sampler_idx);
}

bool RenderedRawRasterPipelineNode::rebindAuxTextures(RenderList& renderer)
{
  bool changed = false;
  const ossia::geometry* mesh
      = geometry.meshes && !geometry.meshes->meshes.empty()
            ? &geometry.meshes->meshes[0]
            : nullptr;

  const auto rebound = m_tex.rebindFromGeometry(renderer, node, mesh);
  changed = rebound.changed;
  const bool auxTexChanged = rebound.auxTexturesChanged;
  if(auxTexChanged)
  {
    // One destroy+setBindings+create per pass however many aux handles changed:
    // the per-texture replaceTexture overload rebuilds the SRB each call, so N
    // of them means N full rebuilds per pass per frame.
    auto rebuildSrb = [&](QRhiShaderResourceBindings* srb) {
      if(!srb)
        return;
      std::vector<QRhiShaderResourceBinding> tmp;
      tmp.assign(srb->cbeginBindings(), srb->cendBindings());
      for(std::size_t i = 0; i < m_tex.auxTextureSamplers.size(); ++i)
      {
        const auto& ats = m_tex.auxTextureSamplers[i];
        if(!ats.texture)
          continue;
        // A ladder rung lives at element ladder_index of the owning rung's
        // array binding; only the owner knows the slot, so walk back to it.
        if(ats.in_ladder())
        {
          const auto& owner = m_tex.auxTextureSamplers[i - (std::size_t)ats.ladder_index];
          if(owner.binding < 0)
            continue;
          score::gfx::replaceTextureElement(
              tmp, owner.binding, ats.ladder_index, ats.texture);
          continue;
        }
        if(ats.binding < 0)
          continue;
        score::gfx::replaceTexture(tmp, ats.binding, ats.texture);
      }
      srb->destroy();
      srb->setBindings(tmp.begin(), tmp.end());
      srb->create();
    };
    // The per-invocation SRB pool (PerMip / PerCubeFace / Manual) holds
    // clones of pass.p.srb taken at construction. Invocation 0 renders through
    // pass.p.srb, so left out, invocations 1..N-1 keep sampling the stale
    // handle.
    forEachSrb([&](QRhiShaderResourceBindings& srb) { rebuildSrb(&srb); });
    changed = true;
  }

  return changed;
}

void RenderedRawRasterPipelineNode::resetPulses(const RenderList& renderer)
{
  if(n.resetEventPortsAfterFrame())
    m_pulseDrawnFrame = renderer.frame;
}

bool RenderedRawRasterPipelineNode::runOnceDone(const RenderList& renderer) const noexcept
{
  // Frames, not runs: an early request can draw a second time in one frame.
  return n.descriptor().run_once && m_hasMRT && !m_cameraInlet.active
         && m_runOnceFrames >= kRunOnceFrames && renderer.frame != m_runOnceLastFrame;
}

bool RenderedRawRasterPipelineNode::hasSomethingToDraw() const noexcept
{
  // Procedural draws don't require a mesh/vertex buffers -- the draw call uses
  // gl_VertexIndex with no vertex bindings.
  return isProceduralDraw() || (m_mesh && !m_meshbufs.buffers.empty());
}

bool RenderedRawRasterPipelineNode::drawsThisFrame(
    const RenderList& renderer) const noexcept
{
  if(m_aux.unallocated || m_passes.empty() || !hasSomethingToDraw())
    return false;
  // The node's own passes ran, or were skipped, for another cable already.
  if(m_hasMRT && m_mrtDrawnFrame == renderer.frame)
    return false;
  return !runOnceDone(renderer);
}

void RenderedRawRasterPipelineNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
    Edge& edge)
{
  // A PERSISTENT auxiliary pair smaller than the shader counts on: nothing
  // is drawn (RawPipelineAuxBuffers::unallocated).
  if(m_aux.unallocated)
    return;

  // The node's own targets are drawn once per frame, however many cables leave
  // it: this is called for each of them, like update().
  bool lastDrawOfFrame = true;
  if(m_hasMRT)
  {
    if(m_mrtDrawnFrame == renderer.frame)
      return;

    // A cable that closes a loop asks before the inputs of this frame are
    // there. It gets the previous frame's picture, still in the targets; the
    // next request draws this frame's. A cable back into this node is no such
    // case: the render list serves it after the other inputs.
    // Targets that were just made hold no picture: they are drawn at once, and
    // again with this frame's inputs. Clearing them instead would empty the
    // loop when a control or a mesh makes them again.
    const bool selfFed
        = edge.sink->node == &n
          && (edge.sink->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource;
    if(!selfFed && renderer.isEarlyRequest(edge))
    {
      if(m_mrtDrawn)
        return;
      lastDrawOfFrame = false;
    }
  }

  // GPU indirect draw without the count rung (Metal for a pipeline that binds
  // textures, drivers without the feature, SCORE_GFX_NO_GPU_INDIRECT_COUNT):
  // the plain rungs draw every command slot, so zero those past the
  // GPU-written count first. Once per frame; the commands do not depend on
  // the edge.
  if(m_countClampedFrame != renderer.frame)
  {
    m_countClampedFrame = renderer.frame;
    // The pipelines may have been rebuilt since the mesh caps were applied.
    m_meshbufs.gpuIndirectCountSupported
        = renderer.state.caps.drawIndirectCount
          && drawIndirectCountUsable(
              renderer.state.api, n.descriptor().multiview_count,
              m_drawBindsTextures);
    m_meshbufs.clampedIndirectBuffer = nullptr;
    if(m_meshbufs.useIndirectDraw && m_meshbufs.gpuIndirectSupported
       && m_meshbufs.indirectDrawBuffer && m_meshbufs.indirectCountBuffer)
    {
      const char* why = nullptr;
      // Draws of a part of the commands (the runs of a topology, the blended
      // ones) have no count of their own: they read the clamped commands.
      const auto* cm = dynamic_cast<const CustomMesh*>(m_mesh);
      const bool ranges = cm && (cm->hasTopologyRuns() || cm->blendCommandRange());
      if(!m_meshbufs.gpuIndirectCountSupported || ranges)
      {
        m_meshbufs.clampedIndirectBuffer = m_countClamp.run(
            renderer.state, cb, updateBatch,
            {.commands = m_meshbufs.indirectDrawBuffer,
             .commandsOffset = m_meshbufs.indirectDrawOffset,
             .stride = m_meshbufs.indirectDrawStride,
             .slots = m_meshbufs.indirectDrawCount,
             .count = m_meshbufs.indirectCountBuffer,
             .countOffset = m_meshbufs.indirectCountOffset,
             .frame = renderer.frame});
        why = m_countClamp.refusal();
      }
      // One line per change of path; GfxIndirectFallbackLadder.cpp and
      // GfxIndirectDrawBench.cpp capture it as the positive control of the
      // path the count took.
      const int path = why ? 2 : m_meshbufs.gpuIndirectCountSupported && !ranges ? 1 : 3;
      if(path != m_countPathLogged || why != m_countClampLastRefusal)
      {
        m_countPathLogged = path;
        m_countClampLastRefusal = why;
        if(path == 1)
          qDebug("score.gfx: raw raster draw count: count rung");
        else if(why)
          qWarning("score.gfx: raw raster draw count: unclamped, %s; every "
                   "command slot is drawn",
                   why);
        else
          qDebug("score.gfx: raw raster draw count: clamped on the GPU");
      }
    }
  }

  // MDI readback fallback for backends without drawIndirect: synchronously read
  // back the GPU indirect buffer so the CPU draw loop has this frame's
  // commands.
  //
  // Re-runs every frame because the indirect buffer is GPU-generated, e.g. by a
  // culling compute pass; gating on cpuDrawCommands.empty() would freeze the
  // draw list after the first readback.
  //
  // Guarded on ReadBackNonUniformBuffer, which OpenGL ES 2.0 lacks. Without it
  // the draw falls back to whatever cpuDrawCommands holds, or a single
  // drawIndexed, and warns once.
  if(m_meshbufs.useIndirectDraw
     && !m_meshbufs.gpuIndirectSupported
     && m_meshbufs.indirectDrawBuffer
     && m_meshbufs.indirectDrawBuffer->size() > 0
     && renderer.state.rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer))
  {
    QRhi& rhi = *renderer.state.rhi;
    auto* rb = rhi.nextResourceUpdateBatch();
    const quint32 bufSize = m_meshbufs.indirectDrawBuffer->size();
    // Word order is the GPU ABI of the record, and it differs between the two
    // shapes the producer may have written (see the DrawIndirectCommand /
    // DrawIndexedIndirectCommand emission in libisf):
    //   indexed     { indexCount,  instanceCount, firstIndex,  baseVertex,
    //                 firstInstance }
    //   non-indexed { vertexCount, instanceCount, firstVertex, firstInstance,
    //                 baseVertex (unused) }
    // Reading the indexed order out of a non-indexed record makes this rung
    // disagree with drawIndirect() about firstInstance.
    const bool indexedCmds = m_meshbufs.indirectDrawIndexed;
    m_meshbufs.readbackResult.completed = [this, bufSize, indexedCmds]() {
      const auto& data = m_meshbufs.readbackResult.data;
      constexpr int cmdSize = 5 * sizeof(uint32_t);
      const int cmdCount = data.size() / cmdSize;
      m_meshbufs.cpuDrawCommands.clear();
      m_meshbufs.cpuDrawCommands.reserve(cmdCount);
      const auto* raw = reinterpret_cast<const uint32_t*>(data.constData());
      for(int c = 0; c < cmdCount; ++c)
      {
        const uint32_t* p = raw + c * 5;
        m_meshbufs.cpuDrawCommands.push_back({
            .index_or_vertex_count = p[0],
            .instance_count = p[1],
            .first_index_or_vertex = p[2],
            .base_vertex = static_cast<int32_t>(indexedCmds ? p[3] : p[4]),
            .first_instance = indexedCmds ? p[4] : p[3]});
      }
    };
    rb->readBackBuffer(m_meshbufs.indirectDrawBuffer, 0, bufSize, &m_meshbufs.readbackResult);
    // GPU-written draw count: read it back alongside the commands so the CPU
    // loop draws exactly what the GPU decided, clamping away the dead command
    // slots (which the producer contract keeps zeroed — but a count buffer
    // means the authoritative number is this one, and honouring it here keeps
    // the CPU rung pixel-identical to the drawIndexedIndirectCount rung even
    // for producers that poison their dead slots).
    const bool wantCount = m_meshbufs.indirectCountBuffer != nullptr;
    if(wantCount)
    {
      m_meshbufs.countReadbackResult.completed = [] {};
      rb->readBackBuffer(
          m_meshbufs.indirectCountBuffer, m_meshbufs.indirectCountOffset,
          sizeof(uint32_t), &m_meshbufs.countReadbackResult);
    }
    cb.resourceUpdate(rb);
    rhi.finish();
    readbackStats().data.fetch_add(1 + (wantCount ? 1 : 0), std::memory_order_relaxed);
    if(wantCount
       && m_meshbufs.countReadbackResult.data.size() >= (qsizetype)sizeof(uint32_t))
    {
      uint32_t gpuCount = 0;
      memcpy(
          &gpuCount, m_meshbufs.countReadbackResult.data.constData(),
          sizeof(uint32_t));
      if(m_meshbufs.cpuDrawCommands.size() > gpuCount)
        m_meshbufs.cpuDrawCommands.resize(gpuCount);
    }
  }
  else if(
      m_meshbufs.useIndirectDraw && !m_meshbufs.gpuIndirectSupported
      && m_meshbufs.indirectDrawBuffer && m_meshbufs.indirectDrawBuffer->size() > 0
      && !renderer.state.rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer))
  {
    // Degraded path: the backend (e.g. OpenGL ES 2.0) can neither draw
    // indirect nor read back the GPU-generated indirect buffer. The draw
    // loop falls back to cpuDrawCommands (if a producer ever filled them) or a
    // single drawIndexed. Warn once so the missing GPU-culled commands are
    // diagnosable rather than a silent visual divergence.
    static bool warned = false;
    if(!warned)
    {
      warned = true;
      qWarning() << "RenderedRawRasterPipelineNode: GPU-generated indirect draws "
                    "require QRhi::ReadBackNonUniformBuffer, unsupported on this "
                    "backend (e.g. OpenGL ES 2.0) — falling back to CPU draw "
                    "commands; GPU culling output will not be reflected.";
    }
  }

  if(!m_hasMRT || m_passes.empty())
    return;
  if(!hasSomethingToDraw())
    return;

  if(lastDrawOfFrame)
  {
    m_mrtDrawnFrame = renderer.frame;
    resetPulses(renderer);
  }

  // "RUN_ONCE": what the passes drew is still in the node's own targets (and
  // their mips): they run for the first frames (twice: the first frame's
  // uploads may not all be there for the first run) and again after a change
  // update() or updateInputTexture() noticed. A scene camera moves in any
  // frame: with one connected the passes run every frame.
  if(n.descriptor().run_once && !m_cameraInlet.active)
  {
    if(runOnceDone(renderer))
    {
      m_runOnceSkipped++;
      return;
    }
    if(renderer.frame != m_runOnceLastFrame)
    {
      m_runOnceLastFrame = renderer.frame;
      m_runOnceFrames++;
      m_runOnceRuns++;
    }
  }

  // MRT: render into the internal multi-attachment target. The MRT pass is the
  // one initMRTPass registered with a null edge; the blit passes that follow
  // each carry their own. Index 0 is not a stand-in -- initMRTPass only
  // registers its pass when the pipeline was created, so a driver-rejected
  // shader leaves a blit pass there, and pairing its non-layered target with
  // the MRT pipeline state segfaults inside QRhi::beginPass.
  auto mrt_it = ossia::find_if(m_passes, [](const auto& p) { return p.first == nullptr; });
  if(mrt_it == m_passes.end())
    return;

  auto& pass = mrt_it->second;

  SCORE_ASSERT(pass.renderTarget.renderTarget);
  SCORE_ASSERT(pass.p.pipeline);
  SCORE_ASSERT(pass.p.srb);

  // Invocation count: Single is 1, PerMip / PerCubeFace use m_mipCount (mip
  // count or 6 faces), Manual evaluates the COUNT expression, falling back to 1
  // when it is empty or unparseable. Manual re-evaluates every frame so the
  // count tracks live input values.
  int invocationCount = 1;
  // A refused COUNT still runs one pass, which clears the targets.
  bool clearOnly = false;
  if(m_executionMode == ExecutionMode::PerMip)
  {
    invocationCount = std::max(1, m_mipCount) * std::max(1, m_perMipViews);
  }
  else if(m_executionMode == ExecutionMode::PerCubeFace
          || m_executionMode == ExecutionMode::PerLayer)
  {
    invocationCount = std::max(1, m_mipCount);
    // PER_LAYER with a COUNT draws the first COUNT layers only (shadow
    // cascades: as many as the scene has, of the 8 the array holds). The
    // layers past it are clear.
    if(m_executionMode == ExecutionMode::PerLayer
       && !n.descriptor().execution_model.count_expression.empty())
      invocationCount
          = std::clamp(resolveManualInvocationCount(), 1, invocationCount);
  }
  else if(m_executionMode == ExecutionMode::Manual)
  {
    m_manualCount = resolveManualInvocationCount();
    if(m_manualCount > kRawPipelineMaxInvocations)
    {
      // Said once per count: the expression is evaluated every frame.
      if(std::exchange(m_manualCountRefused, m_manualCount) != m_manualCount)
        qWarning().noquote()
            << "RawRaster: EXECUTION_MODEL COUNT gives" << m_manualCount
            << "invocations, more than the" << kRawPipelineMaxInvocations
            << "a frame runs: nothing is drawn.";
      clearOnly = true;
    }
    else
    {
      m_manualCountRefused = 0;
      invocationCount = std::max(1, m_manualCount);
    }
  }

  auto* mainTex = pass.renderTarget.texture;
  // Depth-only shaders have no colour attachment, so mainTex is null: fall back
  // to the depth attachment for the render-target size, then to the renderer's
  // render size. PER_LAYER+depth declares WIDTH/HEIGHT on its depth output
  // (2048x2048 for shadow maps) and the viewport must honour that.
  QRhiTexture* sizeTex = mainTex
                             ? mainTex
                             : pass.renderTarget.depthTexture;
  const QSize baseSize
      = sizeTex ? sizeTex->pixelSize() : renderer.state.renderSize;

  QRhi& rhi = *renderer.state.rhi;

  // Grow the per-invocation UBO+SRB pool when invocationCount exceeds what is
  // allocated. Each extra UBO gets its own dynamic slot -- QRhi Dynamic UBOs
  // have a single slot, so aliasing one buffer collapses PASSINDEX to the
  // last-written value. SRB i clones the main SRB with the process-UBO binding
  // swapped to UBO i.
  if(!m_invocations.grow(
         rhi, invocationCount, pass.p.srb, "RRPNode::MRT::perInvocationUBO::",
         "RRPNode::MRT::perInvocationSRB::"))
  {
    if(!std::exchange(m_invocationsWarned, true))
      qWarning() << "RawRaster: the uniform buffer or the bindings of an "
                    "invocation could not be created: nothing is drawn.";
    return;
  }
  const auto copyResolved = [&](const MipRT& target) {
    if(target.resolveCopies.empty())
      return;
    auto* copyBatch = rhi.nextResourceUpdateBatch();
    for(const auto& copy : target.resolveCopies)
    {
      QRhiTextureCopyDescription desc;
      desc.setDestinationLevel(copy.level);
      desc.setDestinationLayer(copy.layer);
      copyBatch->copyTexture(copy.destination, copy.source, desc);
    }
    cb.resourceUpdate(copyBatch);
  };
  for(int i = 0; i < invocationCount; ++i)
  {
    // Stamp the per-invocation index into ProcessUBO. For PerMip this
    // doubles as the mip level; for Manual it's the 0-based loop index.
    // Each invocation writes to ITS OWN UBO (one allocated per slot
    // above) so Dynamic-UBO single-slot-per-frame doesn't collapse
    // every draw to the last-uploaded value.
    QRhiBuffer* invUBO = m_invocations.ubo(i, pass.processUBO);
    QRhiShaderResourceBindings* invSRB = m_invocations.srb(i, pass.p.srb);

    auto* invBatch = (i == 0 && updateBatch)
                         ? updateBatch
                         : rhi.nextResourceUpdateBatch();
    // PASSINDEX is the mip level for PER_MIP (whatever view it renders) and
    // the invocation index otherwise. The view index a lowered MULTIVIEW
    // shader reads is the view within the mip for PER_MIP, and the face /
    // layer for the per-face and per-layer loops.
    const int views = (m_executionMode == ExecutionMode::PerMip)
                          ? std::max(1, m_perMipViews)
                          : 1;
    const int mipLevel = i / views;
    stampRawPipelineInvocation(this->n.standardUBO, m_executionMode, i, views);
    invBatch->updateDynamicBuffer(
        invUBO, 0, sizeof(ProcessUBO), &this->n.standardUBO);
    if(i == 0)
      updateBatch = nullptr;

    QRhiTextureRenderTarget* rtForPass
        = dynamic_cast<QRhiTextureRenderTarget*>(pass.renderTarget.renderTarget);
    QSize viewportSize = baseSize;
    if(m_executionMode == ExecutionMode::PerMip
       && i < (int)m_mipRTs.size() && m_mipRTs[i].renderTarget)
    {
      rtForPass = m_mipRTs[i].renderTarget;
      viewportSize = QSize(
          std::max(1, baseSize.width() >> mipLevel),
          std::max(1, baseSize.height() >> mipLevel));
    }
    else if(m_executionMode == ExecutionMode::PerCubeFace
            && i < (int)m_mipRTs.size() && m_mipRTs[i].renderTarget)
    {
      // Per-face cubemap RT. Face size = base (no per-face mipping in
      // this first cut); viewport stays at baseSize.
      rtForPass = m_mipRTs[i].renderTarget;
    }
    else if(m_executionMode == ExecutionMode::PerLayer)
    {
      // Both paths are one RT per layer in m_mipRTs, same shape as
      // PerCubeFace: the colour path binds layer i with setLayer(), the depth
      // path binds layer i of the OUTPUT depth array with setDepthLayer(). The
      // pass writes its destination directly, so nothing is copied afterwards.
      if(i < (int)m_mipRTs.size() && m_mipRTs[i].renderTarget)
      {
        rtForPass = m_mipRTs[i].renderTarget;
      }
    }

    // rtForPass starts as the node's own render target and is replaced by a
    // per-mip / per-face / per-layer one above, each branch guarded on the RT
    // existing. When none matches it can still be null, and Qt segfaults inside
    // beginPass rather than rejecting it, so skip the pass.
    if(!rtForPass)
    {
      qWarning() << "RenderedRawRasterPipelineNode: pass" << i
                 << "has no render target; skipping it";
      continue;
    }

    cb.beginPass(
        rtForPass, Qt::transparent,
        {depthClearForCompare(this->depthCompare()), 0}, invBatch);

    if(!clearOnly)
    {
      const QRhiViewport passViewport(0, 0, viewportSize.width(), viewportSize.height());
      cb.setGraphicsPipeline(pass.p.pipeline);
      cb.setViewport(passViewport);

      // drawWithPerMeshAuxRebind sets shader resources and issues the
      // draw call (or the per-sub-mesh loop for multi-mesh inputs).
      // Pass the per-invocation SRB so each draw reads its own UBO.
      // Forward the pass's fallback-binding plan so "REQUIRED: false"
      // VERTEX_INPUTS get their identity buffers bound.
      drawWithPerMeshAuxRebind(*pass.p.pipeline, passViewport, *invSRB, cb, pass.p.plan);
    }

    cb.endPass();

    if(i < (int)m_mipRTs.size() && m_mipRTs[i].renderTarget == rtForPass)
      copyResolved(m_mipRTs[i]);
  }

  m_mrtDrawn = true;

  if(m_executionMode == ExecutionMode::PerLayer)
  {
    const int end = std::min(m_perLayerDrawn, (int)m_mipRTs.size());
    for(int i = invocationCount; i < end; ++i)
    {
      if(!m_mipRTs[i].renderTarget)
        continue;
      cb.beginPass(
          m_mipRTs[i].renderTarget, Qt::transparent,
          {depthClearForCompare(this->depthCompare()), 0});
      cb.endPass();
      copyResolved(m_mipRTs[i]);
    }
    m_perLayerDrawn = invocationCount;
  }

  // CUBEMAP + MULTIVIEW finaliser: once every pass has ended, copy each layer of
  // the shadow TextureArray into the matching face of the public CubeMap. QRhi
  // face order is +X, -X, +Y, -Y, +Z, -Z, matching gl_ViewIndex, so layer i
  // maps to face i. With PER_MIP also active both are MipMapped and the loop
  // covers the whole chain: N * 6 pure GPU blits.
  if(m_cubeCopyShadowArray && m_cubeCopyCube)
  {
    auto* copyBatch = rhi.nextResourceUpdateBatch();
    const QSize faceSize = m_cubeCopyCube->pixelSize();
    const int mipLevels
        = (m_executionMode == ExecutionMode::PerMip && m_mipCount > 0)
              ? m_mipCount
              : 1;
    for(int mip = 0; mip < mipLevels; ++mip)
    {
      const QSize mipSize(
          std::max(1, faceSize.width() >> mip),
          std::max(1, faceSize.height() >> mip));
      for(int face = 0; face < 6; ++face)
      {
        QRhiTextureCopyDescription desc;
        desc.setPixelSize(mipSize);
        desc.setSourceLayer(face);
        desc.setSourceLevel(mip);
        desc.setSourceTopLeft(QPoint(0, 0));
        desc.setDestinationLayer(face);
        desc.setDestinationLevel(mip);
        desc.setDestinationTopLeft(QPoint(0, 0));
        copyBatch->copyTexture(
            m_cubeCopyCube, m_cubeCopyShadowArray, desc);
      }
    }
    cb.resourceUpdate(copyBatch);
  }

  // GENERATE_MIPS: call generateMips() on every declared OUTPUT target. For
  // cube-copy outputs that is the public cube, not the shadow array, which
  // downstream never samples and may not even be MipMapped. Skipped when
  // PER_MIP is active on the same output: the render loop already authored
  // distinct content per mip.
  {
    auto* mipBatch = rhi.nextResourceUpdateBatch();
    bool any = false;
    int colorIdx = 0;
    for(const auto& out : n.descriptor().outputs)
    {
      if(out.type == "depth")
        continue;
      if(out.generate_mips)
      {
        const bool perMipOwnsThis
            = m_executionMode == ExecutionMode::PerMip
              && colorIdx == m_perMipOutputIndex;
        if(!perMipOwnsThis)
        {
          QRhiTexture* tgt
              = (colorIdx == m_cubeCopyOutputIdx && m_cubeCopyCube)
                    ? m_cubeCopyCube
                    : (colorIdx == 0
                           ? pass.renderTarget.texture
                           : (colorIdx - 1
                                      < (int)pass.renderTarget
                                            .additionalColorTextures.size()
                                  ? pass.renderTarget
                                        .additionalColorTextures[colorIdx - 1]
                                  : nullptr));
          if(tgt)
          {
            generateMipsIfAny(*mipBatch, tgt);
            any = true;
          }
        }
      }
      ++colorIdx;
    }
    if(any)
      cb.resourceUpdate(mipBatch);
    else
      mipBatch->release();
  }
}

void RenderedRawRasterPipelineNode::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge)
{
  if(m_aux.unallocated)
    return;

  // Debug marker for capture-tool readability (RenderDoc /
  // Nsight show the scope boundary + node name). No GPU timing
  // attribution here — QRhi's lastCompletedGpuTime is CB-scope, not
  // pass-scope. RAII via QByteArray lifetime keeps the end-marker
  // paired even on early returns.
  cb.debugMarkBegin(QByteArrayLiteral("RawRasterPipeline"));
  struct MarkEnd
  {
    QRhiCommandBuffer* c;
    ~MarkEnd() { c->debugMarkEnd(); }
  } _me{&cb};

  // MRT nodes render to their internal target in runInitialPasses,
  // then blit the appropriate texture here.
  if(m_hasMRT)
  {
    auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
    if(it == this->m_passes.end())
      return;

    auto& pass = it->second;
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);

    cb.setGraphicsPipeline(pass.p.pipeline);
    cb.setShaderResources(pass.p.srb);

    auto* tex = pass.renderTarget.texture;
    cb.setViewport(QRhiViewport(
        0, 0, tex->pixelSize().width(), tex->pixelSize().height()));

    m_blit.draw(cb);
    return;
  }

  auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
  // Maybe the shader could not be created
  if(it == this->m_passes.end())
    return;
  // Procedural draws (VERTEX_INPUTS: [] + VERTEX_COUNT) have no mesh
  // and no vertex bindings — the draw issues cb.draw(vcount, icount)
  // directly via drawWithPerMeshAuxRebind's VERTEX_COUNT branch.
  if(!hasSomethingToDraw())
    return;

  resetPulses(renderer);

  auto& pass = it->second;

  // Draw the last pass
  {
    SCORE_ASSERT(pass.renderTarget.renderTarget);
    SCORE_ASSERT(pass.p.pipeline);
    SCORE_ASSERT(pass.p.srb);

    auto pipeline = pass.p.pipeline;
    auto srb = pass.p.srb;
    auto texture = pass.renderTarget.texture;

    auto layer = m_layers.find(&edge);
    if(layer != m_layers.end() && layer->second.resolve.pipeline)
    {
      auto& t = layer->second;
      const QSize sz = texture->pixelSize();
      const QRhiViewport viewport(0, 0, sz.width(), sz.height());
      const QRhiDepthStencilClearValue depthClear{depthClearForCompare(depthCompare()), 0};
      auto fullScreen = [&](const Pipeline& p) {
        cb.setGraphicsPipeline(p.pipeline);
        cb.setShaderResources(p.srb);
        cb.setViewport(viewport);
        cb.draw(3);
      };
      cb.endPass();
      cb.beginPass(t.renderTarget, t.clear, depthClear);
      if(t.clearTargets.pipeline)
        fullScreen(t.clearTargets);
      cb.setGraphicsPipeline(pipeline);
      cb.setViewport(viewport);
      drawWithPerMeshAuxRebind(*pipeline, viewport, *srb, cb, pass.p.plan);
      cb.endPass();

      if(t.readDepthTarget)
      {
        cb.beginPass(t.readDepthTarget, QColor{0, 0, 0, 0}, depthClear);
        fullScreen(t.resolve);
        cb.endPass();
        cb.beginPass(t.resumeTarget, QColor{0, 0, 0, 0}, depthClear);
      }
      else
      {
        cb.beginPass(t.resumeTarget, QColor{0, 0, 0, 0}, depthClear);
        fullScreen(t.resolve);
      }
      if(t.resolveDepth.pipeline)
        fullScreen(t.resolveDepth);
      return;
    }

    {
      const QRhiViewport viewport(
          0, 0, texture->pixelSize().width(), texture->pixelSize().height());
      cb.setGraphicsPipeline(pipeline);
      cb.setViewport(viewport);

      drawWithPerMeshAuxRebind(*pipeline, viewport, *srb, cb, pass.p.plan);
    }
  }
}

QRhiGraphicsPipeline::CompareOp
RenderedRawRasterPipelineNode::depthCompare() const noexcept
{
  const auto& declared = n.descriptor().default_state.depth_compare;
  return declared ? toCompareOp(*declared) : QRhiGraphicsPipeline::Greater;
}

bool RenderedRawRasterPipelineNode::followsRenderSize() const noexcept
{
  // The storage images are allocated at the render size. The MRT target needs
  // no re-init: it goes with the last of the output passes.
  return ossia::any_of(m_storage.images, [](const auto& img) { return img.owned; });
}

void RenderedRawRasterPipelineNode::process(int32_t port, const ossia::transform3d& v)
{
  m_uniforms.modelTransform = v;
}

QRhiGraphicsPipeline*
RenderedRawRasterPipelineNode::blendPassPipeline(QRhiGraphicsPipeline& pipeline)
{
  // Shadow casters and depth pre-passes do not blend: their blended draws
  // keep writing depth.
  const bool blends = std::any_of(
      pipeline.cbeginTargetBlends(), pipeline.cendTargetBlends(),
      [](const QRhiGraphicsPipeline::TargetBlend& b) { return b.enable; });
  if(!blends || !pipeline.hasDepthTest() || !pipeline.hasDepthWrite())
    return nullptr;
  return derivedPipeline(pipeline, pipeline.topology(), false);
}

QRhiGraphicsPipeline* RenderedRawRasterPipelineNode::derivedPipeline(
    QRhiGraphicsPipeline& pipeline, QRhiGraphicsPipeline::Topology topology,
    bool depthWrite)
{
  if(topology == pipeline.topology() && depthWrite == pipeline.hasDepthWrite())
    return &pipeline;
  for(const auto& d : m_derivedPipelines)
    if(d.base == &pipeline && d.topology == topology && d.depthWrite == depthWrite)
      return d.pipeline;
  if(!m_pipelineRhi)
    return nullptr;

  auto* ps = m_pipelineRhi->newGraphicsPipeline();
  ps->setName("RenderedRawRasterPipelineNode::derived");
  ps->setFlags(pipeline.flags());
  ps->setCullMode(pipeline.cullMode());
  ps->setFrontFace(pipeline.frontFace());
  ps->setTargetBlends(pipeline.cbeginTargetBlends(), pipeline.cendTargetBlends());
  ps->setDepthTest(pipeline.hasDepthTest());
  ps->setDepthWrite(depthWrite);
  ps->setDepthOp(pipeline.depthOp());
  ps->setStencilTest(pipeline.hasStencilTest());
  ps->setStencilFront(pipeline.stencilFront());
  ps->setStencilBack(pipeline.stencilBack());
  ps->setStencilReadMask(pipeline.stencilReadMask());
  ps->setStencilWriteMask(pipeline.stencilWriteMask());
  ps->setSampleCount(pipeline.sampleCount());
  ps->setLineWidth(pipeline.lineWidth());
  ps->setDepthBias(pipeline.depthBias());
  ps->setSlopeScaledDepthBias(pipeline.slopeScaledDepthBias());
  ps->setPatchControlPointCount(pipeline.patchControlPointCount());
  ps->setPolygonMode(pipeline.polygonMode());
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  ps->setMultiViewCount(pipeline.multiViewCount());
#endif
  ps->setShaderStages(pipeline.cbeginShaderStages(), pipeline.cendShaderStages());
  ps->setVertexInputLayout(pipeline.vertexInputLayout());
  ps->setShaderResourceBindings(pipeline.shaderResourceBindings());
  ps->setRenderPassDescriptor(pipeline.renderPassDescriptor());
  setSupportedTopology(*ps, topology);
  if(drawsUnsupportedFan(*ps) || !ps->create())
  {
    delete ps;
    ps = nullptr;
  }
  m_derivedPipelines.push_back({&pipeline, topology, depthWrite, ps});
  return ps;
}

void RenderedRawRasterPipelineNode::releaseDerivedPipelines(
    QRhiGraphicsPipeline* pipeline)
{
  std::erase_if(m_derivedPipelines, [&](const DerivedPipeline& d) {
    if(d.base != pipeline)
      return false;
    if(d.pipeline)
      d.pipeline->deleteLater();
    return true;
  });
}

void RenderedRawRasterPipelineNode::drawTopologyRuns(
    const CustomMesh& mesh, QRhiGraphicsPipeline& pipeline,
    const QRhiViewport& viewport, QRhiShaderResourceBindings& srb,
    QRhiCommandBuffer& cb, const FallbackBindingPlan& plan)
{
  using Topology = QRhiGraphicsPipeline::Topology;
  const auto& desc = n.descriptor();
  // A shader that declares it draws triangles gets the triangles. One drawn in
  // several views has no point size (libisf writes it for a declared points
  // topology only), which leaves the size of a point undefined.
  const bool triangles = desc.default_state.topology.has_value();
  const bool points = desc.multiview_count < 2;
  const auto drawn = [&](Topology t) {
    if(t == QRhiGraphicsPipeline::Points)
      return points && !triangles;
    return t == pipeline.topology() || !triangles;
  };

  QRhiGraphicsPipeline* bound = &pipeline;
  const auto draw = [&](std::size_t i, std::size_t base, Topology t, bool depthWrite,
                        uint32_t first, uint32_t end) {
    if(first >= end)
      return;
    auto* ps = derivedPipeline(pipeline, t, depthWrite);
    if(!ps)
      return;
    if(ps != bound)
    {
      cb.setGraphicsPipeline(ps);
      cb.setViewport(viewport);
      cb.setShaderResources(&srb);
      bound = ps;
    }
    mesh.drawSingleMesh(i, base, m_meshbufs, cb, plan, {first, end - first});
  };

  const bool depthWrite = pipeline.hasDepthWrite();
  // Empty when the blended draws need no pass of their own.
  uint32_t blendFirst = 0, blendEnd = 0;
  if(const auto blended = mesh.blendCommandRange();
     blended && blendPassPipeline(pipeline))
  {
    blendFirst = blended->first;
    blendEnd = blended->first + blended->count;
  }

  const auto& meshes = mesh.meshList().meshes;
  std::size_t base = 0;
  for(std::size_t i = 0; i < meshes.size(); base += meshes[i].buffers.size(), ++i)
  {
    if(!mesh.subMeshLayoutMatchesFirst(i))
      continue;
    const auto runs = mesh.topologyRuns(i);
    if(runs.empty())
    {
      draw(i, base, pipeline.topology(), depthWrite, 0u, 0xFFFFFFFFu);
      continue;
    }

    // One topology after the other: a pipeline is bound once.
    for(const Topology t :
        {QRhiGraphicsPipeline::Triangles, QRhiGraphicsPipeline::TriangleStrip,
         QRhiGraphicsPipeline::TriangleFan, QRhiGraphicsPipeline::Lines,
         QRhiGraphicsPipeline::LineStrip, QRhiGraphicsPipeline::Points})
    {
      if(!drawn(t))
        continue;
      for(const auto& run : runs)
      {
        if(run.topology != t)
          continue;
        const uint32_t first = run.commands.first;
        const uint32_t end = first + run.commands.count;
        if(blendFirst == blendEnd)
        {
          draw(i, base, t, depthWrite, first, end);
          continue;
        }
        draw(i, base, t, depthWrite, first, std::min(end, blendFirst));
        draw(i, base, t, depthWrite, std::max(first, blendEnd), end);
      }
    }
    // The blended draws in their order, from back to front.
    for(const auto& run : runs)
    {
      const uint32_t first = run.commands.first;
      const uint32_t end = first + run.commands.count;
      if(drawn(run.topology))
        draw(
            i, base, run.topology, false, std::max(first, blendFirst),
            std::min(end, blendEnd));
    }
  }
}

void RenderedRawRasterPipelineNode::releasePointDraws()
{
  m_pointDraws.clear();
  m_pointDrawsMade = false;
  for(auto** buf : {&m_pointIndices, &m_pointCommands})
    if(*buf)
      std::exchange(*buf, nullptr)->deleteLater();
}

void RenderedRawRasterPipelineNode::updatePointDraws(
    RenderList& renderer, QRhiResourceUpdateBatch& res, bool changed)
{
  const auto* mesh = dynamic_cast<const CustomMesh*>(m_mesh);
  const bool points = mesh && ossia::any_of(m_passes, [](const auto& pass) {
    const auto* ps = pass.second.p.pipeline;
    return ps && ps->topology() == QRhiGraphicsPipeline::Points;
  });
  if(!points)
  {
    releasePointDraws();
    return;
  }
  if(!changed && m_pointDrawsMade)
    return;
  m_pointDrawsMade = true;
  if(!m_pointDraws.update(mesh->meshList()))
    return;

  const auto upload = [&](QRhiBuffer*& buf, QRhiBuffer::UsageFlags usage,
                          const char* name, const void* data, std::size_t bytes) {
    if(!buf || buf->size() < bytes)
    {
      if(buf)
        buf->deleteLater();
      buf = renderer.state.rhi->newBuffer(QRhiBuffer::Static, usage, quint32(bytes));
      buf->setName(name);
      if(!buf->create())
      {
        delete std::exchange(buf, nullptr);
        return;
      }
    }
    res.uploadStaticBuffer(buf, 0, quint32(bytes), data);
  };

  const auto vertices = m_pointDraws.vertices();
  if(vertices.empty())
    return;
  upload(
      m_pointIndices, QRhiBuffer::IndexBuffer, "RawRaster::point_indices",
      vertices.data(), vertices.size_bytes());

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
  // Like the commands of the mesh, those of its points are in a buffer.
  static_assert(
      sizeof(ossia::geometry::draw_command) == MeshBuffers::indirect_record_stride);
  if(const auto* draws = m_pointDraws.mesh(0);
     draws && m_meshbufs.useIndirectDraw && m_meshbufs.gpuIndirectSupported)
    upload(
        m_pointCommands, QRhiBuffer::IndirectBuffer, "RawRaster::point_commands",
        draws->commands.data(),
        draws->commands.size() * sizeof(ossia::geometry::draw_command));
#endif
}

void RenderedRawRasterPipelineNode::drawMesh(
    const CustomMesh& mesh, std::size_t i, std::size_t base,
    const QRhiGraphicsPipeline& pipeline, QRhiCommandBuffer& cb,
    const FallbackBindingPlan& plan, DrawCommandRange range) const
{
  const auto* points = pipeline.topology() == QRhiGraphicsPipeline::Points && m_pointIndices
                           ? m_pointDraws.mesh(i)
                           : nullptr;
  // Otherwise the GPU wrote the commands or their count.
  const bool indirect = mesh.meshList().meshes[i].indirect_count.handle;
  if(!points || (m_meshbufs.useIndirectDraw && !indirect)
     || m_meshbufs.indirectCountBuffer)
  {
    mesh.drawSingleMesh(i, base, m_meshbufs, cb, plan, range);
    return;
  }

  const DrawIndexOverride other{
      .indices = m_pointIndices,
      .commands = points->commands,
      .indirect = indirect && i == 0 ? m_pointCommands : nullptr};
  // In the order of the commands: the blended ones are sorted.
  const auto& listed = points->listed;
  const auto count = uint32_t(listed.size());
  uint32_t c = std::min(range.first, count);
  const uint32_t end = c + std::min(range.count, count - c);
  while(c < end)
  {
    uint32_t next = c + 1;
    while(next < end && listed[next] == listed[c])
      next++;
    mesh.drawSingleMesh(
        i, base, m_meshbufs, cb, plan, {c, next - c}, listed[c] ? &other : nullptr);
    c = next;
  }
}

void RenderedRawRasterPipelineNode::drawWithPerMeshAuxRebind(
    QRhiGraphicsPipeline& pipeline, const QRhiViewport& viewport,
    QRhiShaderResourceBindings& srb, QRhiCommandBuffer& cb,
    const FallbackBindingPlan& plan)
{
  // A triangle fan the backend cannot draw and the engine could not lower
  // (setSupportedTopology warned): nothing, rather than other triangles.
  if(drawsUnsupportedFan(pipeline))
    return;

  // ScenePreprocessor's output geometry is always a single sub-mesh: regular
  // meshes and instance groups all ride one drawIndexedIndirect. The SRB is
  // bound once and the draw fans out through the indirect cmd list.
  cb.setShaderResources(&srb);

  // PIPELINE_STATE: { "VERTEX_COUNT": N, "INSTANCE_COUNT": M, "TOPOLOGY": ... }
  // is a procedural draw override: issue one cb.draw(N, M, 0, 0) and ignore the
  // incoming geometry's index and indirect buffers, letting the vertex shader
  // drive positions from gl_VertexIndex and gl_InstanceIndex. Used by
  // fullscreen passes (skybox, VERTEX_COUNT=3) and procedural geometry (VSA
  // plasma, VERTEX_COUNT=10000, TOPOLOGY=line_strip).
  //
  // When the shader declares non-empty VERTEX_INPUTS it reads vertex
  // attributes, so the draw count is clamped to the incoming geometry's
  // vertex_count. A shader living purely on gl_VertexIndex should declare
  // VERTEX_INPUTS: [], which builds the pipeline with no vertex bindings and
  // uses VERTEX_COUNT verbatim.
  {
    if(const auto declared = declaredVertexCount())
    {
      uint32_t vcount = *declared;
      const uint32_t icount = declaredInstanceCount().value_or(1u);

      const auto& drawn
          = m_primitiveGeometry.meshes ? m_primitiveGeometry : this->geometry;
      const bool hasVertexInputs = !n.descriptor().vertex_inputs.empty();
      if(hasVertexInputs && drawn.meshes && !drawn.meshes->meshes.empty())
      {
        const uint32_t incoming = (uint32_t)drawn.meshes->meshes[0].vertices;
        if(incoming > 0 && vcount > incoming)
          vcount = incoming;
      }

      // Bind vertex buffers from the geometry's `input` list, not from every
      // entry in m_meshbufs.buffers: the scene preprocessor appends the index
      // buffer and the scene-wide SSBOs to g.buffers for the auxiliary mapping,
      // and binding those as vertex buffers trips
      // VUID-vkCmdBindVertexBuffers-pBuffers-00627. g.input is authoritative.
      //
      // Which of those inputs, and in what order, is the plan's business:
      // the pipeline's layout was compacted to the streams the shader
      // reads, so slot k is g.input[plan.mesh_bindings[k]]. Skipping an
      // input on a null handle would shift every slot after it onto the
      // wrong stream, so an incomplete set binds nothing at all.
      QVarLengthArray<QRhiCommandBuffer::VertexInput, 8> inputs;
      bool inputsOk = true;
      if(drawn.meshes && !drawn.meshes->meshes.empty())
      {
        const auto& g0 = drawn.meshes->meshes[0];
        const auto slotCount
            = plan.compacted ? plan.mesh_bindings.size() : g0.input.size();
        for(std::size_t k = 0; k < slotCount && inputsOk; ++k)
        {
          const std::size_t in_idx
              = plan.compacted ? (std::size_t)plan.mesh_bindings[k] : k;
          if(in_idx >= g0.input.size())
          {
            inputsOk = false;
            break;
          }
          const auto& in = g0.input[in_idx];
          const std::size_t idx = (std::size_t)in.buffer;
          QRhiBuffer* h
              = idx < m_meshbufs.buffers.size() ? m_meshbufs.buffers[idx].handle
                                                : nullptr;
          if(!h)
          {
            inputsOk = false;
            break;
          }
          inputs.push_back({h, (quint32)in.byte_offset});
        }
      }
      if(!inputsOk)
        inputs.clear();
      if(!inputs.isEmpty())
        cb.setVertexInput(0, inputs.size(), inputs.data());

      if(plan.point_quads)
      {
        // applyPointQuads only marks a single-instance draw.
        if(vcount > 0 && icount == 1)
          cb.draw(6, vcount, 0, 0);
        return;
      }
      if(vcount > 0 && icount > 0)
        cb.draw(vcount, icount, 0, 0);
      return;
    }
  }

  // Single-mesh draw. ScenePreprocessor unified-MDI emits one sub-mesh
  // covering every regular cmd + every instance group; the indirect cmd
  // list fans out across them. Its alpha-blended draws are drawn after
  // every other one, without depth write, when the pipeline blends.
  if(auto* cm = dynamic_cast<const CustomMesh*>(m_mesh))
  {
    // Points and lines among the draws of a scene keep their topology, unless
    // the Mode control or the shader asks for points or lines everywhere.
    if(cm->hasTopologyRuns() && pipeline.topology() == QRhiGraphicsPipeline::Triangles)
    {
      drawTopologyRuns(*cm, pipeline, viewport, srb, cb, plan);
      return;
    }
    if(const auto blended = cm->blendCommandRange())
    {
      if(auto* blendPass = blendPassPipeline(pipeline))
      {
        drawMesh(*cm, 0, 0, pipeline, cb, plan, {0, blended->first});
        drawMesh(*cm, 0, 0, pipeline, cb, plan, {blended->first + blended->count});
        cb.setGraphicsPipeline(blendPass);
        cb.setViewport(viewport);
        cb.setShaderResources(&srb);
        drawMesh(*cm, 0, 0, pipeline, cb, plan, *blended);
        return;
      }
    }
    // With the plan: the pipeline was built for a compacted binding set,
    // and/or the shader declared "REQUIRED: false" VERTEX_INPUTS whose
    // semantics are missing from upstream geometry.
    const auto& meshes = cm->meshList().meshes;
    std::size_t base = 0;
    for(std::size_t i = 0; i < meshes.size(); base += meshes[i].buffers.size(), ++i)
      if(cm->subMeshLayoutMatchesFirst(i))
        drawMesh(*cm, i, base, pipeline, cb, plan);
  }
  else if(m_mesh)
  {
    m_mesh->draw(m_meshbufs, cb);
  }
}

RenderedRawRasterPipelineNode::~RenderedRawRasterPipelineNode() { }

bool RenderedRawRasterPipelineNode::isProceduralDraw() const noexcept
{
  const auto& desc = n.descriptor();
  return desc.vertex_inputs.empty()
         && ((desc.default_state.vertex_count.has_value()
              && *desc.default_state.vertex_count > 0)
             || !desc.default_state.vertex_count_expression.empty());
}

std::optional<uint32_t> RenderedRawRasterPipelineNode::declaredVertexCount() const
{
  const auto& ds = n.descriptor().default_state;
  if(ds.vertex_count)
    return ds.vertex_count;
  if(!ds.vertex_count_expression.empty())
    return (uint32_t)std::max(0, resolveIntExpression(ds.vertex_count_expression, 0));
  return std::nullopt;
}

std::optional<uint32_t> RenderedRawRasterPipelineNode::declaredInstanceCount() const
{
  const auto& ds = n.descriptor().default_state;
  if(ds.instance_count)
    return ds.instance_count;
  if(!ds.instance_count_expression.empty())
    return (uint32_t)std::max(0, resolveIntExpression(ds.instance_count_expression, 0));
  return std::nullopt;
}

// The node's side of the expression evaluator (RawPipelineExpressions.hpp):
// its ports, its input samplers, and the live byte size of its buffers.
RawPipelineExpressionInputs RenderedRawRasterPipelineNode::expressionInputs() const
{
  return RawPipelineExpressionInputs{
      .descriptor = n.descriptor(),
      .inputs = n.input,
      // Port 0 is the Geometry input.
      .firstPorts = port_counts{1, 0, 0},
      .inputSamplers = m_tex.inputSamplers,
      .bufferByteSize = [this](std::string_view name) -> int64_t {
        for(const auto& aux : m_aux.buffers)
          if(aux.name == name)
            return aux.size;
        for(const auto& s : m_storage.ssbos)
          if(s.name == name && s.buffer && s.buffer != m_storage.sentinelBuffer)
            return s.owned ? (int64_t)s.buffer->size() : borrowedBlockSize(s);
        for(const auto& u : m_storage.ubos)
          if(u.name == name && u.buffer && !u.owned
             && u.buffer != m_storage.sentinelUniformBuffer)
            return borrowedBlockSize(u);
        return 0;
      },
      .context = "RawRaster:",
      .cache = &m_expressionCache};
}

int RenderedRawRasterPipelineNode::resolveIntExpression(
    const std::string& expr, int fallback) const
{
  // Most declarations leave the expression out: skip building the inputs.
  if(expr.empty())
    return fallback;
  return resolveRawPipelineIntExpression(expressionInputs(), expr, fallback);
}

static std::optional<ossia::geometry> expandPrimitives(const ossia::geometry& g)
{
  if(!g.cpu_draw_commands.empty() || g.indirect_count.handle || g.find_auxiliary("_indirect_draw")
     || g.find_auxiliary("_indirect_draw_indexed"))
    return std::nullopt;

  auto cpuData = [&](int idx) -> const ossia::geometry::cpu_buffer* {
    if(idx < 0 || idx >= (int)g.buffers.size())
      return nullptr;
    return ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[idx].data);
  };

  std::vector<uint32_t> order;
  if(g.index.buffer >= 0)
  {
    const auto* ib = cpuData(g.index.buffer);
    if(!ib || !ib->raw_data)
      return std::nullopt;
    const int size = g.index.format == decltype(g.index)::uint16 ? 2 : 4;
    if(g.index.byte_offset + (int64_t)g.indices * size > ib->byte_size)
      return std::nullopt;
    const auto* base = static_cast<const char*>(ib->raw_data.get()) + g.index.byte_offset;
    order.resize(g.indices);
    for(int i = 0; i < g.indices; i++)
    {
      if(size == 2)
      {
        uint16_t v;
        std::memcpy(&v, base + i * 2, 2);
        order[i] = v;
      }
      else
      {
        std::memcpy(&order[i], base + i * 4, 4);
      }
    }
  }
  else
  {
    order.resize(std::max(0, g.vertices));
    for(int i = 0; i < g.vertices; i++)
      order[i] = i;
  }

  std::vector<uint32_t> list;
  auto topology = g.topology;
  switch(g.topology)
  {
    case ossia::geometry::triangle_strip:
      for(std::size_t i = 2; i < order.size(); i++)
      {
        const bool odd = (i - 2) % 2;
        list.insert(
            list.end(), {order[i - (odd ? 1 : 2)], order[i - (odd ? 2 : 1)], order[i]});
      }
      topology = ossia::geometry::triangles;
      break;
    case ossia::geometry::triangle_fan:
      for(std::size_t i = 2; i < order.size(); i++)
        list.insert(list.end(), {order[0], order[i - 1], order[i]});
      topology = ossia::geometry::triangles;
      break;
    case ossia::geometry::line_strip:
      for(std::size_t i = 1; i < order.size(); i++)
        list.insert(list.end(), {order[i - 1], order[i]});
      topology = ossia::geometry::lines;
      break;
    default:
      list = std::move(order);
      break;
  }

  ossia::geometry out = g;
  out.topology = topology;
  out.index.buffer = -1;
  out.index.byte_offset = 0;
  out.indices = 0;
  out.vertices = (int)list.size();
  for(std::size_t i = 0; i < g.input.size(); i++)
  {
    const auto& in = g.input[i];
    if(i >= g.bindings.size())
      return std::nullopt;
    if(g.bindings[i].classification == ossia::geometry::binding::per_instance)
      continue;
    const int64_t stride = g.bindings[i].byte_stride;
    const auto* src = cpuData(in.buffer);
    if(!src || !src->raw_data || stride <= 0)
      return std::nullopt;
    auto data = std::shared_ptr<char[]>(new char[std::max<std::size_t>(1, list.size() * stride)]);
    const auto* from = static_cast<const char*>(src->raw_data.get());
    for(std::size_t k = 0; k < list.size(); k++)
    {
      const int64_t at = in.byte_offset + (int64_t)list[k] * stride;
      if(at + stride > src->byte_size)
        return std::nullopt;
      std::memcpy(data.get() + k * stride, from + at, stride);
    }
    out.buffers.push_back(
        {.data = ossia::geometry::cpu_buffer{
             std::shared_ptr<void>(data, data.get()), (int64_t)(list.size() * stride)},
         .dirty = true});
    out.input[i] = {.buffer = (int)out.buffers.size() - 1, .byte_offset = 0};
  }
  return out;
}

const ossia::geometry_spec& RenderedRawRasterPipelineNode::drawGeometry()
{
  if(!n.descriptor().primitive_data || !geometry.meshes || geometry.meshes->meshes.empty())
    return geometry;

  const auto& g = geometry.meshes->meshes[0];
  const bool listed = g.index.buffer < 0
                      && (g.topology == ossia::geometry::triangles
                          || g.topology == ossia::geometry::lines
                          || g.topology == ossia::geometry::points);
  if(listed)
  {
    m_primitiveGeometry = {};
    m_primitiveSource = {};
    return geometry;
  }

  // NodeRenderer flags a geometry change for as long as the source buffers stay
  // dirty, and only acquireMesh on the source clears them, which never runs
  // here. A dirty flag is thus no proof of new data, and a CPU producer may
  // rewrite a buffer in place (same pointer, size and dirty_index): expand
  // again only when the source list or its CPU payloads' bytes changed.
  const auto payloadKey = [&] {
    std::size_t h = 0;
    for(const auto& b : g.buffers)
      if(const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data);
         cpu && cpu->raw_data && cpu->byte_size > 0)
        ossia::hash_combine(
            h, ossia::hash_bytes(cpu->raw_data.get(), (std::size_t)cpu->byte_size));
    return h;
  };
  const auto sameSource = [&] {
    if(!m_primitiveGeometry.meshes || m_primitiveSource != geometry
       || m_primitiveSourceIndex != geometry.meshes->dirty_index
       || m_primitiveSourceBuffers.size() != g.buffers.size())
      return false;
    for(std::size_t i = 0; i < g.buffers.size(); ++i)
    {
      const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[i].data);
      const auto key = cpu ? std::pair{(const void*)cpu->raw_data.get(), cpu->byte_size}
                           : std::pair{(const void*)nullptr, int64_t{}};
      if(m_primitiveSourceBuffers[i] != key)
        return false;
    }
    return m_primitiveSourceHash == payloadKey();
  };
  if(sameSource())
    return m_primitiveGeometry;
  m_primitiveSource = {};

  auto expanded = expandPrimitives(g);
  if(!expanded)
  {
    m_primitiveGeometry = {};
    if(!std::exchange(m_warnedPrimitiveData, true))
      qWarning() << "RawRaster: PRIMITIVE_DATA needs a non-indexed list or CPU-side "
                    "vertex and index data without indirect draws; PRIMITIVE_ID and "
                    "BARYCENTRIC are not meaningful on this geometry";
    return geometry;
  }
  auto list = std::make_shared<ossia::mesh_list>();
  list->meshes.push_back(std::move(*expanded));
  list->dirty_index = geometry.meshes->dirty_index;
  m_primitiveGeometry = {std::move(list), geometry.filters};
  m_primitiveSource = geometry;
  m_primitiveSourceIndex = geometry.meshes->dirty_index;
  m_primitiveSourceHash = payloadKey();
  m_primitiveSourceBuffers.clear();
  for(const auto& b : g.buffers)
  {
    const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data);
    m_primitiveSourceBuffers.emplace_back(
        cpu ? (const void*)cpu->raw_data.get() : nullptr, cpu ? cpu->byte_size : 0);
  }
  return m_primitiveGeometry;
}

QSize RenderedRawRasterPipelineNode::declaredOutputSize() const
{
  return rawPipelineDeclaredOutputSize(expressionInputs());
}

bool RenderedRawRasterPipelineNode::outputSizeReadsBufferSizes() const noexcept
{
  return rawPipelineOutputSizeReadsBufferSizes(n.descriptor());
}

int RenderedRawRasterPipelineNode::resolveManualInvocationCount() const
{
  return rawPipelineManualInvocationCount(expressionInputs());
}

}
