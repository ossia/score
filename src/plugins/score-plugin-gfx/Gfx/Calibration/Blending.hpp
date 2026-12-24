#pragma once
#include <score_plugin_gfx_export.h>
#include <Gfx/Calibration/ProjectorModel.hpp>

#include <Eigen/Cholesky>
#include <Eigen/Geometry>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// Multi-projector blending (alpha) and black-level (beta) maps from per
// projector XYZ maps in one world frame (maps RGBA32F rows top to bottom,
// w > 0 where valid; alpha and beta in linear light:
// out = content * alpha + beta).
//
//  - Geometric weights: distance of the pixel to the edge of its projector's
//    lit area (image border or valid-mask border), normalised over the
//    projectors that light the same surface point (Raskar et al. 1999).
//  - Luminance: the achievable white W0 = B + sum_j b_j L_j and the black B are
//    replaced by the largest W' <= W0 and smallest B' >= B whose log-luminance
//    gradient is bounded (Majumder & Stevens 2005, constrained gradient), a
//    zero bound being the flat LAM of Majumder & Stevens 2002. Neither
//    follows a lone reflection or dead spot of the measurement.
//  - Per channel (RGB lum / black maps): the white of each channel is bounded
//    separately, W'_c = k_c Y' with k the common white chromaticity and Y' the
//    constrained luminance under min_c W0_c / k_c, the black B'_c per channel;
//    alpha and beta are then RGB (Majumder & Stevens 2004, per channel
//    luminance; Majumder et al. 2000, common white).
namespace score::gfx::blend
{
using Vec3 = Eigen::Vector3d;
using Vec2 = Eigen::Vector2d;

struct Projector
{
  int width{}, height{};
  //! RGBA, rows top to bottom, w > 0 = valid.
  std::vector<float> xyz;
  //! Pinhole model (world -> pixels); without it the XYZ map is inverted by search.
  procam::Model model;
  bool hasModel{};
  //! Optional RGB per pixel: measured white - black, and black, linear light.
  //! A lit pixel without a positive finite white was not measured: it takes
  //! the values of the nearest one that was.
  std::vector<float> lum;
  std::vector<float> black;

  //! Ramp width in pixels from the edge of the lit area; 0 = the raw distance.
  float rampWidth{0.f};
  //! Weight = ramp ^ exponent.
  float exponent{1.f};

