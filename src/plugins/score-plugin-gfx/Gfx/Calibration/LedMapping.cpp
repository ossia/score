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
  struct Acc
  {
    double w{}, u{}, v{}, c{};
    Vec3 p{Vec3::Zero()};
    double pw{};
    int count{};
  };
  std::vector<Acc> acc(code.count);
  for(std::size_t i = 0; i < n; i++)
  {
    const double on = frames[0][i], off = frames[1][i];
    const double span = on - off;
    if(span < opt.minSignal)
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
    if(!ok || c == 0 || int(c) > code.count)
      continue;
    auto& A = acc[c - 1];
    A.w += span;
    A.u += span * double(i % W);
    A.v += span * double(i / W);
    A.c += span * minC;
    A.count++;
    if(positions)
    {
      const float* p = positions->data() + i * 4;
      if(p[3] > 0.f && ossia::safe_isfinite(p[0]) && ossia::safe_isfinite(p[1]) && ossia::safe_isfinite(p[2]))
      {
        A.p += span * Vec3(p[0], p[1], p[2]);
        A.pw += span;
      }
    }
  }
  for(int k = 0; k < code.count; k++)
  {
    const auto& A = acc[k];
    if(A.count < opt.minPixels || A.w <= 0.)
      continue;
    Found f;
    f.index = k;
    f.u = A.u / A.w;
    f.v = A.v / A.w;
    f.nu = (f.u + 0.5) / W;
    f.nv = (f.v + 0.5) / H;
    f.pixels = A.count;
    f.confidence = A.c / A.w;
    if(A.pw > 0.)
    {
      f.world = A.p / A.pw;
      f.hasWorld = true;
    }
    out.push_back(f);
  }
  return out;
}
}
