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
// baseColorArray<k>, metalRoughDyn<s>, ...: the per-channel aliases of the
// Scene Preprocessor's texture pool, deprecated in favour of materialArray<k>
// / materialDyn<s> (shader board P32).
bool isDeprecatedSceneTextureAlias(std::string_view name) noexcept
{
  for(std::string_view channel :
      {"baseColor", "metalRough", "normal", "emissive", "occlusion"})
  {
    if(!name.starts_with(channel))
      continue;
    auto rest = name.substr(channel.size());
    for(std::string_view kind : {"Array", "Dyn"})
    {
      if(!rest.starts_with(kind))
        continue;
      const auto digits = rest.substr(kind.size());
      return !digits.empty()
             && std::all_of(digits.begin(), digits.end(), [](char c) {
        return c >= '0' && c <= '9';
      });
    }
  }
  return false;
}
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

// Whether a raw raster AUXILIARY block refuses the producer's `buf` (U42,
// plan step 3), warning once per change of reason.
template <typename Aux>
bool refusesAux(Aux& aux, const QRhiBuffer* buf, int64_t offset, int64_t range)
{
  const QString why
      = blockRefusal(buf, aux.is_uniform, offset, range, aux.min_size);
  if(why.isEmpty())
  {
    aux.refused.clear();
    return false;
  }
  if(why != aux.refused)
  {
    qWarning().noquote() << "score.gfx:" << QString::fromStdString(aux.name) << why;
    aux.refused = why;
  }
  return true;
}

// The binding of a raw raster AUXILIARY / name-matched buffer: a borrowed
// buffer at the range its producer published (shader board U42).
template <typename Aux>
QRhiShaderResourceBinding auxBufferBinding(
    int slot, QRhiShaderResourceBinding::StageFlags stages, const Aux& aux)
{
  using B = QRhiShaderResourceBinding;
  const auto r = aux.owned ? BufferRange{}
                           : bindableRange(
                               aux.buffer, aux.offset, aux.size, aux.name.c_str(),
                               aux.is_uniform);
  if(r.size > 0)
  {
    if(aux.is_uniform)
      return B::uniformBuffer(slot, stages, aux.buffer, r.offset, r.size);
    if(aux.access == "read_only")
      return B::bufferLoad(slot, stages, aux.buffer, r.offset, r.size);
    if(aux.access == "write_only")
      return B::bufferStore(slot, stages, aux.buffer, r.offset, r.size);
    return B::bufferLoadStore(slot, stages, aux.buffer, r.offset, r.size);
  }
  if(aux.is_uniform)
    return B::uniformBuffer(slot, stages, aux.buffer);
  if(aux.access == "read_only")
    return B::bufferLoad(slot, stages, aux.buffer);
  if(aux.access == "write_only")
    return B::bufferStore(slot, stages, aux.buffer);
  return B::bufferLoadStore(slot, stages, aux.buffer);
}
}


static const constexpr auto rrp_blit_vs = R"_(#version 450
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

static const constexpr auto rrp_blit_fs = R"_(#version 450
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
static const constexpr auto rrp_blit_array_fs = R"_(#version 450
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
static const constexpr auto rrp_blit_cube_fs = R"_(#version 450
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
      if(m_materialUBO)
        b.push_back(QRhiShaderResourceBinding::uniformBuffer(2, stage, m_materialUBO));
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
  score::gfx::updateInputSamplerFilter(m_inputSamplers, node, input, spec);
}

void RenderedRawRasterPipelineNode::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  // Find which image-type sampler index this port corresponds to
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

  // The replaceTexture match key must be the sampler actually in the SRB
  // binding: allSamplers() substitutes m_inputSamplerOverrides[i] when a
  // per-bucket override is present. Same applies to the geometry-buffer
  // sampler rebind further down.
  auto srbKey = [&](int i) -> QRhiSampler* {
    if(i >= 0 && i < (int)m_inputSamplerOverrides.size()
       && m_inputSamplerOverrides[i])
      return m_inputSamplerOverrides[i];
    return m_inputSamplers[i].sampler;
  };

  if(sampler_idx < (int)m_inputSamplers.size())
  {
    auto& sampl = m_inputSamplers[sampler_idx];
    if(score::gfx::retargetSampler(sampl, tex))
    {
      auto* key = srbKey(sampler_idx);
      for(auto& [e, pass] : m_passes)
        if(pass.p.srb)
          score::gfx::replaceTexture(*pass.p.srb, key, tex);
      // Patch the per-invocation SRB pool too (PER_LAYER / PER_MIP /
      // MANUAL COUNT>1 clone the main SRB). QRhi generation-tracking only
      // covers rebuilding the same object, and this swaps to a different
      // QRhiTexture*.
      for(auto* invSrb : m_perInvocationSRBs)
        if(invSrb)
          score::gfx::replaceTexture(*invSrb, key, tex);
    }

    if(depthTex
       && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
       && sampler_idx + 1 < (int)m_inputSamplers.size())
    {
      auto& depthSampl = m_inputSamplers[sampler_idx + 1];
      if(depthSampl.texture != depthTex)
      {
        depthSampl.texture = depthTex;
        auto* depthKey = srbKey(sampler_idx + 1);
        for(auto& [e, pass] : m_passes)
          if(pass.p.srb)
            score::gfx::replaceTexture(*pass.p.srb, depthKey, depthTex);
        // Mirror onto the per-invocation SRB pool (see comment above).
        for(auto* invSrb : m_perInvocationSRBs)
          if(invSrb)
            score::gfx::replaceTexture(*invSrb, depthKey, depthTex);
      }
    }
  }
}

QRhiTexture* RenderedRawRasterPipelineNode::textureForOutput(const Port& output)
{
  if(!m_hasMRT)
    return nullptr;

  const auto& outputs = n.descriptor().outputs;
  for(int i = 0; i < (int)n.output.size() && i < (int)outputs.size(); i++)
  {
    if(n.output[i] == &output)
    {
      // Depth outputs expose the depth attachment directly: a multi-layer
      // Texture2DArray under EXECUTION_MODEL PER_LAYER, a plain 2D depth
      // texture otherwise. Downstream wires it through
      // SceneResourceRoute(ShadowMapArray) into scene_state.
      if(outputs[i].type == "depth")
        return m_mrtRenderTarget.depthTexture;

      // Color output: index 0 = primary texture, 1+ = additional
      int colorIdx = 0;
      for(int j = 0; j < i; j++)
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
      else if(colorIdx - 1 < (int)m_mrtRenderTarget.additionalColorTextures.size())
        return m_mrtRenderTarget.additionalColorTextures[colorIdx - 1];
    }
  }
  return nullptr;
}

std::vector<Sampler> RenderedRawRasterPipelineNode::allSamplers() const noexcept
{
  // Input ports
  std::vector<Sampler> samplers;
  samplers.reserve(m_inputSamplers.size());

  // Apply non-owning per-port sampler overrides published by the upstream
  // geometry's auxiliary_texture::sampler_handle. Applied only on the SRB-build
  // copy: m_inputSamplers keeps its own owning sampler so release() can delete
  // it without touching a registry-owned one.
  for(std::size_t i = 0; i < m_inputSamplers.size(); ++i)
  {
    if(ossia::contains(m_storageImageSamplers, (int)i))
      continue;
    auto s = m_inputSamplers[i];
    if(i < m_inputSamplerOverrides.size() && m_inputSamplerOverrides[i])
      s.sampler = m_inputSamplerOverrides[i];
    samplers.push_back(s);
  }

  // Audio textures, in the order the shader declares them
  return samplersInInputOrder<Sampler>(n.descriptor(), samplers, m_audioSamplers);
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

static QSize clampToTextureSizeMax(const QRhi& rhi, QSize sz, const char* what)
{
  const int maxSize = std::max(1, rhi.resourceLimit(QRhi::TextureSizeMax));
  if(sz.width() > maxSize || sz.height() > maxSize)
  {
    qWarning() << "RawRaster:" << what << sz
               << "exceeds the device limit" << maxSize
               << "; clamped, the shader sees the smaller image";
    sz = sz.boundedTo(QSize(maxSize, maxSize));
  }
  return sz;
}

static int clampToLimit(const QRhi& rhi, QRhi::ResourceLimit limit, int v, const char* what)
{
  const int maxV = std::max(1, rhi.resourceLimit(limit));
  if(v > maxV)
  {
    qWarning() << "RawRaster:" << what << v
               << "exceeds the device limit" << maxV
               << "; clamped, the shader sees the smaller image";
    return maxV;
  }
  return v;
}

// Diagnostic escape hatch, mirroring SCORE_GFX_NO_GPU_INDIRECT: set
// SCORE_GFX_NO_AUX_PLACEHOLDER_ZERO=1 to leave an unbound AUXILIARY placeholder
// created and never written. It exists so the resulting crash can be A/B'd on
// the machine that reproduces it without a second build; nothing in score sets
// it.
static bool auxPlaceholderZeroFillDisabled() noexcept
{
  static const bool off
      = qEnvironmentVariableIntValue("SCORE_GFX_NO_AUX_PLACEHOLDER_ZERO") > 0;
  return off;
}

// A placeholder for an AUXILIARY buffer nothing publishes, so the SRB stays
// valid. Sized from the LAYOUT (declared_size), rounded up to the 4 bytes
// RhiClearBuffer (vkCmdFillBuffer) needs.
//
// Zero-filled because Vulkan does not initialise VkBuffer memory, and shaders
// read these as sentinels: classic_pbr_openpbr gates its clustered-lighting and
// volumetric paths on `cluster_config.cluster_x == 0u`, then indexes
// cluster_light_counts / cluster_light_lists / vol_integrated with an id
// derived from that grid, so recycled memory there turns a 16-byte placeholder
// into a multi-gigabyte out-of-bounds read (same as the INPUTS-side
// placeholders in IsfBindingsBuilder::ensureStorageResources).
//
// The `camera` block is the exception: a shader reads it as a transform, and an
// all-zero viewProjection collapses every vertex to the origin, so it is seeded
// with identities, and with the render size shaders divide gl_FragCoord by.
void RenderedRawRasterPipelineNode::createAuxPlaceholder(
    QRhi& rhi, QRhiResourceUpdateBatch& res, AuxiliarySSBO& aux, QSize renderSize)
{
  const auto usage = aux.is_uniform ? QRhiBuffer::UniformBuffer : QRhiBuffer::StorageBuffer;
  const int64_t size
      = (std::max<int64_t>(aux.declared_size, aux.is_uniform ? 256 : 16) + 3) & ~int64_t(3);
  auto* dummy = rhi.newBuffer(bufferTypeFor(usage), usage, size);
  dummy->setName(aux.is_uniform ? "RRP_ubo_dummy" : "RRP_aux_dummy");
  aux.buffer = dummy;
  aux.size = size;
  aux.owned = true;
  if(!dummy->create())
  {
    qWarning() << "RawRaster: could not create the placeholder buffer for"
               << aux.name.c_str();
    return;
  }

  if(!auxPlaceholderZeroFillDisabled())
    RhiClearBuffer::clearBuffer(rhi, res, dummy, 0, (quint32)size);

  if(aux.name == "camera" && aux.is_uniform)
  {
    const int slots = (int)(size / (int64_t)sizeof(CameraUBOData));
    if(slots <= 0)
      return;
    std::vector<CameraUBOData> seed(slots);
    for(auto& c : seed)
      for(int i = 0; i < 4; i++)
      {
        c.view[i * 5] = 1.f;
        c.projection[i * 5] = 1.f;
        c.viewProjection[i * 5] = 1.f;
      }
    for(auto& c : seed)
    {
      c.renderSize[0] = float(renderSize.width());
      c.renderSize[1] = float(renderSize.height());
    }
    res.updateDynamicBuffer(dummy, 0, slots * (int)sizeof(CameraUBOData), seed.data());
  }
}

static bool isStorageImageBinding(const QRhiShaderResourceBinding& b) noexcept
{
  const auto t = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&b)->type;
  return t == QRhiShaderResourceBinding::ImageLoad
         || t == QRhiShaderResourceBinding::ImageStore
         || t == QRhiShaderResourceBinding::ImageLoadStore;
}

