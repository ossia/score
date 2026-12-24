#pragma once
// The top-level AUXILIARY buffers of a raw pipeline node: storage or uniform
// blocks the shader declares by name, with no input port.
//
// Each is, in turn: the buffer the upstream geometry publishes under that name
// (a GPU buffer is borrowed, a CPU one uploaded into a buffer the node owns), a
// ping-pong pair the node owns when the declaration is PERSISTENT, or a zeroed
// placeholder when nothing else is available.

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <isf.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <score_plugin_gfx_export.h>

#include <QDebug>
#include <QSize>
#include <QString>
#include <QtGui/private/qrhi_p.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace score::gfx
{
struct RawPipelineAuxBuffer
{
  QRhiBuffer* buffer{};
  QRhiBuffer* prev_buffer{}; //!< Only set when persistent == true: the other half of the ping-pong pair.
  int64_t size{};
  //! Byte offset of the published range in a borrowed `buffer` (shader
  //! board U42).
  int64_t offset{};
  //! Why the last upstream buffer was refused (U42): warned once per change.
  QString refused;
  bool owned{true}; // false when adopted from upstream geometry / upstream port
  bool is_uniform{false}; // true for uniform_input, false for storage_input
  bool persistent{false}; //!< Ping-pong pair swapped each frame (raw raster AUXILIARY only)
  std::string name;
  std::string access;
  //! The VISIBILITY of a raw raster shader's block: the stages it is bound to.
  //! Empty: every stage of the pipeline.
  std::string visibility;
  // SRB binding slot assigned at pipeline build time. Needed so the per-
  // sub-mesh draw loop can patch `per_draws` (and any other per-mesh aux)
  // to point at mesh[i]'s buffer before drawing sub-mesh i. -1 when the
  // aux was filtered out of the SRB (e.g. visibility==none).
  int binding{-1};
  // For persistent aux only: binding slot of the <name>_prev (read-only)
  // half of the ping-pong pair. prev_binding + 1 == binding.
  int prev_binding{-1};
  //! Byte size of the block the shader declares (std140 for is_uniform,
  //! std430 otherwise), computed from the descriptor's LAYOUT alone.
  //! Independent of `size`, which is only ever set where a buffer already
  //! exists — so this is what the disconnected-placeholder path must use.
  int64_t declared_size{};
  //! The smallest buffer a uniform block can be bound to (U42): its size
  //! with a trailing array counted as one element.
  int64_t min_size{};
  //! `buffer` is an upload of bytes the geometry carries on the CPU: where
  //! they were, how many, and a hash of them. An upload is made again only
  //! when one of these differs. cpu_source is compared, never read.
  const void* cpu_source{};
  int64_t cpu_size{};
  uint64_t cpu_hash{};
};

// Whether an AUXILIARY block refuses the producer's `buf` (U42, plan step 3),
// warning once per change of reason.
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

struct SCORE_PLUGIN_GFX_TEST_EXPORT RawPipelineAuxBuffers
{
  //! One per descriptor.auxiliary entry, in declaration order: the order of
  //! their binding slots.
  std::vector<RawPipelineAuxBuffer> buffers;

  //! The last rematch() bound another buffer or range, or uploaded other
  //! bytes: what the shader reads through an entry is no longer what it was.
  bool contentChanged{false};

  //! The entries (indices in `buffers`) whose binding changed in a way that
  //! does not rebuild the passes: their producer published another extent of
  //! the buffer it published before, or (follow()) stopped publishing it and
  //! the entry has its placeholder again. The caller binds each one's buffer
  //! at its range (the whole buffer when owned) in every SRB that holds it,
  //! then clears the list. rematch() clears it first; follow() appends.
  std::vector<int> rangeChanged;

  //! An entry has no buffer of the size its shader declares (said where it
  //! happened): init() could not give a PERSISTENT pair its size, or the
  //! device refused a placeholder. The passes must not run: they would read
  //! and write past the end of what is bound in its place, or through a
  //! binding that names no buffer.
  bool unallocated{false};

  //! Creates each half of a PERSISTENT pair. Replaced by the tests, to have
  //! one refused.
  bool (*createBuffer)(QRhiBuffer&){[](QRhiBuffer& b) { return b.create(); }};

  //! Evaluates a SIZE expression (see RawPipelineExpressions.hpp).
  using SizeResolver = std::function<int(const std::string& expr, int fallback)>;

  //! Appends one entry per descriptor.auxiliary: a PERSISTENT storage block
  //! gets its zeroed pair, any other is looked up by name in the first mesh of
  //! `geometry`. An entry left without a buffer gets its placeholder when the
  //! bindings are built (createPlaceholder). `maxStorageBufferSize`: the most
  //! bytes a storage buffer of the device holds
  //! (RenderState caps.maxStorageBufferSize).
  void init(
      const isf::descriptor& desc, QRhi& rhi, QRhiResourceUpdateBatch& res,
      const ossia::geometry_spec& geometry, const SizeResolver& resolveSize,
      int64_t maxStorageBufferSize);

  //! Looks every entry up again in `mesh` after the geometry changed. Returns
  //! true when a binding changed and the passes have to be rebuilt.
  //! `sizeFeedsOutputs`: a mere size change also counts, because an OUTPUTS
  //! size expression reads buffer sizes. A CPU buffer of the same size as the
  //! one uploaded before is uploaded into the same buffer, and only when its
  //! bytes differ: no binding changes then, and `contentChanged` says so.
  bool rematch(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const ossia::geometry& mesh,
      bool sizeFeedsOutputs);

  //! What every frame follows of `mesh` (null without a geometry), since a
  //! producer changes neither its geometry nor its buffer to publish another
  //! range of it (the CSF fast path, the Scene Preprocessor's per-draw
  //! extent): the range of a buffer already borrowed, and a name no longer
  //! published, whose entry drops the buffer it borrowed or uploaded and gets
  //! its placeholder again, once. Adopting another buffer, or uploading a CPU one,
  //! is rematch()'s, on a geometry change. In steady state: one
  //! find_auxiliary and a compare per entry. Returns true when the passes have
  //! to be rebuilt; the bindings to patch are appended to `rangeChanged`.
  bool follow(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const ossia::geometry* mesh,
      bool sizeFeedsOutputs, QSize renderSize);

  //! Exchanges the two buffers of every persistent pair, when `swap`: once per
  //! frame something is drawn in, and not on the first one. Returns true when a
  //! pair was exchanged: the bindings then have to follow.
  bool swapPersistent(bool swap, uint32_t frameIndex) noexcept;

  void release(QRhi& rhi);

  //! A zeroed buffer of the declared size, owned by the entry. The `camera`
  //! uniform block is seeded with identity matrices and `renderSize`. The
  //! entry is left without a buffer when the device refuses it.
  static void createPlaceholder(
      QRhi& rhi, QRhiResourceUpdateBatch& res, RawPipelineAuxBuffer& aux,
      QSize renderSize);
};
}
