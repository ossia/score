#pragma once
#include <Gfx/Graph/Node.hpp>

#include <array>

namespace score::gfx
{
/**
 * @brief NVIDIA DLSS Ray Reconstruction on the picture of a path tracer.
 *
 * Inputs, each the texture of the node upstream as it is (no copy), all of
 * one size, row 0 at the top. The output has the size the render list draws
 * at: inputs that are smaller (a tracer with `render_scale` under 1) are
 * enlarged to it.
 *  - colour: linear HDR radiance, one sample per pixel, not accumulated
 *  - diffuse albedo, specular albedo of the first surface
 *  - its normal (world space, xyz) and roughness (w)
 *  - motion vectors: where the point was a frame before minus where it is, in pixels
 *    (xy)
 *  - depth: what the engine's camera puts in a depth buffer (red): 1 near,
 *    0 far
 *  - specular hit distance (red), optional
 * and `camera`, a buffer: the `camera` block the tracer drew the frame with
 * (CameraUBOData), as "Extract buffer (by name)" gives it from the Scene
 * Preprocessor's geometry. Optional: without it NGX is not told the view and
 * the projection, and the specular hit distance, which is of no use without
 * them, is left out.
 *
 * Two controls follow the cables:
 *  - projection: what the picture is, with the values of the tracer's own
 *    `projection` input. The denoiser assumes a perspective camera: a dome
 *    master or an equirectangular picture is not denoised (rr::reconstructible).
 *  - reset: a value received here voids what the denoiser accumulated, for a
 *    camera cut or a scene swap. It is also void when the tracer's FRAMEINDEX
 *    goes back (rr::frameSequenceBroken) and when an input is replaced.
 *
 * The tracer's outputs of the same names (`reconstruction`,
 * path_tracer_openpbr.rt).
 *
 * The camera ray of every pixel of a frame goes through the pixel's centre
 * plus frameJitter(FRAMEINDEX), FRAMEINDEX being the one of the node cabled
 * to the colour input: the tracer applies the same function
 * (score_rt_frame_jitter, score_rt_common.glsl).
 *
 * The denoiser enlarges by at most three each way: smaller inputs come out at
 * three times their size and the copy to what follows scales the rest
 * (rr::reconstructionSizes).
 *
 * Without the NGX SDK at build time, on a device that cannot run it, for a
 * picture that is not a perspective one, or while an input is missing, the
 * output is the colour input, and the reason is logged once.
 */
struct RayReconstructionNode : NodeModel
{
  /// The cabled inputs, in port order; the two controls come after them.
  static constexpr std::array<const char*, 8> inputNames{
      "color", "diffuse_albedo", "specular_albedo",       "normal_roughness",
      "motion_vectors", "depth", "specular_hit_distance", "camera"};
  enum Input
  {
    Color,
    DiffuseAlbedo,
    SpecularAlbedo,
    NormalRoughness,
    Motion,
    Depth,
    SpecularHitDistance,
    TextureCount,
    Camera = TextureCount,
    ProjectionControl,
    ResetControl,
    InputCount
  };

  RayReconstructionNode();
  ~RayReconstructionNode() override;

  score::gfx::NodeRenderer* createRenderer(RenderList& r) const noexcept override;

  using NodeModel::process;
  void process(int32_t port, const ossia::value& v) override;

  /// The `projection` control (rr::Projection).
  int32_t projection{0};
  /// How many times the `reset` control fired.
  uint32_t resetRequests{0};

  /// The sub-pixel offset of the camera rays of frame @p frameIndex, in
  /// pixels, each in [-0.5, 0.5): the Halton points of bases 2 and 3, 128
  /// of them in turn.
  static std::array<float, 2> frameJitter(int32_t frameIndex) noexcept;
};
}
