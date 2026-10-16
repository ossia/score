#include "DMACaptureInputNode.hpp"

#include <Gfx/Graph/interop/CaptureSyncGroup.hpp>

#include <cstdio>

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/decoders/GPUVideoDecoder.hpp>
#include <Gfx/Graph/interop/VideoCaptureStrategy.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>

#include <algorithm>
#include <chrono>
#include <memory>

namespace score::gfx
{

DMACaptureBackend::~DMACaptureBackend() = default;

std::vector<std::function<std::unique_ptr<interop::VideoCaptureStrategy>()>>
DMACaptureBackend::pickStrategies(
    QRhi::Implementation backend, const interop::GpuCapabilities& caps)
{
  std::vector<std::function<std::unique_ptr<interop::VideoCaptureStrategy>()>> v;
  v.emplace_back([this, backend, &caps] { return pickStrategy(backend, caps); });
  return v;
}

/**
 * @brief Generic renderer for DMA capture-card inputs.
 *
 * Owns the QRhi-side machinery; the vendor `DMACaptureBackend` owns the device
 * and capture thread. Per-frame flow:
 *   capture thread (backend): DMA card -> strategy slot -> publish in slot ring
 *   render thread (here): poll ring -> acquireForRender (sysmem->texture) ->
 *                         sample via decoder -> releaseAfterRender next tick
 */
class DMACaptureInputNode::Renderer final : public score::gfx::NodeRenderer
{
public:
  explicit Renderer(const DMACaptureInputNode& n)
      : score::gfx::NodeRenderer{n}
      , node{n}
  {
  }
  ~Renderer() override
  {
    // Defensive teardown. release() is the only place that stops the capture,
    // and not every deletion path reaches it, so repeat the ordering it
    // documents: stop the vendor capture thread first (no more DMA in flight),
    // then release the strategy -- which unpins its DMA buffers *through the
    // card* -- and only then drop the backend that owns the card handle.
    // No-op when release() already ran: it nulls everything it frees.
    if(m_backend)
      m_backend->stop();
    if(m_strategy)
    {
      m_strategy->release();
      m_strategy.reset();
    }
    m_backend.reset();
  }

  score::gfx::TextureRenderTarget
  renderTargetForInput(const score::gfx::Port&) override
  {
    return {};
  }

  void
  init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    auto& rhi = *renderer.state.rhi;
    m_backendKind = rhi.backend();

    // A fresh device: nothing counted yet. The first count noteFrames() sees is
    // the baseline, not progress, since the counter it reads may belong to the
    // previous device (the ring outlives a reopen) or to a new rig (restarting
    // at zero).
    m_haveFrameCount = false;

    // Must be defaultQuad(): score::gfx::quadRenderPass() hardcodes
    // renderer.defaultQuad() for the draw call (TexturedQuad::setupBindings +
    // 4-vertex draw). Building the mesh buffer or pipeline from a *triangle*
    // makes the draw read the texcoord vertex-binding at the quad's byte offset
    // (4*2*float) instead of the triangle's (3*2*float) and over-run the vertex
    // count — which garbles the sampled texcoords.
    if(m_meshBuffer.buffers.empty())
      m_meshBuffer = renderer.initMeshBuffer(renderer.defaultQuad(), res);

