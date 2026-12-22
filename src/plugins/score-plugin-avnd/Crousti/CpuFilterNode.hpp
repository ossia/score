#pragma once

#if SCORE_PLUGIN_GFX
#include <Crousti/GfxNode.hpp>

#include <ossia/detail/type_if.hpp>

#include <halp/texture.hpp>

namespace oscr
{

template <typename Node_T>
  requires(
    (avnd::texture_output_introspection<Node_T>::size + avnd::buffer_output_introspection<Node_T>::size + avnd::geometry_output_introspection<Node_T>::size + scene_output_introspection<Node_T>::size + avnd::gpu_render_target_output_port_output_introspection<Node_T>::size) >= 1
  )
struct GfxRenderer<Node_T> final
    : score::gfx::GenericNodeRenderer
    , GpuRendererFiles<Node_T>
{
  std::shared_ptr<Node_T> state;
  GpuMessageState m_last_message{};
  // RenderList::frame id of the last frame on which we ran the expensive
  // once-per-frame body of runInitialPasses (input readbacks, operator()(),
  // output uploads). runInitialPasses is invoked once PER OUTGOING EDGE, so
  // without this guard that whole body would re-run for every downstream edge,
  // every frame. -1 = never run yet.
  int64_t m_last_frame{-1};

  AVND_NO_UNIQUE_ADDRESS texture_inputs_storage<Node_T> texture_ins;
  AVND_NO_UNIQUE_ADDRESS texture_outputs_storage<Node_T> texture_outs;

  AVND_NO_UNIQUE_ADDRESS buffer_inputs_storage<Node_T> buffer_ins;
  AVND_NO_UNIQUE_ADDRESS buffer_outputs_storage<Node_T> buffer_outs;

  AVND_NO_UNIQUE_ADDRESS geometry_inputs_storage<Node_T> geometry_ins;
  AVND_NO_UNIQUE_ADDRESS geometry_outputs_storage<Node_T> geometry_outs;
  AVND_NO_UNIQUE_ADDRESS scene_inputs_storage<Node_T> scene_ins;
  AVND_NO_UNIQUE_ADDRESS scene_outputs_storage<Node_T> scene_outs;

  const GfxNode<Node_T>& node() const noexcept
  {
    return static_cast<const GfxNode<Node_T>&>(score::gfx::NodeRenderer::node);
  }

  GfxRenderer(const GfxNode<Node_T>& p)
      : score::gfx::GenericNodeRenderer{p}
      , state{p.rendererState()}
  {
    m_last_message = p.initialMessageState();
  }

  using score::gfx::NodeRenderer::process;
  void process(int32_t port, const ossia::transform3d& v) override
  {
    if constexpr(avnd::geometry_input_introspection<Node_T>::size > 0)
      geometry_ins.setTransform(port, v, *state);
    score::gfx::GenericNodeRenderer::process(port, v);
  }

  score::gfx::TextureRenderTarget
  renderTargetForInput(const score::gfx::Port& p) override
  {
    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
    {
      // Only texture-RT inputs live in m_rts. Geometry / buffer / scene
      // inputs on the same node (e.g. PBRMesh: 4 gpu_texture_inputs + a
      // dynamic_gpu_geometry mesh in) land here through the generic
      // renderTargetForOutput path -- return empty so the upstream's
      // addOutputPass skips creating a graphics render pass for them.
      auto it = texture_ins.m_rts.find(&p);
      if(it == texture_ins.m_rts.end())
        return {};
      return it->second;
    }
    return {};
  }

  score::gfx::BufferView bufferForOutput(const score::gfx::Port& output) override
  {
    if constexpr(avnd::buffer_output_introspection<Node_T>::size > 0)
    {
      for(auto& [p, b] : buffer_outs.m_buffers)
        if(p == &output)
          return b;
    }
    return {};
  }

  // For non-2D gpu_texture_input fields (cubemap / array / 3D) the port is
  // flagged GrabsFromSource, so Graph::updateSinkSampler calls here with the
  // upstream's QRhiTexture; write it into the matching halp field. Classic 2D
  // inputs ignore this path -- texture_inputs_storage resolves their handle.
  //
  // depthTex is passed when the port opts in via halp_meta(samplable_depth,
  // true), and is stored on texture.depth_handle.
  void updateInputTexture(
      const score::gfx::Port& input, QRhiTexture* tex,
      QRhiTexture* depthTex = nullptr) override
  {
    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
    {
      const auto& inputs = this->node().input;
      int port_idx = -1;
      for(int i = 0, n = (int)inputs.size(); i < n; ++i)
      {
        if(inputs[i] == &input)
        {
          port_idx = i;
          break;
        }
      }
      if(port_idx < 0)
        return;

      avnd::texture_input_introspection<Node_T>::for_all_n2(
          avnd::get_inputs<Node_T>(*state),
          [&]<typename F, std::size_t K, std::size_t N>(
              F& t, avnd::predicate_index<K>, avnd::field_index<N>) {
        if constexpr(avnd::gpu_texture_port<F>
                     && halp::texture_kind_of<F>() != halp::texture_kind::texture_2d)
        {
          if((int)N == port_idx)
          {
            t.texture.handle = tex;
            if(tex)
            {
              const auto sz = tex->pixelSize();
              t.texture.width = sz.width();
              t.texture.height = sz.height();
            }
            else
            {
              t.texture.width = 0;
              t.texture.height = 0;
            }
            t.texture.kind = halp::texture_kind_of<F>();
            if constexpr(halp::samplable_depth_of<F>())
            {
              t.texture.depth_handle = depthTex;
              if(depthTex)
                t.texture.depth_format
                    = qrhiToHalpDepthFormat(depthTex->format());
            }
          }
        }
      });
    }
  }

  // An unwired cube / array / 3D inlet is a null handle, not a placeholder.
  void clearInputTexture(
      score::gfx::RenderList&, const score::gfx::Port& input) override
  {
    updateInputTexture(input, nullptr, nullptr);
  }

  QRhiTexture* textureForOutput(const score::gfx::Port& output) override
  {
    if constexpr(avnd::texture_output_introspection<Node_T>::size > 0)
    {
      // Find which output port index this is
      const auto& outputs = this->node().output;
      int port_idx = -1;
      for(int i = 0, n = outputs.size(); i < n; i++)
      {
        if(outputs[i] == &output)
        {
          port_idx = i;
          break;
        }
      }
      if(port_idx < 0)
        return nullptr;

      // Walk the texture outputs; for_all_n2 gives us both the
      // predicate index and the struct field index (== port index)
      QRhiTexture* result = nullptr;
      // A CPU outlet publishes the texture its image is uploaded to, held by
      // its sampler (m_samplers[PredIdx], see texture_outputs_storage), once
      // that texture has the image's size: before the first upload it is the
      // render list's empty texture.
      avnd::cpu_texture_output_introspection<Node_T>::for_all_n2(
          avnd::get_outputs<Node_T>(*state),
          [&]<std::size_t PredIdx, std::size_t FieldIdx>(
              auto& field, avnd::predicate_index<PredIdx>,
              avnd::field_index<FieldIdx>) {
        if(static_cast<int>(FieldIdx) != port_idx || PredIdx >= this->m_samplers.size())
          return;
        auto* tex = this->m_samplers[PredIdx].texture;
        const QSize sz{field.texture.width, field.texture.height};
        if(tex && !sz.isEmpty() && tex->pixelSize() == sz)
          result = tex;
      });
      avnd::gpu_texture_output_introspection<Node_T>::for_all_n2(
          avnd::get_outputs<Node_T>(*state),
          [&]<std::size_t PredIdx, std::size_t FieldIdx>(
              auto& field, avnd::predicate_index<PredIdx>,
              avnd::field_index<FieldIdx>) {
        if(static_cast<int>(FieldIdx) == port_idx)
          result = static_cast<QRhiTexture*>(field.texture.handle);
      });

      return result;
    }
    return nullptr;
  }

  // Each texture outlet owns one sampler in m_samplers: the CPU outlets in field
  // order, then the GPU outlets from texture_outs.gpu_first. The pass drawing an
  // edge must bind the sampler of the outlet that edge leaves from:
  // generic_texgen_fs only samples binding 3.
  std::span<const score::gfx::Sampler>
  samplersForOutputEdge(const score::gfx::Edge& edge) const noexcept override
  {
    constexpr auto n_cpu = avnd::cpu_texture_output_introspection<Node_T>::size;
    constexpr auto n_gpu = avnd::gpu_texture_output_introspection<Node_T>::size;
    if constexpr(n_cpu + n_gpu > 1)
    {
      const auto& outputs = this->node().output;
      int port_idx = -1;
      for(int i = 0, n = outputs.size(); i < n; i++)
      {
        if(outputs[i] == edge.source)
        {
          port_idx = i;
          break;
        }
      }

      // Output ports are created one per output field (initGfxPorts), so the
      // port index is the field index.
      int sampler_idx = -1;
      avnd::cpu_texture_output_introspection<Node_T>::for_all_n2(
          avnd::get_outputs<Node_T>(*state),
          [&]<std::size_t PredIdx, std::size_t FieldIdx>(
              auto&, avnd::predicate_index<PredIdx>, avnd::field_index<FieldIdx>) {
        if(static_cast<int>(FieldIdx) == port_idx)
          sampler_idx = static_cast<int>(PredIdx);
      });
      if constexpr(n_gpu > 0)
      {
        if(sampler_idx < 0)
          avnd::gpu_texture_output_introspection<Node_T>::for_all_n2(
              avnd::get_outputs<Node_T>(*state),
              [&]<std::size_t PredIdx, std::size_t FieldIdx>(
                  auto&, avnd::predicate_index<PredIdx>, avnd::field_index<FieldIdx>) {
            if(static_cast<int>(FieldIdx) == port_idx)
              sampler_idx = static_cast<int>(texture_outs.gpu_first + PredIdx);
          });
      }

      if(sampler_idx >= 0 && sampler_idx < std::ssize(this->m_samplers))
        return std::span<const score::gfx::Sampler>{&this->m_samplers[sampler_idx], 1};
    }
    return this->m_samplers;
  }

  // All of the setup lives in initState(), not init(). The incremental
  // edge-rewire path (Graph::createPassForEdgeIfMissing) only calls
  // initState() on newly-created renderers.
  void initState(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    if(m_initialized)
      return;

    auto& parent = node();

    // Optional renderlist backchannel for CPU halp nodes that need to
    // reach their hosting RenderList's GpuResourceRegistry / AssetTable
    // (e.g. Camera / Light / PBRMesh / MaterialOverride allocating arena
    // slots). Populated by SFINAE so nodes that don't declare the member
    // pay nothing. Lifetime: valid from initState until releaseState
    // clears it back to nullptr.
    if constexpr(requires { state->renderlist = &renderer; })
      state->renderlist = &renderer;

    // Ordering invariant: init -> processControlIn -> operator()().
    //
    // For a node without prepare(), processControlIn is not called here, so
    // state->init() runs before any control-update callback can fire rebuild().
    // Every scene producer -- Camera, CameraArray, Light, Transform3D, SceneGroup
    // -- relies on this: they populate their m_*_ref arena handles in init() and
    // rebuild() reads those handles unconditionally. Both call-graph roots enforce
    // it too: Graph.cpp calls initState() before seedInitialOutputs(), and
    // RenderList.cpp inits every renderer before the first render frame.
    //
    // Adding prepare() to a scene producer makes processControlIn reachable before
    // state->init(), so re-audit that producer's rebuild() ref reads first.
    if constexpr(requires { state->prepare(); })
    {
      parent.processControlIn(
          *this, *state, m_last_message, parent.last_message, parent.m_ctx);
      state->prepare();
    }

    // Init input render targets
    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
      texture_ins.init(*this, renderer);

    if constexpr(avnd::texture_output_introspection<Node_T>::size > 0)
      texture_outs.init(*this, renderer, res);

    if constexpr(avnd::buffer_output_introspection<Node_T>::size > 0)
      buffer_outs.init(renderer, *state, parent);

    if_possible(state->init(renderer, res));

    m_initialized = true;
  }

  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    initState(renderer, res);
  }

