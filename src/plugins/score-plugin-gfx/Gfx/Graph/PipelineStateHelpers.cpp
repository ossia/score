#include "PipelineStateHelpers.hpp"

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <unordered_set>
#include <mutex>
#include <cctype>

namespace
{
// Case-insensitive comparison: "lessOrEqual" == "less_or_equal" == "LEQUAL".
// Strips underscores/hyphens/spaces from both sides so all forms compare equal.
static bool ieq(std::string_view a, std::string_view b)
{
  const auto sep = [](char c) { return c == '_' || c == '-' || c == ' '; };
  std::size_t ai = 0, bi = 0;
  for(;;)
  {
    while(ai < a.size() && sep(a[ai]))
      ++ai;
    while(bi < b.size() && sep(b[bi]))
      ++bi;
    if(ai == a.size() || bi == b.size())
      return ai == a.size() && bi == b.size();
    if(std::tolower((unsigned char)a[ai]) != std::tolower((unsigned char)b[bi]))
      return false;
    ++ai;
    ++bi;
  }
}
}

namespace score::gfx
{

QRhiGraphicsPipeline::CompareOp toCompareOp(std::string_view s) noexcept
{
  if(ieq(s, "never"))          return QRhiGraphicsPipeline::Never;
  if(ieq(s, "less") || ieq(s, "l"))  return QRhiGraphicsPipeline::Less;
  if(ieq(s, "equal") || ieq(s, "eq")) return QRhiGraphicsPipeline::Equal;
  if(ieq(s, "lessorequal") || ieq(s, "lessequal") || ieq(s, "lequal"))
    return QRhiGraphicsPipeline::LessOrEqual;
  if(ieq(s, "greater") || ieq(s, "g") || ieq(s, "gt"))
    return QRhiGraphicsPipeline::Greater;
  if(ieq(s, "notequal") || ieq(s, "neq") || ieq(s, "ne"))
    return QRhiGraphicsPipeline::NotEqual;
  if(ieq(s, "greaterorequal") || ieq(s, "greaterequal") || ieq(s, "gequal"))
    return QRhiGraphicsPipeline::GreaterOrEqual;
  if(ieq(s, "always"))         return QRhiGraphicsPipeline::Always;
  // Reverse-Z (CameraMath.hpp): `less` against the 0 depth clear would reject
  // every fragment.
  static std::atomic_flag warned = ATOMIC_FLAG_INIT;
  if(!warned.test_and_set())
    qWarning() << "score.gfx: unknown DEPTH_COMPARE" << QString::fromUtf8(s.data(), s.size())
               << "; using greater (reverse-Z).";
  return QRhiGraphicsPipeline::Greater;
}

float depthClearForCompare(QRhiGraphicsPipeline::CompareOp compare) noexcept
{
  // Depth after the viewport transform is in [0, 1]. A clear of 0.0 admits
  // nothing under `less` and only the exact plane under `less_equal`; a clear of
  // 1.0 is the mirror problem for `greater`. Pick the end the declared compare
  // can actually move away from.
  switch(compare)
  {
    case QRhiGraphicsPipeline::Less:
    case QRhiGraphicsPipeline::LessOrEqual:
      return 1.0f;
    default:
      return 0.0f;
  }
}

float depthClearForState(const isf::pipeline_state& state) noexcept
{
  return depthClearForCompare(
      state.depth_compare ? toCompareOp(*state.depth_compare)
                          : QRhiGraphicsPipeline::Greater);
}

QRhiGraphicsPipeline::CullMode toCullMode(std::string_view s) noexcept
{
  if(ieq(s, "none"))  return QRhiGraphicsPipeline::None;
  if(ieq(s, "front")) return QRhiGraphicsPipeline::Front;
  if(ieq(s, "back"))  return QRhiGraphicsPipeline::Back;
  return QRhiGraphicsPipeline::None;
}

QRhiGraphicsPipeline::FrontFace toFrontFace(std::string_view s) noexcept
{
  if(ieq(s, "ccw") || ieq(s, "counterclockwise"))
    return QRhiGraphicsPipeline::CCW;
  if(ieq(s, "cw") || ieq(s, "clockwise"))
    return QRhiGraphicsPipeline::CW;
  return QRhiGraphicsPipeline::CCW;
}

QRhiGraphicsPipeline::PolygonMode toPolygonMode(std::string_view s) noexcept
{
  if(ieq(s, "fill") || ieq(s, "solid"))     return QRhiGraphicsPipeline::Fill;
  if(ieq(s, "line") || ieq(s, "wireframe")) return QRhiGraphicsPipeline::Line;
  return QRhiGraphicsPipeline::Fill;
}

QRhiGraphicsPipeline::PolygonMode supportedPolygonMode(
    QRhiGraphicsPipeline::PolygonMode requested, bool nonFillSupported) noexcept
{
  if(requested == QRhiGraphicsPipeline::Fill || nonFillSupported)
    return requested;
  static std::atomic_flag warned = ATOMIC_FLAG_INIT;
  if(!warned.test_and_set())
    qWarning() << "score.gfx: POLYGON_MODE \"line\" is not supported by this graphics "
                  "backend (QRhi::NonFillPolygonMode: OpenGL ES, or a Vulkan device "
                  "without fillModeNonSolid); drawing filled polygons instead.";
  return QRhiGraphicsPipeline::Fill;
}

bool triangleFanSupported(const QRhi& rhi) noexcept
{
  return rhi.isFeatureSupported(QRhi::TriangleFanTopology)
         && qEnvironmentVariableIntValue("SCORE_GFX_NO_TRIANGLE_FAN") <= 0;
}

QRhiGraphicsPipeline::Topology
supportedTopology(const QRhi& rhi, QRhiGraphicsPipeline::Topology requested) noexcept
{
  if(requested != QRhiGraphicsPipeline::TriangleFan || triangleFanSupported(rhi))
    return requested;
  return QRhiGraphicsPipeline::Triangles;
}

namespace
{
// Pipelines standing for a fan the backend cannot draw, by resource id (a new
// pipeline can take a freed one's address, never its id).
std::mutex g_unsupportedFansMutex;
std::unordered_set<quint64> g_unsupportedFans;
}

void setSupportedTopology(
    QRhiGraphicsPipeline& ps, QRhiGraphicsPipeline::Topology requested) noexcept
{
  QRhi* rhi = resourceRhi(ps);
  const auto t = rhi ? supportedTopology(*rhi, requested) : requested;
  ps.setTopology(t);
  const bool demoted = t != requested;
  std::lock_guard lock{g_unsupportedFansMutex};
  if(!demoted)
  {
    g_unsupportedFans.erase(ps.globalResourceId());
    return;
  }
  if(g_unsupportedFans.insert(ps.globalResourceId()).second)
    qWarning().noquote()
        << "score.gfx: triangle fans are not supported by this graphics backend ("
        << (resourceRhi(ps) ? resourceRhi(ps)->backendName() : "?")
        << ") and this triangle fan cannot be converted to a triangle list (a "
           "procedural draw, a GPU index buffer or an indirect draw): it is not "
           "drawn." << ps.name();
}

bool drawsUnsupportedFan(const QRhiGraphicsPipeline& ps) noexcept
{
  if(ps.topology() != QRhiGraphicsPipeline::Triangles)
    return false;
  std::lock_guard lock{g_unsupportedFansMutex};
  return g_unsupportedFans.contains(ps.globalResourceId());
}

QRhiGraphicsPipeline::Topology toTopology(std::string_view s) noexcept
{
  if(ieq(s, "triangles") || ieq(s, "triangle_list"))
    return QRhiGraphicsPipeline::Triangles;
  if(ieq(s, "triangle_strip")) return QRhiGraphicsPipeline::TriangleStrip;
  if(ieq(s, "triangle_fan"))   return QRhiGraphicsPipeline::TriangleFan;
  if(ieq(s, "lines") || ieq(s, "line_list"))
    return QRhiGraphicsPipeline::Lines;
  if(ieq(s, "line_strip"))     return QRhiGraphicsPipeline::LineStrip;
  if(ieq(s, "points"))         return QRhiGraphicsPipeline::Points;
  return QRhiGraphicsPipeline::Triangles;
}

QRhiGraphicsPipeline::BlendFactor toBlendFactor(std::string_view s) noexcept
{
  using B = QRhiGraphicsPipeline;
  if(ieq(s, "zero"))                  return B::Zero;
  if(ieq(s, "one"))                   return B::One;
  if(ieq(s, "srccolor"))              return B::SrcColor;
  if(ieq(s, "oneminussrccolor") || ieq(s, "1-srccolor")) return B::OneMinusSrcColor;
  if(ieq(s, "dstcolor"))              return B::DstColor;
  if(ieq(s, "oneminusdstcolor") || ieq(s, "1-dstcolor")) return B::OneMinusDstColor;
  if(ieq(s, "srcalpha"))              return B::SrcAlpha;
  if(ieq(s, "oneminussrcalpha") || ieq(s, "1-srcalpha")) return B::OneMinusSrcAlpha;
  if(ieq(s, "dstalpha"))              return B::DstAlpha;
  if(ieq(s, "oneminusdstalpha") || ieq(s, "1-dstalpha")) return B::OneMinusDstAlpha;
  if(ieq(s, "constantcolor"))         return B::ConstantColor;
  if(ieq(s, "oneminusconstantcolor") || ieq(s, "1-constantcolor")) return B::OneMinusConstantColor;
  if(ieq(s, "constantalpha"))         return B::ConstantAlpha;
  if(ieq(s, "oneminusconstantalpha") || ieq(s, "1-constantalpha")) return B::OneMinusConstantAlpha;
  if(ieq(s, "srcalphasaturate"))      return B::SrcAlphaSaturate;
  if(ieq(s, "src1color"))             return B::Src1Color;
  if(ieq(s, "oneminussrc1color"))     return B::OneMinusSrc1Color;
  if(ieq(s, "src1alpha"))             return B::Src1Alpha;
  if(ieq(s, "oneminussrc1alpha"))     return B::OneMinusSrc1Alpha;
  return B::One;
}

QRhiGraphicsPipeline::BlendOp toBlendOp(std::string_view s) noexcept
{
  using B = QRhiGraphicsPipeline;
  if(ieq(s, "add"))             return B::Add;
  if(ieq(s, "subtract") || ieq(s, "sub")) return B::Subtract;
  if(ieq(s, "reversesubtract") || ieq(s, "revsub")) return B::ReverseSubtract;
  if(ieq(s, "min"))             return B::Min;
  if(ieq(s, "max"))             return B::Max;
  return B::Add;
}

QRhiGraphicsPipeline::StencilOp toStencilOp(std::string_view s) noexcept
{
  using S = QRhiGraphicsPipeline;
  if(ieq(s, "zero"))              return S::StencilZero;
  if(ieq(s, "keep"))              return S::Keep;
  if(ieq(s, "replace"))           return S::Replace;
  if(ieq(s, "incrementandclamp") || ieq(s, "incclamp") || ieq(s, "increment"))
    return S::IncrementAndClamp;
  if(ieq(s, "decrementandclamp") || ieq(s, "decclamp") || ieq(s, "decrement"))
    return S::DecrementAndClamp;
  if(ieq(s, "invert"))            return S::Invert;
  if(ieq(s, "incrementandwrap") || ieq(s, "incwrap"))
    return S::IncrementAndWrap;
  if(ieq(s, "decrementandwrap") || ieq(s, "decwrap"))
    return S::DecrementAndWrap;
  return S::Keep;
}

QRhiGraphicsPipeline::ColorMask toColorMask(std::string_view s) noexcept
{
  using M = QRhiGraphicsPipeline;
  M::ColorMask out = M::ColorMask(0);
  for(char c : s)
  {
    switch(std::tolower((unsigned char)c))
    {
      case 'r': out |= M::R; break;
      case 'g': out |= M::G; break;
      case 'b': out |= M::B; break;
      case 'a': out |= M::A; break;
      default: break;
    }
  }
  if(out == M::ColorMask(0) && s != "none")
    out = M::R | M::G | M::B | M::A;
  return out;
}

QRhiGraphicsPipeline::TargetBlend toTargetBlend(const isf::blend_attachment& b) noexcept
{
  QRhiGraphicsPipeline::TargetBlend out;
  out.enable = b.enable;
  out.srcColor = toBlendFactor(b.src_color);
  out.dstColor = toBlendFactor(b.dst_color);
  out.opColor  = toBlendOp(b.op_color);
  out.srcAlpha = toBlendFactor(b.src_alpha);
  out.dstAlpha = toBlendFactor(b.dst_alpha);
  out.opAlpha  = toBlendOp(b.op_alpha);
  out.colorWrite = toColorMask(b.color_write);
  return out;
}

QRhiGraphicsPipeline::TargetBlend premultipliedOverBlend() noexcept
{
  QRhiGraphicsPipeline::TargetBlend b;
  b.enable = true;
  b.srcColor = QRhiGraphicsPipeline::One;
  b.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  b.srcAlpha = QRhiGraphicsPipeline::One;
  b.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  return b;
}

QRhiGraphicsPipeline::TargetBlend straightOverBlend() noexcept
{
  auto b = premultipliedOverBlend();
  b.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  return b;
}

QRhiGraphicsPipeline::TargetBlend
blendFor(isf::alpha_mode alpha, isf::composite_mode composite) noexcept
{
  if(isf::premultiplied_by_engine(alpha, composite))
    alpha = isf::alpha_mode::premultiplied;
  const auto src = alpha == isf::alpha_mode::straight ? QRhiGraphicsPipeline::SrcAlpha
                                                      : QRhiGraphicsPipeline::One;
  QRhiGraphicsPipeline::TargetBlend b;
  b.enable = true;
  b.srcAlpha = QRhiGraphicsPipeline::One;
  b.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  switch(composite)
  {
    case isf::composite_mode::add:
      b.srcColor = src;
      b.dstColor = QRhiGraphicsPipeline::One;
      b.dstAlpha = QRhiGraphicsPipeline::One;
      break;
    case isf::composite_mode::multiply:
      b.srcColor = QRhiGraphicsPipeline::DstColor;
      b.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      break;
    case isf::composite_mode::screen:
      b.srcColor = QRhiGraphicsPipeline::OneMinusDstColor;
      b.dstColor = QRhiGraphicsPipeline::One;
      break;
    case isf::composite_mode::replace:
      b.srcColor = src;
      b.dstColor = QRhiGraphicsPipeline::Zero;
      b.dstAlpha = QRhiGraphicsPipeline::Zero;
      break;
    case isf::composite_mode::unspecified:
    case isf::composite_mode::over:
      b.srcColor = src;
      b.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      break;
  }
  return b;
}

QRhiGraphicsPipeline::TargetBlend
layerBlendFor(isf::alpha_mode alpha, isf::composite_mode composite) noexcept
{
  if(isf::premultiplied_by_engine(alpha, composite))
    alpha = isf::alpha_mode::premultiplied;
  if(composite == isf::composite_mode::multiply)
    composite = isf::composite_mode::over;
  return blendFor(alpha, composite);
}

QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> outputBlends(
    const isf::descriptor& desc, int colorAttachmentCount, bool ownTargets)
{
  const auto blend = ownTargets ? layerBlendFor : blendFor;
  QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
  const int n = std::max(1, colorAttachmentCount);
  blends.reserve(n);
  int colorIndex = 0;
  for(const auto& out : desc.outputs)
  {
    if(out.type == "depth")
      continue;
    if(colorIndex++ >= n)
      break;
    if(formatSupportsBlending(parseOutputFormat(out.format, QRhiTexture::RGBA8)))
      blends.push_back(
          blend(isf::resolve_alpha(desc, &out), isf::resolve_composite(desc, &out)));
    else
      blends.push_back(QRhiGraphicsPipeline::TargetBlend{});
  }
  while(blends.size() < n)
    blends.push_back(blend(isf::resolve_alpha(desc), isf::resolve_composite(desc)));
  return blends;
}

QRhiGraphicsPipeline::TargetBlend
copyBlendFor(const isf::descriptor& desc, const isf::output_declaration* out) noexcept
{
  bool blend = isf::declares_blend(desc.default_state);
  for(const auto& pass : desc.passes)
    blend |= isf::declares_blend(pass.override_state);
  return blendFor(
      isf::alpha_mode::premultiplied,
      blend ? isf::composite_mode::over : isf::resolve_composite(desc, out));
}

int outputDeclarationIndex(
    const isf::descriptor& desc, const Node& node, const Port& output) noexcept
{
  const auto count = std::ssize(desc.outputs);
  const auto first = std::ssize(node.output) - count;
  if(first < 0)
    return -1;
  for(std::ptrdiff_t i = 0; i < count; i++)
    if(node.output[first + i] == &output)
      return int(i);
  return -1;
}

const isf::output_declaration*
colorOutputDeclaration(const isf::descriptor& desc, const Node& node, const Port& output)
{
  const int index = outputDeclarationIndex(desc, node, output);
  if(index < 0 || desc.outputs[index].type == "depth")
    return nullptr;
  return &desc.outputs[index];
}

bool formatSupportsBlending(QRhiTexture::Format f) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  switch(f)
  {
    case QRhiTexture::R8UI:
    case QRhiTexture::R32UI:
    case QRhiTexture::RG32UI:
    case QRhiTexture::RGBA32UI:
    case QRhiTexture::R8SI:
    case QRhiTexture::R32SI:
    case QRhiTexture::RG32SI:
    case QRhiTexture::RGBA32SI:
      return false;
    default:
      break;
  }
#elif QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  switch(f)
  {
    case QRhiTexture::R8UI:
    case QRhiTexture::R32UI:
      return false;
    default:
      break;
  }
#else
  Q_UNUSED(f);
#endif
  return true;
}