  bool valid(int i) const noexcept { return xyz[std::size_t(i) * 4 + 3] > 0.f; }
  Vec3 point(int i) const noexcept
  {
    const float* p = xyz.data() + std::size_t(i) * 4;
    return {p[0], p[1], p[2]};
  }
};

struct Options
{
  //! A projector lights a point when its own map, at the pixel the point
  //! projects to, is within this distance of it (occlusion test).
  double visibilityTolerance{0.05};
  //! Added to the tolerance: this many pixel footprints of the other projector.
  double footprintPixels{4.};
  //! Use Projector::lum / black when present.
  bool photometric{true};
  //! Black of a projector without a black map, as a fraction of its white.
  float blackLevel{0.f};
  bool luminanceUniformity{false};
  bool blackCompensation{true};
  //! RGB alpha and beta when every projector has RGB lum data.
  bool perChannel{false};
  //! Bound on |d log L| per radian seen from the viewer (or per metre without
  //! one); 0 flattens to the dimmest point.
  double maxLogSlope{2.86};
  bool hasViewer{};
  Vec3 viewer{0., 1.6, 0.};
  int threads{0};
};

struct Result
{
  //! Per projector, `channels` floats per pixel (1 grey, 3 RGB).
  std::vector<std::vector<float>> alpha;
  std::vector<std::vector<float>> beta;
  int channels{1};
  //! Per channel mode: the common white, luma 1.
  std::array<float, 3> whiteChroma{1.f, 1.f, 1.f};
  //! Per projector: pixels lit by at least two projectors / lit pixels.
  std::vector<float> overlap;
  //! Per projector RGB gains matching the white points (1 without RGB data).
  std::vector<std::array<float, 3>> colorGain;
  float blackTarget{};
  float whiteTarget{};
  std::string status;
};

namespace detail
{
//! Felzenszwalb & Huttenlocher 2012: squared distance to the nearest site
//! (f = 0) of a sampled function, one dimension.
SCORE_PLUGIN_GFX_EXPORT void edt1d(const float* f, int n, float* d, int* v, float* z);

inline bool& inParallelFor() noexcept
{
  static thread_local bool v = false;
  return v;
}

//! f(0) .. f(n - 1) over `threads` threads (0: one per core); the first
//! exception thrown is rethrown here. Nested in another one, it runs in place.
template <typename F>
void parallelFor(int n, int threads, F&& f)
{
  if(inParallelFor())
    threads = 1;
  else if(threads <= 0)
    threads = std::max(1u, std::thread::hardware_concurrency());
  threads = std::clamp(threads, 1, std::max(1, n));
  if(threads == 1)
  {
    for(int i = 0; i < n; i++)
      f(i);
    return;
  }
  std::mutex mutex;
  std::exception_ptr error;
  auto run = [&](int t) {
    const bool outer = std::exchange(inParallelFor(), true);
    try
    {
      for(int i = t; i < n; i += threads)
        f(i);
    }
    catch(...)
    {
      std::lock_guard lock{mutex};
      if(!error)
        error = std::current_exception();
    }
    inParallelFor() = outer;
  };
  std::vector<std::thread> pool;
  pool.reserve(threads);
  int started = 0;
  try
  {
    for(; started < threads; started++)
      pool.emplace_back(run, started);
  }
  catch(const std::system_error&)
  {
    for(; started < threads; started++)
      run(started);
  }
  for(auto& th : pool)
    th.join();
  if(error)
    std::rethrow_exception(error);
}

//! f(from, to) over the rows 0 .. n - 1, in blocks of `block`: the blocks are
//! the same whatever the number of threads.
template <typename F>
void parallelRows(int n, int threads, F&& f, int block = 16)
{
  parallelFor((n + block - 1) / block, threads, [&](int b) {
    f(b * block, std::min(n, (b + 1) * block));
  });
}

inline float luma(const float* rgb) noexcept
{
  return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
}
}

//! Euclidean distance in pixels from each lit pixel to the nearest site, -1 on
//! unlit pixels. Without sites given, the sites are the unlit pixels and the
//! image border and the distance is minus one, 0 on the outermost lit pixels;
//! with sites and none set, every lit pixel gets 1e6.
inline std::vector<float> distanceToEdge(
    const Projector& p, const std::vector<uint8_t>* sites = nullptr, int threads = 0)
{
  const int W = p.width + 2, H = p.height + 2;
  const float inf = 1e20f;
  std::vector<float> g(std::size_t(W) * H, sites ? inf : 0.f);
  bool any = !sites;
  for(int y = 0; y < p.height; y++)
    for(int x = 0; x < p.width; x++)
    {
      const int i = y * p.width + x;
      float& c = g[std::size_t(y + 1) * W + x + 1];
      if(sites)
      {
        c = (*sites)[i] ? 0.f : inf;
        any |= (*sites)[i] != 0;
      }
      else
        c = p.valid(i) ? inf : 0.f;
    }

  std::vector<float> out(std::size_t(p.width) * p.height, -1.f);
  if(!any)
  {
    for(std::size_t i = 0; i < out.size(); i++)
      if(p.valid(int(i)))
        out[i] = 1e6f;
    return out;
  }
  detail::parallelRows(W, threads, [&](int from, int to) {
    const int columns = to - from;
    std::vector<float> f(std::size_t(columns) * H), d(H), z(H + 1);
    std::vector<int> v(H);
    for(int y = 0; y < H; y++)
      for(int c = 0; c < columns; c++)
        f[std::size_t(c) * H + y] = g[std::size_t(y) * W + from + c];
    for(int c = 0; c < columns; c++)
    {
      float* column = f.data() + std::size_t(c) * H;
      detail::edt1d(column, H, d.data(), v.data(), z.data());
      std::copy_n(d.data(), H, column);
    }
    for(int y = 0; y < H; y++)
      for(int c = 0; c < columns; c++)
        g[std::size_t(y) * W + from + c] = f[std::size_t(c) * H + y];
  });
  detail::parallelRows(p.height, threads, [&](int from, int to) {
    std::vector<float> d(W), z(W + 1);
    std::vector<int> v(W);
    for(int y = from; y < to; y++)
    {
      detail::edt1d(g.data() + std::size_t(y + 1) * W, W, d.data(), v.data(), z.data());
      for(int x = 0; x < p.width; x++)
      {
        const int i = y * p.width + x;
        if(!p.valid(i))
          continue;
        const float s = std::sqrt(d[x + 1]);
        out[i] = sites ? s : s - 1.f;
      }
    }
  });
  return out;
}

//! The blend weight of a pixel from its distance to the edge.
SCORE_PLUGIN_GFX_EXPORT float rampWeight(float dist, float rampWidth, float exponent) noexcept;

SCORE_PLUGIN_GFX_EXPORT float sampleBilinear(
    const std::vector<float>& m, int W, int H, double u, double v, int C = 1,
    int c = 0) noexcept;

//! World point -> pixel of a projector, through its pinhole model or, without
//! one, by inverting its XYZ map: nearest coarse sample, then Gauss-Newton on
//! the bilinearly interpolated map.
class Reprojector
{
public:
  explicit Reprojector(const Projector& p, int step = 8)
      : m_p{p}
  {
    if(p.hasModel)
      return;
    m_step = step;
    for(int y = 0; y < p.height; y += step)
      for(int x = 0; x < p.width; x += step)
      {
        const int i = y * p.width + x;
        if(!p.valid(i))
          continue;
        const Vec3 X = p.point(i);
        if(!X.allFinite())
          continue;
        Sample s{X, x, y, 0.};
        for(const auto [dx, dy] : {std::pair{step, 0}, {-step, 0}, {0, step}, {0, -step}})
        {
          const int nx = x + dx, ny = y + dy;
          if(nx >= 0 && ny >= 0 && nx < p.width && ny < p.height
             && p.valid(ny * p.width + nx))
            s.reach = std::max(s.reach, 2. * (p.point(ny * p.width + nx) - X).norm());
        }
        m_reach = s.reach > 0. ? std::max(m_reach, s.reach)
                               : std::numeric_limits<double>::infinity();
        m_samples.push_back(s);
      }
    build(0, int(m_samples.size()), 0);
  }

