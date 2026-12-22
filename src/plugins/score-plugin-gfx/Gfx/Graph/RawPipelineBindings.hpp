#pragma once
// The resource bindings of a raw pipeline shader that come after the three
// fixed uniform blocks and the samplers, and where each family starts.
//
// The order is the one the generated GLSL declares (libisf):
//
//   0, 1, 2     renderer, process, material uniform blocks
//   from 3      INPUTS storage images, then AUXILIARY storage images
//   next        INPUTS samplers (and audio textures)
//   next        INPUTS storage buffers and uniform blocks, in declaration order
//   next        AUXILIARY buffers; a PERSISTENT pair takes two slots, `_prev`
//               first
//   next        AUXILIARY sampled textures; a ladder takes two slots
//   last        the model uniform block (raw raster only)
//
// The list is expressed as QRhiShaderResourceBinding values: each names its
// slot, its kind and the QRhi resource behind it, which is what a renderer that
// does not go through a QRhi SRB needs as well.

#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/RawPipelineAuxBuffers.hpp>
#include <Gfx/Graph/RawPipelineInputTextures.hpp>
#include <isf.hpp>

#include <ossia/detail/small_vector.hpp>

#include <score_plugin_gfx_export.h>

#include <QSize>
#include <QtGui/private/qrhi_p.h>

namespace score::gfx
{
struct RawPipelineSlots
{
  //! First slot after the three fixed uniform blocks: the INPUTS storage
  //! images start here.
  static constexpr int firstImage = 3;

  int firstAuxImage{3}; //!< AUXILIARY storage images
  int firstSampler{3};  //!< INPUTS samplers
  int firstStorage{-1}; //!< INPUTS storage buffers / uniform blocks; < 0: not computed
};

//! `samplerCount`: the number of samplers bound (allSamplers().size()).
SCORE_PLUGIN_GFX_TEST_EXPORT
RawPipelineSlots computeRawPipelineSlots(
    const isf::descriptor& desc, int samplerCount, IsfVisibilityPredicate visible = nullptr);

using RawPipelineBindingList = ossia::small_vector<QRhiShaderResourceBinding, 4>;

//! Every binding that follows the samplers: INPUTS storage, AUXILIARY buffers,
//! AUXILIARY textures, then the model UBO when `modelUBO` is not null (a ray
//! tracing pipeline has none). Records the slot of each AUXILIARY buffer and
//! texture in its entry, and creates the placeholder of an AUXILIARY buffer
//! that has none yet.
SCORE_PLUGIN_GFX_TEST_EXPORT
RawPipelineBindingList buildRawPipelineBindings(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QSize renderSize,
    const RawPipelineSlots& slots, int samplerCount, GraphicsStorageResources& storage,
    RawPipelineAuxBuffers& auxBuffers, RawPipelineInputTextures& tex,
    QRhiBuffer* modelUBO, QRhiShaderResourceBinding::StageFlags stages);

//! The same list into `out`, emptied first, whose storage is reused: what a
//! renderer that builds it every frame keeps as a member.
SCORE_PLUGIN_GFX_TEST_EXPORT
void buildRawPipelineBindings(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QSize renderSize,
    const RawPipelineSlots& slots, int samplerCount, GraphicsStorageResources& storage,
    RawPipelineAuxBuffers& auxBuffers, RawPipelineInputTextures& tex,
    QRhiBuffer* modelUBO, QRhiShaderResourceBinding::StageFlags stages,
    RawPipelineBindingList& out);

//! For every frame the shader runs in: the blocks of other producers it may
//! write are no longer what GpuResourceRegistry::updateSlot() last uploaded.
void forgetSlotsWrittenByShader(
    GpuResourceRegistry& registry, const GraphicsStorageResources& storage,
    const RawPipelineAuxBuffers& aux) noexcept;
}
