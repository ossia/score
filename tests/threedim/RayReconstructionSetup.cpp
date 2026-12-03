// What the Ray Reconstruction node decides without a GPU
// (Threedim/RayReconstruction/RayReconstructionSetup.hpp):
//   - the jitter of a frame, against a transcription of the tracers'
//     score_rt_frame_jitter (shaderlib/include/score_rt_common.glsl);
//   - the pair of sizes a denoiser is made for: the output is the render
//     size when the denoiser can write it, and never silently the input's;
//   - the camera's matrices in the denoiser's layout and depth range;
//   - when the denoiser's history is void, and which pictures it takes.
#include <Threedim/RayReconstruction/RayReconstructionSetup.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rr = score::gfx::rr;
using Catch::Approx;

namespace
{
// score_rt_halton and score_rt_frame_jitter, as the GLSL has them.
float glsl_halton(unsigned i, unsigned base)
{
  float f = 1.0f, r = 0.0f;
  while(i > 0u)
  {
    f /= float(base);
    r += f * float(i % base);
    i /= base;
  }
  return r;
}
std::array<float, 2> glsl_frame_jitter(unsigned frame)
{
  const unsigned i = (frame & 127u) + 1u;
  return {glsl_halton(i, 2u) - 0.5f, glsl_halton(i, 3u) - 0.5f};
}

// What a tracer with `render_scale` draws for an output of `render`
// (path_tracer_openpbr_reconstruction.rt: max(1, ceil(size * scale))).
rr::Extent traced(rr::Extent render, double scale)
{
  return {
      std::max(1, int(std::ceil(render.width * scale))),
      std::max(1, int(std::ceil(render.height * scale)))};
}

// The engine's projection (CameraMath.hpp): column-major, clip y up, clip
// z / w from 1 at the near plane to -1 at the far plane.
void reverseZProjection(float fovY, float aspect, float n, float f, float* m)
{
  for(int i = 0; i < 16; i++)
    m[i] = 0.f;
  const float t = 1.f / std::tan(fovY * 0.5f);
  m[0] = t / aspect;
  m[5] = t;
  m[10] = (n + f) / (f - n);
  m[11] = -1.f;
  m[14] = 2.f * f * n / (f - n);
}

// A matrix read row by row, times a column vector.
std::array<float, 4> rowMajorTimes(const float* m, std::array<float, 4> v)
{
  std::array<float, 4> r{};
  for(int row = 0; row < 4; row++)
    for(int col = 0; col < 4; col++)
      r[row] += m[row * 4 + col] * v[col];
  return r;
}
}

TEST_CASE("the frame jitter is the tracers'", "[threedim][ray_reconstruction]")
{
  for(int frame = 0; frame < 400; frame++)
  {
    const auto a = rr::frameJitter(frame);
    const auto b = glsl_frame_jitter(unsigned(frame));
    CAPTURE(frame);
    CHECK(a[0] == b[0]);
    CHECK(a[1] == b[1]);
    CHECK(a[0] >= -0.5f);
    CHECK(a[0] < 0.5f);
    CHECK(a[1] >= -0.5f);
    CHECK(a[1] < 0.5f);
    // 128 offsets in turn.
    CHECK(rr::frameJitter(frame + 128) == a);
  }
  // The first Halton points: 1/2 and 1/3, then 1/4 and 2/3.
  CHECK(rr::frameJitter(0)[0] == Approx(0.0f).margin(1e-7));
  CHECK(rr::frameJitter(0)[1] == Approx(1.0 / 3.0 - 0.5).margin(1e-6));
  CHECK(rr::frameJitter(1)[0] == Approx(-0.25).margin(1e-7));
  CHECK(rr::frameJitter(1)[1] == Approx(2.0 / 3.0 - 0.5).margin(1e-6));
  // The 128 offsets differ from one another.
  for(int i = 0; i < 128; i++)
    for(int j = i + 1; j < 128; j++)
      REQUIRE(rr::frameJitter(i) != rr::frameJitter(j));
}