void RenderedRawRasterPipelineNode::appendAuxTextureBindings(
    ossia::small_vector<QRhiShaderResourceBinding, 4>& out, int& binding,
    int imageBinding)
{
  const auto stages = QRhiShaderResourceBinding::StageFlag::VertexStage
                      | QRhiShaderResourceBinding::StageFlag::FragmentStage;

  for(std::size_t i = 0; i < m_auxTextureSamplers.size(); ++i)
  {
    auto& ats = m_auxTextureSamplers[i];

    // Ladder: the owning rung binds the whole run as one textures() array plus
    // the shared sampler, matching the `<base>_tex[N]` / `<base>_smp` pair
    // isf.cpp emits, in that slot order. The other rungs are elements of the
    // array and take no slot of their own.
    if(ats.in_ladder())
    {
      if(!ats.owns_ladder())
      {
        ats.binding = -1;
        continue;
      }

      const int count = std::min<int>(
          ats.ladder_size, int(m_auxTextureSamplers.size() - i));
      ossia::small_vector<QRhiTexture*, 16> rungs;
      rungs.reserve(count);
      for(int k = 0; k < count; ++k)
      {
        auto& rung = m_auxTextureSamplers[i + k];
        rungs.push_back(rung.texture ? rung.texture : rung.placeholder);
      }

      out.push_back(
          QRhiShaderResourceBinding::textures(binding, stages, count, rungs.data()));
      ats.binding = binding;
      binding++;

      out.push_back(
          QRhiShaderResourceBinding::sampler(binding, stages, ats.boundSampler()));
      binding++;
      continue;
    }

    QRhiShaderResourceBinding b;
    if(ats.is_storage)
    {
      if(ats.access == "read_only")
        b = QRhiShaderResourceBinding::imageLoad(imageBinding, stages, ats.texture, 0);
      else if(ats.access == "write_only")
        b = QRhiShaderResourceBinding::imageStore(imageBinding, stages, ats.texture, 0);
      else
        b = QRhiShaderResourceBinding::imageLoadStore(
            imageBinding, stages, ats.texture, 0);
      out.push_back(b);
      ats.binding = imageBinding;
      imageBinding++;
      continue;
    }

    b = QRhiShaderResourceBinding::sampledTexture(
        binding, stages, ats.texture, ats.boundSampler());
    out.push_back(b);
    ats.binding = binding;
    binding++;
  }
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

  if(refusesBackend(renderer))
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

    int max_binding = m_firstSamplerBinding;
    auto samplers = allSamplers();
    if(!samplers.empty())
      max_binding += samplers.size();

    // Build additional bindings: auxiliary SSBOs + model UBO
    const auto bindingStages = QRhiShaderResourceBinding::StageFlag::VertexStage
                               | QRhiShaderResourceBinding::StageFlag::FragmentStage;

    ossia::small_vector<QRhiShaderResourceBinding, 4> additionalBindings;

    // INPUTS storage trio (storage_input SSBO / csf_image_input image2D /
    // uniform_input UBO) — order MUST match isf_emit_graphics_storage's
    // GLSL emission (declaration order, sequential bindings starting at
    // max_binding == m_firstSamplerBinding + samplers count; the images
    // carry their own bindings from 3).
    {
      auto extras = buildExtraBindings(m_storage);
      for(const auto& b : extras)
      {
        additionalBindings.push_back(b);
        if(!isStorageImageBinding(b))
          max_binding++;
      }
    }

    for(auto& aux : m_auxiliarySSBOs)
    {
      if(!aux.buffer)
        createAuxPlaceholder(rhi, res, aux, renderer.state.renderSize);

      // Persistent ping-pong pair: emit the read-only <name>_prev binding
      // FIRST (binding N), then the writable <name> binding (binding N+1).
      // GLSL emission uses the same ordering.
      if(aux.persistent && aux.prev_buffer)
      {
        additionalBindings.push_back(
            QRhiShaderResourceBinding::bufferLoad(
                max_binding, bindingStages, aux.prev_buffer));
        aux.prev_binding = max_binding;
        max_binding++;
      }

      const QRhiShaderResourceBinding binding
          = auxBufferBinding(max_binding, bindingStages, aux);


      additionalBindings.push_back(binding);
      aux.binding = max_binding;  // remember slot for per-sub-mesh patching
      max_binding++;
    }

    appendAuxTextureBindings(
        additionalBindings, max_binding, m_firstAuxImageBinding);

    additionalBindings.push_back(QRhiShaderResourceBinding::uniformBuffer(
        max_binding, bindingStages, m_modelUBO));

    auto bindings = createDefaultBindings(
        renderer, renderTarget, pubo, m_materialUBO, samplers,
        std::span<QRhiShaderResourceBinding>(
            additionalBindings.data(), additionalBindings.size()),
        m_firstSamplerBinding);

    auto& rhi = *renderer.state.rhi;
    auto ps = rhi.newGraphicsPipeline();
    ps->setName("RenderedRawRasterPipelineNode::initPass::ps");
    SCORE_ASSERT(ps);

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
    ps->setSampleCount(pipelineSamples);

    // Procedural draws (VERTEX_INPUTS: [] + VERTEX_COUNT) don't need
    // a mesh — skip preparePipeline (no vertex-input layout bindings
    // to set).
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

    if(hasDescriptorState)
    {
      // New path: pipeline_state drives blend/depth/cull/stencil. Seed the
      // blend (the runtime blend UI when enabled, else the ALPHA-derived
      // "over") on every attachment first so that a partial PIPELINE_STATE
      // declaration (e.g. just CULL_MODE) keeps it; applyPipelineState only
      // overrides blend when BLEND was explicitly declared.
      const auto seedBlends = rasterSeedBlends(
          desc, customBlend, renderTarget.colorAttachmentCount(), false);
      ps->setTargetBlends(seedBlends.begin(), seedBlends.end());
      ps->setDepthTest(true);
      ps->setDepthWrite(true);
      // Reverse-Z project rule (applyPipelineState overrides only if the
      // shader explicitly declares depth_compare).
      ps->setDepthOp(QRhiGraphicsPipeline::Greater);

      const bool depthAvailable
          = (renderTarget.depthTexture != nullptr)
            || (renderTarget.depthRenderBuffer != nullptr)
            || (renderTarget.msDepthTexture != nullptr);
      applyPipelineState(
          rhi, *ps, desc.default_state, renderTarget.colorAttachmentCount(),
          depthAvailable, /*wantsDepthByDefault=*/true);
    }
    else
    {
      // Legacy path: blend from the runtime UI or ALPHA, depth hardcoded on.
      const auto seedBlends = rasterSeedBlends(
          desc, customBlend, renderTarget.colorAttachmentCount(), false);
      ps->setTargetBlends(seedBlends.begin(), seedBlends.end());

      // Depth only when this target actually has a depth attachment: Metal's
      // API validation aborts on a depth-enabled draw with a nil
      // depthAttachment (the modern branch above gets this from
      // applyPipelineState's depthAvailable; this legacy branch has no such
      // call, so ask directly).
      const bool depthAvailable
          = (renderTarget.depthTexture != nullptr)
            || (renderTarget.depthRenderBuffer != nullptr)
            || (renderTarget.msDepthTexture != nullptr);
      ps->setDepthTest(depthAvailable);
      ps->setDepthWrite(depthAvailable);
      // Reverse-Z project rule.
      ps->setDepthOp(QRhiGraphicsPipeline::Greater);
    }

    if(desc.layer.enabled())
      applyLayerState(
          *ps,
          renderTarget.depthTexture || renderTarget.depthRenderBuffer
              || renderTarget.msDepthTexture,
          internalLayer);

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
    FallbackBindingPlan fallbackPlan;
    if(m_mesh)
    {
      if(auto* geom = m_mesh->semanticGeometry())
      {
        if(!remapPipelineVertexInputs(
               *ps, v, *geom, n.descriptor(),
               rhi, renderer.vertexFallbackPool(), res, fallbackPlan))
        {
          warnUnresolvedVertexInputs(v, *geom, n.descriptor());
          delete ps;
          delete pubo;
          delete bindings;
          return;
        }
      }
    }

    applyPointQuads(renderer, *ps, fallbackPlan);

    if(!checkMetalBufferBudget(rhi, *bindings, *ps, v, n.descriptor()))
    {
      delete ps;
      delete pubo;
      delete bindings;
      return;
    }

    ps->setShaderStages({{QRhiShaderStage::Vertex, v}, {QRhiShaderStage::Fragment, s}});
    requestIndirectCommandBuffers(*ps, rhi, v, s);
    dropStencilWithoutAttachment(*ps, renderTarget.hasStencil(), desc.description);

    ps->setShaderResourceBindings(bindings);

    SCORE_ASSERT(renderTarget.renderPass);
    ps->setRenderPassDescriptor(renderTarget.renderPass);

    compensateEpilogueMirror(*ps, renderer.state.api, n.descriptor());

    // A mesh whose geometry was filtered away has an empty vertex-input layout,
    // which cannot satisfy a vertex shader that declares inputs
    // (VUID-VkGraphicsPipelineCreateInfo-Input-07904), and there is nothing to
    // draw. Drop the pass; it is rebuilt when geometry comes back.
    const bool meshEmpty = m_mesh && !m_mesh->hasGeometry();
    if(meshEmpty || !ps->create())
    {
      if(!meshEmpty)
        qDebug() << "Warning! Pipeline not created";
      delete ps;
      ps = nullptr;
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
  for(auto* ubo : m_perInvocationUBOs)
    if(ubo) ubo->deleteLater();
  m_perInvocationUBOs.clear();
  for(auto* srb : m_perInvocationSRBs)
    if(srb) srb->deleteLater();
  m_perInvocationSRBs.clear();

  // A shader the backend cannot run draws nothing (refusesBackend warns):
  // allocate none of its targets, and publish none for consumers to read
  // uninitialised.
  if(refusesBackend(renderer))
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
    if(et == "PER_MIP")
      m_executionMode = ExecutionMode::PerMip;
    else if(et == "PER_CUBE_FACE")
      m_executionMode = ExecutionMode::PerCubeFace;
    else if(et == "PER_LAYER")
      m_executionMode = ExecutionMode::PerLayer;
    else if(et == "MANUAL")
      m_executionMode = ExecutionMode::Manual;
    else
      m_executionMode = ExecutionMode::Single;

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
        SCORE_ASSERT(mipRT->create());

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

    int max_binding = m_firstSamplerBinding;
    auto samplers = allSamplers();
    if(!samplers.empty())
      max_binding += samplers.size();

    // Build additional bindings: auxiliary SSBOs + model UBO
    const auto bindingStages = QRhiShaderResourceBinding::StageFlag::VertexStage
                               | QRhiShaderResourceBinding::StageFlag::FragmentStage;

    ossia::small_vector<QRhiShaderResourceBinding, 4> additionalBindings;

    // INPUTS storage trio (storage_input SSBO / csf_image_input image2D /
    // uniform_input UBO) — order MUST match isf_emit_graphics_storage's
    // GLSL emission (declaration order, sequential bindings starting at
    // max_binding == m_firstSamplerBinding + samplers count; the images
    // carry their own bindings from 3).
    {
      auto extras = buildExtraBindings(m_storage);
      for(const auto& b : extras)
      {
        additionalBindings.push_back(b);
        if(!isStorageImageBinding(b))
          max_binding++;
      }
    }

    for(auto& aux : m_auxiliarySSBOs)
    {
      if(!aux.buffer)
        createAuxPlaceholder(rhi, res, aux, renderer.state.renderSize);

      // Persistent ping-pong: <name>_prev (readonly) goes first.
      if(aux.persistent && aux.prev_buffer)
      {
        additionalBindings.push_back(
            QRhiShaderResourceBinding::bufferLoad(
                max_binding, bindingStages, aux.prev_buffer));
        aux.prev_binding = max_binding;
        max_binding++;
      }

      const QRhiShaderResourceBinding binding
          = auxBufferBinding(max_binding, bindingStages, aux);

      additionalBindings.push_back(binding);
      aux.binding = max_binding;  // remember slot for per-sub-mesh patching
      max_binding++;
    }

    appendAuxTextureBindings(
        additionalBindings, max_binding, m_firstAuxImageBinding);

    additionalBindings.push_back(QRhiShaderResourceBinding::uniformBuffer(
        max_binding, bindingStages, m_modelUBO));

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
        renderer, m_mrtRenderTarget, pubo, m_materialUBO, samplers,
        std::span<QRhiShaderResourceBinding>(
            additionalBindings.data(), additionalBindings.size()),
        m_firstSamplerBinding, pipelineSamples);

    auto ps = rhi.newGraphicsPipeline();
    ps->setName("RenderedRawRasterPipelineNode::initMRTPass::ps");
    SCORE_ASSERT(ps);

    ps->setSampleCount(pipelineSamples);

    // Multiview: activate the matching view count on the pipeline so that
    // `gl_ViewIndex` in the shader actually picks up the per-view state
    // (mat4[] viewProjection etc., emitted by the ISF layer). Must match
    // the color attachment's setMultiViewCount set in
    // createMultiViewRenderTarget above.
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    if(wantMultiview)
      ps->setMultiViewCount(mvCount);
#endif

    // preparePipeline sets the vertex-input layout from the mesh's
    // attributes. Skip for procedural draws (VERTEX_INPUTS: []): the
    // pipeline has no vertex bindings and the draw uses gl_VertexIndex.
    std::optional<QRhiGraphicsPipeline::Topology> geometryTopology;
    if(m_mesh && m_mesh->hasGeometry())
    {
      m_mesh->preparePipeline(*ps);
      geometryTopology = ps->topology();
    }

    const auto& desc = n.m_descriptor;
    const bool hasDescriptorState = stateAffectsPipeline(desc.default_state);

    QRhiGraphicsPipeline::TargetBlend customBlend = materialBlend(mat);

    if(hasDescriptorState)
    {
      // Seed the UI or ALPHA-derived blend on every attachment first;
      // applyPipelineState only overrides BLEND when the shader declares it.
      const auto seedBlends
          = rasterSeedBlends(desc, customBlend, pipelineColorCount, true);
      ps->setTargetBlends(seedBlends.begin(), seedBlends.end());
      ps->setDepthTest(true);
      ps->setDepthWrite(true);
      // Reverse-Z project rule (applyPipelineState overrides only if the
      // shader explicitly declares depth_compare).
      ps->setDepthOp(QRhiGraphicsPipeline::Greater);

      const bool depthAvailable
          = iterated || (m_mrtRenderTarget.depthTexture != nullptr)
            || (m_mrtRenderTarget.depthRenderBuffer != nullptr)
            || (m_mrtRenderTarget.msDepthTexture != nullptr);
      applyPipelineState(
          rhi, *ps, desc.default_state, pipelineColorCount,
          depthAvailable, /*wantsDepthByDefault=*/true);
    }
    else
    {
      // Legacy: UI or ALPHA-derived blend, hardcoded depth.
      const auto seedBlends
          = rasterSeedBlends(desc, customBlend, pipelineColorCount, true);
      ps->setTargetBlends(seedBlends.begin(), seedBlends.end());

      // Depth only when this target actually has a depth attachment: Metal's
      // API validation aborts on a depth-enabled draw with a nil
      // depthAttachment (the modern branch above gets this from
      // applyPipelineState's depthAvailable; this legacy branch has no such
      // call, so ask directly).
      const bool depthAvailable
          = iterated || (m_mrtRenderTarget.depthTexture != nullptr)
            || (m_mrtRenderTarget.depthRenderBuffer != nullptr)
            || (m_mrtRenderTarget.msDepthTexture != nullptr);
      ps->setDepthTest(depthAvailable);
      ps->setDepthWrite(depthAvailable);
      // Reverse-Z project rule.
      ps->setDepthOp(QRhiGraphicsPipeline::Greater);
    }

    // Same precedence rule as the single-target pass above: an explicitly
    // declared PIPELINE_STATE TOPOLOGY wins over the material mode control.
    if(!desc.default_state.topology.has_value())
    {
      applyModeTopology(*ps, mat.mode, geometryTopology);
    }

    // Remap vertex inputs by semantic (CSF-style; honour explicit
    // SEMANTIC). Procedural draws have no vertex inputs to remap — skip.
    // Same fallback-aware path as initPass — "REQUIRED: false" inputs
    // missing upstream land on a pooled identity buffer.
    FallbackBindingPlan fallbackPlan;
    if(m_mesh)
    {
      if(auto* geom = m_mesh->semanticGeometry())
      {
        if(!remapPipelineVertexInputs(
               *ps, v, *geom, n.descriptor(),
               rhi, renderer.vertexFallbackPool(), res, fallbackPlan))
        {
          qWarning() << "RawRaster::initMRTPass: remapPipelineVertexInputs FAILED";
          warnUnresolvedVertexInputs(v, *geom, n.descriptor());
          delete ps;
          delete pubo;
          delete bindings;
          return;
        }
      }
    }

    applyPointQuads(renderer, *ps, fallbackPlan);

    if(!checkMetalBufferBudget(rhi, *bindings, *ps, v, n.descriptor()))
    {
      delete ps;
      delete pubo;
      delete bindings;
      return;
    }

    ps->setShaderStages({{QRhiShaderStage::Vertex, v}, {QRhiShaderStage::Fragment, s}});
    requestIndirectCommandBuffers(*ps, rhi, v, s);
    dropStencilWithoutAttachment(
        *ps, m_mrtRenderTarget.hasStencil(), n.descriptor().description);
    ps->setShaderResourceBindings(bindings);

    SCORE_ASSERT(pipelineRP);
    ps->setRenderPassDescriptor(pipelineRP);

    compensateEpilogueMirror(*ps, renderer.state.api, n.descriptor());

    // A mesh whose geometry was filtered away has an empty vertex-input layout,
    // which cannot satisfy a vertex shader that declares inputs
    // (VUID-VkGraphicsPipelineCreateInfo-Input-07904), and there is nothing to
    // draw. Drop the pass; it is rebuilt when geometry comes back.
    const bool meshEmpty = m_mesh && !m_mesh->hasGeometry();
    if(meshEmpty || !ps->create())
    {
      if(!meshEmpty)
        qDebug() << "Warning! MRT Pipeline not created";
      delete ps;
      ps = nullptr;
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

  const bool srcIsArray = srcTex && (srcTex->flags() & QRhiTexture::TextureArray);
  const bool srcIsCube = srcTex && (srcTex->flags() & QRhiTexture::CubeMap);
  auto [vertexS, fragmentS] = score::gfx::makeShaders(
      renderer.state, rrp_blit_vs,
      srcIsCube ? rrp_blit_cube_fs : srcIsArray ? rrp_blit_array_fs : rrp_blit_fs);

  QRhiSampler* sampler = renderer.state.rhi->newSampler(
      QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  sampler->setName("RenderedRawRasterPipelineNode::MRT::blitSampler");
  sampler->create();
  m_blitSamplersByEdge[&edge] = sampler;

  const auto& mat
      = *reinterpret_cast<const PipelineChangingMaterial*>(m_prevPipelineChangingMaterial);
  QRhiGraphicsPipeline::TargetBlend blend
      = mat.enable_blend
            ? blendFor(isf::alpha_mode::premultiplied, isf::composite_mode::over)
            : copyBlendFor(
                  n.descriptor(), colorOutputDeclaration(n.descriptor(), n, *edge.source));
  if(rt.texture && !formatSupportsBlending(rt.texture->format()))
    blend = {};
  auto pip = score::gfx::buildPipeline(
      renderer, *m_blitMesh, vertexS, fragmentS, rt, nullptr, nullptr,
      std::array<Sampler, 1>{Sampler{sampler, srcTex}}, blend);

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

  m_materialSize = n.m_materialSize;
  if(m_materialSize > 0)
  {
    m_materialUBO
        = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, m_materialSize);
    m_materialUBO->setName("RenderedRawRasterPipelineNode::init::m_materialUBO");
    SCORE_ASSERT(m_materialUBO->create());
    if(n.m_material_data)
      res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, n.m_material_data.get());
  }

  m_modelUBO
      = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(float[16]));
  m_modelUBO->setName("RenderedRawRasterPipelineNode::init::m_modelUBO");
  SCORE_ASSERT(m_modelUBO->create());

  SCORE_ASSERT(m_passes.empty());
  SCORE_ASSERT(m_inputSamplers.empty());
  SCORE_ASSERT(m_audioSamplers.empty());

  m_inputSamplers = initInputSamplers(this->n, renderer, n.input, &n.descriptor());
  m_storageImageSamplers = storageImageInputSamplers(
      n.descriptor(), n.input, n.descriptor().mode == isf::descriptor::RawRaster ? 1 : 0);
  warnStorageImageUnits(rhi, "raw raster", {&n.m_vertexS, &n.m_fragmentS});

  // Build the auxiliary-texture binding table and seed the initial texture
  // pointers from the incoming geometry, recording a (sampler_idx, name) pair
  // for every image-style INPUT a geometry aux texture might serve. update()
  // re-runs the lookup on geometry change, so rebuilt or grown channel arrays
  // flow through without a cable.
  bindAuxTexturesInit(renderer);

  m_audioSamplers = initAudioTextures(renderer, n.m_audio_textures);

  {
    const auto& desc = n.descriptor();
    m_auxiliarySSBOs.clear();
    m_auxiliarySSBOs.reserve(desc.auxiliary.size() + desc.inputs.size());

    // Resolve a buffer for `ssbo` by looking up its name in the first
    // incoming geometry's auxiliary_buffer list. Used for the scene-aware
    // wiring where the upstream ScenePreprocessor publishes scene_lights /
    // scene_materials / per_draws as named aux buffers travelling with the
    // geometry edge.
    auto try_bind_from_geometry = [&](AuxiliarySSBO& ssbo) {
      if(!geometry.meshes || geometry.meshes->meshes.empty())
        return;
      const auto& mesh = geometry.meshes->meshes[0];
      auto* geo_aux = mesh.find_auxiliary(ssbo.name);
      if(!geo_aux || geo_aux->buffer < 0
         || geo_aux->buffer >= (int)mesh.buffers.size())
        return;
      const auto& geo_buf = mesh.buffers[geo_aux->buffer];
      if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
      {
        if(!gpu->handle
           || refusesAux(
               ssbo, static_cast<QRhiBuffer*>(gpu->handle), geo_aux->byte_offset,
               geo_aux->byte_size))
          return;
        ssbo.buffer = static_cast<QRhiBuffer*>(gpu->handle);
        // Borrowed, so take the reference update() and the teardown both
        // assume: releaseState() drops one for every non-owned slot.
        RenderList::adoptBuffer(ssbo.buffer);
        // As refreshAuxiliaryBuffers: 0 is the rest of the buffer.
        ssbo.size = geo_aux->byte_size > 0
                        ? geo_aux->byte_size
                        : std::max<int64_t>(0, gpu->byte_size - geo_aux->byte_offset);
        ssbo.offset = geo_aux->byte_offset;
        ssbo.owned = false;
      }
      else if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf.data))
      {
        // The published range is what gets uploaded (U42).
        const int64_t off = std::max<int64_t>(0, geo_aux->byte_offset);
        if(!cpu->raw_data || cpu->byte_size <= off)
          return;
        int64_t sz = geo_aux->byte_size > 0
                         ? std::min<int64_t>(geo_aux->byte_size, cpu->byte_size - off)
                         : cpu->byte_size - off;
        const auto* src = static_cast<const char*>(cpu->raw_data.get()) + off;
        // Usage flag must match the aux kind — binding a StorageBuffer-
        // only buffer as a uniform block (or vice versa) is rejected by
        // the Vulkan validation layer.
        const auto usage = ssbo.is_uniform ? QRhiBuffer::UniformBuffer
                                           : QRhiBuffer::StorageBuffer;
        const auto type = bufferTypeFor(usage);
        auto* buf = rhi.newBuffer(type, usage, sz);
        buf->setName(QByteArray("RRP_aux_") + ssbo.name.c_str());
        if(!buf->create())
        {
          qWarning() << "RawRaster: could not create the auxiliary buffer for"
                     << ssbo.name.c_str();
          delete buf;
          return;
        }
        // uploadStaticBuffer is only defined for non-Dynamic buffers, and a
        // uniform block is Dynamic everywhere -- see bufferTypeFor.
        if(type == QRhiBuffer::Dynamic)
          res.updateDynamicBuffer(buf, 0, (quint32)sz, src);
        else
          res.uploadStaticBuffer(buf, 0, sz, src);
        ssbo.buffer = buf;
        ssbo.size = sz;
        ssbo.offset = 0;
        ssbo.owned = true;
      }
    };

    // Compute the byte size required by a LAYOUT. Used when we need to
    // own the buffer (persistent aux). Flexible array members use `size`
    // as the element count (falls back to 1 if unspecified).
    auto aux_owned_size = [this](const isf::geometry_input::auxiliary_request& aux) -> int64_t {
      int64_t total = 0;
      int64_t arr_elem_bytes = 0;
      for(const auto& f : aux.layout)
      {
        auto bracket = f.type.find('[');
        std::string base = (bracket == std::string::npos) ? f.type : f.type.substr(0, bracket);
        int64_t sz = 0;
        if(base == "float" || base == "int" || base == "uint") sz = 4;
        else if(base == "vec2" || base == "ivec2" || base == "uvec2") sz = 8;
        else if(base == "vec3" || base == "ivec3" || base == "uvec3") sz = 16; // std430 pads
        else if(base == "vec4" || base == "ivec4" || base == "uvec4") sz = 16;
        else if(base == "mat4") sz = 64;
        else if(base == "mat3") sz = 48;
        else sz = 16; // conservative default for unknown types / structs
        if(bracket != std::string::npos)
        {
          // Flexible array (`name[]`) — size comes from SIZE expression.
          arr_elem_bytes = sz;
        }
        else
        {
          total += sz;
        }
      }
      int64_t count = 1;
      if(!aux.size.empty())
      {
        // A SIZE naming no input, or failing to parse, keeps 1024 elements.
        count = resolveIntExpression(aux.size, 1024);
      }
      else if(arr_elem_bytes > 0)
      {
        qWarning() << "RenderedRawRasterPipelineNode: aux SSBO has element size but no count;"
                      " falling back to 1024.";
        count = 1024;
      }
      return total + arr_elem_bytes * count;
    };

    // Top-level AUXILIARY textures: allocate one QRhiSampler per sampled
    // entry (storage-image entries don't need a sampler — imageLoad /
    // imageStore don't take one), seed with a type-appropriate
    // placeholder texture. Actual upstream resolution happens in
    // rebindAuxTextures() every frame.
    for(const auto& atx : desc.auxiliary_textures)
    {
      AuxTextureAuxSampler ats;
      ats.name = atx.name;
      ats.is_storage = atx.is_storage;
      ats.access = atx.access;
      ats.ladder_index = atx.ladder_index;
      ats.ladder_size = atx.ladder_size;

      // One sampler per ladder, held by the owning rung: that is the single
      // `sampler` binding isf.cpp emits alongside the texture array, and the
      // rungs cannot differ in sampler config -- it is part of the grouping key.
      if(!atx.is_storage && (!ats.in_ladder() || ats.owns_ladder()))
      {
        ats.sampler = score::gfx::makeSampler(rhi, atx.sampler);
        ats.declares_compare = score::gfx::declaresCompare(atx.sampler);
        ats.mips_follow_texture = atx.sampler.mipmap_mode.empty();
        ats.sampler->setName(
            ("RRP_aux_tex_sampler::" + atx.name).c_str());
      }

      // Pick placeholder matching the declared shape. Stored separately
      // so rebindAuxTextures can revert to it when upstream stops
      // publishing the aux name (otherwise we'd keep the stale upstream
      // handle around — UAF waiting to happen when the producer releases
      // the texture).
      if(atx.is_storage)
      {
        // A writable image nothing produces is the node's own: it gets its
        // declared WIDTH / HEIGHT (and DEPTH / LAYERS), resolved against the
        // node's inputs like the INPUTS storage images, instead of 1 x 1
        // (shader board R46). The render size fills in a missing side.
        QSize size{1, 1};
        int extent = 1;
        if(atx.access != "read_only"
           && (!atx.width_expression.empty() || !atx.height_expression.empty()))
        {
          const QSize rs = renderer.state.renderSize;
          size = QSize{
              atx.width_expression.empty()
                  ? rs.width()
                  : resolveIntExpression(atx.width_expression, rs.width()),
              atx.height_expression.empty()
                  ? rs.height()
                  : resolveIntExpression(atx.height_expression, rs.height())};
          const auto& ext
              = atx.dimensions == 3 ? atx.depth_expression : atx.layers_expression;
          if(!ext.empty())
            extent = resolveIntExpression(ext, 1);
          size = clampToTextureSizeMax(rhi, size, "storage image size");
          extent = clampToLimit(
              rhi,
              atx.dimensions == 3 ? QRhi::TextureSizeMax : QRhi::TextureArraySizeMax,
              extent, "storage image extent");
        }
        ats.placeholder = createStorageImagePlaceholder(
            rhi, res, atx.format, atx.dimensions, atx.is_array, atx.is_cubemap, size,
            extent);
      }
      ats.owns_placeholder = ats.placeholder != nullptr;
      if(!ats.placeholder)
      {
        if(atx.is_cubemap)
          ats.placeholder = &renderer.emptyTextureCube();
        else if(atx.dimensions == 3)
          ats.placeholder = &renderer.emptyTexture3D();
        else if(atx.is_array)
          ats.placeholder = &renderer.emptyTextureArray();
        else
          ats.placeholder = &renderer.emptyTexture();
      }
      ats.texture = ats.placeholder;

      m_auxTextureSamplers.push_back(std::move(ats));
    }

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
    // isf_emit_graphics_storage emits in GLSL.
    //
    // The walker below is still needed for indirect_draw storage_input, which
    // is special-cased at runtime and has no SRB binding.
    walk_descriptor_inputs(
        desc, startPC,
        [&](const isf::input& inp, const port_counts&, const port_counts&) {
          if(auto* s = ossia::get_if<isf::storage_input>(&inp.data))
          {
            if(!s->buffer_usage.empty())
              return; // indirect_draw handled elsewhere
          }
          // INPUTS storage_input / uniform_input / csf_image_input flow
          // through m_storage (initialised below). All other variants:
          // nothing to record here; the canonical walker still advances
          // port_idx correctly via `delta`.
        });

    // Init m_storage from desc.inputs (storage_input + csf_image_input
    // + uniform_input), in the GLSL emission order of isf.cpp: storage
    // images first from binding 3 (INPUTS, then AUXILIARY), then samplers,
    // then INPUTS storage in declaration order via isf_emit_graphics_storage,
    // then AUXILIARY storage, then AUXILIARY textures, then model UBO.
    if(m_firstStorageBinding < 0)
    {
      const int inputImageBindings = graphicsStorageImageBindingCount(desc);
      const int auxImageBindings = (int)ossia::count_if(
          desc.auxiliary_textures, [](const auto& atx) { return atx.is_storage; });
      m_firstAuxImageBinding = 3 + inputImageBindings;
      m_firstSamplerBinding = m_firstAuxImageBinding + auxImageBindings;
      const int firstStorageBinding = m_firstSamplerBinding
                                      + (int)allSamplers().size();
      m_firstStorageBinding = firstStorageBinding;
      collectGraphicsStorageResources(
          desc, firstStorageBinding, m_storage, startPC.inlets, 3);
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
    // aux_declared_size is the byte size the shader's own LAYOUT implies, so an
    // unresolved aux still gets a placeholder covering every member it reads.
    auto aux_declared_size
        = [&](const isf::geometry_input::auxiliary_request& aux) -> int64_t {
      int64_t count = 0;
      if(!aux.is_uniform && !aux.size.empty())
      {
        count = resolveIntExpression(aux.size, 1024);
      }
      return aux.is_uniform
                 ? score::gfx::calculateUniformBlockSize(aux.layout, (int)count, desc)
                 : score::gfx::calculateStorageBufferSize(aux.layout, (int)count, desc);
    };

    for(const auto& aux : desc.auxiliary)
    {
      AuxiliarySSBO ssbo;
      ssbo.name = aux.name;
      ssbo.access = aux.access;
      ssbo.persistent = aux.persistent && !aux.is_uniform;
      ssbo.is_uniform = aux.is_uniform;
      ssbo.declared_size = aux_declared_size(aux);
      if(aux.is_uniform)
        ssbo.min_size = score::gfx::minimumUniformBlockSize(aux.layout, desc);

      if(ssbo.persistent)
      {
        const int64_t sz = std::max<int64_t>(16, aux_owned_size(aux));
        auto alloc = [&](const char* suffix) -> QRhiBuffer* {
          auto* b = rhi.newBuffer(
              QRhiBuffer::Static, QRhiBuffer::StorageBuffer, (quint32)sz);
          b->setName(QByteArray("RRP_persistent_aux_") + aux.name.c_str() + suffix);
          b->create();
          // Zero-initialise so the first frame's readonly _prev reads don't
          // hit uninitialised memory.
          std::vector<char> zeros(sz, 0);
          res.uploadStaticBuffer(b, 0, sz, zeros.data());
          return b;
        };
        ssbo.buffer = alloc("");
        ssbo.prev_buffer = alloc("_prev");
        ssbo.size = sz;
        ssbo.owned = true;
      }
      else
      {
        try_bind_from_geometry(ssbo);
      }

      // Resolution census, printed before any placeholder exists: which
      // AUXILIARY names the upstream geometry actually published and which the
      // node will have to invent a buffer for. Whoever reads the
      // [AUX-PLACEHOLDER] lines below needs this list to know the trace was in
      // a position to observe anything at all.

      m_auxiliarySSBOs.push_back(std::move(ssbo));
    }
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
    m_blitMesh = &renderer.defaultQuad();
    if(m_blitMeshbufs.buffers.empty())
      m_blitMeshbufs = renderer.initMeshBuffer(*m_blitMesh, res);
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
    releaseBlendPassPipeline(it->second.p.pipeline);
    it->second.p.release();
    if(it->second.processUBO)
      it->second.processUBO->deleteLater();
    m_passes.erase(it);
  }

  if(m_hasMRT)
  {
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
      auto mrtIt = ossia::find_if(m_passes, [](auto& p) { return p.first == nullptr; });
      if(mrtIt != m_passes.end())
      {
        releaseBlendPassPipeline(mrtIt->second.p.pipeline);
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

  m_countClamp.release();
  m_meshbufs.clampedIndirectBuffer = nullptr;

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
      releaseBlendPassPipeline(pass.p.pipeline);
      pass.p.release();

      if(pass.processUBO)
      {
        pass.processUBO->deleteLater();
      }
    }

    m_passes.clear();
  }
  releaseLayerTargets();

  for(auto sampler : m_inputSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  m_inputSamplers.clear();
  // Override entries are non-owning (registry-owned). Just drop the
  // pointers — the registry's destroy() will deleteLater the underlying
  // QRhiSampler.
  m_inputSamplerOverrides.clear();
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

  delete m_materialUBO;
  m_materialUBO = nullptr;

  delete m_modelUBO;
  m_modelUBO = nullptr;

  m_blitMeshbufs = {}; // Freed in RenderList

  for(auto& aux : m_auxiliarySSBOs)
  {
    if(aux.owned && aux.buffer)
      aux.buffer->deleteLater();
    else if(aux.buffer)
      RenderList::dropAdoptedBuffer(*r.state.rhi, aux.buffer);
    if(aux.owned && aux.prev_buffer)
      aux.prev_buffer->deleteLater();
  }
  m_auxiliarySSBOs.clear();

  if(m_cameraInletBuffer)
  {
    m_cameraInletBuffer->deleteLater();
    m_cameraInletBuffer = nullptr;
  }
  m_cameraInletFrame = -1;
  m_cameraInletActive = false;

  // INPUTS storage trio (storage_input/csf_image_input/uniform_input)
  // — owned by m_storage; release frees the underlying QRhiBuffer/Texture.
  m_storage.release(r);
  m_firstStorageBinding = -1;

  for(auto& ats : m_auxTextureSamplers)
  {
    if(ats.sampler)
      ats.sampler->deleteLater();
    if(ats.owns_placeholder && ats.placeholder)
      ats.placeholder->deleteLater();
  }
  m_auxTextureSamplers.clear();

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
  for(auto* ubo : m_perInvocationUBOs)
    if(ubo) ubo->deleteLater();
  m_perInvocationUBOs.clear();
  for(auto* srb : m_perInvocationSRBs)
    if(srb) srb->deleteLater();
  m_perInvocationSRBs.clear();

  // Release MRT render target (textures are owned by us)
  if(m_hasMRT)
  {
    m_mrtRenderTarget.release();
    m_hasMRT = false;
  }

  m_mesh = nullptr;
  m_meshbufs = {};
  m_blitMesh = nullptr;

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
  m_blendPassRhi = renderer.state.rhi;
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
      audioChanged = true;

      auto& rhiSampler = (*sampl).sampler;
      auto& tex = (*sampl).texture;
      // Keep m_audioSamplers[i].texture in sync with the live GPU texture so
      // any later pipeline rebuild (rt_changed path in RenderList::render
      // calling removeOutputPass + addOutputPass) uses the live binding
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

  if(m_materialUBO && m_materialSize > 0 && (materialChanged || audioChanged))
  {
    char* data = n.m_material_data.get();
    SCORE_ASSERT(m_materialSize >= size_of_pipeline_material);
    if(std::memcmp(data, this->m_prevPipelineChangingMaterial, size_of_pipeline_material)
       != 0)
    {
      mustRecreatePasses = true;
      std::copy_n(data, size_of_pipeline_material, this->m_prevPipelineChangingMaterial);
    }
    res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, data);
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
  // What find_aux_size reports for a borrowed block: its published size, or
  // with a size of 0 the end of its buffer from its offset. Compared without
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
  for(auto& [e, pass] : m_passes)
    patch(pass.p.srb);
  for(auto* invSrb : m_perInvocationSRBs)
    patch(invSrb);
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
  // Matched by name in the first mesh's auxiliaries. What is cheap runs every
  // frame, since a producer changes neither the geometry nor its buffer to
  // publish another range of it (the CSF fast path, the Scene Preprocessor's
  // per-draw extent): the range of the buffer already borrowed, and a name that
  // is no longer published. Adopting another buffer, or uploading a CPU one,
  // waits for a geometry change, as producers that do it flag one.
  QRhi& rhi = *renderer.state.rhi;
  bool mustRecreatePasses = false;
  const ossia::geometry* mesh = geometry.meshes && !geometry.meshes->meshes.empty()
                                    ? &geometry.meshes->meshes[0]
                                    : nullptr;

  // Bind `aux` at its current range in every SRB that holds it.
  const auto rebind = [&](const AuxiliarySSBO& aux) {
    if(aux.binding < 0 || !aux.buffer)
      return;
    const auto range = aux.owned ? BufferRange{}
                                 : bindableRange(
                                       aux.buffer, aux.offset, aux.size,
                                       aux.name.c_str(), aux.is_uniform);
    for(auto& [e, pass] : m_passes)
      if(pass.p.srb)
        replaceBuffer(*pass.p.srb, aux.binding, aux.buffer, range);
    for(auto* invSrb : m_perInvocationSRBs)
      if(invSrb)
        replaceBuffer(*invSrb, aux.binding, aux.buffer, range);
  };

  for(auto& aux : m_auxiliarySSBOs)
  {
    const auto* geo_aux = mesh ? mesh->find_auxiliary(aux.name) : nullptr;
    const auto* geo_buf
        = geo_aux && geo_aux->buffer >= 0 && geo_aux->buffer < (int)mesh->buffers.size()
              ? &mesh->buffers[geo_aux->buffer]
              : nullptr;
    const auto* gpu
        = geo_buf ? ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf->data) : nullptr;
    const auto* cpu
        = geo_buf ? ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf->data) : nullptr;

    if(!(gpu && gpu->handle) && !cpu)
    {
      // No longer published (an InjectBuffer unwired, the producer gone): a
      // block that borrowed it reads a zero-filled placeholder again, as when
      // the name was never published, rather than the last buffer. Once: the
      // placeholder is owned, so the frames after it skip this.
      if(!aux.owned && aux.buffer)
      {
        RenderList::dropAdoptedBuffer(rhi, aux.buffer);
        aux.buffer = nullptr;
        aux.offset = 0;
        createAuxPlaceholder(rhi, res, aux, renderer.state.renderSize);
        rebind(aux);
      }
      continue;
    }

    if(gpu)
    {
      auto* new_buf = static_cast<QRhiBuffer*>(gpu->handle);
      // A size of 0 is the buffer to its end, from the published offset.
      const int64_t published
          = geo_aux->byte_size > 0
                ? geo_aux->byte_size
                : std::max<int64_t>(0, gpu->byte_size - geo_aux->byte_offset);
      if(aux.buffer == new_buf && !aux.owned)
      {
        if(aux.offset == geo_aux->byte_offset && aux.size == published)
          continue;
        if(refusesAux(aux, new_buf, geo_aux->byte_offset, geo_aux->byte_size))
        {
          // Stop borrowing it: the binding pass re-creates the placeholder
          // for a null buffer.
          RenderList::dropAdoptedBuffer(rhi, aux.buffer);
          aux.buffer = nullptr;
          aux.offset = 0;
          mustRecreatePasses = true;
          continue;
        }
        if(aux.offset != geo_aux->byte_offset)
        {
          // The same buffer, a new range: rebind it (U42).
          aux.offset = geo_aux->byte_offset;
          aux.size = published;
          mustRecreatePasses = true;
        }
        else
        {
          // The same buffer, more or less of it: the block's range is the
          // published extent, in every SRB that holds it, and $BYTESIZE_ /
          // $COUNT_ follow it.
          aux.size = published;
          if(outputSizeReadsBufferSizes())
            mustRecreatePasses = true;
          else
            rebind(aux);
        }
        continue;
      }
      if(!geometryChanged || aux.buffer == new_buf)
        continue;

      const bool refused
          = refusesAux(aux, new_buf, geo_aux->byte_offset, geo_aux->byte_size);
      if(refused && aux.buffer && !aux.owned)
      {
        // Stop borrowing the previous producer buffer: the binding pass
        // re-creates the placeholder for a null buffer.
        RenderList::dropAdoptedBuffer(rhi, aux.buffer);
        aux.buffer = nullptr;
        aux.offset = 0;
        mustRecreatePasses = true;
      }
      else if(!refused)
      {
        if(aux.owned && aux.buffer)
          aux.buffer->deleteLater();
        else if(aux.buffer)
          RenderList::dropAdoptedBuffer(rhi, aux.buffer);
        // Borrowed: a reference in RenderList's adoption registry, so the
        // producer's release defers to the drop above.
        RenderList::adoptBuffer(new_buf);
        aux.buffer = new_buf;
        aux.size = published;
        aux.offset = geo_aux->byte_offset;
        aux.owned = false;
        mustRecreatePasses = true;
      }
    }
    else if(cpu && geometryChanged)
    {
      // CPU buffer: upload its published range to the GPU (U42), in a buffer
      // of the kind the shader declares, as the first bind does: a uniform
      // block got a storage buffer here.
      const int64_t off = std::max<int64_t>(0, geo_aux->byte_offset);
      if(cpu->raw_data && cpu->byte_size > off)
      {
        const int64_t sz
            = geo_aux->byte_size > 0
                  ? std::min<int64_t>(geo_aux->byte_size, cpu->byte_size - off)
                  : cpu->byte_size - off;
        const auto* src = static_cast<const char*>(cpu->raw_data.get()) + off;

        if(aux.owned && aux.buffer)
          renderer.releaseBuffer(aux.buffer);
        else if(aux.buffer)
          RenderList::dropAdoptedBuffer(rhi, aux.buffer);

        const auto usage
            = aux.is_uniform ? QRhiBuffer::UniformBuffer : QRhiBuffer::StorageBuffer;
        const auto type = bufferTypeFor(usage);
        auto* buf = rhi.newBuffer(type, usage, sz);
        buf->setName(QByteArray("RRP_aux_") + aux.name.c_str());
        buf->create();
        if(type == QRhiBuffer::Dynamic)
          res.updateDynamicBuffer(buf, 0, (quint32)sz, src);
        else
          res.uploadStaticBuffer(buf, 0, sz, src);

        aux.buffer = buf;
        aux.size = sz;
        aux.offset = 0;
        aux.owned = true;
        mustRecreatePasses = true;
      }
    }
  }
  return mustRecreatePasses;
}

