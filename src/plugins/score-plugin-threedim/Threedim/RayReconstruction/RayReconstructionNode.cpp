#include "RayReconstructionNode.hpp"

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RawPipelineOutputBlit.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/network/value/value.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>

// (Defines SCORE_NGX_NODE when the build has the NGX SDK and a Vulkan QRhi
// that traces rays. Everything of NGX is in there.)
#include <Threedim/RayReconstruction/NgxRayReconstruction.hpp>
#include <Threedim/RayReconstruction/RayReconstructionSetup.hpp>

#if defined(SCORE_NGX_NODE)
#include <Gfx/Graph/rt/RtRenderList.hpp>

#include <cstring>
#include <memory>
#endif

namespace score::gfx
{
std::array<float, 2> RayReconstructionNode::frameJitter(int32_t frameIndex) noexcept
{
  return rr::frameJitter(frameIndex);
}

RayReconstructionNode::RayReconstructionNode()
{
  for(int i = 0; i < TextureCount; i++)
    input.push_back(new Port{this, {}, Types::Image, Flag::GrabsFromSource, {}});
  input.push_back(new Port{this, {}, Types::Buffer, Flag::UniformBuffer, {}});
  input.push_back(new Port{this, &projection, Types::Int, {}, {}});
  input.push_back(new Port{this, &resetRequests, Types::Int, {}, {}});
  output.push_back(new Port{this, {}, Types::Image, {}, {}});
  this->requiresDepth = false;
}

RayReconstructionNode::~RayReconstructionNode() = default;

void RayReconstructionNode::process(int32_t port, const ossia::value& v)
{
  if(!v.valid())
    return;
  switch(port)
  {
    case ProjectionControl:
      projection = ossia::convert<int>(v);
      break;
    case ResetControl:
      // A bang, or a value that is not zero.
      if(v.target<ossia::impulse>() || ossia::convert<bool>(v))
        resetRequests++;
      break;
    default:
      break;
  }
}

#if defined(SCORE_NGX_NODE)
static_assert(int(RayReconstructionNode::Color) == int(ngx::FrameInputs::Color));
static_assert(int(RayReconstructionNode::Depth) == int(ngx::FrameInputs::Depth));
static_assert(
    int(RayReconstructionNode::SpecularHitDistance)
    == int(ngx::FrameInputs::HitDistance));
#endif

struct RayReconstructionRenderer final : NodeRenderer
{
  const RayReconstructionNode& n;

  struct Pass
  {
    TextureRenderTarget renderTarget;
    Pipeline p;
  };
  ossia::small_vector<std::pair<Edge*, Pass>, 2> m_passes;
  RawPipelineOutputBlit m_blit;
  /// The texture the passes sample. The output is the denoised picture or the
  /// colour input, and either can be replaced from one frame to the next: the
  /// passes are made again when what they sample is no longer the output.
  QRhiTexture* m_blitSource{};
  /// A pass was asked for before this renderer had its quad.
  bool m_blitPending{};

  std::array<QRhiTexture*, RayReconstructionNode::TextureCount> m_in{};
  QRhiTexture* m_out{};
  int64_t m_evaluatedFrame{-1};
  bool m_reset{true};

  /// Why the colour input is passed on instead of a denoised picture. Each
  /// is logged once, until a picture has been denoised again.
  enum class Refusal : uint8_t
  {
    NoSdk,
    Device,
    Projection,
    Inputs,
    Ngx,
    Output,
    Commands,
    Create,
    Evaluate
  };
  uint32_t m_said{};

#if defined(SCORE_NGX_NODE)
  /// How long the sizes hold still before a denoiser is made for them.
  static constexpr qint64 settleMs = 150;

  ngx::Context* m_ngx{};
  ngx::Feature m_feature;
  /// The sizes asked for a frame ago, and those a denoiser could not be made
  /// for: it is not tried again for the same ones.
  rr::Sizes m_wanted;
  rr::Sizes m_failed;
  uint32_t m_resetSeen{};
  int32_t m_frameIndex{};
  bool m_hasFrameIndex{false};
  bool m_cameraShown{false};
  /// The node cabled to the colour input, and what it is as a ProcessNode.
  const Node* m_colorNode{};
  const ProcessNode* m_colorSource{};

