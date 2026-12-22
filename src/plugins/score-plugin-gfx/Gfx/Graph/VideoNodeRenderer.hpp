#pragma once
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/VideoNode.hpp>
#include <Gfx/Graph/decoders/GPUVideoDecoder.hpp>
#include <Video/GpuFormats.hpp>
#include <Video/VideoInterface.hpp>

namespace score::gfx
{
class GPUVideoDecoder;

//! How a frame's samples are encoded, as libav describes it.
struct FrameColor
{
  AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
  AVColorSpace space = AVCOL_SPC_UNSPECIFIED;
  AVColorTransferCharacteristic trc = AVCOL_TRC_UNSPECIFIED;
  AVColorPrimaries primaries = AVCOL_PRI_UNSPECIFIED;

  static FrameColor of(const AVFrame& f) noexcept
  {
    return {f.color_range, f.colorspace, f.color_trc, f.color_primaries};
  }
};

//! The colour range frames of @p fmt are decoded with: what the source
//! declares, else the frame's own range, else full range for the YUVJ formats.
inline AVColorRange effectiveColorRange(
    AVPixelFormat fmt, AVColorRange declared, AVColorRange frame) noexcept
{
  if(declared != AVCOL_RANGE_UNSPECIFIED)
    return declared;
  if(frame != AVCOL_RANGE_UNSPECIFIED)
    return frame;
  return Video::formatIsJpegRange(fmt) ? AVCOL_RANGE_JPEG : declared;
}

//! The YCbCr matrix, resolved like the range. JFIF is BT.601 at every size.
inline AVColorSpace effectiveColorSpace(
    AVPixelFormat fmt, AVColorSpace declared, AVColorSpace frame) noexcept
{
  if(declared != AVCOL_SPC_UNSPECIFIED)
    return declared;
  if(frame != AVCOL_SPC_UNSPECIFIED && frame != AVCOL_SPC_RESERVED)
    return frame;
  return Video::formatIsJpegRange(fmt) ? AVCOL_SPC_BT470BG : declared;
}

//! What a frame of @p fmt asks the GPU decoder for: the input's format @p src
//! with the node's output settings, and the colour description completed from
//! the frame where the input declares none.
inline Video::ImageFormat requestedVideoFormat(
    Video::ImageFormat src, AVPixelFormat fmt, const FrameColor& frame,
    Video::OutputFormat output, Video::Tonemap tonemap) noexcept
{
  src.color_range = effectiveColorRange(fmt, src.color_range, frame.range);
  src.color_space = effectiveColorSpace(fmt, src.color_space, frame.space);
  if(src.color_trc == AVCOL_TRC_UNSPECIFIED)
    src.color_trc = frame.trc;
  if(src.color_primaries == AVCOL_PRI_UNSPECIFIED)
    src.color_primaries = frame.primaries;
  src.output_format = output;
  src.tonemap = tonemap;
  return src;
}

//! The format a GPU decoder is built with, from @p built, for frames of @p fmt
//! sized @p w x @p h requesting @p src.
inline Video::ImageFormat builtVideoFormat(
    Video::ImageFormat built, const Video::ImageFormat& src, AVPixelFormat fmt, int w,
    int h) noexcept
{
  built.pixel_format = fmt;
  built.width = w;
  built.height = (src.interlacing == Video::Interlacing::Fields) ? h * 2 : h;
  built.output_format = src.output_format;
  built.tonemap = src.tonemap;
  built.color_space = src.color_space;
  built.color_range = src.color_range;
  built.color_trc = src.color_trc;
  built.color_primaries = src.color_primaries;
  built.interlacing = src.interlacing;
  return built;
}

/**
 * @brief Whether the GPU decoder has to be rebuilt for this frame.
 *
 * Free and inline rather than a member: a static member of this class is not
 * exported from the plugin, and this has to be callable from a test. A wrong
 * answer here is not a visible defect -- it is a rebuild on every frame, whose
 * only symptom is a frame rate that is quietly worse than it should be.
 *
 * @p built is what the current decoder was built for, @p src what the input
 * reports now, and @p w / @p h the incoming AVFrame's own size -- which for a
 * fielded source is HALF the picture height that @p src carries.
 */
inline bool videoDecoderNeedsRebuild(
    bool hasDecoder, const Video::ImageFormat& built, const Video::ImageFormat& src,
    AVPixelFormat fmt, int w, int h) noexcept
{
  if(!hasDecoder)
    return true;

  // A fielded source hands over half-height frames while describing the whole
  // picture, so the two heights are compared in the same units -- get this
  // wrong and every frame looks like a size change.
  const int pictureH = (src.interlacing == Video::Interlacing::Fields) ? h * 2 : h;

  return fmt != built.pixel_format || w != built.width || pictureH != built.height
         || src.output_format != built.output_format || src.tonemap != built.tonemap
         // A live input may revise its colour description while running -- a
         // sender that starts declaring HDR. The matrix is baked into the
         // shader, so that rebuilds.
         || src.color_space != built.color_space || src.color_range != built.color_range
         || src.color_trc != built.color_trc
         || src.color_primaries != built.color_primaries
         // Interlacing changes the texture geometry; the deinterlace MODE does
         // not -- it is a uniform, so switching weave to bob must not rebuild.
         || src.interlacing != built.interlacing;
}

/**
 * @brief The decoded frame, converted to RGBA into a texture of the renderer's
 * own.
 *
 * A video renderer otherwise only ever draws its conversion into its
 * consumers' render targets, which an input sampling the producer's texture
 * (STATIC, a capture: see ownTextureWanted) does not have. Sized like the
 * frame, RGBA8 for SDR output of 8-bit frames, float for the HDR and linear
 * outputs and for deeper samples.
 */
class VideoOwnTexture
{
public:
  //! Null until a frame was drawn into it: it holds undefined pixels before.
  QRhiTexture* texture() const noexcept
  {
    return m_renderedFrame >= 0 ? m_rt.texture : nullptr;
  }