QRhiGraphicsPipeline::StencilOpState toStencilOpState(const isf::stencil_op_state& s) noexcept
{
  QRhiGraphicsPipeline::StencilOpState out;
  out.failOp      = toStencilOp(s.fail_op);
  out.depthFailOp = toStencilOp(s.depth_fail_op);
  out.passOp      = toStencilOp(s.pass_op);
  out.compareOp   = toCompareOp(s.compare_op);
  return out;
}

// --- pipeline_state manipulation ------------------------------------------

isf::pipeline_state mergeState(isf::pipeline_state base, const isf::pipeline_state& over)
{
  if(over.depth_test.has_value())             base.depth_test = over.depth_test;
  if(over.depth_write.has_value())            base.depth_write = over.depth_write;
  if(over.depth_compare.has_value())          base.depth_compare = over.depth_compare;
  if(over.depth_bias.has_value())             base.depth_bias = over.depth_bias;
  if(over.slope_scaled_depth_bias.has_value())base.slope_scaled_depth_bias = over.slope_scaled_depth_bias;
  if(over.cull_mode.has_value())              base.cull_mode = over.cull_mode;
  if(over.front_face.has_value())             base.front_face = over.front_face;
  if(over.polygon_mode.has_value())           base.polygon_mode = over.polygon_mode;
  if(over.line_width.has_value())             base.line_width = over.line_width;
  if(over.vertex_count.has_value())           base.vertex_count = over.vertex_count;
  if(over.instance_count.has_value())         base.instance_count = over.instance_count;
  if(!over.vertex_count_expression.empty())   base.vertex_count_expression = over.vertex_count_expression;
  if(!over.instance_count_expression.empty()) base.instance_count_expression = over.instance_count_expression;
  if(over.topology.has_value())               base.topology = over.topology;
  if(over.color_write.has_value())            base.color_write = over.color_write;
  if(over.blend_all.has_value())              base.blend_all = over.blend_all;
  if(!over.blend_per_attachment.empty())      base.blend_per_attachment = over.blend_per_attachment;
  if(over.stencil_test.has_value())           base.stencil_test = over.stencil_test;
  if(over.stencil_read_mask.has_value())      base.stencil_read_mask = over.stencil_read_mask;
  if(over.stencil_write_mask.has_value())     base.stencil_write_mask = over.stencil_write_mask;
  if(over.stencil_front.has_value())          base.stencil_front = over.stencil_front;
  if(over.stencil_back.has_value())           base.stencil_back = over.stencil_back;
  // shading_rate has to be merged along with the nineteen other fields:
  // stateAffectsPipeline() knows about it and the pipeline applies it, so
  // leaving it out lets a per-pass SHADING_RATE override be parsed and
  // validated, then silently replaced by the global value on the way to the
  // pipeline.
  if(over.shading_rate.has_value())           base.shading_rate = over.shading_rate;
  return base;
}

