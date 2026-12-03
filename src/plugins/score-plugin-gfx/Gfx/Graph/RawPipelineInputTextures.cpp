#include <Gfx/Graph/RawPipelineInputTextures.hpp>

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/detail/math.hpp>

#include <QDebug>
#include <QString>

namespace score::gfx
{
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

void RawPipelineInputTextures::initGeometryBindings(const isf::descriptor& desc)
{
  auxTextureBindings.clear();

  // initInputSamplers walks the node's inputs and pushes one sampler per
  // Types::Image port, plus a depth sampler when the port has SamplableDepth.
  // walk_descriptor_inputs supplies the canonical sampler delta per input, so
  // each image-like INPUT lands on its matching slot.
  walk_descriptor_inputs(
      desc, [&](const isf::input& inp, const port_counts& cur, const port_counts& delta) {
        if(delta.samplers > 0)
          auxTextureBindings.push_back({cur.samplers, inp.name});
      });
}

void RawPipelineInputTextures::initAuxiliaryTextures(
    const isf::descriptor& desc, RenderList& renderer, QRhiResourceUpdateBatch& res,
    const std::function<int(const std::string&, int)>& resolveSize,
    const std::string& samplerNamePrefix)
{
  QRhi& rhi = *renderer.state.rhi;
  // One QRhiSampler per sampled entry (storage-image entries don't need a
  // sampler — imageLoad / imageStore don't take one), seeded with a
  // type-appropriate placeholder texture. Actual upstream resolution happens
  // in rebindFromGeometry().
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
          (samplerNamePrefix + atx.name).c_str());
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
                : resolveSize(atx.width_expression, rs.width()),
            atx.height_expression.empty()
                ? rs.height()
                : resolveSize(atx.height_expression, rs.height())};
        const auto& ext
            = atx.dimensions == 3 ? atx.depth_expression : atx.layers_expression;
        if(!ext.empty())
          extent = resolveSize(ext, 1);
        size = clampToTextureSizeMax(rhi, size, "storage image size");
        extent = clampToLimit(
            rhi, atx.dimensions == 3 ? QRhi::TextureSizeMax : QRhi::TextureArraySizeMax,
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

    auxTextureSamplers.push_back(std::move(ats));
  }
}

void RawPipelineInputTextures::releaseSamplers()
{
  for(auto sampler : inputSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  inputSamplers.clear();
  // Override entries are non-owning (registry-owned). Just drop the
  // pointers — the registry's destroy() will deleteLater the underlying
  // QRhiSampler.
  inputSamplerOverrides.clear();
  for(auto sampler : audioSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  audioSamplers.clear();
}

void RawPipelineInputTextures::releaseAuxiliaryTextures()
{
  for(auto& ats : auxTextureSamplers)
  {
    if(ats.sampler)
      ats.sampler->deleteLater();
    if(ats.owns_placeholder && ats.placeholder)
      ats.placeholder->deleteLater();
  }
  auxTextureSamplers.clear();
}

int RawPipelineInputTextures::samplerSlotsOfPort(const Port& port) noexcept
{
  if(port.type != Types::Image)
    return 0;
  if((port.flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
    return 1;
  return (port.flags & Flag::SamplableDepth) == Flag::SamplableDepth ? 2 : 1;
}

int RawPipelineInputTextures::samplerIndexOfPort(
    const Node& node, const Port& input) noexcept
{
  int idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    idx += samplerSlotsOfPort(*p);
  }
  return idx;
}

QRhiTexture* RawPipelineInputTextures::portTexture(
    RenderList& renderer, const Node& node, int sampler_idx)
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
    idx += samplerSlotsOfPort(*p);
  }
  return &renderer.emptyTexture();
}

auto RawPipelineInputTextures::rebindFromGeometry(
    RenderList& renderer, const Node& node, const ossia::geometry* mesh) -> Rebound
{
  bool changed = false;

  // Path A: texture overrides on input-port-backed samplers -- an INPUTS image
  // whose name matches a geometry aux texture gets its sampler's texture
  // swapped. When the geometry also publishes a sampler_handle, swap that too:
  // that is how ScenePreprocessor's per-bucket samplers take effect.
  for(auto& b : auxTextureBindings)
  {
    if(!ossia::valid_index(b.sampler_idx, inputSamplers))
      continue;
    const auto* aux = mesh ? mesh->find_auxiliary_texture(b.name) : nullptr;
    auto* tex = aux ? static_cast<QRhiTexture*>(aux->native_handle) : nullptr;
    auto& slot = inputSamplers[b.sampler_idx];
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
          score::gfx::retargetSampler(slot, portTexture(renderer, node, b.sampler_idx));
          changed = true;
        }
        b.applied = nullptr;
        if(b.sampler_idx < (int)inputSamplerOverrides.size()
           && inputSamplerOverrides[b.sampler_idx])
        {
          inputSamplerOverrides[b.sampler_idx] = nullptr;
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
    // QRhiSampler. Kept in the parallel inputSamplerOverrides so
    // inputSamplers still holds the sampler release() deletes.
    if((int)inputSamplerOverrides.size() <= b.sampler_idx)
      inputSamplerOverrides.resize(b.sampler_idx + 1, nullptr);
    auto* smp = aux->sampler_handle
                    ? static_cast<QRhiSampler*>(aux->sampler_handle)
                    : nullptr;
    if(inputSamplerOverrides[b.sampler_idx] != smp)
    {
      inputSamplerOverrides[b.sampler_idx] = smp;
      changed = true;
    }
  }

  // Path B: top-level AUXILIARY textures (no input port). Resolve each
  // entry against the geometry's auxiliary_textures by name; fall back
  // to the shape-matched placeholder when nothing matches so we never
  // keep a stale upstream handle (protects against UAFs when a producer
  // disconnects or frees its texture).
  // No mesh at all (the geometry cable went away) is the same as a mesh that
  // publishes nothing: every entry goes back to its placeholder. A renderer
  // that goes on drawing without geometry would otherwise bind textures
  // their producer has released.
  bool auxTexChanged = false;
  for(auto& ats : auxTextureSamplers)
  {
    const auto* aux = mesh ? mesh->find_auxiliary_texture(ats.name) : nullptr;
    if(!ats.is_storage && ats.sampler && !ats.declares_compare)
    {
      auto* smp = aux ? static_cast<QRhiSampler*>(aux->sampler_handle) : nullptr;
      if(smp != ats.sampler_override)
      {
        ats.sampler_override = smp;
        auxSamplerChanged = true;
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
  return {changed, auxTexChanged};
}
}