    m_processUBO = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
        sizeof(score::gfx::ProcessUBO));
    m_processUBO->create();
    m_materialUBO = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
        sizeof(score::gfx::CaptureMaterialUBO));
    m_materialUBO->create();

    m_backend = node.makeCaptureBackend(m_ring);
    if(!m_backend || !m_backend->open())
    {
      qWarning() << "DMA capture: device open failed; falling back";
      m_backend.reset();
      return;
    }

    // Strategy construction must come AFTER open: vendor strategies capture the
    // device handle at construction. pickStrategy may return null (no GPU-direct
    // strategy for this backend) — the CPU-staging fallback below still applies.
    m_caps = interop::probeContextFree();
    interop::probeFromQRhi(m_caps, &rhi);
    interop::probeGlExtensions(m_caps, &rhi);
    auto candidates = m_backend->pickStrategies(m_backendKind, m_caps);

    // SCORE_GFX_CAPTURE_STRATEGY pins a rung of the ladder for matrix testing:
    // a case-insensitive substring matched against the strategy's name()
    // ("rdma", "dvp", ...), or "cpu" to force the CPU-staging rung. Without it,
    // selection is fastest first, degrading on init failure. This is how a
    // Quadro box can be made to behave like a machine without one, which is the
    // only way to test the CPU rung on hardware that would skip it.
    const auto pinWant
        = qEnvironmentVariable("SCORE_GFX_CAPTURE_STRATEGY").toLower();
    const bool pinForceCpu = (pinWant == "cpu" || pinWant == "cpu-staging");
    if(pinForceCpu)
      candidates.clear();

    // Decoder + texture. The decoder allocates an input texture sized to the
    // card's wire byte layout; the strategy DMAs raw bytes into it and the
    // decoder's shader unpacks + converts to RGB at sample time. The backend's
    // colour metadata (VPID/InfoFrame-derived) drives the conversion.
    static_cast<Video::ImageFormat&>(m_metadata) = m_backend->imageFormat();
    m_gpu = m_backend->makeDecoder(m_metadata);
    if(!m_gpu)
    {
      qWarning() << "DMA capture: no decoder for wire format; falling back";
      m_backend.reset();
      return;
    }
    std::tie(m_vertexS, m_fragmentS) = m_gpu->init(renderer);
    SCORE_ASSERT(!m_gpu->samplers.empty());

    // Strategy init must precede defaultPassesInit: a zero-copy strategy may
    // provide its own renderer-facing texture (see the swap below), which the
    // pass's shader-resource bindings must reference.
    score::gfx::interop::VideoCaptureStrategyConfig icfg{
        .rhi = &rhi,
        .state = &renderer.state,
        .frameByteSize = m_backend->frameByteSize(),
        .width = m_backend->width(),
        .height = m_backend->height(),
        .outputTexture = m_gpu->samplers[0].texture,
        .planes = [&] {
      std::vector<QRhiTexture*> p;
      p.reserve(m_gpu->samplers.size());
      for(auto& smp : m_gpu->samplers)
        p.push_back(smp.texture);
      return p;
    }()};
    // Walk the ladder: each rung is only known to work once it initialises, so
    // a failure moves to the next one rather than all the way to CPU staging.
    m_strategy.reset();
    for(auto& make : candidates)
    {
      if(!make)
        continue;
      auto cand = make();
      if(!cand)
        continue;
      if(!pinWant.isEmpty()
         && !QString::fromUtf8(cand->name()).toLower().contains(pinWant))
      {
        qWarning() << "DMA capture: SCORE_GFX_CAPTURE_STRATEGY=" << pinWant
                   << "rejects" << cand->name();
        continue;
      }
      m_backend->setStrategy(cand.get());
      if(cand->init(icfg))
      {
        if(!pinWant.isEmpty())
          qWarning() << "DMA capture: SCORE_GFX_CAPTURE_STRATEGY=" << pinWant
                     << "pinned" << cand->name();
        m_strategy = std::move(cand);
        break;
      }
      qDebug() << "DMA capture: strategy" << cand->name()
               << "init failed; trying the next rung";
      // Detach before destroying it: the backend keeps raw pointers to the
      // strategy it was told about, and its capture thread must not be left
      // holding one that is about to go away.
      m_backend->setStrategy(nullptr);
    }

    if(!m_strategy)
    {
      // The decoder is chosen before the ladder runs, so a backend that asked
      // for the whole-frame external image already has a decoder only that
      // rung can feed. If the rung declined, that decoder would sample a
      // texture nothing ever uploads to. Remake it for the staged rungs
      // instead.
      if(m_backend->decoderNeedsExternalImage())
      {
        qWarning() << "DMA capture: the external-image rung declined; rebuilding"
                      " the decoder for host-staged upload";
        m_backend->dropExternalImageRequest();

        // GPUVideoDecoder::release() is what frees the samplers and input
        // textures init() created (the destructor does not) — dropping the
        // external decoder without it leaks its textures into QRhi
        // teardown, which debug Vulkan catches as a VMA
        // "allocations were not freed" abort.
        m_gpu->release(renderer);
        m_gpu.reset();
        static_cast<Video::ImageFormat&>(m_metadata) = m_backend->imageFormat();
        m_gpu = m_backend->makeDecoder(m_metadata);
        if(!m_gpu)
        {
          qWarning() << "DMA capture: no host-staged decoder either; falling back";
          m_backend.reset();
          return;
        }
        auto reshaders = m_gpu->init(renderer);
        m_vertexS = reshaders.first;
        m_fragmentS = reshaders.second;
        SCORE_ASSERT(!m_gpu->samplers.empty());

        // The config points at the decoder's textures, so it has to be rebuilt
        // around the new ones.
        icfg.outputTexture = m_gpu->samplers[0].texture;
        icfg.planes.clear();
        for(auto& smp : m_gpu->samplers)
          icfg.planes.push_back(smp.texture);
      }

      // Universal CPU-staging fallback (works on every backend).
      m_strategy = m_backend->makeCpuStrategy();
      if(m_strategy)
        m_backend->setStrategy(m_strategy.get());
      if(!m_strategy || !m_strategy->init(icfg))
      {
        qWarning() << "DMA capture: no working capture strategy; falling back";
        m_backend.reset();
        m_strategy.reset();
        return;
      }
    }

    // A multi-sensor backend can only be grouped if the engaged rung can bind a
    // caller-chosen slot. If it cannot, stay on the unsynchronised path rather
    // than mis-bind: a wrong frame is worse than an unsynchronised one, because
    // it looks correct.
    //
    // After the CPU fallback, not before it: the ladder leaves m_strategy null
    // when every zero-copy rung fails.
    if(const auto mem = m_backend->syncGroup(); mem.group)
    {
      if(m_strategy->supportsSlotSelection())
      {
        m_syncGroup = mem.group;
        m_syncMember = mem.member;
        m_seenReopenEpoch = m_syncGroup->reopenEpoch();
        m_syncGroup->setRetireDepth(
            static_cast<std::size_t>(rhi.resourceLimit(QRhi::FramesInFlight)) + 1u);
      }
      else
      {
        qWarning() << "DMA capture: rung" << m_strategy->name()
                   << "cannot bind a chosen slot; this stream will run "
                      "unsynchronised with the rest of the rig";
      }
    }
    // Unconditional: a backend that offered a group has to learn it was turned
    // down, and one that never offered still has to be told nothing changed.
    m_backend->setSyncGroupEngaged(m_syncGroup != nullptr);

    // Some strategies (the Vulkan zero-copy path) allocate the renderer-facing
    // texture themselves — an exportable, CUDA-mapped VkImage — instead of
    // uploading into the decoder's. When the strategy provides its own texture,
    // swap it into the decoder's sampler so the pass samples it. The strategy
    // owns that texture (frees it in release()); release() below detaches it
    // from the decoder to avoid a double-free.
    // A planar zero-copy import supplies one texture per plane, so walk them:
    // swapping only plane 0 would leave the decoder's chroma sampler pointing
    // at an empty texture while the rung still reported itself engaged.
    const auto planes
        = std::min(m_strategy->outputPlaneCount(), m_gpu->samplers.size());
    for(std::size_t pi = 0; pi < planes; ++pi)
    {
      if(auto* st = m_strategy->outputPlane(pi);
         st && st != m_gpu->samplers[pi].texture)
      {
        delete m_gpu->samplers[pi].texture; // decoder's original input texture
        m_gpu->samplers[pi].texture = st;
        m_strategyOwnsTexture = true;
      }
    }
    // Baseline for the per-frame rebind below: the texture the passes are about
    // to be built against. A double-buffering strategy will swap to a different
    // slot texture on later frames (currentTexture()); single-texture
    // strategies keep this forever.
    m_currentTex = m_gpu->samplers[0].texture;

    score::gfx::defaultPassesInit(
        m_p, this->node.output[0]->edges, renderer, renderer.defaultQuad(),
        m_vertexS, m_fragmentS, m_processUBO, m_materialUBO,
        m_gpu->samplers);

    // Material UBO holds the OUTPUT (consumer-visible) texture size, always the
    // full pixel geometry regardless of whether the input texture is
    // half-width / quarter-width. Decoders' shaders use mat.texSz.x to compute
    // the output column index for chroma upsampling (UYVY) or v210 group decode.
    m_material.textureSize[0] = float(m_metadata.width);
    m_material.textureSize[1] = float(m_metadata.height);
    node.adjustments().poll(m_adjust, m_adjustGeneration);
    score::gfx::applyTo(m_adjust, m_material);
    updateGeometryScale(renderer);
    res.updateDynamicBuffer(
        m_materialUBO, 0, sizeof(score::gfx::CaptureMaterialUBO), &m_material);

    {
      const auto pin
          = qEnvironmentVariable("SCORE_GFX_CAPTURE_STRATEGY").toLower();
      const auto engaged = QString::fromUtf8(m_strategy->name()).toLower();
      // The pin uses ladder-rung names; engaged names are the strategies'
      // own. "uploadtexture" IS the CPU-QRhi rung, so a literal substring test
      // reports a false mismatch.
      // Vendor CPU strategies spell it "<Vendor>-CPU", not "CPU-...".
      const auto rung = [&](const QString& e) -> QString {
        if(e.contains("hostimport"))
          return "hostimport";
        if(e.startsWith("cpu") || e.endsWith("-cpu"))
          return "uploadtexture";
        if(e.contains("rdma"))
          return "rdma";
        if(e.contains("dvp"))
          return "dvp";
        return e;
      }(engaged);
      const bool unmet
          = !pin.isEmpty() && pin != rung
            && !(pin == "cpu" && (rung == "uploadtexture" || rung == "hostimport"))
            && !engaged.contains(pin);
      this->node.setEngagedCaptureStrategy(m_strategy->name(), unmet);
      if(unmet)
        qWarning() << "DMA capture: SCORE_GFX_CAPTURE_STRATEGY=" << pin
                   << "was NOT honoured - engaged" << m_strategy->name()
                   << "instead; treat any measurement from this run as invalid";
    }
    qDebug() << "DMA capture: GPU-direct" << m_strategy->name() << "engaged"
             << m_backend->width() << "x" << m_backend->height();

    m_backend->start();
    // Baseline the live-format channel to what we just opened at, so the first
    // update() doesn't mistake the initial publish for a change.
    m_lastFormatGen = m_ring.loadFormat().generation;
  }

  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    if(handleStall(renderer, res))
      return;

    // Live input-resolution change: the capture thread published a new wire
    // geometry into the ring. Rebuild the size-dependent GPU resources at the
    // new size with the same teardown+reinit the RenderList runs on a window
    // resize. release() stops the backend first, so the capture thread cannot
    // write a new-size frame into an old-size slot. Done at the top of
    // update(), before this frame draws with m_p, so the rebuilt passes are the
    // ones used. init() re-opens the backend, which for an auto-detecting input
    // re-reads the current wire format.
    if(const auto fmt = m_ring.loadFormat();
       fmt.generation != m_lastFormatGen && fmt.width > 0 && fmt.height > 0)
    {
      qDebug() << "DMA capture: input format changed to" << fmt.width << "x"
               << fmt.height << "- reallocating";
      release(renderer);
      init(renderer, res);
      return;
    }

    if(!m_strategy)
      return;
    res.updateDynamicBuffer(
        m_processUBO, 0, sizeof(score::gfx::ProcessUBO),
        &this->node.standardUBO);

    // The corrections and the fit are UI-driven, so they move rarely: one
    // relaxed load per frame, and the buffer is only rewritten when something
    // actually changed or the viewport resized under us.
    const bool adjusted = node.adjustments().poll(m_adjust, m_adjustGeneration);
    if(adjusted || currentRenderSize(renderer) != m_lastRenderSize)
    {
      score::gfx::applyTo(m_adjust, m_material);
      updateGeometryScale(renderer);
      res.updateDynamicBuffer(
          m_materialUBO, 0, sizeof(score::gfx::CaptureMaterialUBO), &m_material);
    }

    // Poll the capture thread's frame counter. If it advanced since we last
    // sampled, hand the previous frame's texture back to the strategy and take
    // ownership of the new one. Doing the release on the NEXT update() — rather
    // than a per-edge finishFrame hook — works because by the time we're back in
    // update() the QRhi command buffer for the previous frame has been
    // submitted, so the EndAPI signal sequences correctly with the WaitDVP in
    // the capture thread's next ingestFrame.
    // Null outside a frame; only the Vulkan host-import upload needs it, every
    // other strategy ignores it.
    QRhiCommandBuffer* const cb = renderer.currentCommandBuffer();

    // Multi-sensor capture: the group decides which slot this stream binds, so
    // that every stream in the rig binds frames from the same capture. Pinned per
    // render pass by RenderList::frame -- members are updated sequentially, and
    // without a pin a capture published between two of them would split them.
    if(m_syncGroup)
    {
      const auto l = m_syncGroup->take(m_syncMember, renderer.frame);
      this->node.setCapturedFrameCount(l.generation);
      if(l.fresh && l.slot >= 0)
      {
        if(m_renderHoldsTexture)
        {
          m_strategy->releaseAfterRender();
          m_renderHoldsTexture = false;
        }
        if(m_strategy->acquireSlotForRender(std::size_t(l.slot), res, cb))
        {
          m_renderHoldsTexture = true;
          rebindPlanes();
        }
      }
      return;
    }

    const uint64_t latest = m_ring.latestFrameId.load(std::memory_order_acquire);
    this->node.setCapturedFrameCount(latest);
    if(latest != m_lastIngestedFrameId)
    {
      if(m_renderHoldsTexture)
      {
        m_strategy->releaseAfterRender();
        m_renderHoldsTexture = false;
      }
      // Pass the active resource-update batch: the portable CPU strategy uses it
      // for QRhi uploadTexture; raw-API strategies (GL/DVP) ignore it and fall
      // through to the no-arg acquireForRender().
      m_strategy->acquireForRender(res, cb);
      m_lastIngestedFrameId = latest;
      m_renderHoldsTexture = true;

      rebindPlanes();
    }
  }

  /// Reopening a device that stopped delivering (SCORE_DMACAPTURE_STALL_MS).
  ///
  /// A source can go silent with the device still open and no error anywhere:
  /// a GMSL camera knocked hard enough to drop its link, for one. The capture
  /// thread then waits forever and the stream stays frozen until the whole
  /// render list is rebuilt -- which a window resize does, and which is what
  /// this does for the stalled node alone: close the device and open it again,
  /// through the same release() + init() the format-change path below uses.
  /// Closing matters, not just restarting the stream: on FRAMOS's GMSL drivers
  /// the last close powers the deserializer down, and the open after it is what
  /// brings the link back.
  ///
  /// Render thread only, like everything else in this class. The capture
  /// thread is not involved: release() stops and joins it as it always does.
  ///
  /// In a rig the members must reopen together. They share a correlator that
  /// lives as long as one of them holds it, so a member reopening while another
  /// still holds the stalled one would rejoin it, stale slots and all. The member
  /// that detects the stall raises the group's reopen epoch, every member
  /// releases when it sees it move, and each reopens kReopenDelayFrames later,
  /// by which time all of them have let go and the first to open gets a fresh
  /// correlator. Detection is shared anyway: the rig's count is the group's,
  /// so any member stopping stops it for all of them.
  ///
  /// Returns true when this frame should draw nothing more.
  bool handleStall(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res)
  {
    if(m_stallAfter.count() <= 0)
      return false;

    using clock = std::chrono::steady_clock;

    // Released on an earlier frame: reopen once the rest of the rig let go too.
    if(m_reopenCountdown >= 0)
    {
      if(m_reopenCountdown-- > 0)
        return true;
      m_reopenCountdown = -1;
      qWarning() << "DMA capture: reopening the device";
      init(renderer, res);
      // From after the open, which blocks while the device powers up.
      m_lastProgress = clock::now();
      return true;
    }

    const auto now = clock::now();
    if(m_lastProgress == clock::time_point{})
    {
      m_lastProgress = now;
      return false;
    }

    // Another member of the rig asked for a reopen.
    if(m_syncGroup && m_syncGroup->reopenEpoch() != m_seenReopenEpoch)
    {
      beginReopen(renderer, false);
      return true;
    }

    // Read the producer's count here rather than where update() publishes it:
    // deciding before this frame's count is in would mistake a slow render
    // frame -- a pipeline compile, a drain -- for a stalled device, when the
    // frames kept arriving all along. Side-effect free, unlike take().
    noteFrames(
        m_syncGroup ? m_syncGroup->newestGeneration()
                    : m_ring.latestFrameId.load(std::memory_order_acquire));

    // Until frames arrive and their period is known, the open itself is under
    // test, and a GMSL sensor takes seconds to come up; after that, a few frame
    // periods -- which on a sensor still at its 1.5 fps boot rate is seconds too.
    const bool characterised
        = !m_awaitingFirstFrame && m_frameInterval.count() > 0;
    const auto limit
        = characterised
              ? std::max<clock::duration>(m_stallAfter, 6 * m_frameInterval)
              : clock::duration{m_firstFrameAfter};
    if(now - m_lastProgress < limit || now < m_nextAttempt)
      return false;

    if(m_awaitingFirstFrame)
    {
      // The last reopen produced nothing either: the device is gone rather than
      // stalled, so back off instead of reopening it in a loop.
      m_failedReopens = std::min(m_failedReopens + 1, 5);
      m_nextAttempt = now + std::chrono::seconds{1 << m_failedReopens};
    }
    qWarning() << "DMA capture: no new frame for"
               << std::chrono::duration_cast<std::chrono::milliseconds>(
                      now - m_lastProgress)
                      .count()
               << "ms, reopening the device";
    beginReopen(renderer, true);
    return true;
  }

  void beginReopen(score::gfx::RenderList& renderer, bool initiator)
  {
    if(initiator && m_syncGroup)
      m_syncGroup->requestReopen();
    this->node.noteCaptureReopen();
    release(renderer);
    m_reopenCountdown = kReopenDelayFrames;
    m_awaitingFirstFrame = true;
  }

  /// Called with the producer's frame count once per update(). Render thread.
  void noteFrames(std::uint64_t count) noexcept
  {
    if(!m_haveFrameCount)
    {
      m_haveFrameCount = true;
      m_lastFrameCount = count;
      return;
    }
    if(count == m_lastFrameCount)
      return;

    const auto now = std::chrono::steady_clock::now();
    if(!m_awaitingFirstFrame)
    {
      // Per captured frame, not per render frame: after a slow render frame the
      // count has moved by several, and the gap divided by all of them is still
      // the device's period. A count that went backwards is a new producer.
      const auto frames = count > m_lastFrameCount ? count - m_lastFrameCount : 1u;
      const auto period = (now - m_lastProgress) / std::int64_t(frames);
      m_frameInterval = m_frameInterval.count() == 0
                            ? period
                            : (m_frameInterval * 7 + period) / 8;
    }
    m_lastFrameCount = count;
    m_lastProgress = now;
    m_awaitingFirstFrame = false;
    m_failedReopens = 0;
    m_nextAttempt = {};
  }

  /// The viewport this node's first output edge draws into, or an invalid size
  /// when nothing is connected yet.
  QSize currentRenderSize(score::gfx::RenderList& renderer) const
  {
    const auto& edges = this->node.output[0]->edges;
    if(edges.empty())
      return {};
    return renderer.renderSize(edges.front());
  }

  /// Fits the frame to the viewport per the chosen mode, by scaling the quad --
  /// which is what `mat.scale` multiplies in the vertex shader.
  ///
  /// One material buffer serves every output edge, so the first edge's size
  /// drives it. The video path makes the same approximation; a node fanned out
  /// to two differently-sized outputs would need a buffer per edge, which is
  /// not worth it until something actually does that.
  void updateGeometryScale(score::gfx::RenderList& renderer)
  {
    const auto rs = currentRenderSize(renderer);
    m_lastRenderSize = rs;
    if(!rs.isValid() || m_metadata.width <= 0 || m_metadata.height <= 0)
      return;

    const auto sz = score::gfx::computeScaleForMeshSizing(
        m_adjust.scaleMode, QSizeF(rs),
        QSizeF(m_metadata.width, m_metadata.height));
    m_material.scale[0] = float(sz.width());
    m_material.scale[1] = float(sz.height());
  }

  /// Double-buffered strategies (the Vulkan zero-copy path) publish a fresh
  /// sampled texture per frame so the capture-thread write and the render-thread
  /// sample never touch the same VkImage. When the current texture changes,
  /// rebind every pass's SRB to it (updateResources only — no pipeline rebuild).
  /// No-op for single-texture strategies: their currentTexture() is constant, so
  /// cur == m_currentTex every frame.
  void rebindPlanes()
  {
    if(!m_gpu || m_gpu->samplers.empty())
      return;
    const auto planes
        = std::min(m_strategy->outputPlaneCount(), m_gpu->samplers.size());
    for(std::size_t pi = 0; pi < planes; ++pi)
    {
      auto* cur = m_strategy->currentPlane(pi);
      if(!cur || cur == m_gpu->samplers[pi].texture)
        continue;
      QRhiSampler* s = m_gpu->samplers[pi].sampler;
      for(auto& pass : m_p)
        if(pass.second.p.srb)
          score::gfx::replaceTexture(*pass.second.p.srb, s, cur);
      m_gpu->samplers[pi].texture = cur;
      if(pi == 0)
        m_currentTex = cur;
    }
  }

  void runRenderPass(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& cb,
      score::gfx::Edge& edge) override
  {
    score::gfx::quadRenderPass(renderer, m_meshBuffer, cb, edge, m_p);
  }
  void addOutputPass(
      score::gfx::RenderList& renderer, score::gfx::Edge& edge,
      QRhiResourceUpdateBatch& res) override
  {
    if(!m_gpu || m_gpu->samplers.empty() || !m_vertexS.isValid()
       || !m_fragmentS.isValid())
      return;

    auto rt = renderer.renderTargetForOutput(edge);
    if(rt.renderTarget)
    {
      auto pip = score::gfx::buildPipeline(
          renderer, renderer.defaultQuad(), m_vertexS, m_fragmentS, rt,
          m_processUBO, m_materialUBO, m_gpu->samplers);
      if(pip.pipeline)
        m_p.emplace_back(&edge, score::gfx::Pass{rt, pip, nullptr});
    }
  }

  void removeOutputPass(
      score::gfx::RenderList& renderer, score::gfx::Edge& edge) override
  {
    auto it = ossia::find_if(m_p, [&](const auto& p) { return p.first == &edge; });
    if(it != m_p.end())
    {
      it->second.release();
      m_p.erase(it);
    }
  }

  bool hasOutputPassForEdge(score::gfx::Edge& edge) const override
  {
    // Without this, Graph::createAllMissingPasses (re-run on every
    // document edit) can't tell this edge already has a pass and stacks
    // duplicates; removeOutputPass then drops only the first, leaving a
    // stale pass bound to a destroyed render target — the UAF class
    // addOutputPass/removeOutputPass exist to prevent.
    return ossia::find_if(m_p, [&](const auto& p) { return p.first == &edge; })
           != m_p.end();
  }

  void release(score::gfx::RenderList& r) override
  {
    // If the strategy owns the decoder's sampler texture (the Vulkan zero-copy
    // swap, recorded at init), detach it before either release() runs so the decoder
    // doesn't free a texture the strategy also frees. For every other strategy
    // outputTexture() IS the decoder's own texture — detaching would leak it,
    // since GPUVideoDecoder::release() is what deletes it.
    // Detach every plane the strategy swapped in, not just plane 0: a planar
    // import owns one texture per plane and would otherwise be double-freed.
    if(m_strategyOwnsTexture && m_gpu && !m_gpu->samplers.empty())
    {
      const auto planes = m_strategy
                              ? std::min(
                                    m_strategy->outputPlaneCount(),
                                    m_gpu->samplers.size())
                              : std::size_t(1);
      for(std::size_t pi = 0; pi < planes; ++pi)
        m_gpu->samplers[pi].texture = nullptr;
    }
    m_strategyOwnsTexture = false;
    if(m_strategy && m_renderHoldsTexture)
    {
      m_strategy->releaseAfterRender();
      m_renderHoldsTexture = false;
    }
    // Stop the vendor capture thread first (no more DMA in flight), then
    // release the strategy — which unpins its DMA buffers *through the card*
    // — and only afterwards destroy the backend that owns the card handle.
    // Resetting the backend before the strategy would close the card out from
    // under DMABufferUnlock (a use-after-free that only surfaces once a
    // real GPUDirect-RDMA capture strategy actually pinned buffers).
    if(m_backend)
      m_backend->stop();
    if(m_strategy)
    {
      m_strategy->release();
      m_strategy.reset();
    }
    if(m_backend)
      m_backend.reset();
    // The group is owned by the rig the backend held, which may have gone with
    // it. init() sets it again when the reopened backend joins a rig.
    m_syncGroup = nullptr;
    for(auto& p : m_p)
      p.second.release();
    m_p.clear();
    m_meshBuffer = {}; // Freed in RenderList
    delete m_processUBO;
    m_processUBO = nullptr;
    delete m_materialUBO;
    m_materialUBO = nullptr;
    if(m_gpu)
    {
      m_gpu->release(r);
      m_gpu.reset();
    }
  }