bool stateAffectsPipeline(const isf::pipeline_state& s) noexcept
{
  return s.depth_test.has_value()
      || s.depth_write.has_value()
      || s.depth_compare.has_value()
      || s.depth_bias.has_value()
      || s.slope_scaled_depth_bias.has_value()
      || s.cull_mode.has_value()
      || s.front_face.has_value()
      || s.polygon_mode.has_value()
      || s.line_width.has_value()
      || s.blend_all.has_value()
      || !s.blend_per_attachment.empty()
      || s.stencil_test.has_value()
      || s.stencil_read_mask.has_value()
      || s.stencil_write_mask.has_value()
      || s.stencil_front.has_value()
      || s.stencil_back.has_value()
      || s.topology.has_value()
      || s.color_write.has_value()
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
      // shading_rate toggles the QRhiGraphicsPipeline::UsesShadingRate opt-in
      // flag (set in Utils.cpp buildPipelineWithState), so it does affect the
      // pipeline even though the per-draw rate itself is recorded on the
      // command buffer at draw time.
      || s.shading_rate.has_value()
#endif
      ;
  // vertex_count / instance_count don't affect the pipeline itself
  // (they change draw arguments, not pipeline state), so they're
  // intentionally absent from this check.
}

bool declaresDepthWrite(const isf::pipeline_state& state) noexcept
{
  return state.depth_test.value_or(false) && state.depth_write.value_or(false);
}

