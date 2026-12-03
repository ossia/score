#pragma once
// The textures a raw pipeline node samples, and the samplers they are read
// through:
//
//  - one sampler slot per image-like INPUTS entry (plus a depth companion where
//    the port carries one), fed by the input port, or by a texture the
//    upstream geometry publishes under the input's name;
//  - the top-level AUXILIARY textures, which have no port and resolve by name
//    from the geometry only;
//  - the audio textures.
//
// This holds the state and resolves it against the geometry. Creating the
// samplers at init and patching the bindings that reference a changed texture
// are the node's.

#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <isf.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <ossia/detail/algorithms.hpp>

#include <score_plugin_gfx_export.h>

#include <QtGui/private/qrhi_p.h>

#include <QDebug>
#include <QSize>

#include <algorithm>

#include <functional>
#include <list>
#include <optional>
#include <string>
#include <vector>

namespace score::gfx
{
class RenderList;
class Node;

//! A size a raw pipeline asks for, brought down to what the device allows,
//! with a warning: the allocation fails otherwise and nothing is rendered.
inline QSize clampToTextureSizeMax(const QRhi& rhi, QSize sz, const char* what)
{
  const int maxSize = std::max(1, rhi.resourceLimit(QRhi::TextureSizeMax));
  if(sz.width() > maxSize || sz.height() > maxSize)
  {
    qWarning() << "Raw pipeline:" << what << sz
               << "exceeds the device limit" << maxSize
               << "; clamped, the shader sees the smaller image";
    sz = sz.boundedTo(QSize(maxSize, maxSize));
  }
  return sz;
}

//! The same for a count of layers or a depth.
inline int
clampToLimit(const QRhi& rhi, QRhi::ResourceLimit limit, int v, const char* what)
{
  const int maxV = std::max(1, rhi.resourceLimit(limit));
  if(v > maxV)
  {
    qWarning() << "Raw pipeline:" << what << v
               << "exceeds the device limit" << maxV
               << "; clamped, the shader sees the smaller image";
    return maxV;
  }
  return v;
}

struct RawPipelineInputTextures
{
  //! Owned samplers, in the order of the canonical walker
  //! (walk_descriptor_inputs).
  std::vector<Sampler> inputSamplers;
  //! Indices in inputSamplers that back a storage image, not a sampler.
  std::vector<int> storageImageSamplers;
  std::vector<Sampler> audioSamplers;

  // Texture auxes carried on the input geometry (see
  // ossia::geometry::auxiliary_textures). Each entry records a sampler
  // slot in inputSamplers that auto-resolves its texture pointer from
  // the incoming geometry's aux-texture list by name at init() time and
  // again every time the geometry changes. Eliminates the need for a
  // dedicated texture cable (base_color_array / skybox / ...).
  struct AuxTextureBinding
  {
    int sampler_idx{-1}; // index into inputSamplers
    std::string name;    // INPUT name, matched against auxiliary_texture::name
    // The geometry texture last written into the slot, null when the slot is
    // the port's own.
    QRhiTexture* applied{};
    // Named like one of the Scene Preprocessor's deprecated per-channel
    // texture aliases (P32), and said so once.
    bool aliasWarned{};
  };
  std::vector<AuxTextureBinding> auxTextureBindings;

  // Non-owning per-port sampler overrides published by the upstream geometry's
  // auxiliary_texture::sampler_handle, parallel to inputSamplers. Kept separate
  // because inputSamplers entries are owned and released with
  // `delete sampler.sampler`, which would double-free a registry-owned sampler.
  std::vector<QRhiSampler*> inputSamplerOverrides;