void RenderedRawRasterPipelineNode::dropCameraInletGeometry()
{
  const int port = n.cameraInput();
  if(port < 0)
    return;
  bool clobbered = false;
  for(auto it = m_portGeometries.begin(); it != m_portGeometries.end();)
  {
    if(it->first.first == port)
    {
      clobbered |= it->second == this->geometry;
      it = m_portGeometries.erase(it);
    }
    else
    {
      ++it;
    }
  }
  if(!clobbered)
    return;
  ossia::geometry_spec own;
  if(!m_portGeometries.empty())
    own = m_portGeometries.begin()->second;
  if(this->geometry != own)
  {
    this->geometry = std::move(own);
    this->geometryChanged = true;
  }
}

void RenderedRawRasterPipelineNode::updateCameraInlet(
    RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize)
{
  auto cam = ossia::find_if(m_auxiliarySSBOs, [](const AuxiliarySSBO& aux) {
    return aux.name == "camera" && aux.is_uniform;
  });
  if(cam == m_auxiliarySSBOs.end() || cam->binding < 0)
    return;

  // update() runs once per output edge; the scene walk and the upload are
  // per frame, the SRB patch below is per call since a pass rebuilt by a
  // later edge binds the geometry's buffer again.
  if(m_cameraInletFrame != renderer.frame)
  {
    m_cameraInletFrame = renderer.frame;
    m_cameraInletActive = false;
    if(const int port = n.cameraInput(); port >= 0)
    {
      ossia::small_vector<ossia::scene_spec, 2> scenes;
      forEachSceneOnPort(port, [&](const ossia::scene_spec& s) { scenes.push_back(s); });
      if(!scenes.empty())
      {
        const ossia::scene_spec scene
            = scenes.size() == 1 ? scenes.front()
                                 : ossia::merge_scenes(std::span<const ossia::scene_spec>{
                                       scenes.data(), scenes.size()});
        FlatScene fs;
        flattenScene(
            scene, fs,
            renderSize.height() > 0 ? float(renderSize.width()) / renderSize.height()
                                    : 1.f);
        const std::size_t count = fs.cameras.size();
        if(count > 0 && !m_cameraInletBuffer)
        {
          const int64_t size = std::max<int64_t>(
              (cam->declared_size + 15) & ~int64_t(15),
              16 * (int64_t)sizeof(CameraUBOData));
          m_cameraInletBuffer = renderer.state.rhi->newBuffer(
              QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, (quint32)size);
          m_cameraInletBuffer->setName("RRP_camera_inlet");
          if(!m_cameraInletBuffer->create())
          {
            qWarning()
                << "RawRaster: could not create the camera buffer for the Camera input";
            delete m_cameraInletBuffer;
            m_cameraInletBuffer = nullptr;
          }
        }
        if(count > 0 && m_cameraInletBuffer)
        {
          const std::size_t fit = std::min<std::size_t>(
              count, m_cameraInletBuffer->size() / sizeof(CameraUBOData));
          ossia::small_vector<CameraUBOData, 4> packed(fit);
          for(std::size_t k = 0; k < fit; ++k)
          {
            const auto& e = fs.cameras[cameraPackIndex(k, count, fs.activeCameraIndex)];
            packCameraUBO(packed[k], *e.component, e.worldTransform, renderSize, 0.f);
          }
          res.updateDynamicBuffer(
              m_cameraInletBuffer, 0, (quint32)(fit * sizeof(CameraUBOData)),
              packed.data());
          m_cameraInletActive = true;
        }
      }
    }
  }
  if(!m_cameraInletBuffer)
    return;

  QRhiBuffer* const want = m_cameraInletActive ? m_cameraInletBuffer : cam->buffer;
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
      if(cur != want && (cur == cam->buffer || cur == m_cameraInletBuffer))
        replaceBuffer(*srb, cam->binding, want);
      return;
    }
  };
  for(auto& [e, pass] : m_passes)
    patch(pass.p.srb);
  for(auto* invSrb : m_perInvocationSRBs)
    patch(invSrb);
}

void RenderedRawRasterPipelineNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  dropCameraInletGeometry();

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
    for(auto& [edge, pass] : m_passes)
      if(pass.p.srb)
        bindUpstreamImagesFromGeometry(
            m_storage, geometry.meshes->meshes[0], pass.p.srb);
    // Mirror onto the per-invocation SRB pool (PER_LAYER / PER_MIP /
    // MANUAL COUNT>1 clone the main SRB): invocations 1..N-1 own separate
    // SRBs and must pick up the same geometry-published buffer/image swaps,
    // otherwise they keep the stale (possibly deleteLater'd) upstream handle
    // -> UAF/garbage on all layers/mips but the first when upstream reallocs.
    for(auto* invSrb : m_perInvocationSRBs)
      if(invSrb)
        bindUpstreamImagesFromGeometry(
            m_storage, geometry.meshes->meshes[0], invSrb);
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
      // Geometry removed — need to recreate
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
  if(std::exchange(m_auxSamplerChanged, false))
    mustRecreatePasses = true;
  // OUTPUTS.WIDTH / HEIGHT may read inputs: the target follows them.
  if(m_hasMRT && m_declaredOutputSize.isValid()
     && declaredOutputSize() != m_declaredOutputSize)
    mustRecreatePasses = true;

  if(mustRecreatePasses)
  {
    for(auto& pass : m_passes)
    {
      releaseBlendPassPipeline(pass.second.p.pipeline);
      pass.second.p.release();
      if(pass.second.processUBO)
        pass.second.processUBO->deleteLater();
    }
    m_passes.clear();
    releaseLayerTargets();

    for(auto& [e, sampler] : m_blitSamplersByEdge)
      sampler->deleteLater();
    m_blitSamplersByEdge.clear();

    if(m_hasMRT)
    {
      m_mrtRenderTarget.release();
      initMRTPass(renderer, res);
      initMRTBlitPasses(renderer, res);
    }
    else
    {
      for(Edge* edge : n.output[0]->edges)
      {
        auto rt = renderer.renderTargetForOutput(*edge);
        if(rt.renderTarget)
        {
          initPass(rt, renderer, res, *edge);
        }
      }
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
      for(auto& [edge, pass] : m_passes)
        if(pass.p.srb)
          bindUpstreamImagesFromGeometry(
              m_storage, geometry.meshes->meshes[0], pass.p.srb);
      // Mirror onto the per-invocation SRB pool (see the symmetric loop in
      // the per-frame refresh above): invocations 1..N-1 own separate SRBs
      // and must pick up the same freshly-bound geometry buffers/images.
      for(auto* invSrb : m_perInvocationSRBs)
        if(invSrb)
          bindUpstreamImagesFromGeometry(
              m_storage, geometry.meshes->meshes[0], invSrb);
      bindGeometryBuffersToAllSrbs(renderer, res);

      // Re-run rebindAuxTextures here. It is idempotent, short-circuiting when
      // the slot's cached texture matches the upstream's current one. On true,
      // hot-patch the existing SRBs with replaceTexture instead of another
      // mustRecreatePasses cycle: the pipeline layout is unchanged.
      if(rebindAuxTextures(renderer))
      {
        // The replaceTexture match key must be the sampler actually in the SRB
        // binding. allSamplers() substitutes m_inputSamplerOverrides[i] when
        // ScenePreprocessor publishes a per-bucket sampler_handle, so each
        // material's wrap/filter survives; replaceTexture matches by sampler
        // pointer (Utils.cpp), and passing the original sampler as the key when
        // the SRB holds the override silently no-ops.
        const auto srb_key = [&](std::size_t i) -> QRhiSampler* {
          if(i < m_inputSamplerOverrides.size() && m_inputSamplerOverrides[i])
            return m_inputSamplerOverrides[i];
          return m_inputSamplers[i].sampler;
        };
        for(auto& [edge, pass] : m_passes)
        {
          if(!pass.p.srb)
            continue;
          for(std::size_t i = 0; i < m_inputSamplers.size(); ++i)
          {
            auto& s = m_inputSamplers[i];
            if(s.texture && s.sampler)
              score::gfx::replaceTexture(
                  *pass.p.srb, srb_key(i), s.texture);
          }
        }
        for(auto* invSrb : m_perInvocationSRBs)
        {
          if(!invSrb)
            continue;
          for(std::size_t i = 0; i < m_inputSamplers.size(); ++i)
          {
            auto& s = m_inputSamplers[i];
            if(s.texture && s.sampler)
              score::gfx::replaceTexture(
                  *invSrb, srb_key(i), s.texture);
          }
        }
      }
    }
  }

  m_mrtRenderedThisFrame = false;
  m_countClampedThisFrame = false;

  updateCameraInlet(renderer, res, renderer.renderSize(edge));

  n.standardUBO.passIndex = 0;
  n.standardUBO.viewIndex = 0;
  const bool firstUpdateOfFrame
      = advanceFrameIndex(n.standardUBO.frameIndex, m_frameIndexFrame, renderer.frame);
  std::copy_n(renderer.currentDate, 4, n.standardUBO.date);

  auto sz = renderer.renderSize(edge);
  n.standardUBO.renderSize[0] = sz.width();
  n.standardUBO.renderSize[1] = sz.height();

  // Update all the process UBOs (blit passes have nullptr processUBO)
  for(auto& [e, pass] : m_passes)
  {
    if(!pass.processUBO)
      continue;
    res.updateDynamicBuffer(
        pass.processUBO, 0, sizeof(ProcessUBO), &this->n.standardUBO);
  }

  res.updateDynamicBuffer(m_modelUBO, 0, sizeof(float[16]), m_modelTransform.matrix);

  // Reset event ports now that the material UBO has captured their pulse
  // value via updateMaterials() above. If anything fired, set the shared
  // materialChanged flag so next frame's updateMaterials() uploads the
  // now-zero CPU memory instead of being gated out as unchanged.
  if(n.resetEventPortsAfterFrame())
    this->materialChanged = true;

  // Persistent AUXILIARY ping-pong: swap buffer/prev_buffer pointers, then
  // patch every pipeline's SRB so binding slots reference the post-swap
  // buffers. Done at the end of update() so the pass that renders this
  // frame already reads the previous frame's writes via `<name>_prev`.
  bool anyPersistentSwap = false;
  for(auto& aux : m_auxiliarySSBOs)
  {
    if(!firstUpdateOfFrame || !aux.persistent || !aux.prev_buffer
       || n.standardUBO.frameIndex < 1u)
      continue;
    std::swap(aux.buffer, aux.prev_buffer);
    anyPersistentSwap = true;
  }
  if(anyPersistentSwap)
  {
    for(auto& [e, pass] : m_passes)
    {
      if(!pass.p.srb)
        continue;
      for(const auto& aux : m_auxiliarySSBOs)
      {
        if(!aux.persistent || aux.binding < 0 || aux.prev_binding < 0)
          continue;
        score::gfx::replaceBuffer(*pass.p.srb, aux.prev_binding, aux.prev_buffer);
        score::gfx::replaceBuffer(*pass.p.srb, aux.binding, aux.buffer);
      }
      // No trailing create() — replaceBuffer's updateResources() fast
      // path already refreshes the backend descriptor state.
    }
    // Per-invocation SRB pool (PerMip / PerCubeFace / Manual EXECUTION_MODELs)
    // shares the same persistent aux bindings as pass.p.srb. Without this
    // loop, invocation 0 reads post-swap data while invocations 1..N-1 read
    // the pre-swap (now `prev_buffer`-backed) buffers.
    for(auto* invSrb : m_perInvocationSRBs)
    {
      if(!invSrb)
        continue;
      for(const auto& aux : m_auxiliarySSBOs)
      {
        if(!aux.persistent || aux.binding < 0 || aux.prev_binding < 0)
          continue;
        score::gfx::replaceBuffer(*invSrb, aux.prev_binding, aux.prev_buffer);
        score::gfx::replaceBuffer(*invSrb, aux.binding, aux.buffer);
      }
    }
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
  m_auxTextureBindings.clear();
  const auto& desc = n.descriptor();

  // initInputSamplers walks n.input[] and pushes one sampler per Types::Image
  // port, plus a depth sampler when the port has SamplableDepth.
  // walk_descriptor_inputs supplies the canonical sampler delta per input, so
  // each image-like INPUT lands on its matching slot.
  walk_descriptor_inputs(
      desc, [&](const isf::input& inp, const port_counts& cur, const port_counts& delta) {
        if(delta.samplers > 0)
          m_auxTextureBindings.push_back({cur.samplers, inp.name});
      });

  // Seed initial texture pointers from whatever geometry was already
  // published at init() time (typically none — the real lookup happens
  // on the first update()'s geometryChanged branch).
  rebindAuxTextures(renderer);
}

