#include <Gfx/Calibration/LedMapping.hpp>
#include <Gfx/Calibration/PairCode.hpp>
#include <ossia/math/safe_math.hpp>

#include <Eigen/Dense>

#include <locale>
#include <utility>

namespace score::gfx::led
{

std::vector<Module> parseModules(std::string_view csv, std::string* error)
{
  std::vector<Module> out;
  if(csv.starts_with("\xEF\xBB\xBF"))
    csv.remove_prefix(3);
  bool first = true;
  std::size_t pos = 0;
  int line = 0;
  while(pos <= csv.size())
  {
    std::size_t end = csv.find('\n', pos);
    if(end == std::string_view::npos)
      end = csv.size();
    std::string l(csv.substr(pos, end - pos));
    pos = end + 1;
    line++;
    if(l.find(';') != std::string::npos)
      std::replace(l.begin(), l.end(), ',', '.');
    for(char& c : l)
      if(c == ',' || c == ';' || c == '\t' || c == '\r')
        c = ' ';
    std::size_t b = l.find_first_not_of(' ');
    if(b == std::string::npos || l[b] == '#')
      continue;
    std::istringstream s(l);
    s.imbue(std::locale::classic());
    std::vector<double> v;
    double d;
    while(s >> d)
      v.push_back(d);
    const bool complete = s.eof();
    if(v.empty() && std::exchange(first, false))
      continue;
    first = false;
    if(v.size() != 16 || !complete)
    {
      if(error)
        *error = "line " + std::to_string(line) + ": " + std::to_string(v.size())
                 + " numbers" + (complete ? "" : " then text")
                 + ", 16 expected (x y w h, then TL TR BL BR xyz)";
      continue;
    }
    const bool inRange = std::all_of(v.begin(), v.begin() + 4, [](double d) {
      return std::abs(d) <= 65536.;
    }) && std::all_of(v.begin() + 4, v.begin() + 16, [](double d) { return ossia::safe_isfinite(d); });
    if(!inRange)
    {
      if(error)
        *error = "line " + std::to_string(line)
                 + ": raster coordinates beyond 65536 or non-finite corners";
      continue;
    }
    Module m;
    m.x = int(v[0]);
    m.y = int(v[1]);
    m.w = int(v[2]);
    m.h = int(v[3]);
    m.tl = Vec3(v[4], v[5], v[6]);
    m.tr = Vec3(v[7], v[8], v[9]);
    m.bl = Vec3(v[10], v[11], v[12]);
    m.br = Vec3(v[13], v[14], v[15]);
    if(m.w > 0 && m.h > 0)
      out.push_back(m);
  }
  return out;
}

Screen boundingScreen(const std::vector<Module>& modules)
{
  Screen s;
  if(modules.empty())
    return s;
  std::vector<Vec3> pts;
  for(const auto& m : modules)
    for(const Vec3& p : {m.tl, m.tr, m.bl, m.br})
      pts.push_back(p);
  Vec3 c = Vec3::Zero();
  for(auto& p : pts)
    c += p;
  c /= double(pts.size());
  auto rows = [](const Module& m) -> Vec3 { return (m.tr - m.tl) + (m.br - m.bl); };
  auto columns = [](const Module& m) -> Vec3 { return (m.tl - m.bl) + (m.tr - m.br); };
  Vec3 n = Vec3::Zero();
  double area = 0.;
  for(const auto& m : modules)
  {
    const Vec3 a = rows(m).cross(columns(m));
    n += a;
    area += a.norm();
  }
  if(!(n.norm() > 1e-6 * area))
  {
    s.single = false;
    n = rows(modules.front()).cross(columns(modules.front()));
  }
  n.normalize();
  const Module* reference = &modules.front();
  double facing = -2.;
  for(const auto& m : modules)
  {
    const double f = rows(m).cross(columns(m)).normalized().dot(n);
    if(f < -0.1)
      s.single = false;
    if(f > facing)
    {
      facing = f;
      reference = &m;
    }
  }
  if(const Vec3 r = rows(modules.front()); (r - r.dot(n) * n).norm() > 0.5 * r.norm())
    reference = &modules.front();
  Vec3 vr = rows(*reference);
  vr = (vr - vr.dot(n) * n).normalized();
  const Vec3 vu = n.cross(vr);
  double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
  for(auto& p : pts)
  {
    x0 = std::min(x0, vr.dot(p - c));
    x1 = std::max(x1, vr.dot(p - c));
    y0 = std::min(y0, vu.dot(p - c));
    y1 = std::max(y1, vu.dot(p - c));
  }
  s.pa = c + x0 * vr + y0 * vu;
  s.pb = c + x1 * vr + y0 * vu;
  s.pc = c + x0 * vr + y1 * vu;
  return s;
}

std::vector<Found> decode(
    const BlinkCode& code, const std::vector<std::vector<float>>& frames, int W, int H,
    const DecodeOptions& opt, const std::vector<float>* positions)
{
  std::vector<Found> out;
  if(W <= 0 || H <= 0 || code.count < 1 || int(frames.size()) < code.frames())
    return out;
  const std::size_t n = std::size_t(W) * H;
  for(int k = 0; k < code.frames(); k++)
    if(frames[k].size() < n)
      return out;
  if(positions && positions->size() < n * 4)
    positions = nullptr;
  struct Pixel
  {
    uint32_t code{};
    float span{}, contrast{};
  };
  std::vector<Pixel> lit(n);
  for(std::size_t i = 0; i < n; i++)
  {
    const double on = frames[0][i], off = frames[1][i];
    const double span = on - off;
    if(!(span >= opt.minSignal))
      continue;
    uint32_t c = 0;
    double minC = 1e9;
    bool ok = true;
    for(int b = 0; b < code.bits && ok; b++)
    {
      const auto bit = paircode::read(
          frames[2 + 2 * b][i], frames[3 + 2 * b][i], span, opt.minContrast);
      ok = bit.clear;
      minC = std::min(minC, double(bit.contrast));
      c = (c << 1) | (bit.one ? 1u : 0u);
    }
    if(ok && c != 0 && int(c) <= code.count)
      lit[i] = {c, float(span), float(minC)};
  }

  struct Blob
  {
    double w{}, u{}, v{}, c{};
    Vec3 p{Vec3::Zero()};
    double pw{};
    int count{};
  };
  std::vector<Blob> brightest(code.count);
  std::vector<double> total(code.count, 0.);
  std::vector<std::size_t> open;
  // Pixels up to two apart belong together: noise leaves gaps in a blob.
  constexpr int gap = 2;
  for(std::size_t start = 0; start < n; start++)
  {
    const uint32_t c = lit[start].code;
    if(c == 0)
      continue;
    Blob B;
    open.assign(1, start);
    lit[start].code = 0;
    while(!open.empty())
    {
      const std::size_t i = open.back();
      open.pop_back();
      const int x = int(i % W), y = int(i / W);
      const double span = lit[i].span;
      B.w += span;
      B.u += span * x;
      B.v += span * y;
      B.c += span * lit[i].contrast;
      B.count++;
      if(positions)
      {
        const float* p = positions->data() + i * 4;
        if(p[3] > 0.f && ossia::safe_isfinite(p[0]) && ossia::safe_isfinite(p[1]) && ossia::safe_isfinite(p[2]))
        {
          B.p += span * Vec3(p[0], p[1], p[2]);
          B.pw += span;
        }
      }
      for(int ny = std::max(0, y - gap); ny <= std::min(H - 1, y + gap); ny++)
        for(int nx = std::max(0, x - gap); nx <= std::min(W - 1, x + gap); nx++)
          if(auto& q = lit[std::size_t(ny) * W + nx]; q.code == c)
          {
            q.code = 0;
            open.push_back(std::size_t(ny) * W + nx);
          }
    }
    total[c - 1] += B.w;
    if(B.w > brightest[c - 1].w)
      brightest[c - 1] = B;
  }
  for(int k = 0; k < code.count; k++)
  {
    const auto& B = brightest[k];
    if(B.count < opt.minPixels || B.w <= 0.)
      continue;
    Found f;
    f.index = k;
    f.u = B.u / B.w;
    f.v = B.v / B.w;
    f.nu = (f.u + 0.5) / W;
    f.nv = (f.v + 0.5) / H;
    f.pixels = B.count;
    f.confidence = B.c / B.w * (B.w / total[k]);
    if(B.pw > 0.)
    {
      f.world = B.p / B.pw;
      f.hasWorld = true;
    }
    out.push_back(f);
  }
  return out;
}
}