isf::pipeline_state depthCopyState(const isf::pipeline_state& source)
{
  isf::pipeline_state copy;
  copy.depth_test = true;
  copy.depth_write = true;
  copy.depth_compare = source.depth_compare;
  return copy;
}

void dropStencilWithoutAttachment(
    QRhiGraphicsPipeline& pip, bool stencilAttachmentAvailable,
    std::string_view what) noexcept
{
  if(stencilAttachmentAvailable || !pip.hasStencilTest())
    return;
  qWarning().noquote() << "score.gfx: STENCIL_TEST ignored, the render target has no"
                       << "stencil attachment:" << QString::fromUtf8(what.data(), what.size());
  pip.setStencilTest(false);
}

void applyPipelineState(
    const QRhi& rhi, QRhiGraphicsPipeline& pip,
    const isf::pipeline_state& state,
    int colorAttachmentCount,
    bool depthAttachmentAvailable,
    bool wantsDepthByDefault) noexcept
{
  // ── Depth ──────────────────────────────────────────────────────────
  // Only override depth state when explicitly set, OR when we need to force
  // it off (no depth attachment, or upstream doesn't require depth). This
  // preserves whatever the caller / mesh.preparePipeline already configured.
  if(state.depth_test.has_value())
  {
    pip.setDepthTest(depthAttachmentAvailable && *state.depth_test);
  }
  else if(!depthAttachmentAvailable || !wantsDepthByDefault)
  {
    pip.setDepthTest(false);
  }

  if(state.depth_write.has_value())
  {
    pip.setDepthWrite(depthAttachmentAvailable && *state.depth_write);
  }
  else if(!depthAttachmentAvailable || !wantsDepthByDefault)
  {
    pip.setDepthWrite(false);
  }

  // Reverse-Z project rule: when depth is enabled and the shader didn't
  // pick a compare op explicitly, default to Greater (near → 1.0, far →
  // 0.0 in the float depth buffer). QRhi's built-in default is Less, which
  // rejects every fragment under reverse-Z conventions.
  if(state.depth_compare.has_value())
    pip.setDepthOp(toCompareOp(*state.depth_compare));
  else
    pip.setDepthOp(QRhiGraphicsPipeline::Greater);
  if(state.depth_bias.has_value())
    pip.setDepthBias((int)*state.depth_bias);
  if(state.slope_scaled_depth_bias.has_value())
    pip.setSlopeScaledDepthBias(*state.slope_scaled_depth_bias);

  // ── Cull / front-face / polygon mode ────────────────────────────────
  // Only override when explicitly set; else preserve the caller's setup.
  if(state.cull_mode.has_value())
    pip.setCullMode(toCullMode(*state.cull_mode));

  if(state.front_face.has_value())
    pip.setFrontFace(toFrontFace(*state.front_face));

  if(state.polygon_mode.has_value())
  {
    pip.setPolygonMode(supportedPolygonMode(
        toPolygonMode(*state.polygon_mode),
        rhi.isFeatureSupported(QRhi::NonFillPolygonMode)));
  }

  if(state.line_width.has_value())
    pip.setLineWidth(*state.line_width);

  // Topology override (paired with vertex_count for procedural draws):
  // lets a shader that uses VERTEX_COUNT emit points / lines / strips
  // without depending on the incoming geometry's topology.
  if(state.topology.has_value())
    setSupportedTopology(pip, toTopology(*state.topology));

  // ── Blending ────────────────────────────────────────────────────────
  // Only override target blends when the shader explicitly declares blend
  // state. Otherwise the caller's seeded blend (the ALPHA-derived "over")
  // is preserved bit-exact.
  const int nAttachments = std::max(1, colorAttachmentCount);
  if(!state.blend_per_attachment.empty())
  {
    QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
    blends.reserve(nAttachments);
    for(int i = 0; i < nAttachments; ++i)
    {
      std::size_t idx = std::min<std::size_t>(i, state.blend_per_attachment.size() - 1);
      blends.push_back(toTargetBlend(state.blend_per_attachment[idx]));
    }
    pip.setTargetBlends(blends.begin(), blends.end());
  }
  else if(state.blend_all.has_value())
  {
    QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
    blends.reserve(nAttachments);
    auto t = toTargetBlend(*state.blend_all);
    for(int i = 0; i < nAttachments; ++i)
      blends.push_back(t);
    pip.setTargetBlends(blends.begin(), blends.end());
  }
  if(state.color_write.has_value())
  {
    QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends(
        pip.cbeginTargetBlends(), pip.cendTargetBlends());
    while(blends.size() < nAttachments)
      blends.push_back({});
    const auto mask = toColorMask(*state.color_write);
    for(auto& b : blends)
      b.colorWrite = mask;
    pip.setTargetBlends(blends.begin(), blends.end());
  }

  // ── Stencil ─────────────────────────────────────────────────────────
  // Toggle is gated on `stencil_test` only; sub-fields apply
  // independently so a shader can override e.g. front op without
  // re-stating `stencil_test`.
  if(state.stencil_test.has_value())
    pip.setStencilTest(*state.stencil_test);
  if(state.stencil_front.has_value())
    pip.setStencilFront(toStencilOpState(*state.stencil_front));
  if(state.stencil_back.has_value())
    pip.setStencilBack(toStencilOpState(*state.stencil_back));
  if(state.stencil_read_mask.has_value())
    pip.setStencilReadMask(*state.stencil_read_mask);
  if(state.stencil_write_mask.has_value())
    pip.setStencilWriteMask(*state.stencil_write_mask);

  // ── Variable-rate shading (per-draw rate) ───────────────────────────
  // There is NO QRhiGraphicsPipeline::setShadingRate() and no
  // QRhiGraphicsPipeline::ShadingRate enum in ANY Qt version.
  // The pipeline only carries the opt-in flag
  // QRhiGraphicsPipeline::UsesShadingRate, which Utils.cpp's
  // buildPipelineWithState() already sets when caps.variableRateShading is
  // true. The actual per-draw coarse-pixel rate is the command-buffer state
  // QRhiCommandBuffer::setShadingRate(QSize), which must be recorded between
  // setGraphicsPipeline() and draw() at the draw site (CustomMesh::draw /
  // Mesh::draw). applyPipelineState() has no command buffer in scope, so it
  // intentionally does nothing with state.shading_rate here. The requested
  // {w,h} maps directly to the coarse-pixel QSize (clamped to {1,2,4}).
}

}