QRhiTexture*
RenderedRawRasterPipelineNode::portTexture(RenderList& renderer, int sampler_idx) const
{
  // Same sampler numbering as updateInputTexture, same texture choice as
  // initInputSamplers.
  int idx = 0;
  for(auto* p : node.input)
  {
    if(p->type != Types::Image)
      continue;
    if(idx == sampler_idx)
    {
      QRhiTexture* tex = nullptr;
      if((p->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
      {
        for(auto* edge : p->edges)
        {
          auto it = edge->source->node->renderedNodes.find(&renderer);
          if(it != edge->source->node->renderedNodes.end())
          {
            tex = it->second->textureForOutput(*edge->source);
            break;
          }
        }
      }
      else
      {
        tex = renderer.renderTargetForInputPort(*p).texture;
      }
      return tex ? tex : &renderer.emptyTextureFor(*p);
    }
    idx++;
    if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
      idx++;
  }
  return &renderer.emptyTexture();
}

bool RenderedRawRasterPipelineNode::rebindAuxTextures(RenderList& renderer)
{
  bool changed = false;
  const ossia::geometry* mesh
      = geometry.meshes && !geometry.meshes->meshes.empty()
            ? &geometry.meshes->meshes[0]
            : nullptr;

  // Path A: texture overrides on input-port-backed samplers -- an INPUTS image
  // whose name matches a geometry aux texture gets its sampler's texture
  // swapped. When the geometry also publishes a sampler_handle, swap that too:
  // that is how ScenePreprocessor's per-bucket samplers take effect.
  for(auto& b : m_auxTextureBindings)
  {
    if(b.sampler_idx < 0 || b.sampler_idx >= (int)m_inputSamplers.size())
      continue;
    const auto* aux = mesh ? mesh->find_auxiliary_texture(b.name) : nullptr;
    auto* tex = aux ? static_cast<QRhiTexture*>(aux->native_handle) : nullptr;
    auto& slot = m_inputSamplers[b.sampler_idx];
    if(aux && !b.aliasWarned && isDeprecatedSceneTextureAlias(b.name))
    {
      // The Scene Preprocessor still publishes its texture pool under the
      // per-channel aliases saved shaders declare (shader board P32).
      b.aliasWarned = true;
      qWarning().noquote()
          << QStringLiteral(
                 "Raw raster: input \"%1\" is a deprecated name of the Scene "
                 "Preprocessor's texture pool; use materialArray<k> / "
                 "materialDyn<s>.")
                 .arg(QString::fromStdString(b.name));
    }
    if(!tex)
    {
      // The geometry no longer publishes it, and its producer may already have
      // released it (a disconnected Cubemap Loader): hand the slot back to the
      // port, unless updateInputTexture already has, and drop the override
      // sampler that came with it.
      if(b.applied)
      {
        if(slot.texture == b.applied)
        {
          score::gfx::retargetSampler(slot, portTexture(renderer, b.sampler_idx));
          changed = true;
        }
        b.applied = nullptr;
        if(b.sampler_idx < (int)m_inputSamplerOverrides.size()
           && m_inputSamplerOverrides[b.sampler_idx])
        {
          m_inputSamplerOverrides[b.sampler_idx] = nullptr;
          changed = true;
        }
      }
      continue;
    }
    b.applied = tex;
    if(score::gfx::retargetSampler(slot, tex))
    {
      changed = true;
    }
    // The override is non-owning: the bucket in GpuResourceRegistry owns the
    // QRhiSampler. Kept in the parallel m_inputSamplerOverrides so
    // m_inputSamplers still holds the sampler release() deletes.
    if((int)m_inputSamplerOverrides.size() <= b.sampler_idx)
      m_inputSamplerOverrides.resize(b.sampler_idx + 1, nullptr);
    auto* smp = aux->sampler_handle
                    ? static_cast<QRhiSampler*>(aux->sampler_handle)
                    : nullptr;
    if(m_inputSamplerOverrides[b.sampler_idx] != smp)
    {
      m_inputSamplerOverrides[b.sampler_idx] = smp;
      changed = true;
    }
  }

  // Path B: top-level AUXILIARY textures (no input port). Resolve each
  // entry against the geometry's auxiliary_textures by name; fall back
  // to the shape-matched placeholder when nothing matches so we never
  // keep a stale upstream handle (protects against UAFs when a producer
  // disconnects or frees its texture).
  if(!mesh)
    return changed;
  bool auxTexChanged = false;
  for(auto& ats : m_auxTextureSamplers)
  {
    const auto* aux = mesh->find_auxiliary_texture(ats.name);
    if(!ats.is_storage && ats.sampler && !ats.declares_compare)
    {
      auto* smp = aux ? static_cast<QRhiSampler*>(aux->sampler_handle) : nullptr;
      if(smp != ats.sampler_override)
      {
        ats.sampler_override = smp;
        m_auxSamplerChanged = true;
        changed = true;
      }
    }
    auto* tex = aux ? static_cast<QRhiTexture*>(aux->native_handle) : nullptr;
    if(!tex)
      tex = ats.placeholder; // revert to empty of the right kind
    if(!tex || tex == ats.texture)
      continue;
    ats.texture = tex;
    if(ats.sampler && ats.mips_follow_texture)
      score::gfx::followTextureMips(*ats.sampler, *tex);
    auxTexChanged = true;
  }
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
      for(std::size_t i = 0; i < m_auxTextureSamplers.size(); ++i)
      {
        const auto& ats = m_auxTextureSamplers[i];
        if(!ats.texture)
          continue;
        // A ladder rung lives at element ladder_index of the owning rung's
        // array binding; only the owner knows the slot, so walk back to it.
        if(ats.in_ladder())
        {
          const auto& owner = m_auxTextureSamplers[i - (std::size_t)ats.ladder_index];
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
    for(auto& [e, pass] : m_passes)
      rebuildSrb(pass.p.srb);
    // Per-invocation SRB pool (PerMip / PerCubeFace / Manual): clones of
    // pass.p.srb taken at construction. Invocation 0 renders through
    // pass.p.srb, so without this mirror invocations 1..N-1 keep sampling the
    // stale handle.
    for(auto* invSrb : m_perInvocationSRBs)
      rebuildSrb(invSrb);
    changed = true;
  }

  return changed;
}

void RenderedRawRasterPipelineNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
    Edge& edge)
{
  // GPU indirect draw without the count rung (Metal for a pipeline that binds
  // textures, drivers without the feature, SCORE_GFX_NO_GPU_INDIRECT_COUNT):
  // the plain rungs draw every command slot, so zero those past the
  // GPU-written count first. Once per frame; the commands do not depend on
  // the edge.
  if(!m_countClampedThisFrame)
  {
    m_countClampedThisFrame = true;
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
      if(!m_meshbufs.gpuIndirectCountSupported)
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
      const int path = m_meshbufs.gpuIndirectCountSupported ? 1 : why ? 2 : 3;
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
  // Procedural draws don't require a mesh/vertex buffers — the draw
  // call uses gl_VertexIndex with no vertex bindings. Block only on
  // the non-procedural path.
  if(!isProceduralDraw() && (!m_mesh || m_meshbufs.buffers.empty()))
    return;

  // Only render once per frame even if multiple downstream nodes trigger us
  if(m_mrtRenderedThisFrame)
    return;
  m_mrtRenderedThisFrame = true;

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
  if(m_executionMode == ExecutionMode::PerMip)
  {
    invocationCount = std::max(1, m_mipCount) * std::max(1, m_perMipViews);
  }
  else if(m_executionMode == ExecutionMode::PerCubeFace
          || m_executionMode == ExecutionMode::PerLayer)
  {
    invocationCount = std::max(1, m_mipCount);
  }
  else if(m_executionMode == ExecutionMode::Manual)
  {
    m_manualCount = resolveManualInvocationCount();
    invocationCount = std::max(1, m_manualCount);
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
  const int needed_extra = std::max(0, invocationCount - 1);
  while((int)m_perInvocationUBOs.size() < needed_extra)
  {
    const int k = (int)m_perInvocationUBOs.size() + 1;

    auto* ubo = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
    ubo->setName(
        ("RRPNode::MRT::perInvocationUBO::" + std::to_string(k)).c_str());
    ubo->create();
    m_perInvocationUBOs.push_back(ubo);

    // Clone the main SRB's bindings and swap binding=1, the process UBO per ISF
    // convention, to the new buffer. The main pass's SRB defines the layout;
    // the clones are structurally identical and stay pipeline-compatible.
    std::vector<QRhiShaderResourceBinding> tmp;
    if(pass.p.srb)
      tmp.assign(pass.p.srb->cbeginBindings(), pass.p.srb->cendBindings());
    for(auto& b : tmp)
    {
      auto* d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
      if(d->type == QRhiShaderResourceBinding::Type::UniformBuffer
         && d->binding == 1)
      {
        d->u.ubuf.buf = ubo;
      }
    }
    auto* srb = rhi.newShaderResourceBindings();
    srb->setName(
        ("RRPNode::MRT::perInvocationSRB::" + std::to_string(k)).c_str());
    srb->setBindings(tmp.begin(), tmp.end());
    srb->create();
    m_perInvocationSRBs.push_back(srb);
  }
  for(int i = 0; i < invocationCount; ++i)
  {
    // Stamp the per-invocation index into ProcessUBO. For PerMip this
    // doubles as the mip level; for Manual it's the 0-based loop index.
    // Each invocation writes to ITS OWN UBO (one allocated per slot
    // above) so Dynamic-UBO single-slot-per-frame doesn't collapse
    // every draw to the last-uploaded value.
    QRhiBuffer* invUBO
        = (i == 0) ? pass.processUBO : m_perInvocationUBOs[i - 1];
    QRhiShaderResourceBindings* invSRB
        = (i == 0) ? pass.p.srb : m_perInvocationSRBs[i - 1];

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
    if(m_executionMode == ExecutionMode::PerMip)
    {
      this->n.standardUBO.passIndex = mipLevel;
      this->n.standardUBO.viewIndex = i % views;
    }
    else
    {
      this->n.standardUBO.passIndex = i;
      this->n.standardUBO.viewIndex
          = (m_executionMode == ExecutionMode::PerCubeFace
             || m_executionMode == ExecutionMode::PerLayer)
                ? i
                : 0;
    }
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

    const QRhiViewport passViewport(0, 0, viewportSize.width(), viewportSize.height());
    cb.setGraphicsPipeline(pass.p.pipeline);
    cb.setViewport(passViewport);

    // drawWithPerMeshAuxRebind sets shader resources and issues the
    // draw call (or the per-sub-mesh loop for multi-mesh inputs).
    // Pass the per-invocation SRB so each draw reads its own UBO.
    // Forward the pass's fallback-binding plan so "REQUIRED: false"
    // VERTEX_INPUTS get their identity buffers bound.
    drawWithPerMeshAuxRebind(*pass.p.pipeline, passViewport, *invSRB, cb, pass.p.plan);

    cb.endPass();

    if(i < (int)m_mipRTs.size() && m_mipRTs[i].renderTarget == rtForPass
       && !m_mipRTs[i].resolveCopies.empty())
    {
      auto* copyBatch = rhi.nextResourceUpdateBatch();
      for(const auto& copy : m_mipRTs[i].resolveCopies)
      {
        QRhiTextureCopyDescription desc;
        desc.setDestinationLevel(copy.level);
        desc.setDestinationLayer(copy.layer);
        copyBatch->copyTexture(copy.destination, copy.source, desc);
      }
      cb.resourceUpdate(copyBatch);
    }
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

    m_blitMesh->draw(this->m_blitMeshbufs, cb);
    return;
  }

  auto it = ossia::find_if(this->m_passes, [&](auto& p) { return p.first == &edge; });
  // Maybe the shader could not be created
  if(it == this->m_passes.end())
    return;
  // Procedural draws (VERTEX_INPUTS: [] + VERTEX_COUNT) have no mesh
  // and no vertex bindings — the draw issues cb.draw(vcount, icount)
  // directly via drawWithPerMeshAuxRebind's VERTEX_COUNT branch.
  const bool procedural = isProceduralDraw();
  if(!procedural && (!m_mesh || this->m_meshbufs.buffers.empty()))
    return;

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
  m_modelTransform = v;
}

QRhiGraphicsPipeline*
RenderedRawRasterPipelineNode::blendPassPipeline(QRhiGraphicsPipeline& pipeline)
{
  if(auto it = m_blendPassPipelines.find(&pipeline); it != m_blendPassPipelines.end())
    return it->second;

  // Shadow casters and depth pre-passes do not blend: their blended draws
  // keep writing depth.
  const bool blends = std::any_of(
      pipeline.cbeginTargetBlends(), pipeline.cendTargetBlends(),
      [](const QRhiGraphicsPipeline::TargetBlend& b) { return b.enable; });
  QRhiGraphicsPipeline* ps{};
  if(blends && m_blendPassRhi && pipeline.hasDepthTest() && pipeline.hasDepthWrite())
  {
    ps = m_blendPassRhi->newGraphicsPipeline();
    ps->setName("RenderedRawRasterPipelineNode::blendPass");
    ps->setFlags(pipeline.flags());
    ps->setTopology(pipeline.topology());
    ps->setCullMode(pipeline.cullMode());
    ps->setFrontFace(pipeline.frontFace());
    ps->setTargetBlends(pipeline.cbeginTargetBlends(), pipeline.cendTargetBlends());
    ps->setDepthTest(true);
    ps->setDepthWrite(false);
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
    if(!ps->create())
    {
      delete ps;
      ps = nullptr;
    }
  }
  m_blendPassPipelines[&pipeline] = ps;
  return ps;
}

void RenderedRawRasterPipelineNode::releaseBlendPassPipeline(
    QRhiGraphicsPipeline* pipeline)
{
  if(auto it = m_blendPassPipelines.find(pipeline); it != m_blendPassPipelines.end())
  {
    if(it->second)
      it->second->deleteLater();
    m_blendPassPipelines.erase(it);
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
    if(const auto blended = cm->blendCommandRange())
    {
      if(auto* blendPass = blendPassPipeline(pipeline))
      {
        cm->drawSingleMesh(0, 0, m_meshbufs, cb, plan, {0, blended->first});
        cm->drawSingleMesh(
            0, 0, m_meshbufs, cb, plan, {blended->first + blended->count});
        cb.setGraphicsPipeline(blendPass);
        cb.setViewport(viewport);
        cb.setShaderResources(&srb);
        cm->drawSingleMesh(0, 0, m_meshbufs, cb, plan, *blended);
        return;
      }
    }
  }
  if(m_mesh)
  {
    // Plan-aware draw: the pipeline was built for a compacted binding
    // set, and/or the shader declared "REQUIRED: false" VERTEX_INPUTS
    // whose semantics are missing from upstream geometry. Plain
    // pass-through otherwise (zero overhead when the plan is empty).
    if(!plan.empty())
    {
      if(auto* cm2 = dynamic_cast<const CustomMesh*>(m_mesh))
        cm2->drawWithFallbackBindings(m_meshbufs, cb, plan);
      else
        m_mesh->draw(m_meshbufs, cb);
    }
    else
    {
      m_mesh->draw(m_meshbufs, cb);
    }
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

// Generic integer-expression evaluator, shared by EXECUTION_MODEL=MANUAL
// (COUNT) and OUTPUTS.WIDTH / HEIGHT, with a pure-integer fast path for the
// common literal case. The variable surface matches CSF dispatch expressions:
// $WIDTH / $HEIGHT / $DEPTH / $LAYERS of the first input image, unsuffixed and
// per-name, plus scalar input values as $<inputName>; '$' rewrites to 'var_'.
int RenderedRawRasterPipelineNode::resolveIntExpression(
    const std::string& expr, int fallback) const
{
  if(expr.empty())
    return fallback;

  // Pure-integer fast path — std::stoi would otherwise silently accept
  // "6 * $x" as 6 (ignoring the variable reference entirely).
  {
    std::size_t i = 0;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    const std::size_t first_digit = i;
    while(i < expr.size() && std::isdigit((unsigned char)expr[i]))
      ++i;
    const std::size_t last_digit = i;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    if(first_digit < last_digit && i == expr.size())
    {
      try
      {
        return std::max(1, std::stoi(expr));
      }
      catch(...)
      {
      }
    }
  }

  ossia::math_expression e;
  ossia::small_pod_vector<double, 16> data;
  // ossia::math_expression::add_constant stores a double& into `data`, so the
  // reserve must cover every emplace_back below: a realloc past capacity
  // dangles every previously registered reference. Upper bound: up to 4 doubles
  // per image input plus 4 one-time, 1 per scalar input, and 2 per INPUTS
  // storage/uniform and per top-level AUXILIARY. 6*inputs covers the inputs and
  // the fixed 16 absorbs the one-time set.
  {
    const auto& desc0 = n.descriptor();
    data.reserve(16 + 6 * desc0.inputs.size() + 2 * desc0.auxiliary.size());
  }

  auto register_size = [&](const std::string& name, QRhiTexture* tex,
                           bool& first) {
    QSize px = tex ? tex->pixelSize() : QSize{1280, 720};
    int depth = 1, layers = 1;
    if(tex)
    {
      if((int)(tex->flags() & QRhiTexture::ThreeDimensional))
        depth = std::max(1, tex->depth());
      if((int)(tex->flags() & QRhiTexture::TextureArray))
        layers = std::max(1, tex->arraySize());
    }
    if(px.width() <= 0)
      px.setWidth(1280);
    if(px.height() <= 0)
      px.setHeight(720);
    e.add_constant("var_WIDTH_" + name, data.emplace_back(px.width()));
    e.add_constant("var_HEIGHT_" + name, data.emplace_back(px.height()));
    e.add_constant("var_DEPTH_" + name, data.emplace_back(depth));
    e.add_constant("var_LAYERS_" + name, data.emplace_back(layers));
    if(first)
    {
      e.add_constant("var_WIDTH", data.emplace_back(px.width()));
      e.add_constant("var_HEIGHT", data.emplace_back(px.height()));
      e.add_constant("var_DEPTH", data.emplace_back(depth));
      e.add_constant("var_LAYERS", data.emplace_back(layers));
      first = false;
    }
  };

  // Walk the descriptor's image-style inputs in declared order so the
  // first one supplies the unsuffixed $WIDTH / $HEIGHT family, matching
  // CSF's `registerCommonExpressionVariables` semantics. Scalar inputs mirror
  // the $<inputName> surface from their live port values. Ports and sampler
  // slots are not one per input: port 0 is the Geometry input, and an input
  // may own none or several, so both come from the canonical walker.
  bool first_image = true;
  walk_descriptor_inputs(
      n.descriptor(), port_counts{1, 0, 0},
      [&](const isf::input& inp, const port_counts& cur, const port_counts&) {
    if(ossia::get_if<isf::texture_input>(&inp.data)
       || ossia::get_if<isf::image_input>(&inp.data))
    {
      QRhiTexture* t = nullptr;
      if(cur.samplers < (int)m_inputSamplers.size())
        t = m_inputSamplers[cur.samplers].texture;
      register_size(inp.name, t, first_image);
      return;
    }
    auto port = cur.inlets < (int)n.input.size() ? n.input[cur.inlets] : nullptr;
    if(!port || !port->value)
      return;
    if(ossia::get_if<isf::float_input>(&inp.data))
      e.add_constant("var_" + inp.name, data.emplace_back(*(float*)port->value));
    else if(ossia::get_if<isf::long_input>(&inp.data))
      e.add_constant("var_" + inp.name, data.emplace_back(*(int*)port->value));
  });

  // Register $COUNT_<bufferName> / $BYTESIZE_<bufferName> for every SSBO and UBO
  // the pipeline binds. Same semantics as CSF: COUNT is the flexible array's
  // element count, or 1 for UBOs and fixed-layout SSBOs; BYTESIZE is the raw
  // byte size. Lets OUTPUTS.WIDTH / HEIGHT and MANUAL-count expressions size
  // themselves against upstream buffer extents by name.
  //
  // Live sizes come from m_auxiliarySSBOs, layout from the descriptor,
  // cross-referenced by name.
  {
    ossia::hash_set<std::string> registered;
    const auto& desc = n.descriptor();

    // Find the live byte size for a given aux name. Falls back to 0 if
    // the binding isn't yet live (first frame, unbound edge, etc.) —
    // count then resolves to 1, which is the zero-copy-safe default.
    // A borrowed block's size is the extent its producer published, not the
    // buffer's allocation; a published size of 0 is the rest of the buffer.
    const auto borrowed_size = [](const auto& b) -> int64_t {
      return b.size > 0 ? b.size
                        : std::max<int64_t>(0, (int64_t)b.buffer->size() - b.offset);
    };
    auto find_aux_size = [&](const std::string& name) -> int64_t {
      for(const auto& aux : m_auxiliarySSBOs)
        if(aux.name == name)
          return aux.size;
      for(const auto& s : m_storage.ssbos)
        if(s.name == name && s.buffer && s.buffer != m_storage.sentinelBuffer)
          return s.owned ? (int64_t)s.buffer->size() : borrowed_size(s);
      for(const auto& u : m_storage.ubos)
        if(u.name == name && u.buffer && !u.owned
           && u.buffer != m_storage.sentinelUniformBuffer)
          return borrowed_size(u);
      return 0;
    };

    // Register a buffer whose storage-side layout is available. SSBOs
    // use the layout to derive element stride (fixed part + flexible-
    // array element), UBOs skip the layout lookup since they're always
    // one struct instance with $COUNT = 1.
    auto register_ssbo
        = [&](const std::string& name, int64_t byte_size,
              std::span<const isf::storage_input::layout_field> layout) {
      if(name.empty() || registered.contains(name))
        return;
      int64_t element_count = 1;
      const int64_t fixed_part
          = score::gfx::calculateStorageBufferSize(layout, 0, desc);
      const int64_t with_one
          = score::gfx::calculateStorageBufferSize(layout, 1, desc);
      const int64_t stride = with_one - fixed_part;
      if(stride > 0 && byte_size > fixed_part)
        element_count = (byte_size - fixed_part) / stride;
      if(element_count < 1)
        element_count = 1;
      e.add_constant(
          "var_COUNT_" + name, data.emplace_back((double)element_count));
      e.add_constant(
          "var_BYTESIZE_" + name, data.emplace_back((double)byte_size));
      registered.insert(name);
    };

    auto register_ubo
        = [&](const std::string& name, int64_t byte_size) {
      if(name.empty() || registered.contains(name))
        return;
      e.add_constant("var_COUNT_" + name, data.emplace_back(1.0));
      e.add_constant(
          "var_BYTESIZE_" + name, data.emplace_back((double)byte_size));
      registered.insert(name);
    };

    // INPUTS storage_input / uniform_input
    for(const auto& inp : desc.inputs)
    {
      if(auto* s = ossia::get_if<isf::storage_input>(&inp.data))
        register_ssbo(inp.name, find_aux_size(inp.name), s->layout);
      else if(ossia::get_if<isf::uniform_input>(&inp.data))
        register_ubo(inp.name, find_aux_size(inp.name));
    }

    // Top-level AUXILIARY entries (declared at descriptor root).
    for(const auto& aux : desc.auxiliary)
    {
      if(aux.is_uniform)
        register_ubo(aux.name, find_aux_size(aux.name));
      else
        register_ssbo(aux.name, find_aux_size(aux.name), aux.layout);
    }
  }

  std::string eval_expr = expr;
  boost::algorithm::replace_all(eval_expr, "$", "var_");
  e.register_symbol_table();
  if(e.set_expression(eval_expr))
    if(const double v = e.value(); is_texture_dimension(v))
      return int(v);
    else
      return 1;

  qWarning() << "RawRaster: integer expression failed:"
             << e.error().c_str() << eval_expr.c_str();
  return fallback;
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
  // First non-zero explicit WIDTH/HEIGHT wins. Depth outputs participate
  // too: shadow_cascades.frag (depth-only, no colour outputs at all)
  // declares the shadow-map resolution on its depth output, and we want
  // that to drive the RT size rather than falling through to renderSize.
  for(const auto& out : n.descriptor().outputs)
  {
    const int w = out.width_expression.empty()
                      ? out.width
                      : resolveIntExpression(out.width_expression, 0);
    const int h = out.height_expression.empty()
                      ? out.height
                      : resolveIntExpression(out.height_expression, 0);
    if(w > 0 && h > 0)
      return QSize(w, h);
  }
  return {};
}

bool RenderedRawRasterPipelineNode::outputSizeReadsBufferSizes() const noexcept
{
  auto reads = [](const std::string& e) {
    return e.find("$COUNT_") != std::string::npos
           || e.find("$BYTESIZE_") != std::string::npos;
  };
  return std::any_of(
      n.descriptor().outputs.begin(), n.descriptor().outputs.end(),
      [&](const auto& o) { return reads(o.width_expression) || reads(o.height_expression); });
}

int RenderedRawRasterPipelineNode::resolveManualInvocationCount() const
{
  return resolveIntExpression(
      n.descriptor().execution_model.count_expression, 1);
}

}