  // Textures declared in the top-level AUXILIARY array (TYPE: image /
  // texture / cubemap / image_cube). Do NOT create a score input port —
  // resolved only from ossia::geometry::auxiliary_textures by name, with
  // a placeholder bound until the first matching handle arrives.
  struct AuxTextureAuxSampler
  {
    QRhiSampler* sampler{};  // Null for storage-image entries.
    QRhiTexture* texture{};
    // Shape-matched empty fallback. Set at init from is_cubemap / dimensions /
    // is_array and never changes. When rebindAuxTextures stops finding a
    // matching aux_texture upstream (producer stopped publishing the name, got
    // disconnected, etc.) `texture` reverts to this placeholder rather
    // than keeping the previous, possibly-freed, upstream handle.
    // One of the RenderList-owned empty textures for a sampled entry; owned
    // here, in the declared FORMAT, for a storage image.
    QRhiTexture* placeholder{};
    bool owns_placeholder{false};
    std::string name;
    int binding{-1};
    // Storage-image variant: bound with imageLoad / imageStore /
    // imageLoadStore instead of sampledTexture. `access` distinguishes
    // which of the three — "read_only" / "write_only" / "read_write".
    bool is_storage{false};
    std::string access;
    // Ladder rung, mirroring isf::…::auxiliary_texture_request. The rung with
    // ladder_index == 0 owns two SRB slots -- a `textures()` array at
    // `binding` and a `sampler()` at `binding + 1` -- and the other rungs are
    // elements of that array, so they take no slot of their own and keep
    // binding == -1. `sampler` is only allocated on the owner.
    int ladder_index{-1};
    int ladder_size{0};
    bool in_ladder() const noexcept { return ladder_size > 0; }
    bool owns_ladder() const noexcept { return ladder_index == 0 && ladder_size > 0; }
    // The publisher's sampler for this texture (auxiliary_texture::
    // sampler_handle), bound in place of `sampler` when set. Non-owning: the
    // publisher owns it. Never taken for a declaration that asks for COMPARE,
    // which is the shader's own intent rather than the texture's.
    QRhiSampler* sampler_override{};
    bool declares_compare{false};
    // MIPMAP_MODE left out of the declaration: `sampler` follows the bound
    // texture's mips (followTextureMips).
    bool mips_follow_texture{false};
    QRhiSampler* boundSampler() const noexcept
    {
      return sampler_override ? sampler_override : sampler;
    }
  };
  std::vector<AuxTextureAuxSampler> auxTextureSamplers;
  // Set by rebindAuxTextures when an AUXILIARY texture's bound sampler
  // changed; the passes are rebuilt, since a hot texture swap keeps the
  // sampler.
  bool auxSamplerChanged{false};

  //! One auxTextureBindings entry per image-like INPUTS entry. Must run after
  //! inputSamplers is filled.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  void initGeometryBindings(const isf::descriptor& desc);

  //! Uploads the audio inputs that have new samples and points audioSamplers
  //! at their textures, so that bindings built later use them. Calls
  //! `onChanged(sampler, texture)` for each one that changed: bindings that
  //! exist already are the caller's to patch. Returns true when one changed.
  template <typename F>
  bool updateAudioTextures(
      std::optional<AudioTextureUpload>& upload, std::list<AudioTexture>& textures,
      RenderList& renderer, char* materialData, QRhiResourceUpdateBatch& res,
      F&& onChanged)
  {
    if(!textures.empty() && !upload)
      upload.emplace();

    bool audioChanged = false;
    std::size_t audio_idx = 0;
    for(auto& audio : textures)
    {
      if(std::optional<Sampler> sampl
         = upload->updateAudioTexture(audio, renderer, materialData, res))
      {
        audioChanged = true;

        auto& rhiSampler = (*sampl).sampler;
        auto& tex = (*sampl).texture;
        // Keep audioSamplers[i].texture in sync with the live GPU texture so
        // any later pipeline rebuild (rt_changed path in RenderList::render
        // calling removeOutputPass + addOutputPass) uses the live binding
        // instead of the placeholder empty texture.
        if(audio_idx < audioSamplers.size())
          audioSamplers[audio_idx].texture = tex;

        onChanged(rhiSampler, tex);
      }
      ++audio_idx;
    }
    return audioChanged;
  }

  //! One auxTextureSamplers entry per top-level AUXILIARY texture: its
  //! sampler (none for a storage image, one per ladder) and the placeholder
  //! it shows until the geometry publishes the name. A writable storage image
  //! nothing produces is the node's own, at its declared size: `resolveSize`
  //! evaluates its WIDTH / HEIGHT / DEPTH / LAYERS expressions.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  void initAuxiliaryTextures(
      const isf::descriptor& desc, RenderList& renderer, QRhiResourceUpdateBatch& res,
      const std::function<int(const std::string&, int)>& resolveSize,
      const std::string& samplerNamePrefix);