TEST_CASE(
    "the denoiser writes the render size for inputs down to a third of it",
    "[threedim][ray_reconstruction][sizes]")
{
  const rr::Extent render{1920, 1080};

  struct Case
  {
    double scale;
    rr::Quality quality;
  };
  for(const Case c : {Case{1.0, rr::Quality::Native}, Case{2.0 / 3.0, rr::Quality::Quality},
                      Case{0.58, rr::Quality::Balanced}, Case{0.5, rr::Quality::Performance},
                      Case{1.0 / 3.0, rr::Quality::UltraPerformance}})
  {
    CAPTURE(c.scale);
    const rr::Extent in = traced(render, c.scale);
    const rr::Sizes s = rr::reconstructionSizes(in, render);
    REQUIRE(s.valid());
    CHECK(s.input == in);
    CHECK(s.output == render);
    CHECK_FALSE(s.limited);
    CHECK(s.quality == c.quality);
  }
}

TEST_CASE(
    "inputs under a third of the render size are enlarged three times, not shown as they are",
    "[threedim][ray_reconstruction][sizes]")
{
  const rr::Extent render{1920, 1080};

  // What a user types for "a third": ceil(1920 * 0.33) = 634, and 3 * 634 is
  // less than 1920.
  {
    const rr::Extent in = traced(render, 0.33);
    REQUIRE(in == rr::Extent{634, 357});
    const rr::Sizes s = rr::reconstructionSizes(in, render);
    REQUIRE(s.valid());
    CHECK(s.output == rr::Extent{1902, 1071});
    CHECK(s.limited);
    CHECK(s.quality == rr::Quality::UltraPerformance);
  }
  // The lower bound of the tracer's `render_scale`.
  {
    const rr::Sizes s = rr::reconstructionSizes(traced(render, 0.25), render);
    REQUIRE(s.valid());
    CHECK(s.input == rr::Extent{480, 270});
    CHECK(s.output == rr::Extent{1440, 810});
    CHECK(s.limited);
    CHECK(s.quality == rr::Quality::UltraPerformance);
  }

  // Over the whole range of `render_scale`, for a few outputs: the output is
  // within what the denoiser does, is the render size whenever that is
  // within it, and is larger than the input whenever the render size is.
  for(const rr::Extent out :
      {rr::Extent{1920, 1080}, rr::Extent{3840, 2160}, rr::Extent{1280, 1024},
       rr::Extent{4096, 4096}, rr::Extent{97, 61}, rr::Extent{1, 1}})
    for(int k = 250; k <= 1000; k++)
    {
      const rr::Extent in = traced(out, k / 1000.0);
      const rr::Sizes s = rr::reconstructionSizes(in, out);
      CAPTURE(out.width, out.height, k);
      REQUIRE(s.valid());
      REQUIRE(s.input == in);
      REQUIRE(s.output.width >= in.width);
      REQUIRE(s.output.height >= in.height);
      REQUIRE(s.output.width <= rr::maxUpscale * in.width);
      REQUIRE(s.output.height <= rr::maxUpscale * in.height);
      REQUIRE(s.output.width <= out.width);
      REQUIRE(s.output.height <= out.height);
      const bool reachable = out.width <= rr::maxUpscale * in.width
                             && out.height <= rr::maxUpscale * in.height;
      REQUIRE((s.output == out) == reachable);
      REQUIRE(s.limited == !reachable);
      if(out.width > in.width)
        REQUIRE(s.output.width > in.width);
    }
}

TEST_CASE(
    "inputs larger than the render size, and sizes that are no picture",
    "[threedim][ray_reconstruction][sizes]")
{
  // The denoiser does not reduce: it works at the input's size.
  const rr::Sizes s = rr::reconstructionSizes({2560, 1440}, {1920, 1080});
  REQUIRE(s.valid());
  CHECK(s.output == rr::Extent{2560, 1440});
  CHECK(s.limited);
  CHECK(s.quality == rr::Quality::Native);

  CHECK_FALSE(rr::reconstructionSizes({0, 0}, {1920, 1080}).valid());
  CHECK_FALSE(rr::reconstructionSizes({640, 360}, {0, 0}).valid());
  CHECK_FALSE(rr::reconstructionSizes({-1, 360}, {1920, 1080}).valid());
  CHECK_FALSE(rr::Sizes{}.valid());

  // Evaluated by the compiler too.
  static_assert(rr::reconstructionSizes({640, 360}, {1920, 1080}).output.width == 1920);
  static_assert(rr::reconstructionSizes({634, 357}, {1920, 1080}).limited);
}

