#include "LensConversion.hpp"

#include <Gfx/Calibration/Blending.hpp>
#include <Threedim/PlaneCompletion.hpp>

#include <Threedim/CalibrationFiles.hpp>

#include <ossia/math/safe_math.hpp>

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace Threedim
{
bool saveMeasuredCamera(const QString& base, const MeasuredCamera& c)
{
  QJsonObject o;
  o["intrinsics"]
      = QJsonArray{c.intrinsics[0], c.intrinsics[1], c.intrinsics[2], c.intrinsics[3]};
  o["width"] = c.width;
  o["height"] = c.height;
  o["lens"] = QString::fromLatin1(CameraLens::name(c.lens.model));
  QJsonArray k;
  for(double v : c.lens.k)
    k.append(v);
  o["k"] = k;
  return writeJsonFile(base + QStringLiteral(".measured.json"), o);
}

std::optional<MeasuredCamera> loadMeasuredCamera(const QString& base)
{
  const auto parsed = parseJsonFile(base + QStringLiteral(".measured.json"));
  if(!parsed)
    return std::nullopt;
  const auto& o = *parsed;
  MeasuredCamera c;
  const auto k = o["intrinsics"].toArray();
  if(k.size() != 4)
    return std::nullopt;
  for(int i = 0; i < 4; i++)
    c.intrinsics[i] = k[i].toDouble();
  c.width = o["width"].toInt();
  c.height = o["height"].toInt();
  c.lens.model = CameraLens::fromName(o["lens"].toString().toStdString());
  const auto lk = o["k"].toArray();
  for(int i = 0; i < 5 && i < lk.size(); i++)
    c.lens.k[i] = lk[i].toDouble();
  if(c.width <= 0 || c.height <= 0 || !(c.intrinsics[0] > 0.) || !(c.intrinsics[1] > 0.)
     || !ossia::safe_isfinite(c.intrinsics[2]) || !ossia::safe_isfinite(c.intrinsics[3]))
    return std::nullopt;
  return c;
}

std::vector<float> convertLens(
    const std::vector<float>& d, const MeasuredCamera& from, const MeasuredCamera& to,
    const std::array<float, 16>& M)
{
  std::vector<float> out = d;
  const double R[3][3]{
      {M[0], M[4], M[8]}, {M[1], M[5], M[9]}, {M[2], M[6], M[10]}};
  score::gfx::blend::detail::parallelRows(int(d.size() / 4), 0, [&](int begin, int end) {
    for(std::size_t i = std::size_t(begin) * 4; i < std::size_t(end) * 4; i += 4)
    {
      if(!(d[i + 3] > 0.5f))
        continue;
      std::array<double, 3> w{d[i], d[i + 1], d[i + 2]}, c;
      for(int r = 0; r < 3; r++)
        c[r] = R[0][r] * w[0] + R[1][r] * w[1] + R[2][r] * w[2];
      double px, py;
      if(!from.lens.project(from.intrinsics, c, px, py))
      {
        out[i + 3] = 0.f;
        continue;
      }
      const auto n = to.lens.unproject(to.intrinsics, px, py);
      if(double bx, by; !to.lens.project(to.intrinsics, n, bx, by)
                        || !(std::hypot(bx - px, by - py) < 0.5))
      {
        out[i + 3] = 0.f;
        continue;
      }
      for(int r = 0; r < 3; r++)
        out[i + r] = float(R[r][0] * n[0] + R[r][1] * n[1] + R[r][2] * n[2]);
    }
  }, 4096);
  return out;
}

namespace
{
std::vector<float> subsample(const std::vector<float>& m, int W, int H, int s, int& w, int& h)
{
  w = (W + s - 1) / s;
  h = (H + s - 1) / s;
  std::vector<float> out(std::size_t(w) * h * 4);
  for(int y = 0; y < h; y++)
    for(int x = 0; x < w; x++)
      std::copy_n(&m[(std::size_t(y * s) * W + x * s) * 4], 4, &out[(std::size_t(y) * w + x) * 4]);
  return out;
}
}

LensEstimate estimateRadialDistortion(
    const std::vector<std::vector<float>>& maps, const std::vector<std::array<int, 2>>& sizes,
    const MeasuredCamera& measured, CameraLens::Model model,
    const std::array<double, 4>& K, const std::array<float, 16>& M,
    const std::atomic_bool* cancel)
{
  LensEstimate est;
  std::vector<std::vector<float>> small;
  std::vector<std::array<int, 2>> smallSize;
  for(std::size_t i = 0; i < maps.size() && i < sizes.size(); i++)
  {
    if(sizes[i][0] <= 0 || sizes[i][1] <= 0
       || maps[i].size() < std::size_t(sizes[i][0]) * sizes[i][1] * 4)
      continue;
    const int s = std::max(1, std::max(sizes[i][0], sizes[i][1]) / 480);
    int w{}, h{};
    small.push_back(subsample(maps[i], sizes[i][0], sizes[i][1], s, w, h));
    smallSize.push_back({w, h});
  }
  if(small.empty())
  {
    est.status = "no direction map";
    return est;
  }
  auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
  auto costs = [&](const std::vector<double>& k1) {
    const std::size_t maps = small.size();
    std::vector<double> residual(k1.size() * maps, -1.);
    score::gfx::blend::detail::parallelFor(int(residual.size()), 0, [&](int i) {
      if(cancelled())
        return;
      MeasuredCamera to = measured;
      to.intrinsics = K;
      to.lens.model = model;
      to.lens.k = {};
      to.lens.k[0] = k1[i / maps];
      const auto m = i % maps;
      residual[i] = planeResidual(
          convertLens(small[m], measured, to, M), smallSize[m][0], smallSize[m][1]);
    });
    std::vector<double> out;
    for(std::size_t k = 0; k < k1.size(); k++)
    {
      double sum = 0.;
      int used = 0;
      for(std::size_t m = 0; m < maps; m++)
        if(const double r = residual[k * maps + m]; r >= 0.)
        {
          sum += r;
          used++;
        }
      out.push_back(used ? sum / used : 1e9);
    }
    return out;
  };
  auto cost = [&](double k1) { return costs({k1})[0]; };
  constexpr int scan = 10;
  constexpr double lo = -0.45, hi = 0.45, stepK = (hi - lo) / (scan - 1);
  int bestK = 0;
  double bestCost = 1e300;
  std::vector<double> scanned;
  for(int i = 0; i < scan; i++)
    scanned.push_back(lo + i * stepK);
  const auto scores = costs(scanned);
  for(int i = 0; i < scan; i++)
    if(scores[i] < bestCost)
    {
      bestCost = scores[i];
      bestK = i;
    }
  double a = lo + std::max(0, bestK - 1) * stepK, b = lo + std::min(scan - 1, bestK + 1) * stepK;
  const double g = (std::sqrt(5.) - 1.) / 2.;
  double c = b - g * (b - a), d = a + g * (b - a);
  const auto first = costs({c, d});
  double fc = first[0], fd = first[1];
  for(int it = 0; it < 12 && !cancelled(); it++)
  {
    if(fc < fd)
    {
      b = d;
      d = c;
      fd = fc;
      c = b - g * (b - a);
      fc = cost(c);
    }
    else
    {
      a = c;
      c = d;
      fc = fd;
      d = a + g * (b - a);
      fd = cost(d);
    }
  }
  if(cancelled())
  {
    est.status = "cancelled";
    return est;
  }
  est.k1 = (a + b) / 2.;
  const auto last = costs({est.k1, 0.});
  est.residual = last[0];
  if(bestCost < est.residual)
  {
    est.k1 = lo + bestK * stepK;
    est.residual = bestCost;
  }
  est.residualAtZero = last[1];
  // Of the pixels, a third off every plane: more is not flat surfaces.
  constexpr double flat = 0.35;
  if(!(est.residual < flat))
    est.status = "the surfaces are not flat enough to tell the lens";
  else if(est.residualAtZero < flat && est.residual > 0.8 * est.residualAtZero)
  {
    est.k1 = 0.;
    est.residual = est.residualAtZero;
    est.ok = true;
    est.status = "no distortion found";
  }
  else if(est.k1 < lo + 0.02 || est.k1 > hi - 0.02)
    est.status = "the distortion is past the range searched";
  else
  {
    est.ok = true;
    est.status = "estimated";
  }
  if(cancelled())
  {
    est.ok = false;
    est.status = "cancelled";
  }
  return est;
}
}