private:
  const DMACaptureInputNode& node;
  QRhi::Implementation m_backendKind{QRhi::Null};
  score::gfx::interop::GpuCapabilities m_caps{};

  /// Set when this stream belongs to a multi-sensor capture; then the group,
  /// not m_ring, decides which slot to bind. Null for a single-stream device,
  /// which stays on the unsynchronised path.
  score::gfx::interop::CaptureSyncGroup* m_syncGroup{};
  std::size_t m_syncMember{0};

  std::unique_ptr<DMACaptureBackend> m_backend;
  std::unique_ptr<score::gfx::interop::VideoCaptureStrategy> m_strategy;
  score::gfx::interop::VideoCaptureSlotRing m_ring;
  uint64_t m_lastIngestedFrameId{0};
  uint64_t m_lastFormatGen{0};
  bool m_renderHoldsTexture{false};
  /// True when the strategy swapped its own texture into the decoder sampler
  /// (the Vulkan zero-copy path); gates the detach in release() so decoder-owned
  /// textures are still freed by GPUVideoDecoder::release().
  bool m_strategyOwnsTexture{false};
  /// The texture currently bound in every pass's SRB. Tracked so a
  /// double-buffering strategy's per-frame texture change triggers exactly one
  /// SRB rebind; constant for single-texture strategies.
  QRhiTexture* m_currentTex{};

  std::unique_ptr<score::gfx::GPUVideoDecoder> m_gpu;
  QShader m_vertexS, m_fragmentS;
  score::gfx::PassMap m_p;
  score::gfx::MeshBuffers m_meshBuffer{};
  QRhiBuffer* m_processUBO{};
  QRhiBuffer* m_materialUBO{};
  score::gfx::CaptureMaterialUBO m_material;
  score::gfx::CaptureAdjust m_adjust;
  std::uint32_t m_adjustGeneration{0};
  QSize m_lastRenderSize;
  Video::VideoMetadata m_metadata;

  // Stall recovery, see handleStall(). SCORE_DMACAPTURE_STALL_MS unset or 0
  // leaves it off, and the node behaves exactly as before.
  const std::chrono::milliseconds m_stallAfter{
      qEnvironmentVariableIntValue("SCORE_DMACAPTURE_STALL_MS")};
  const std::chrono::milliseconds m_firstFrameAfter{[] {
    bool ok{};
    const int v = qEnvironmentVariableIntValue("SCORE_DMACAPTURE_STALL_FIRST_MS", &ok);
    return ok && v > 0 ? v : 8000;
  }()};
  /// Frames between a member releasing and reopening: long enough for every
  /// member of the rig to have released.
  static constexpr int kReopenDelayFrames = 2;
  int m_reopenCountdown{-1};
  bool m_haveFrameCount{false};
  bool m_awaitingFirstFrame{true};
  int m_failedReopens{0};
  std::uint64_t m_lastFrameCount{0};
  std::uint64_t m_seenReopenEpoch{0};
  std::chrono::steady_clock::time_point m_lastProgress{};
  std::chrono::steady_clock::time_point m_nextAttempt{};
  std::chrono::steady_clock::duration m_frameInterval{};
};

DMACaptureInputNode::DMACaptureInputNode()
{
  output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}});
}

DMACaptureInputNode::~DMACaptureInputNode() = default;

NodeRenderer*
DMACaptureInputNode::createRenderer(RenderList& r) const noexcept
{
  return new Renderer{*this};
}

} // namespace score::gfx
