#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/RawPipelineBindings.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

namespace score::gfx
{
namespace
{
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

bool isStorageImageBinding(const QRhiShaderResourceBinding& b) noexcept
{
  const auto t = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&b)->type;
  return t == QRhiShaderResourceBinding::ImageLoad
         || t == QRhiShaderResourceBinding::ImageStore
         || t == QRhiShaderResourceBinding::ImageLoadStore;
}

// The bindings of the AUXILIARY textures, advancing `binding` for the sampled
// ones and `imageBinding` for the storage images, and recording each entry's
// slot. A ladder takes two slots on its owning rung, a textures() array then a
// sampler, and none on the others.
void appendAuxTextureBindings(
    RawPipelineInputTextures& tex, QRhiShaderResourceBinding::StageFlags stages,
    RawPipelineBindingList& out, int& binding, int imageBinding)
{
  for(std::size_t i = 0; i < tex.auxTextureSamplers.size(); ++i)
  {
    auto& ats = tex.auxTextureSamplers[i];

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

      // textures() stores at most MAX_TEX_SAMPLER_ARRAY_SIZE entries and
      // does not check it in a release build. libisf makes no longer ladder.
      const int count = std::min<int>(
          {ats.ladder_size, int(tex.auxTextureSamplers.size() - i),
           int(QRhiShaderResourceBinding::Data::MAX_TEX_SAMPLER_ARRAY_SIZE)});
      ossia::small_vector<QRhiTexture*, 16> rungs;
      rungs.reserve(count);
      for(int k = 0; k < count; ++k)
      {
        auto& rung = tex.auxTextureSamplers[i + k];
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
}

RawPipelineSlots computeRawPipelineSlots(
    const isf::descriptor& desc, int samplerCount, IsfVisibilityPredicate visible)
{
  RawPipelineSlots slots;
  const int inputImageBindings = graphicsStorageImageBindingCount(desc, visible);
  const int auxImageBindings = (int)ossia::count_if(
      desc.auxiliary_textures, [](const auto& atx) { return atx.is_storage; });
  slots.firstAuxImage = RawPipelineSlots::firstImage + inputImageBindings;
  slots.firstSampler = slots.firstAuxImage + auxImageBindings;
  slots.firstStorage = slots.firstSampler + samplerCount;
  return slots;
}

RawPipelineBindingList buildRawPipelineBindings(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QSize renderSize,
    const RawPipelineSlots& slots, int samplerCount, GraphicsStorageResources& storage,
    RawPipelineAuxBuffers& auxBuffers, RawPipelineInputTextures& tex,
    QRhiBuffer* modelUBO, QRhiShaderResourceBinding::StageFlags stages)
{
  RawPipelineBindingList additionalBindings;
  buildRawPipelineBindings(
      rhi, res, renderSize, slots, samplerCount, storage, auxBuffers, tex, modelUBO,
      stages, additionalBindings);
  return additionalBindings;
}

void buildRawPipelineBindings(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QSize renderSize,
    const RawPipelineSlots& slots, int samplerCount, GraphicsStorageResources& storage,
    RawPipelineAuxBuffers& auxBuffers, RawPipelineInputTextures& tex,
    QRhiBuffer* modelUBO, QRhiShaderResourceBinding::StageFlags stages,
    RawPipelineBindingList& additionalBindings)
{
  int max_binding = slots.firstSampler + samplerCount;

  additionalBindings.clear();

  // INPUTS storage trio (storage_input SSBO / csf_image_input image2D /
  // uniform_input UBO) — order MUST match isf_emit_graphics_storage's
  // GLSL emission (declaration order, sequential bindings starting at
  // max_binding == slots.firstSampler + samplers count; the images
  // carry their own bindings from 3).
  {
    appendExtraBindings(storage, additionalBindings);
    for(const auto& b : additionalBindings)
      if(!isStorageImageBinding(b))
        max_binding++;
  }

  for(auto& aux : auxBuffers.buffers)
  {
    if(!aux.buffer)
    {
      RawPipelineAuxBuffers::createPlaceholder(rhi, res, aux, renderSize);
      // The binding below keeps the slot the stages declare, and names no
      // buffer: the node does not run its passes.
      if(!aux.buffer)
        auxBuffers.unallocated = true;
    }

    // As declared by isf_emit_raw_pipeline_resources: a block no stage sees
    // has no binding.
    const auto bindingStages
        = aux.visibility.empty() ? stages : visibilityToStages(aux.visibility) & stages;
    if(!bindingStages)
    {
      aux.binding = -1;
      aux.prev_binding = -1;
      continue;
    }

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
      tex, stages, additionalBindings, max_binding, slots.firstAuxImage);

  // A ray tracing pipeline has no model block: its instances carry the
  // transform, and what follows the shared resources is its own.
  if(modelUBO)
    additionalBindings.push_back(QRhiShaderResourceBinding::uniformBuffer(
        max_binding, stages, modelUBO));
}

void forgetSlotsWrittenByShader(
    GpuResourceRegistry& registry, const GraphicsStorageResources& storage,
    const RawPipelineAuxBuffers& aux) noexcept
{
  for(const auto& b : storage.ssbos)
    if(!b.owned && b.access != "read_only")
      registry.forgetSlotUploads(b.buffer);
  for(const auto& b : aux.buffers)
    if(!b.owned && !b.is_uniform && b.access != "read_only")
      registry.forgetSlotUploads(b.buffer);
}
}