  //! The sample nearest to the last point found: the next one is close to it.
  using Hint = int;

  //! Pixel (u, v) of the projector at X, without visibility test. The hint
  //! only makes it faster.
  bool find(const Vec3& X, Vec2& px, Hint* hint = nullptr) const
  {
    if(m_p.hasModel)
      return m_p.model.project(X, px);
    // Just above what is known to hold the nearest one, or to be too far.
    constexpr double above = 1. + 1e-9;
    double best = m_reach * m_reach * above;
    if(hint && *hint >= 0)
      best = std::min(best, (m_samples[*hint].X - X).squaredNorm() * above + 1e-300);
    int bi = -1;
    nearest(X, 0, int(m_samples.size()), 0, best, bi);
    if(bi < 0)
      return false;
    if(hint)
      *hint = bi;
    const auto& s = m_samples[bi];
    if(s.reach > 0. && best > s.reach * s.reach)
      return false;
    Vec2 p(s.x, s.y);
    for(int it = 0; it < 10; it++)
    {
      Vec2 step;
      if(!newtonStep(p, X, step))
        break;
      const double n = step.norm();
      const double lim = 2. * m_step;
      const Vec2 q = p + (n > lim ? Vec2(step * (lim / n)) : step);
      const Vec2 c(
          std::clamp(q.x(), 0., double(m_p.width - 1)),
          std::clamp(q.y(), 0., double(m_p.height - 1)));
      if(c != q && (c - p).norm() < 1e-3)
      {
        p = q;
        break;
      }
      p = c;
      if(n < 1e-3)
        break;
    }
    px = p;
    return true;
  }

  //! Gauss-Newton step towards X with one-sided differences of the map.
  bool newtonStep(Vec2 p, const Vec3& X, Vec2& step) const
  {
    p.x() = std::clamp(p.x(), 0., double(m_p.width - 1));
    p.y() = std::clamp(p.y(), 0., double(m_p.height - 1));
    Vec3 f, a, b;
    if(!at(p.x(), p.y(), f))
      return false;
    Eigen::Matrix<double, 3, 2> J;
    if(at(p.x() + 1., p.y(), a))
      J.col(0) = a - f;
    else if(at(p.x() - 1., p.y(), a))
      J.col(0) = f - a;
    else
      return false;
    if(at(p.x(), p.y() + 1., b))
      J.col(1) = b - f;
    else if(at(p.x(), p.y() - 1., b))
      J.col(1) = f - b;
    else
      return false;
    const Eigen::Matrix2d JtJ = J.transpose() * J;
    if(std::abs(JtJ.determinant()) < 1e-30)
      return false;
    step = JtJ.ldlt().solve(J.transpose() * (X - f));
    return step.allFinite();
  }