  //! (Re)allocates the target and pipeline when `output` has such an input,
  //! frees them when it no longer has, and uploads `material`.
  void update(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const Port& output,
      const Video::ImageFormat& format, const VideoMaterialUBO& material,
      const QShader& vertex, const QShader& fragment, QRhiBuffer* processUBO,
      std::span<const Sampler> samplers);

  //! Draws the frame into the texture, once per frame.
  void render(
      RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& res,
      const MeshBuffers& mesh);

  //! The decoder's samplers were rebuilt.
  void releasePipeline();
  void release();

private:
  TextureRenderTarget m_rt;
  Pipeline m_pipeline;
  QRhiBuffer* m_material{};
  int64_t m_renderedFrame{-1};
};

class VideoNodeRenderer : public NodeRenderer
{
public:
  explicit VideoNodeRenderer(
      const VideoNodeBase& node, VideoFrameShare& frames) noexcept;
  ~VideoNodeRenderer();

  VideoNodeRenderer() = delete;
  VideoNodeRenderer(const VideoNodeRenderer&) = delete;
  VideoNodeRenderer(VideoNodeRenderer&&) = delete;
  VideoNodeRenderer& operator=(const VideoNodeRenderer&) = delete;
  VideoNodeRenderer& operator=(VideoNodeRenderer&&) = delete;

  TextureRenderTarget renderTargetForInput(const Port& input) override;

  void createGpuDecoder();
  void setupGpuDecoder(RenderList& r);
  void checkFormat(
      RenderList& r, AVPixelFormat fmt, int w, int h, const FrameColor& frameColor);

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) override;

  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;
  void runInitialPasses(
      RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge) override;
  QRhiTexture* textureForOutput(const Port& output) override;
  QRhiTexture* ownTextureForOutput(const Port& output) override;
  std::optional<int64_t> ownTextureFrame(const Port& output) const noexcept override;
  void release(RenderList& r) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& renderer) override;
  void addOutputPass(
      RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeOutputPass(RenderList& renderer, Edge& edge) override;
  bool hasOutputPassForEdge(Edge& edge) const override;

private:
  void createPipelines(RenderList& r);
  void displayFrame(AVFrame& frame, RenderList& renderer, QRhiResourceUpdateBatch& res);
  Video::VideoMetadata& decoder() const noexcept;

  const VideoNodeBase& node() const noexcept
  {
    return static_cast<const VideoNodeBase&>(NodeRenderer::node);
  }
  VideoFrameShare& reader;

  PassMap m_p;
  MeshBuffers m_meshBuffer{};
  QRhiBuffer* m_processUBO{};
  QRhiBuffer* m_materialUBO{};

  using Material = VideoMaterialUBO;

  std::unique_ptr<GPUVideoDecoder> m_gpu;
  std::pair<QShader, QShader> m_shaders;

  Video::ImageFormat m_frameFormat{};

  /// Parity of the most recent field: 0 for field 0 (the even lines), 1 for
  /// field 1. Meaningless unless the format says Fields.
  float m_fieldParity{};

  /// Whether the other half of the stacked texture holds this field's partner.
  /// False after a dropped field, and before the second field of a connection.
  bool m_fieldPartnerValid{};
  bool m_sawField{};
  score::gfx::ScaleMode m_currentScaleMode{};
  QSize m_scaleRenderSize{};

  std::shared_ptr<RefcountedFrame> m_currentFrame{};
  int64_t m_currentFrameIdx{-1};
  bool m_recomputeScale{};
  VideoOwnTexture m_ownTexture;
};

}
