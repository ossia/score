#include "PlaneCompletion.hpp"

#include <Gfx/Calibration/Blending.hpp>

#include <ossia/math/safe_math.hpp>

#include <Eigen/Dense>

#include <QtMath>

#include <algorithm>
#include <cmath>
#include <complex>

namespace Threedim
{
namespace
{
using Vec3 = Eigen::Vector3d;
using Mat3 = Eigen::Matrix3d;
using score::gfx::blend::detail::parallelFor;
using score::gfx::blend::detail::parallelRows;

struct Sample
{
  Vec3 p, d;
};

double angle(const Mat3& H, const Vec3& p, const Vec3& d)
{
  const Vec3 q = H * p;
  const double n = q.norm();
  if(!(n > 1e-12))
    return M_PI;
  return std::acos(std::min(1., std::abs(q.dot(d)) / n));
}

void addRows(Eigen::Matrix<double, 9, 9>& N, const Vec3& p, const Vec3& d)
{
  Eigen::Matrix<double, 1, 9> r1, r2;
  r1 << 0, 0, 0, -d.z() * p.transpose(), d.y() * p.transpose();
  r2 << d.z() * p.transpose(), 0, 0, 0, -d.x() * p.transpose();
  N += r1.transpose() * r1 + r2.transpose() * r2;
}

Mat3 solve(const Eigen::Matrix<double, 9, 9>& N)
{
  Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double, 9, 9>> es(N);
  const Eigen::Matrix<double, 9, 1> h = es.eigenvectors().col(0);
  Mat3 H;
  H << h(0), h(1), h(2), h(3), h(4), h(5), h(6), h(7), h(8);
  return H;
}

Mat3 fit(const std::vector<Sample>& s, const std::vector<int>& idx)
{
  Eigen::Matrix<double, 9, 9> N = Eigen::Matrix<double, 9, 9>::Zero();
  for(int i : idx)
    addRows(N, s[i].p, s[i].d);
  Mat3 H = solve(N);
  double sign = 0.;
  for(int i : idx)
    sign += (H * s[i].p).dot(s[i].d);
  return sign < 0. ? Mat3(-H) : H;
}

//! The same sequence on every standard library, unlike std's distributions.
struct Rng
{
  uint64_t state{12345};
  uint64_t operator()() noexcept
  {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::size_t below(std::size_t n) noexcept { return std::size_t((*this)() % n); }
};

double median(std::vector<double> v)
{
  if(v.empty())
    return 0.;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

//! The line of p where H1 p and H2 p are the same direction: the fixed line
//! of M = H2^-1 H1, spanned by the eigenvectors of its two closest eigenvalues.
bool cornerLine(const Mat3& H1, const Mat3& H2, Vec3& line)
{
  if(std::abs(H2.determinant()) < 1e-15)
    return false;
  const Mat3 M = H2.inverse() * H1;
  Eigen::EigenSolver<Mat3> es(M);
  if(es.info() != Eigen::Success)
    return false;
  const auto ev = es.eigenvalues();
  const auto V = es.eigenvectors();
  int a = 0, b = 1;
  double best = 1e300;
  for(int i = 0; i < 3; i++)
    for(int j = i + 1; j < 3; j++)
      if(const double dist = std::abs(ev(i) - ev(j)); dist < best)
      {
        best = dist;
        a = i;
        b = j;
      }
  Vec3 e1, e2;
  if(std::abs(ev(a).imag()) > 1e-9 * std::max(1., std::abs(ev(a))))
  {
    e1 = V.col(a).real();
    e2 = V.col(a).imag();
  }
  else
  {
    e1 = V.col(a).real();
    e2 = V.col(b).real();
  }
  line = e1.cross(e2);
  return line.norm() > 1e-12;
}

//! The part of the image each plane takes: every two planes are split along
//! the image of their corner, on the sides that more measured pixels agree
//! with, and a pixel goes to the plane that is on its side of its corners.
struct Cells
{
  struct Split
  {
    Vec3 line;
    int plus{}, minus{};
  };
  int planes{};
  std::vector<Split> splits;
  bool ok{};
  //! Fraction of the samples on the model of their cell.
  double explained{};

  int at(const Vec3& p) const
  {
    int wins[3]{};
    for(const auto& s : splits)
      wins[s.line.dot(p) >= 0. ? s.plus : s.minus]++;
    return int(std::max_element(wins, wins + planes) - wins);
  }
};

Cells cellsOf(const std::vector<Mat3>& models, const std::vector<Sample>& samples, double tol)
{
  Cells out;
  out.planes = int(models.size());
  std::vector<std::array<bool, 3>> fits(samples.size());
  parallelRows(int(samples.size()), 0, [&](int from, int to) {
    for(int i = from; i < to; i++)
      for(int m = 0; m < out.planes; m++)
        fits[i][m] = angle(models[m], samples[i].p, samples[i].d) < tol;
  }, 4096);
  for(int a = 0; a < out.planes; a++)
    for(int b = a + 1; b < out.planes; b++)
    {
      Cells::Split s;
      if(!cornerLine(models[a], models[b], s.line))
        return out;
      int straight = 0, swapped = 0;
      for(std::size_t i = 0; i < samples.size(); i++)
      {
        const bool plus = s.line.dot(samples[i].p) >= 0.;
        straight += fits[i][plus ? a : b];
        swapped += fits[i][plus ? b : a];
      }
      s.plus = straight >= swapped ? a : b;
      s.minus = straight >= swapped ? b : a;
      out.splits.push_back(s);
    }
  std::size_t good = 0;
  for(std::size_t i = 0; i < samples.size(); i++)
    good += fits[i][out.at(samples[i].p)];
  out.explained = samples.empty() ? 0. : double(good) / double(samples.size());
  out.ok = true;
  return out;
}
}

namespace
{
struct Fitted
{
  std::vector<Mat3> models;
  std::vector<std::array<double, 9>> homographies;
  std::vector<int> inliers;
  std::vector<double> medianArcmin;
};

std::vector<Sample> sampleMap(
    const std::vector<float>& dir, int W, int H, int grid)
{
  std::vector<Sample> samples;
  const double S = std::max(W, H);
  for(int y = 0; y < H; y += grid)
    for(int x = 0; x < W; x += grid)
    {
      const float* q = &dir[(std::size_t(y) * W + x) * 4];
      if(!(q[3] > 0.5f) || !ossia::safe_isfinite(q[0]) || !ossia::safe_isfinite(q[1]) || !ossia::safe_isfinite(q[2]))
        continue;
      Vec3 d(q[0], q[1], q[2]);
      const double l = d.norm();
      if(!(l > 1e-9))
        continue;
      samples.push_back({Vec3((x - W / 2.) / S, (y - H / 2.) / S, 1.), d / l});
    }
  return samples;
}

Fitted fitPlanes(const std::vector<Sample>& samples, double thr, int maxPlanes)
{
  Fitted res;
  Rng rng;
  std::vector<int> remaining(samples.size());
  for(std::size_t i = 0; i < samples.size(); i++)
    remaining[i] = int(i);
  const std::size_t minLeft
      = std::max(samples.size() / 25, std::min<std::size_t>(400, samples.size() / 8));
  std::vector<Mat3> models;
  while((int)res.models.size() < maxPlanes && remaining.size() >= 8
        && (res.models.empty() || remaining.size() >= minLeft))
  {
    std::vector<int> scoring = remaining;
    if(scoring.size() > 20000)
    {
      for(std::size_t k = 0; k < 20000; k++)
        std::swap(scoring[k], scoring[k + rng.below(scoring.size() - k)]);
      scoring.resize(20000);
    }
    std::size_t bestScore = 0;
    Mat3 bestModel = Mat3::Identity();
    int iterations = 1500;
    // Scored by batches, taken in order: the result is that of one at a time.
    struct Try
    {
      std::vector<int> four;
      Mat3 model;
      std::size_t score{};
      Rng after;
    };
    std::vector<Try> batch;
    for(int it = 0; it < iterations;)
    {
      batch.assign(std::min(iterations - it, 200), {});
      for(auto& t : batch)
      {
        while(t.four.size() < 4)
          if(const int k = remaining[rng.below(remaining.size())];
             std::find(t.four.begin(), t.four.end(), k) == t.four.end())
            t.four.push_back(k);
        t.after = rng;
      }
      parallelRows(int(batch.size()), 0, [&](int from, int to) {
        for(int b = from; b < to; b++)
        {
          auto& t = batch[b];
          t.model = fit(samples, t.four);
          for(int k : scoring)
            t.score += angle(t.model, samples[k].p, samples[k].d) < thr;
        }
      }, 4);
      for(std::size_t b = 0; b < batch.size() && it < iterations; b++, it++)
      {
        const auto& t = batch[b];
        rng = t.after;
        if(t.score > bestScore)
        {
          bestScore = t.score;
          bestModel = t.model;
          const double all = std::pow(double(t.score) / double(scoring.size()), 4.);
          const double need = all < 1. ? std::log(1e-6) / std::log1p(-all) : 0.;
          iterations = int(std::clamp(need, 200., double(iterations)));
        }
      }
    }
    std::vector<int> best;
    for(int k : remaining)
      if(angle(bestModel, samples[k].p, samples[k].d) < thr)
        best.push_back(k);
    if(best.size() < 8 || (!res.models.empty() && best.size() < minLeft))
      break;
    Mat3 Hm = fit(samples, best);
    for(int round = 0; round < 4; round++)
    {
      std::vector<int> in;
      for(int k : remaining)
        if(angle(Hm, samples[k].p, samples[k].d) < thr)
          in.push_back(k);
      if(in.size() < 8)
        break;
      best = std::move(in);
      Hm = fit(samples, best);
    }
    std::vector<double> err;
    for(int k : best)
      err.push_back(angle(Hm, samples[k].p, samples[k].d));
    res.models.push_back(Hm);
    res.inliers.push_back(int(best.size()));
    res.medianArcmin.push_back(median(err) * 180. / M_PI * 60.);
    std::array<double, 9> h;
    for(int r = 0; r < 3; r++)
      for(int c = 0; c < 3; c++)
        h[r * 3 + c] = Hm(r, c);
    res.homographies.push_back(h);
    std::vector<int> rest;
    std::sort(best.begin(), best.end());
    for(int k : remaining)
      if(!std::binary_search(best.begin(), best.end(), k))
        rest.push_back(k);
    remaining = std::move(rest);
  }
  return res;
}
}

namespace
{
//! Puts the measurement back where it is off its model along with most of its
//! neighbourhood, and clears the unmeasured pixels nearest to such a place.
std::size_t keepUnexplained(
    const std::vector<float>& measured, const std::vector<uint8_t>& state, int W, int H,
    std::vector<float>& directions)
{
  // Lone wrong pixels come in clusters along the edges of the wide stripes.
  const int reach = std::max(2, std::max(W, H) / 480);
  const std::size_t n = state.size();
  // 0 not reached, 1 the model, 2 the measurement.
  std::vector<uint8_t> source(n, 0);
  std::vector<std::size_t> front, next;
  std::size_t kept = 0;
  const std::size_t stride = std::size_t(W) + 1;
  std::vector<uint32_t> seenSum(stride * (H + 1), 0), offSum(stride * (H + 1), 0);
  for(int y = 0; y < H; y++)
  {
    uint32_t seen = 0, off = 0;
    for(int x = 0; x < W; x++)
    {
      const auto s = state[std::size_t(y) * W + x];
      const std::size_t k = (std::size_t(y) + 1) * stride + x + 1;
      seenSum[k] = seenSum[k - stride] + (seen += s != 0);
      offSum[k] = offSum[k - stride] + (off += s == 2);
    }
  }
  struct Row
  {
    std::size_t kept{};
    std::vector<std::size_t> front;
  };
  std::vector<Row> rows(H);
  parallelRows(H, 0, [&](int from, int to) {
    for(int y = from; y < to; y++)
      for(int x = 0; x < W; x++)
      {
        const std::size_t i = std::size_t(y) * W + x;
        if(state[i] == 0)
          continue;
        uint32_t off = 0, seen = 0;
        if(state[i] == 2)
        {
          const std::size_t x0 = std::max(0, x - reach), x1 = std::min(W, x + reach + 1);
          const std::size_t y0 = std::max(0, y - reach), y1 = std::min(H, y + reach + 1);
          auto area = [&](const std::vector<uint32_t>& t) {
            return t[y1 * stride + x1] - t[y0 * stride + x1] - t[y1 * stride + x0]
                   + t[y0 * stride + x0];
          };
          seen = area(seenSum);
          off = area(offSum);
        }
        source[i] = seen > 1 && off * 2 > seen ? 2 : 1;
        bool border = false;
        for(int ny = std::max(0, y - 1); ny <= std::min(H - 1, y + 1); ny++)
          for(int nx = std::max(0, x - 1); nx <= std::min(W - 1, x + 1); nx++)
            border |= state[std::size_t(ny) * W + nx] == 0;
        if(border)
          rows[y].front.push_back(i);
        if(source[i] == 2)
        {
          std::copy_n(&measured[i * 4], 4, &directions[i * 4]);
          rows[y].kept++;
        }
      }
  });
  for(const auto& row : rows)
  {
    kept += row.kept;
    front.insert(front.end(), row.front.begin(), row.front.end());
  }
  while(kept > 0 && !front.empty())
  {
    next.clear();
    for(std::size_t i : front)
    {
      const int x = int(i % W), y = int(i / W);
      for(int ny = std::max(0, y - 1); ny <= std::min(H - 1, y + 1); ny++)
        for(int nx = std::max(0, x - 1); nx <= std::min(W - 1, x + 1); nx++)
        {
          const std::size_t k = std::size_t(ny) * W + nx;
          if(source[k])
            continue;
          source[k] = source[i];
          if(source[k] == 2)
            std::fill_n(&directions[k * 4], 4, 0.f);
          next.push_back(k);
        }
    }
    front.swap(next);
  }
  return kept;
}
}

double planeResidual(
    const std::vector<float>& dir, int W, int H, double thresholdArcmin, int maxPlanes)
{
  const std::size_t n = std::size_t(W) * H;
  if(W <= 0 || H <= 0 || dir.size() < n * 4)
    return -1.;
  const double thr = thresholdArcmin / 60. * M_PI / 180.;
  const auto samples = sampleMap(dir, W, H, 6);
  if(samples.size() < 8)
    return -1.;
  const auto fit = fitPlanes(samples, thr, std::clamp(maxPlanes, 1, 3));
  double cost = 0.;
  for(const auto& s : samples)
  {
    double e = M_PI;
    for(const auto& m : fit.models)
      e = std::min(e, angle(m, s.p, s.d));
    const double t = std::min(e, thr) / thr;
    cost += t * t;
  }
  return cost / double(samples.size());
}

PlaneCompletion completeFromPlanes(
    const std::vector<float>& dir, int W, int H, double thresholdArcmin, int maxPlanes)
{
  maxPlanes = std::clamp(maxPlanes, 1, 3);
  PlaneCompletion out;
  out.width = W;
  out.height = H;
  const std::size_t n = std::size_t(W) * H;
  if(W <= 0 || H <= 0 || dir.size() < n * 4)
  {
    out.status = "no direction map";
    return out;
  }
  const double S = std::max(W, H);
  const double thr = thresholdArcmin / 60. * M_PI / 180.;
  auto pix = [&](int x, int y) { return Vec3((x - W / 2.) / S, (y - H / 2.) / S, 1.); };
  auto measured = [&](std::size_t i, Vec3& d) {
    const float* q = &dir[i * 4];
    if(!(q[3] > 0.5f) || !ossia::safe_isfinite(q[0]) || !ossia::safe_isfinite(q[1]) || !ossia::safe_isfinite(q[2]))
      return false;
    d = Vec3(q[0], q[1], q[2]);
    const double l = d.norm();
    if(!(l > 1e-9))
      return false;
    d /= l;
    return true;
  };

  const auto samples = sampleMap(dir, W, H, 6);
  if(samples.size() < 8)
  {
    out.status = "too few measured pixels to fit a plane";
    return out;
  }

  auto fit = fitPlanes(samples, thr, maxPlanes);
  auto& models = fit.models;
  if(models.empty())
  {
    out.status = "no plane fits the measured directions";
    return out;
  }

  Cells cells = cellsOf(models, samples, 2. * thr);
  if(models.size() > 2)
  {
    // A third plane only where it explains more: two walls stay two walls.
    auto two = models;
    two.resize(2);
    const Cells c2 = cellsOf(two, samples, 2. * thr);
    if(!cells.ok || (c2.ok && c2.explained >= cells.explained))
    {
      cells = c2;
      models.resize(2);
      fit.homographies.resize(2);
      fit.inliers.resize(2);
      fit.medianArcmin.resize(2);
    }
  }
  out.homographies = fit.homographies;
  out.inliers = fit.inliers;
  out.medianArcmin = fit.medianArcmin;
  if(!cells.ok)
  {
    out.status = "two planes found, but no room corner between them";
    return out;
  }

  out.directions.assign(n * 4, 0.f);
  std::size_t total = 0, explained = 0;
  // 0 not measured, 1 explained by its model, 2 not.
  std::vector<uint8_t> state(n, 0);
  std::vector<std::array<std::size_t, 2>> counts(H);
  parallelRows(H, 0, [&](int from, int to) {
    for(int y = from; y < to; y++)
      for(int x = 0; x < W; x++)
      {
        const std::size_t i = std::size_t(y) * W + x;
        const Vec3 p = pix(x, y);
        const int m = cells.at(p);
        Vec3 q = models[m] * p;
        q.normalize();
        out.directions[i * 4 + 0] = float(q.x());
        out.directions[i * 4 + 1] = float(q.y());
        out.directions[i * 4 + 2] = float(q.z());
        out.directions[i * 4 + 3] = 1.f;
        if(Vec3 d; measured(i, d))
        {
          counts[y][0]++;
          const bool fits = std::acos(std::min(1., std::abs(q.dot(d)))) < 2. * thr;
          counts[y][1] += fits;
          state[i] = fits ? 1 : 2;
        }
      }
  });
  for(const auto& c : counts)
  {
    total += c[0];
    explained += c[1];
  }
  out.explained = total ? double(explained) / double(total) : 0.;
  out.status = std::to_string(models.size()) + " plane(s), "
               + std::to_string(int(std::lround(100. * out.explained)))
               + "% of the measured pixels explained";
  if(const auto kept = keepUnexplained(dir, state, W, H, out.directions); kept > 0)
    out.status += ", " + std::to_string(kept) + " kept as measured (another surface)";
  out.ok = out.explained >= 0.8;
  if(!out.ok)
    out.status += ": not flat surfaces, the measured map is kept";
  return out;
}
}