  // Called by Graph::reconcileAllRenderLists right after this renderer is
  // spawned, in particular when a scene-producing node is live-inserted into a
  // running graph. Runs the node's operator()() once and pushes the result into
  // every downstream sink's per-port scene cache immediately, rather than waiting
  // for the next render frame's upstream-input scan to find the new edge.
  void seedInitialOutputs(score::gfx::RenderList& renderer) override
  {
    if constexpr(
        scene_output_introspection<Node_T>::size > 0
        || avnd::geometry_output_introspection<Node_T>::size > 0)
    {
      auto& parent = node();
      // Apply any control values that arrived before we were created.
      // processControlIn is normally called from update() but the render
      // loop won't run update() until the first frame after reconcile --
      // the inserted Camera's slider defaults would leak through for one
      // frame otherwise.
      parent.processControlIn(
          *this, *state, m_last_message, parent.last_message, parent.m_ctx);

      parent.drainWorker(renderer.dateFromStepClock);
      if constexpr(requires { state->drives_node = true; })
        state->drives_node = GpuControlOuts::drivesControlOuts(renderer, parent);
      if_possible((*state)());
      geometry_outs.objectRan();
      parent.consumeControlIn(*state, m_last_message);

      // Push to every existing output edge on scene and geometry ports. The upload
      // helpers use edge.sink to find the downstream renderer and call its
      // NodeRenderer::process(port, scene_spec, source), seeding the same
      // m_portScenes slot the next runInitialPasses would have filled.
      //
      // Both port kinds stamp score::gfx::Types::Geometry, since
      // Process::GeometryInlet carries either by design, so the runtime port type can
      // never be Types::Scene and the branch is on compile-time introspection
      // instead. Each helper is a no-op for nodes without that output kind.
      const auto& outs = parent.output;
      for(std::size_t i = 0; i < outs.size(); ++i)
      {
        auto* port = outs[i];
        if(!port || port->edges.empty())
          continue;
        for(auto* edge : port->edges)
        {
          if(!edge->sink->node->renderedNodes.contains(&renderer))
            continue;
          if constexpr(scene_output_introspection<Node_T>::size > 0)
            scene_outs.upload(renderer, *this->state, *edge);
          if constexpr(avnd::geometry_output_introspection<Node_T>::size > 0)
            geometry_outs.upload(renderer, *this->state, *edge);
        }
      }
    }
  }

  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge* e) override
  {
    auto& parent = node();
    parent.processControlIn(
        *this, *state, m_last_message, parent.last_message, parent.m_ctx);

    bool updated = false;
    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
    {
      updated |= texture_ins.update(*this, renderer, res);
    }

    if constexpr(avnd::texture_output_introspection<Node_T>::size > 0)
    {
      this->defaultUBOUpdate(renderer, res);
    }

    if_possible(state->update(renderer, res, e));

    if(updated)
    {
      // We must notify the graph that the previous nodes have to be recomputed
    }
  }

  void releaseState(score::gfx::RenderList& r) override
  {
    if(!m_initialized)
      return;

    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
      texture_ins.release();

    if constexpr(avnd::texture_output_introspection<Node_T>::size > 0)
      texture_outs.release(*this, r);

    if constexpr(avnd::buffer_output_introspection<Node_T>::size > 0)
      buffer_outs.release(r);

    if constexpr(avnd::geometry_input_introspection<Node_T>::size > 0)
      geometry_ins.release(r);

    if constexpr(scene_input_introspection<Node_T>::size > 0)
      scene_ins.release(r);

    // Symmetric with the other *_outs.release calls above. No-ops today
    // (scene_outputs_storage / geometry_outputs_storage own no QRhi
    // resources -- scene_spec is value-semantics + a shared_ptr; geometry
    // wraps non-owning pointers + transform values). Wired so future
    // RHI handles on the storages release cleanly.
    if constexpr(avnd::geometry_output_introspection<Node_T>::size > 0)
      geometry_outs.release(r);
    if constexpr(scene_output_introspection<Node_T>::size > 0)
      scene_outs.release(r);

    if constexpr(avnd::texture_input_introspection<Node_T>::size > 0 || avnd::texture_output_introspection<Node_T>::size > 0)
    {
      this->defaultRelease(r);
    }

    if_possible(state->release(r));

    // Clear the optional renderlist backchannel. Paired with the init
    // assignment; same SFINAE guard so nodes without the member are
    // unaffected.
    if constexpr(requires { state->renderlist = nullptr; })
      state->renderlist = nullptr;

    m_initialized = false;
  }

  void release(score::gfx::RenderList& r) override
  {
    releaseState(r);
  }

  void inputAboutToFinish(
      score::gfx::RenderList& renderer, const score::gfx::Port& p,
      QRhiResourceUpdateBatch*& res) override
  {
    if constexpr(
        avnd::texture_input_introspection<Node_T>::size > 0
        || avnd::buffer_input_introspection<Node_T>::size > 0
        || avnd::geometry_input_introspection<Node_T>::size > 0)
    {
      // The render list may hand a batch it has not given back yet (an input
      // kept from the last frame): take another only without one. One
      // overwritten here was lost, one per frame, until the 64 ran out.
      if(!res)
        res = renderer.state.rhi->nextResourceUpdateBatch();

      if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
        texture_ins.inputAboutToFinish(*this, renderer, p, res);
      if constexpr(avnd::buffer_input_introspection<Node_T>::size > 0)
        buffer_ins.inputAboutToFinish(renderer, res, *state, this->node());
      if constexpr(avnd::geometry_input_introspection<Node_T>::size > 0)
        geometry_ins.inputAboutToFinish(
            renderer, res, this->geometry, *state, this->node());
    }

    if_possible(state->inputAboutToFinish(renderer, p, res));
  }

  //! Whether the last frame waited for the GPU before reading its inputs.
  bool m_waitedForReadback{};

  bool readbackNeedsFinish(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
      QRhiResourceUpdateBatch*& res, score::gfx::Edge& edge)
  {
    if constexpr(
        avnd::buffer_input_introspection<Node_T>::size == 0
        && avnd::geometry_input_introspection<Node_T>::size == 0
        && !requires {
             state->inputAboutToFinish(
                 renderer, std::declval<const score::gfx::Port&>(), res);
           } && !requires { state->runInitialPasses(renderer, commands, res, edge); })
      return texture_ins.takeReadbackQueued();
    else
      return true;
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
      QRhiResourceUpdateBatch*& res, score::gfx::Edge& edge) override
  {
    auto& parent = node();
    auto& rhi = *renderer.state.rhi;

    // runInitialPasses runs once per outgoing edge per frame, but the expensive
    // work below -- the rhi.finish() sync point, input readbacks, operator()() and
    // the output uploads -- only needs to run once: its result lives in
    // *this->state and the storages, identical for every edge. Deduped on
    // RenderList::frame, bumped once at the end of each RenderList::render().
    //
    // Not a transport-date gate: operator()() still re-runs every frame, so live
    // parameter edits take effect while the transport is paused. The per-edge
    // geometry and scene uploads run for every edge, below the guard.
    const bool firstEdgeThisFrame = (renderer.frame != m_last_frame);
    if(firstEdgeThisFrame)
    {
      m_last_frame = renderer.frame;

      // Only what is read back to the CPU waits for the previous frame:
      // GPU textures and buffers are bound as they are. A geometry input may
      // carry GPU buffers its CPU mesh is read back from.
      if constexpr(
          avnd::cpu_texture_input_introspection<Node_T>::size > 0
          || avnd::cpu_buffer_input_introspection<Node_T>::size > 0
          || avnd::geometry_input_introspection<Node_T>::size > 0)
      {
        // FIXME: buffer and geometry inputs always sync, even when not needed on the CPU
        m_waitedForReadback = readbackNeedsFinish(renderer, commands, res, edge);
        if(m_waitedForReadback)
          rhi.finish();
      }

      if constexpr(avnd::texture_input_introspection<Node_T>::size > 0)
        texture_ins.runInitialPasses(*this, renderer);
      if constexpr(avnd::buffer_input_introspection<Node_T>::size > 0)
        buffer_ins.readInputBuffers(renderer, parent, *state);
      if constexpr(avnd::geometry_input_introspection<Node_T>::size > 0)
        geometry_ins.readInputGeometries(renderer, this->geometry, parent, *state);
      if constexpr(scene_input_introspection<Node_T>::size > 0)
        scene_ins.readInputScenes(*this, *state);

      buffer_outs.prepareUpload(*res);

      // The object is shared by every renderer of this node: the upload
      // callbacks it holds point at whichever renderer bound them last, so
      // make them ours before it runs for us.
      if constexpr(CpuOnlyBufferNode<Node_T>)
        buffer_outs.bindUploads(*state);

      // Run the processor
      parent.drainWorker(renderer.dateFromStepClock);
      if constexpr(requires { state->drives_node = true; })
        state->drives_node = GpuControlOuts::drivesControlOuts(renderer, parent);
      if_possible(state->runInitialPasses(renderer, commands, res, edge));
      if_possible((*state)());
      geometry_outs.objectRan();
      parent.consumeControlIn(*state, m_last_message);

      if constexpr(avnd::buffer_output_introspection<Node_T>::size > 0)
        buffer_outs.upload(renderer, *state, *res);

      // Upload output textures
      if constexpr(avnd::texture_output_introspection<Node_T>::size > 0)
      {
        texture_outs.runInitialPasses(*this, renderer, res);

        commands.resourceUpdate(res);
        res = renderer.state.rhi->nextResourceUpdateBatch();
      }

      // Copy the data to the model node
      parent.processControlOut(*this->state, renderer, parent);
    }

    // Per-edge uploads: these target the specific downstream sink
    // (edge.sink) and must run for every outgoing edge, even on edges
    // after the first this frame. The producer's output is already
    // populated in *this->state by the once-per-frame body above.

    // Copy the geometry
    if constexpr(avnd::geometry_output_introspection<Node_T>::size > 0)
      geometry_outs.upload(renderer, *this->state, edge);

    // Copy the scene (travels on the same Gfx::GeometryOutlet as geometry,
    // published via NodeRenderer::process(scene_spec)).
    if constexpr(scene_output_introspection<Node_T>::size > 0)
      scene_outs.upload(renderer, *this->state, edge);
  }

  // Customization point for halp nodes producing their output through their own
  // GPU pipeline (post-process effects, custom rasterizers).
  //
  // The default GenericNodeRenderer::runRenderPass blits the upstream input into
  // the consumer's per-edge RT with a pre-built fullscreen quad sampling
  // m_samplers[0]. That is right for a halp filter whose output is a CPU-uploaded
  // copy of its input, and wrong for a node that did real work in
  // runInitialPasses: the blit would overwrite the result.
  //
  // When the halp class declares its own runRenderPass, hand off to it. It runs
  // inside the consumer's beginPass/endPass cycle and must only record draw
  // commands against the currently bound render target.
  void runRenderPass(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
      score::gfx::Edge& edge) override
  {
    if constexpr(requires { state->runRenderPass(renderer, commands, edge); })
      state->runRenderPass(renderer, commands, edge);
    else
      score::gfx::GenericNodeRenderer::runRenderPass(renderer, commands, edge);
  }
};