  //! Bilinear XYZ at (u, v) when the four neighbours are lit.
  bool at(double u, double v, Vec3& out) const noexcept
  {
    const int W = m_p.width, H = m_p.height;
    if(u < 0. || v < 0. || u > W - 1 || v > H - 1)
      return false;
    const int x0 = std::min(int(u), std::max(0, W - 2)), y0 = std::min(int(v), std::max(0, H - 2));
    const int x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
    const int i00 = y0 * W + x0, i10 = y0 * W + x1, i01 = y1 * W + x0, i11 = y1 * W + x1;
    if(!m_p.valid(i00) || !m_p.valid(i10) || !m_p.valid(i01) || !m_p.valid(i11))
      return false;
    const double fx = u - x0, fy = v - y0;
    out = (m_p.point(i00) * (1. - fx) + m_p.point(i10) * fx) * (1. - fy)
          + (m_p.point(i01) * (1. - fx) + m_p.point(i11) * fx) * fy;
    return true;
  }

private:
  //! A pixel of the map, twice the distance to its furthest neighbour among
  //! the samples: a point further than that is off the lit surface.
  struct Sample
  {
    Vec3 X;
    int x{}, y{};
    double reach{};
  };

  //! m_samples as an implicit k-d tree: the median of a range splits it.
  void build(int from, int to, int axis)
  {
    if(to - from < 2)
      return;
    const int mid = (from + to) / 2;
    std::nth_element(
        m_samples.begin() + from, m_samples.begin() + mid, m_samples.begin() + to,
        [axis](const Sample& a, const Sample& b) { return a.X[axis] < b.X[axis]; });
    build(from, mid, (axis + 1) % 3);
    build(mid + 1, to, (axis + 1) % 3);
  }

  void nearest(const Vec3& X, int from, int to, int axis, double& best, int& index) const
  {
    if(from >= to)
      return;
    const int mid = (from + to) / 2;
    const auto& s = m_samples[mid];
    if(const double d = (s.X - X).squaredNorm(); d < best)
    {
      best = d;
      index = mid;
    }
    const double side = X[axis] - s.X[axis];
    const int next = (axis + 1) % 3;
    if(side < 0.)
      nearest(X, from, mid, next, best, index);
    else
      nearest(X, mid + 1, to, next, best, index);
    if(side * side >= best)
      return;
    if(side < 0.)
      nearest(X, mid + 1, to, next, best, index);
    else
      nearest(X, from, mid, next, best, index);
  }

  const Projector& m_p;
  int m_step{8};
  //! The largest reach; no limit when a sample has none.
  double m_reach{};
  std::vector<Sample> m_samples;
};

//! Where projector j lights the world point X seen from a pixel of another
//! projector: its pixel, if j's own map agrees at that pixel (visibility).
SCORE_PLUGIN_GFX_EXPORT bool lights(
    const Projector& pj, const Reprojector& rj, const Vec3& X, const Options& opt,
    Vec2& px, Reprojector::Hint* hint = nullptr);

//! The outermost lit pixels of projector i beyond which another projector
//! keeps lighting the surface: the edges its weight ramps down to. An edge on
//! the outer border of the whole display does not attenuate.
SCORE_PLUGIN_GFX_EXPORT std::vector<uint8_t> innerEdges(
    const std::vector<Projector>& P, const std::vector<const Reprojector*>& rep, int i,
    const Options& opt);

namespace detail
{
struct Link
{
  uint32_t pixel;
  uint32_t other;
  uint32_t projector;
};

//! Bounds |log f(p) - log f(q)| by slope * dist(p, q) on each projector's
//! 8-connected grid and keeps f equal across the links: the largest f below
//! (upper = true: the smallest f above) the input, exactly, as a multi-source
//! shortest path in log f. A zero slope gives each connected set its extremum.
SCORE_PLUGIN_GFX_EXPORT void constrainSlope(
    std::vector<std::vector<float>>& f, const std::vector<Projector>& P,
    const std::vector<std::vector<Link>>& links, double slope, const Options& opt,
    bool upper);
}

SCORE_PLUGIN_GFX_EXPORT Result compute(std::vector<Projector>& P, const Options& opt);
}