  //! Deletes the input and audio samplers and forgets the overrides, which
  //! their publisher owns.
  SCORE_PLUGIN_GFX_TEST_EXPORT void releaseSamplers();
  //! Retires the AUXILIARY texture samplers and the placeholders owned here.
  SCORE_PLUGIN_GFX_TEST_EXPORT void releaseAuxiliaryTextures();

  //! What the input port behind inputSamplers[sampler_idx] provides without
  //! any geometry override: its upstream or render-target texture, else the
  //! port's empty placeholder.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static QRhiTexture*
  portTexture(RenderList& renderer, const Node& node, int sampler_idx);

  struct Rebound
  {
    //! A texture or a sampler override changed: the passes are to be rebuilt.
    bool changed{};
    //! An AUXILIARY texture changed: the bindings that hold it are to be
    //! patched (auxTextureSamplers[i].binding / .texture).
    bool auxTexturesChanged{};
  };
  //! Resolves the input samplers and the AUXILIARY textures against the
  //! textures `mesh` publishes by name; hands a slot back to its port, or to
  //! its placeholder, when the name is no longer published. A null `mesh`
  //! publishes nothing.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  Rebound rebindFromGeometry(
      RenderList& renderer, const Node& node, const ossia::geometry* mesh);

  //! The samplers to bind, in the order the shader declares them: the input
  //! samplers that are not storage images, with the publisher's sampler where
  //! one overrides the node's, and the audio textures in between. Into `out`,
  //! whose storage is reused: what a renderer that binds them every frame
  //! keeps as a member.
  void allSamplers(const isf::descriptor& desc, std::vector<Sampler>& out) const
  {
    out.clear();
    out.reserve(inputSamplers.size() + audioSamplers.size());

    // The input samplers that are not storage images, in port order.
    std::size_t next = 0;
    const auto image = [&]() noexcept {
      while(next < inputSamplers.size() && ossia::contains(storageImageSamplers, (int)next))
        ++next;
      return next < inputSamplers.size();
    };
    // Non-owning per-port sampler overrides published by the upstream
    // geometry's auxiliary_texture::sampler_handle. Applied only on the copy:
    // inputSamplers keeps its own owning sampler so release() can delete it
    // without touching a registry-owned one.
    const auto push = [&] {
      auto s = inputSamplers[next];
      if(next < inputSamplerOverrides.size() && inputSamplerOverrides[next])
        s.sampler = inputSamplerOverrides[next];
      out.push_back(s);
      ++next;
    };

    // Audio textures in the order the shader declares them: the walk of
    // samplersInInputOrder (ISFVisitors.hpp).
    std::size_t a = 0;
    walk_descriptor_inputs(
        desc, [&](const isf::input& inp, port_counts, port_counts delta) {
      if(ossia::get_if<isf::audio_input>(&inp.data)
         || ossia::get_if<isf::audioFFT_input>(&inp.data)
         || ossia::get_if<isf::audioHist_input>(&inp.data))
      {
        if(a < audioSamplers.size())
          out.push_back(audioSamplers[a++]);
        return;
      }
      for(int k = 0; k < delta.samplers && image(); k++)
        push();
    });
    while(image())
      push();
    out.insert(out.end(), audioSamplers.begin() + a, audioSamplers.end());
  }

  std::vector<Sampler> allSamplers(const isf::descriptor& desc) const
  {
    std::vector<Sampler> samplers;
    allSamplers(desc, samplers);
    return samplers;
  }

  //! How many slots of inputSamplers an input port takes: none unless it is
  //! an image, one for an image, and one more for the depth of a port that
  //! has a render target with samplable depth. An input that takes its
  //! source's texture as it is (Flag::GrabsFromSource) has no depth slot,
  //! whatever it declares: initInputSamplers makes none.
  SCORE_PLUGIN_GFX_TEST_EXPORT static int samplerSlotsOfPort(const Port& port) noexcept;
  //! The slot of inputSamplers `input` starts at, among the ports of `node`.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static int samplerIndexOfPort(const Node& node, const Port& input) noexcept;
};
}