template <typename Node_T>
  requires(
    (avnd::texture_output_introspection<Node_T>::size + avnd::buffer_output_introspection<Node_T>::size + avnd::geometry_output_introspection<Node_T>::size + scene_output_introspection<Node_T>::size + avnd::gpu_render_target_output_port_output_introspection<Node_T>::size) >= 1
  )
struct GfxNode<Node_T> final
    : CustomGfxNodeBase
    , GpuWorker
    , GpuControlIns
    , GpuControlOuts
    , GpuNodeElements<Node_T>
{
  // Renderers are rebuilt during document teardown, after the model is gone.
  QPointer<oscr::ProcessModel<Node_T>> processModel;
  GfxNode(
      oscr::ProcessModel<Node_T>& element,
      std::weak_ptr<Execution::ExecutionCommandQueue> q, Gfx::exec_controls ctls,
      int64_t id, const score::DocumentContext& ctx)
      : CustomGfxNodeBase{ctx}
      , GpuControlOuts{std::move(q), std::move(ctls)}
      , processModel{&element}
  {
    this->instance = id;

    initGfxPorts<Node_T>(this, this->input, this->output);
  }

  //! The object instance a renderer of this node has to use.
  //!
  //! A node that touches the RHI keeps state that belongs to one RenderList,
  //! so it gets one object per renderer. A CPU-only buffer producer
  //! (oscr::CpuOnlyBufferNode) has no renderer-side state and a CPU identity
  //! that must not be duplicated: it gets a single instance, owned by the
  //! node and shared by every renderer of it.
  std::shared_ptr<Node_T> rendererState() const noexcept
  {
    if constexpr(CpuOnlyBufferNode<Node_T>)
    {
      auto& shared = m_shared.value;
      if(!shared)
      {
        shared = std::make_shared<Node_T>();
        prepareNewState<Node_T>(shared, *this);
      }
      return shared;
    }
    else
    {
      auto state = std::make_shared<Node_T>();
      prepareNewState<Node_T>(state, *this);
      return state;
    }
  }

  [[no_unique_address]] mutable ossia::
      type_if<std::shared_ptr<Node_T>, CpuOnlyBufferNode<Node_T>> m_shared;

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList& r) const noexcept override
  {
    return new GfxRenderer<Node_T>{*this};
  }
};
}
#endif
