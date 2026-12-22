#include "EquirectWarp.hpp"

#include <Gfx/Calibration/Blending.hpp>
#include <Gfx/Graph/FloatImageIO.hpp>
#include <Threedim/CalibrationFiles.hpp>

#include <ossia/math/safe_math.hpp>

#include <QtMath>
#include <QFileInfo>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace Threedim
{
using score::gfx::blend::detail::parallelRows;

EquirectWarp equirectWarp(
    const std::vector<float>& d, int width, int height, QRectF src,
    const std::array<double, 9>* R)
{
  EquirectWarp w;
  w.width = width;
  w.height = height;
  const std::size_t n = std::size_t(width) * height;
  w.uv.assign(n * 2, 0.f);
  w.valid.assign(n, 0.f);
  if(d.size() < n * 4 || src.width() <= 0. || src.height() <= 0.)
    return w;

  auto dir = [&](std::size_t i, double& x, double& y, double& z) {
    const float* p = &d[i * 4];
    if(!(p[3] > 0.5f) || !ossia::safe_isfinite(p[0]) || !ossia::safe_isfinite(p[1]) || !ossia::safe_isfinite(p[2]))
      return false;
    const double l = std::sqrt(double(p[0]) * p[0] + double(p[1]) * p[1] + double(p[2]) * p[2]);
    if(!(l > 1e-9))
      return false;
    x = p[0] / l;
    y = p[1] / l;
    z = p[2] / l;
    if(R)
    {
      const auto& r = *R;
      const double rx = r[0] * x + r[1] * y + r[2] * z;
      const double ry = r[3] * x + r[4] * y + r[5] * z;
      const double rz = r[6] * x + r[7] * y + r[8] * z;
      x = rx;
      y = ry;
      z = rz;
    }
    return true;
  };
  // Not a number where there is no direction.
  std::vector<double> lons(n);
  std::vector<std::array<double, 2>> sums(height);
  parallelRows(height, 0, [&](int from, int to) {
    for(int row = from; row < to; row++)
      for(std::size_t i = std::size_t(row) * width; i < std::size_t(row + 1) * width;
          i++)
      {
        double x, y, z;
        if(!dir(i, x, y, z))
        {
          lons[i] = std::numeric_limits<double>::quiet_NaN();
          continue;
        }
        lons[i] = std::atan2(x, -z);
        sums[row][0] += std::sin(lons[i]);
        sums[row][1] += std::cos(lons[i]);
      }
  });
  auto longitude = [&](std::size_t i, double& lon) {
    lon = lons[i];
    return !ossia::safe_isnan(lon);
  };

  auto turn = [&](const auto& loop) {
    double sum = 0., first = 0., prev = 0.;
    int seen = 0;
    for(std::size_t i : loop)
      if(double lon; longitude(i, lon))
      {
        if(seen++ == 0)
          first = lon;
        else
          sum += std::remainder(lon - prev, 2. * M_PI);
        prev = lon;
      }
    return seen > 2 ? std::abs(sum + std::remainder(first - prev, 2. * M_PI)) : 0.;
  };
  // A pole inside the lit area is inside one of its cells; one in a hole of it
  // shows in the turn around the border.
  std::atomic_bool pole{};
  parallelRows(height - 1, 0, [&](int from, int to) {
    for(int y = from; y < to; y++)
      for(int x = 0; x + 1 < width && !pole.load(std::memory_order_relaxed); x++)
      {
        const std::size_t i = std::size_t(y) * width + x;
        const std::array<std::size_t, 4> cell{i, i + 1, i + width + 1, i + width};
        double lon;
        if(std::all_of(cell.begin(), cell.end(), [&](std::size_t k) {
          return longitude(k, lon);
        }) && turn(cell) > M_PI)
          pole.store(true, std::memory_order_relaxed);
      }
  });
  w.enclosesPole = pole;

  int x0 = width, y0 = height, x1 = -1, y1 = -1;
  for(int y = 0; y < height; y++)
    for(int x = 0; x < width; x++)
      if(double lon; longitude(std::size_t(y) * width + x, lon))
      {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
      }
  if(x1 > x0 && y1 > y0 && !w.enclosesPole)
  {
    std::vector<std::size_t> ring;
    for(int x = x0; x <= x1; x++)
      ring.push_back(std::size_t(y0) * width + x);
    for(int y = y0 + 1; y <= y1; y++)
      ring.push_back(std::size_t(y) * width + x1);
    for(int x = x1 - 1; x >= x0; x--)
      ring.push_back(std::size_t(y1) * width + x);
    for(int y = y1 - 1; y > y0; y--)
      ring.push_back(std::size_t(y) * width + x0);
    w.enclosesPole = turn(ring) > M_PI;
  }

  double s = 0., c = 0.;
  for(const auto& row : sums)
  {
    s += row[0];
    c += row[1];
  }
  const double ref = (s != 0. || c != 0.) ? std::atan2(s, c) : 0.;

  parallelRows(height, 0, [&](int from, int to) {
    for(std::size_t i = std::size_t(from) * width; i < std::size_t(to) * width; i++)
    {
      double x, y, z;
      if(!dir(i, x, y, z))
        continue;
      double dl = lons[i] - ref;
      dl -= 2. * M_PI * std::floor((dl + M_PI) / (2. * M_PI));
      const double lon = ref + dl;
      const double lat = std::asin(std::clamp(y, -1., 1.));
      const double u = lon / (2. * M_PI) + 0.5;
      const double v = 0.5 - lat / M_PI;
      w.uv[i * 2] = float((u - src.x()) / src.width());
      w.uv[i * 2 + 1] = float((v - src.y()) / src.height());
      w.valid[i] = 1.f;
    }
  });
  return w;
}

bool savePointsMap(
    const QString& base, const std::vector<float>& points, int width, int height,
    QString* error)
{
  const std::size_t n = std::size_t(width) * height;
  if(width <= 0 || height <= 0 || points.size() < n * 4)
  {
    if(error)
      *error = QStringLiteral("empty points map");
    return false;
  }
  if(!parseJsonFile(base + QStringLiteral(".json"), error))
    return false;
  score::gfx::FloatImage xyz, valid;
  xyz.width = valid.width = width;
  xyz.height = valid.height = height;
  xyz.channels = 3;
  valid.channels = 1;
  xyz.data.resize(n * 3);
  valid.data.resize(n);
  for(std::size_t i = 0; i < n; i++)
  {
    const float* p = &points[i * 4];
    const bool ok = p[3] > 0.5f && ossia::safe_isfinite(p[0]) && ossia::safe_isfinite(p[1])
                    && ossia::safe_isfinite(p[2]);
    for(int c = 0; c < 3; c++)
      xyz.data[i * 3 + c] = ok ? p[c] : 0.f;
    valid.data[i] = ok ? 1.f : 0.f;
  }
  const QString map = base + QStringLiteral(".points.pfm");
  const QString mask = score::gfx::validMapPath(map);
  if(!score::gfx::writePFM(map, xyz, error) || !score::gfx::writePFM(mask, valid, error))
    return false;
  return listCalibrationFiles(
      base, {QFileInfo{map}.fileName(), QFileInfo{mask}.fileName()}, error);
}

bool saveEquirectWarp(const QString& base, const EquirectWarp& w, QString* error)
{
  const std::size_t n = std::size_t(w.width) * w.height;
  if(w.width <= 0 || w.height <= 0 || w.uv.size() < n * 2 || w.valid.size() < n)
  {
    if(error)
      *error = QStringLiteral("empty warp");
    return false;
  }
  if(w.enclosesPole)
  {
    if(error)
      *error = QStringLiteral(
          "%1 goes round a pole of the canvas: no equirectangular warp is continuous "
          "there, use its points map")
                   .arg(base);
    return false;
  }
  if(!parseJsonFile(base + QStringLiteral(".json"), error))
    return false;
  score::gfx::FloatImage uv;
  uv.width = w.width;
  uv.height = w.height;
  uv.channels = 3;
  uv.data.assign(n * 3, 0.f);
  for(std::size_t i = 0; i < n; i++)
  {
    uv.data[i * 3] = w.uv[i * 2];
    uv.data[i * 3 + 1] = w.uv[i * 2 + 1];
  }
  score::gfx::FloatImage valid;
  valid.width = w.width;
  valid.height = w.height;
  valid.channels = 1;
  valid.data = w.valid;
  const QString map = base + QStringLiteral(".warp.pfm");
  const QString mask = score::gfx::validMapPath(map);
  if(!score::gfx::writePFM(map, uv, error) || !score::gfx::writePFM(mask, valid, error))
    return false;

  return listCalibrationFiles(
      base, {QFileInfo{map}.fileName(), QFileInfo{mask}.fileName()}, error);
}
}