  /// The view and projection matrices of the `camera` input, as last read
  /// (column-major, as CameraUBOData has them).
  struct CameraRead
  {
    QRhiReadbackResult result;
    float matrices[32]{};
    bool known{false};
    /// Reads QRhi has not answered yet: it holds the address of `result`
    /// until it has.
    int pending{0};
  };
  std::unique_ptr<CameraRead> m_camera{makeCameraRead()};

  static std::unique_ptr<CameraRead> makeCameraRead()
  {
    auto read = std::make_unique<CameraRead>();
    read->result.completed = [r = read.get()] {
      r->pending--;
      if(r->result.data.size() >= 128)
      {
        std::memcpy(r->matrices, r->result.data.constData(), 128);
        r->known = true;
      }
    };
    return read;
  }
#endif

  explicit RayReconstructionRenderer(const RayReconstructionNode& node)
      : NodeRenderer{node}
      , n{node}
  {
#if defined(SCORE_NGX_NODE)
    m_resetSeen = n.resetRequests;
#endif
  }

  /// Whether @p why is to be logged: it was not since the last denoised
  /// picture.
  bool firstTime(Refusal why) noexcept
  {
    const uint32_t bit = 1u << int(why);
    const bool first = !(m_said & bit);
    m_said |= bit;
    return first;
  }

  /// Nothing is denoised this frame: what follows gets the colour input.
  void passThrough(RenderList& renderer)
  {
    if(m_out)
      m_out->deleteLater();
    m_out = nullptr;
#if defined(SCORE_NGX_NODE)
    m_feature.retire(renderer.frame);
#endif
  }

  /// @p text is only called, and the message only built, the first time.
  template <typename F>
  void refuse(RenderList& renderer, Refusal why, F&& text)
  {
    if(firstTime(why))
      qWarning().noquote() << "[ray-reconstruction]" << text()
                           << "The colour input is passed on.";
    passThrough(renderer);
  }

  int inputIndex(const Port& p) const noexcept
  {
    for(int i = 0; i < (int)n.input.size(); i++)
      if(n.input[i] == &p)
        return i;
    return -1;
  }

  void
  updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture*) override
  {
    const int i = inputIndex(input);
    if(i < 0 || i >= (int)m_in.size() || m_in[i] == tex)
      return;
    m_in[i] = tex;
    m_reset = true;
  }

  /// What the nodes downstream read: the denoised picture, or the colour
  /// input while there is none.
  QRhiTexture* textureForOutput(const Port&) override
  {
    return m_out ? m_out : m_in[RayReconstructionNode::Color];
  }

  bool followsRenderSize() const noexcept override { return true; }

