#pragma once
#include <array>
#include <cstdint>

/**
 * What the Ray Reconstruction node decides without a GPU: the jitter of a
 * frame, the pair of sizes a feature is made for, the matrices in the layout
 * the denoiser reads, and when its history is void. Plain functions of their
 * arguments, shared by the node and its tests; nothing here names an SDK.
 */
namespace score::gfx::rr
{
constexpr float halton(uint32_t i, uint32_t base) noexcept
{
  float f = 1.f, r = 0.f;
  while(i > 0)
  {
    f /= float(base);
    r += f * float(i % base);
    i /= base;
  }
  return r;
}

/// The sub-pixel offset of the camera rays of frame @p frameIndex, in pixels,
/// each in [-0.5, 0.5): the Halton points of bases 2 and 3, 128 of them in
/// turn. score_rt_frame_jitter (score_rt_common.glsl) is the same function.
constexpr std::array<float, 2> frameJitter(int32_t frameIndex) noexcept
{
  const uint32_t i = (uint32_t(frameIndex) & 127u) + 1u;
  return {halton(i, 2) - 0.5f, halton(i, 3) - 0.5f};
}

/// What the picture is, with the values of the tracers' `projection` input
/// (score_rt_common.glsl), so that one control can drive both.
enum class Projection : int32_t
{
  Perspective = 0,
  DomeMaster = 1,
  Equirectangular = 2
};

/// DLSS Ray Reconstruction is given a view matrix, a projection matrix and a
/// depth buffer, and works out from them where a point of a frame was in the
/// one before: it takes pixel = projection x view x point for granted. Only a
/// perspective picture is such a picture.
constexpr bool reconstructible(int32_t projection) noexcept
{
  return projection == int32_t(Projection::Perspective);
}

struct Extent
{
  int width{};
  int height{};
  constexpr bool operator==(const Extent&) const noexcept = default;
};

/// The models of the denoiser, one per range of enlargement.
enum class Quality : uint8_t
{
  Native,           //!< no enlargement (DLAA)
  Quality,          //!< x 1.5
  Balanced,         //!< x 1.72
  Performance,      //!< x 2
  UltraPerformance  //!< x 3
};

/// The largest enlargement the denoiser does, each way.
inline constexpr int maxUpscale = 3;

struct Sizes
{
  Extent input;   //!< what the tracer drew
  Extent output;  //!< what the denoiser writes
  Quality quality{Quality::Native};
  /// The output is not the size the render list draws at: the copy to what
  /// follows scales the rest of the way.
  bool limited{false};

  constexpr bool valid() const noexcept
  {
    return input.width > 0 && input.height > 0 && output.width > 0 && output.height > 0;
  }
  constexpr bool operator==(const Sizes&) const noexcept = default;
};

/**
 * The sizes of a feature for inputs of @p input in a render list that draws
 * at @p render.
 *
 * The denoiser writes at the render size when it can. It enlarges by at most
 * maxUpscale each way and never reduces: outside that range its output is the
 * nearest size it can write, and `limited` says so. An empty result (not
 * valid()) for sizes that are not pictures.
 */
constexpr Sizes reconstructionSizes(Extent input, Extent render) noexcept
{
  Sizes s;
  if(input.width <= 0 || input.height <= 0 || render.width <= 0 || render.height <= 0)
    return s;
  const auto fit = [](int in, int out) constexpr noexcept {
    const int64_t most = int64_t(in) * maxUpscale;
    return out < in ? in : (int64_t(out) > most ? int(most) : out);
  };
  s.input = input;
  s.output = {fit(input.width, render.width), fit(input.height, render.height)};
  s.limited = !(s.output == render);

  const float ratio = float(input.width) / float(s.output.width);
  s.quality = ratio > 0.9f    ? Quality::Native
              : ratio > 0.62f ? Quality::Quality
              : ratio > 0.54f ? Quality::Balanced
              : ratio > 0.42f ? Quality::Performance
                              : Quality::UltraPerformance;
  return s;
}

/**
 * The camera's matrices as the denoiser reads them.
 *
 * @p view and @p projection are column-major, as CameraUBOData has them; the
 * projection is the engine's: clip y up, clip z / w from 1 (near) to -1
 * (far). The denoiser reads row by row, its screen has y down as the images
 * do, and its depth runs from 1 (near) to 0 (far), as the depth input does.
 */
constexpr void denoiserMatrices(
    const float* view, const float* projection, float* worldToView,
    float* viewToClip) noexcept
{
  for(int row = 0; row < 4; row++)
    for(int col = 0; col < 4; col++)
    {
      worldToView[row * 4 + col] = view[col * 4 + row];
      viewToClip[row * 4 + col] = (row == 1 ? -1.f : 1.f) * projection[col * 4 + row];
    }
  for(int col = 0; col < 4; col++)
    viewToClip[8 + col] = 0.5f * (viewToClip[8 + col] + viewToClip[12 + col]);
}

/// Whether the tracer started its frames again between two frames of the
/// denoiser: FRAMEINDEX went back. The tracer was made again, or its shader
/// edited: what the denoiser accumulated is of another sequence of jitters.
/// (Going on by more than one is not a restart: a tracer drawn by two render
/// lists advances once for each.)
constexpr bool frameSequenceBroken(int32_t previous, int32_t now) noexcept
{
  return now < previous;
}
}