TEST_CASE(
    "the camera's matrices in the denoiser's layout",
    "[threedim][ray_reconstruction][matrices]")
{
  const float n = 0.1f, f = 100.f;
  float projection[16];
  reverseZProjection(1.0f, 16.f / 9.f, n, f, projection);
  // A view that only translates: column-major, the translation in the last
  // column.
  float view[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1};

  float worldToView[16], viewToClip[16];
  rr::denoiserMatrices(view, projection, worldToView, viewToClip);

  // Row by row: the translation is the last entry of each row.
  CHECK(worldToView[3] == 2.f);
  CHECK(worldToView[7] == 3.f);
  CHECK(worldToView[11] == 4.f);
  CHECK(worldToView[12] == 0.f);
  CHECK(worldToView[15] == 1.f);
  const auto moved = rowMajorTimes(worldToView, {1.f, 1.f, 1.f, 1.f});
  CHECK(moved[0] == 3.f);
  CHECK(moved[1] == 4.f);
  CHECK(moved[2] == 5.f);

  // Depth as the depth input has it: 1 on the near plane, 0 on the far one,
  // and in between where the engine's own depth buffer puts it
  // (0.5 * clip.z / clip.w + 0.5).
  const auto nearPoint = rowMajorTimes(viewToClip, {0.f, 0.f, -n, 1.f});
  const auto farPoint = rowMajorTimes(viewToClip, {0.f, 0.f, -f, 1.f});
  CHECK(nearPoint[2] / nearPoint[3] == Approx(1.0).margin(1e-5));
  CHECK(farPoint[2] / farPoint[3] == Approx(0.0).margin(1e-5));
  {
    const float z = -7.f;
    const float clipZ = projection[10] * z + projection[14];
    const float clipW = -z;
    const auto p = rowMajorTimes(viewToClip, {0.f, 0.f, z, 1.f});
    CHECK(p[2] / p[3] == Approx(0.5 * clipZ / clipW + 0.5).margin(1e-5));
  }

  // The screen has y down: a point above the axis has a negative y. x is
  // kept.
  const auto up = rowMajorTimes(viewToClip, {0.f, 1.f, -5.f, 1.f});
  CHECK(up[1] / up[3] < 0.f);
  CHECK(up[0] == 0.f);
  const auto right = rowMajorTimes(viewToClip, {1.f, 0.f, -5.f, 1.f});
  CHECK(right[0] / right[3] > 0.f);
  CHECK(right[1] == 0.f);
}

TEST_CASE(
    "what voids the denoiser's history, and which pictures it takes",
    "[threedim][ray_reconstruction]")
{
  // The tracer goes on, or did not draw.
  CHECK_FALSE(rr::frameSequenceBroken(5, 6));
  CHECK_FALSE(rr::frameSequenceBroken(5, 5));
  // Drawn by two render lists, it advances once for each.
  CHECK_FALSE(rr::frameSequenceBroken(5, 7));
  // It started again.
  CHECK(rr::frameSequenceBroken(5, 0));
  CHECK(rr::frameSequenceBroken(1, 0));
  CHECK_FALSE(rr::frameSequenceBroken(0, 0));

  // Only a perspective picture is one the denoiser's assumptions hold for.
  CHECK(rr::reconstructible(int(rr::Projection::Perspective)));
  CHECK_FALSE(rr::reconstructible(int(rr::Projection::DomeMaster)));
  CHECK_FALSE(rr::reconstructible(int(rr::Projection::Equirectangular)));
  CHECK_FALSE(rr::reconstructible(7));
  // The values of the tracers' `projection` input.
  CHECK(int(rr::Projection::Perspective) == 0);
  CHECK(int(rr::Projection::DomeMaster) == 1);
  CHECK(int(rr::Projection::Equirectangular) == 2);
}