  // The render list sets a renderer up in one of two ways: init() when it
  // builds everything at once, initState() followed by addOutputPass() for
  // each cable when it adds this renderer to what exists already (a document
  // being loaded, a window that changes, an output that is resized, playback
  // that starts again). Both must end in the same state.
  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    initState(renderer, res);
    for(auto* out_port : n.output)
      for(auto* edge : out_port->edges)
        addOutputPass(renderer, *edge, res);
  }
  void release(RenderList& renderer) override { releaseState(renderer); }

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    m_blit.init(renderer, res);
    m_reset = true;
  }

  void update(RenderList&, QRhiResourceUpdateBatch&, Edge*) override { }

  bool initBlitPass(RenderList& renderer, Edge& edge, QRhiTexture& src)
  {
    auto rt = renderer.renderTargetForOutput(edge);
    if(!rt.renderTarget)
      return false;
    auto pip = m_blit.buildPipeline(renderer, edge, src, rt, {});
    if(!pip.pipeline)
      return false;
    m_passes.emplace_back(&edge, Pass{rt, pip});
    return true;
  }

  /// Every pass is made again, to sample @p src (none when there is nothing
  /// to show). Inside a frame: what the passes of the frame used is handed to
  /// QRhi's deferred release.
  void rebuildBlitPasses(RenderList& renderer, QRhiTexture* src)
  {
    for(auto& [edge, pass] : m_passes)
      pass.p.release();
    m_passes.clear();
    m_blit.retireSamplers();
    m_blitSource = src;
    m_blitPending = false;
    if(!src)
      return;
    for(auto* out_port : n.output)
      for(auto* edge : out_port->edges)
        initBlitPass(renderer, *edge, *src);
  }

  // The inputs are only known from the first frame on (the render list hands
  // them over in updateInputTexture while it draws), so there is often
  // nothing to sample yet when a pass is asked for: runInitialPasses makes
  // the passes as soon as there is.
  void addOutputPass(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch&) override
  {
    if(hasOutputPassForEdge(edge))
      return;
    if(!m_blit.mesh)
    {
      m_blitPending = true;
      return;
    }
    QRhiTexture* src = textureForOutput(*edge.source);
    if(src && (m_passes.empty() || src == m_blitSource))
      if(initBlitPass(renderer, edge, *src))
        m_blitSource = src;
  }

  void removeOutputPass(RenderList&, Edge& edge) override
  {
    auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
    if(it != m_passes.end())
    {
      it->second.p.release();
      m_passes.erase(it);
    }
    m_blit.removeEdge(edge);
  }

  bool hasOutputPassForEdge(Edge& edge) const override
  {
    return ossia::find_if(m_passes, [&](const auto& p) { return p.first == &edge; })
           != m_passes.end();
  }

  void addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch&) override
  {
    if(edge.sink->type != Types::Image)
      return;
    if(auto it = edge.source->node->renderedNodes.find(&renderer);
       it != edge.source->node->renderedNodes.end())
      if(auto* tex = it->second->textureForOutput(*edge.source))
        updateInputTexture(*edge.sink, tex, nullptr);
  }

  void removeInputEdge(RenderList& renderer, Edge& edge) override
  {
    NodeRenderer::removeInputEdge(renderer, edge);
    if(edge.sink->type == Types::Image)
      updateInputTexture(*edge.sink, nullptr, nullptr);
#if defined(SCORE_NGX_NODE)
    m_colorNode = nullptr;
    m_colorSource = nullptr;
#endif
  }

  void releaseState(RenderList& renderer) override
  {
    for(auto& [edge, pass] : m_passes)
      pass.p.release();
    m_passes.clear();
    m_blit.deleteSamplers();
    m_blit.meshbufs = {}; // Freed in RenderList
    m_blit.mesh = nullptr;
    m_blitSource = nullptr;
    m_blitPending = false;
#if defined(SCORE_NGX_NODE)
    // The denoiser goes with the render list's resources; NGX itself stays,
    // for as long as the QRhi does (ngx::Context).
    if(m_ngx)
      m_feature.releaseAll(*m_ngx, *renderer.state.rhi, renderer.frame);
    m_ngx = nullptr;
    m_failed = {};
    m_hasFrameIndex = false;
    m_colorNode = nullptr;
    m_colorSource = nullptr;
    // A read QRhi has not answered is answered once the GPU is idle. Should
    // one still be owed, QRhi keeps the address of its result: the result is
    // left to it rather than freed under it.
    if(m_camera->pending > 0)
      renderer.state.rhi->finish();
    if(m_camera->pending > 0)
    {
      (void)m_camera.release();
      m_camera = makeCameraRead();
    }
    m_camera->known = false;
#endif
    if(m_out)
      m_out->deleteLater();
    m_out = nullptr;
    // Nothing of this render list is kept for the next one: its textures are
    // gone.
    m_in = {};
    m_evaluatedFrame = -1;
  }

  void runInitialPasses(
      RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
      Edge& edge) override
  {
    if(m_evaluatedFrame == renderer.frame)
      return;
    m_evaluatedFrame = renderer.frame;
#if defined(SCORE_NGX_NODE)
    evaluate(renderer, cb, updateBatch);
#else
    if(firstTime(Refusal::NoSdk))
      qWarning().noquote() << "[ray-reconstruction] built without the NGX SDK."
                           << "The colour input is passed on.";
#endif

    QRhiTexture* src = textureForOutput(*edge.source);
    if((src != m_blitSource || m_blitPending) && m_blit.mesh)
      rebuildBlitPasses(renderer, src);
  }

#if defined(SCORE_NGX_NODE)
  /// The node cabled to the colour input, if it is one with a FRAMEINDEX.
  const ProcessNode* colorSource()
  {
    auto* port = n.input[RayReconstructionNode::Color];
    const Node* node
        = port->edges.empty() ? nullptr : port->edges.front()->source->node;
    if(node != m_colorNode)
    {
      m_colorNode = node;
      m_colorSource = dynamic_cast<const ProcessNode*>(node);
    }
    return m_colorSource;
  }

  void evaluate(
      RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch)
  {
    using In = RayReconstructionNode::Input;
    QRhi& rhi = *renderer.state.rhi;
    if(m_ngx)
      m_feature.releaseRetired(*m_ngx, renderer.frame);

    auto* rt = renderer.rayTracing();
    if(!rt || !rt->dev)
      return refuse(renderer, Refusal::Device, [] {
        return QStringLiteral("the device has no ray tracing.");
      });

    if(!rr::reconstructible(n.projection))
      return refuse(renderer, Refusal::Projection, [] {
        return QStringLiteral(
            "DLSS Ray Reconstruction works out where things were a frame ago "
            "from the matrices and the depth of a perspective camera: a dome "
            "master or an equirectangular picture is not denoised.");
      });

    // The six guides are required, of one size, in formats NGX reads.
    QSize size;
    for(int i = 0; i <= In::Depth; i++)
    {
      QRhiTexture* t = m_in[i];
      if(!t || ngx::vkFormat(t->format()) == VK_FORMAT_UNDEFINED
         || (i > 0 && t->pixelSize() != size))
        return refuse(renderer, Refusal::Inputs, [i] {
          return QStringLiteral("input '%1' is missing, of another size than the "
                                "colour, or of a format NGX does not read.")
              .arg(RayReconstructionNode::inputNames[i]);
        });
      size = t->pixelSize();
    }
    QRhiTexture* hit = m_in[In::SpecularHitDistance];
    if(hit
       && (hit->pixelSize() != size || ngx::vkFormat(hit->format()) == VK_FORMAT_UNDEFINED))
      hit = nullptr;

    if(!m_ngx)
      m_ngx = ngx::contextFor(rhi);
    if(!m_ngx)
      return refuse(renderer, Refusal::Ngx, [] {
        return QStringLiteral("NGX needs a Vulkan device.");
      });
    if(!m_ngx->available)
      return refuse(renderer, Refusal::Ngx, [this] { return m_ngx->refusal; });

    // The picture comes out at the size the render list draws at, or as near
    // to it as the denoiser gets.
    const QSize render = renderer.state.renderSize;
    const rr::Sizes sizes = rr::reconstructionSizes(
        {size.width(), size.height()}, {render.width(), render.height()});
    if(!sizes.valid())
      return refuse(renderer, Refusal::Inputs, [] {
        return QStringLiteral("the colour input or the output is empty.");
      });
    if(m_wanted.valid() && !(sizes == m_wanted))
      m_ngx->noteResize();
    m_wanted = sizes;

    // The output, and the denoiser, are for one pair of sizes.
    const bool fits = m_out && m_feature.created() && m_feature.sizes() == sizes;
    if(!fits)
    {
      if(m_failed.valid() && m_failed == sizes)
        return passThrough(renderer);
      if(!m_ngx->settled(settleMs))
        return passThrough(renderer);
    }

    // The camera the frame was drawn with. Its buffer is one the Scene
    // Preprocessor writes from the host: QRhi reads such a buffer back at
    // once, when the batch is handed over. (Another kind of buffer is read a
    // frame or two late; no other read is asked for meanwhile.)
    if(auto* port = n.input[In::Camera]; !port->edges.empty())
    {
      const BufferView view = renderer.bufferForInput(*port->edges.front());
      if(view.handle && view.byte_size >= 128 && m_camera->pending == 0)
      {
        if(!updateBatch)
          updateBatch = rhi.nextResourceUpdateBatch();
        if(updateBatch)
        {
          m_camera->pending++;
          updateBatch->readBackBuffer(
              view.handle, view.byte_offset, 128, &m_camera->result);
        }
      }
    }
    else
      m_camera->known = false;

    if(updateBatch)
    {
      cb.resourceUpdate(updateBatch);
      updateBatch = nullptr;
    }

    if(!fits)
    {
      passThrough(renderer);
      m_out = rhi.newTexture(
          QRhiTexture::RGBA16F, QSize{sizes.output.width, sizes.output.height}, 1,
          QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource);
      m_out->setName("RayReconstructionNode::output");
      if(!m_out->create())
      {
        delete m_out;
        m_out = nullptr;
        m_failed = sizes;
        return refuse(renderer, Refusal::Output, [] {
          return QStringLiteral("the output image could not be created.");
        });
      }
    }

    RtFrameCommands cmd = rtBeginNative(rhi, cb);
    if(!cmd)
      return refuse(renderer, Refusal::Commands, [] {
        return QStringLiteral("the frame has no native command buffer.");
      });

    if(!m_feature.created())
    {
      const NVSDK_NGX_Result r = m_feature.create(*m_ngx, rt->dev, cmd, sizes);
      if(NVSDK_NGX_FAILED(r))
      {
        rtEndNative(cb);
        m_failed = sizes;
        return refuse(renderer, Refusal::Create, [&] {
          return QStringLiteral("no denoiser could be created for %1 x %2 to %3 x %4: %5.")
              .arg(sizes.input.width)
              .arg(sizes.input.height)
              .arg(sizes.output.width)
              .arg(sizes.output.height)
              .arg(ngx::resultText(r));
        });
      }
      m_reset = true;
      if(sizes.limited)
        qWarning().noquote()
            << QStringLiteral(
                   "[ray-reconstruction] inputs of %1 x %2 for an output of %3 x %4: "
                   "DLSS enlarges by 1 to %5 each way, so it writes %6 x %7 and the "
                   "copy to what follows scales the rest.")
                   .arg(sizes.input.width)
                   .arg(sizes.input.height)
                   .arg(render.width())
                   .arg(render.height())
                   .arg(rr::maxUpscale)
                   .arg(sizes.output.width)
                   .arg(sizes.output.height);
    }

    // The frame index the tracer upstream drew this frame with.
    int32_t frameIndex = 0;
    if(const ProcessNode* src = colorSource())
      frameIndex = src->standardUBO.frameIndex;
    if(m_hasFrameIndex && rr::frameSequenceBroken(m_frameIndex, frameIndex))
      m_reset = true;
    m_frameIndex = frameIndex;
    m_hasFrameIndex = true;
    const auto jitter = rr::frameJitter(frameIndex);

    if(const uint32_t requests = n.resetRequests; requests != m_resetSeen)
    {
      m_resetSeen = requests;
      m_reset = true;
    }

    const bool camera = m_camera->known;
    if(camera)
    {
      // SCORE_NGX_DEBUG: what was read, once.
      static const bool debug = qEnvironmentVariableIsSet("SCORE_NGX_DEBUG");
      if(debug && !m_cameraShown)
      {
        m_cameraShown = true;
        const float* m = m_camera->matrices;
        qDebug() << "[ray-reconstruction] camera: view translation" << m[12] << m[13]
                 << m[14] << "projection diagonal" << m[16] << m[21] << m[26]
                 << "frame index" << frameIndex << "jitter" << jitter[0] << jitter[1];
      }
      rr::denoiserMatrices(
          m_camera->matrices, m_camera->matrices + 16, m_feature.worldToView,
          m_feature.viewToClip);
    }
    else
    {
      for(int i = 0; i < 16; i++)
        m_feature.worldToView[i] = m_feature.viewToClip[i] = (i % 5 == 0) ? 1.f : 0.f;
    }

    ngx::FrameInputs in;
    for(int i = 0; i <= In::Depth; i++)
      in.textures[i] = m_in[i];
    // The hit distance is turned into the motion of reflections with the
    // camera's matrices: without them it is left out.
    in.textures[ngx::FrameInputs::HitDistance] = camera ? hit : nullptr;
    in.textures[ngx::FrameInputs::Output] = m_out;
    // What NGX is given is the offset that brings the samples back to the
    // pixel centres.
    in.jitterX = -jitter[0];
    in.jitterY = -jitter[1];
    in.reset = m_reset;
    m_reset = false;

    const NVSDK_NGX_Result r = m_feature.evaluate(*m_ngx, rt->dev, cmd, in);
    rtEndNative(cb);
    if(NVSDK_NGX_FAILED(r))
    {
      m_failed = sizes;
      return refuse(renderer, Refusal::Evaluate, [r] {
        return QStringLiteral("evaluation failed: %1.").arg(ngx::resultText(r));
      });
    }
    m_said = 0;
  }
#endif

  void runRenderPass(RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge) override
  {
    auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
    if(it == m_passes.end() || !it->second.p.pipeline)
      return;
    auto& pass = it->second;
    cb.setGraphicsPipeline(pass.p.pipeline);
    cb.setShaderResources(pass.p.srb);
    const QSize sz = pass.renderTarget.texture ? pass.renderTarget.texture->pixelSize()
                                               : renderer.renderSize(&edge);
    cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));
    m_blit.draw(cb);
  }
};

score::gfx::NodeRenderer*
RayReconstructionNode::createRenderer(RenderList& r) const noexcept
{
  return new RayReconstructionRenderer{*this};
}
}
