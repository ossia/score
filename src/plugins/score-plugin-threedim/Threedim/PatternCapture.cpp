#include "PatternCapture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Threedim
{
std::array<std::vector<float>, 3> PatternCapture::gammaTable(float gamma, int size)
{
  std::array<std::vector<float>, 3> t;
  const float g = gamma > 0.f ? gamma : 1.f;
  for(auto& c : t)
  {
    c.resize(std::max(2, size));
    for(std::size_t i = 0; i < c.size(); i++)
      c[i] = std::pow(float(i) / float(c.size() - 1), g);
  }
  return t;
}

void PatternCapture::reset() noexcept
{
  m_w = m_h = 0;
  m_hasPrevious = false;
  m_unchanged = 0;
  m_dark.clear();
  m_lit.clear();
  m_lastSerial = 0;
  m_lastAt = -1e300;
  m_state = State::Done;
}

void PatternCapture::begin(double now, const Options& o)
{
  m_opt = o;
  m_opt.frames = std::max(1, o.frames);
  m_state = State::Settling;
  m_shownAt = now;
  m_taken = 0;
  m_discarded = 0;
  m_accepted = false;
  m_lum.clear();
  m_rgb.clear();
  m_clipped.clear();
}

float PatternCapture::linear(int c, float v) const noexcept
{
  if(!m_opt.linearise)
    return v;
  const auto& t = (*m_opt.linearise)[c];
  if(t.size() < 2)
    return v;
  const float x = std::clamp(v, 0.f, 1.f) * float(t.size() - 1);
  const std::size_t i = std::min(std::size_t(x), t.size() - 2);
  const float f = x - float(i);
  return t[i] + (t[i + 1] - t[i]) * f;
}

uint64_t PatternCapture::signature(const CameraFrame& f) const noexcept
{
  const std::size_t n = std::size_t(f.width) * f.height * 4;
  const std::size_t step = std::max<std::size_t>(1, n / 4096) | 1;
  uint64_t h = 1469598103934665603ull;
  for(std::size_t i = 0; i < n; i += step)
  {
    uint32_t b;
    std::memcpy(&b, f.rgba + i, 4);
    h = (h ^ b) * 1099511628211ull;
  }
  return h;
}

namespace
{
std::size_t sampleStep(std::size_t pixels) noexcept
{
  return std::max<std::size_t>(1, pixels / 4096);
}
}

std::vector<float> PatternCapture::sample(const CameraFrame& f) const
{
  const std::size_t n = std::size_t(f.width) * f.height, step = sampleStep(n);
  std::vector<float> v;
  v.reserve(n / step + 1);
  for(std::size_t i = 0; i < n; i += step)
  {
    const float* p = f.rgba + i * 4;
    v.push_back((linear(0, p[0]) + linear(1, p[1]) + linear(2, p[2])) * (1.f / 3.f));
  }
  return v;
}

bool PatternCapture::levelReached(const CameraFrame& f)
{
  if(m_opt.level == Level::Rise && !m_dark.empty())
  {
    auto v = sample(f);
    if(v.size() != m_dark.size())
      return true;
    int rose = 0, fell = 0;
    for(std::size_t i = 0; i < v.size(); i++)
    {
      rose += v[i] - m_dark[i] > m_opt.levelChange;
      fell += m_dark[i] - v[i] > m_opt.levelChange;
    }
    const int enough = std::max(1, int(v.size() / 200));
    // The reference was taken before the projector got black.
    if(fell - rose >= enough)
      m_dark = std::move(v);
    return rose - fell >= enough;
  }
  if(m_opt.level == Level::Fall && !m_lit.empty())
  {
    const auto v = sample(f);
    if(m_lit.back() >= v.size())
      return true;
    double sum = 0.;
    for(std::size_t i : m_lit)
      sum += v[i];
    return sum / double(m_lit.size()) < m_middle;
  }
  return true;
}

void PatternCapture::keepLevel()
{
  if(m_opt.level != Level::Dark && m_opt.level != Level::Rise)
    return;
  std::vector<float> v;
  for(std::size_t i = 0, step = sampleStep(m_lum.size()); i < m_lum.size(); i += step)
    v.push_back(m_lum[i]);
  m_lit.clear();
  if(m_opt.level == Level::Dark)
  {
    m_dark = std::move(v);
    return;
  }
  if(v.size() != m_dark.size())
    return;
  double sum = 0.;
  for(std::size_t i = 0; i < v.size(); i++)
    if(v[i] - m_dark[i] > m_opt.levelChange)
    {
      m_lit.push_back(i);
      sum += 0.5 * (v[i] + m_dark[i]);
    }
  m_middle = m_lit.empty() ? 0.f : float(sum / double(m_lit.size()));
}

PatternCapture::State PatternCapture::feed(double now, const CameraFrame& f)
{
  m_accepted = false;
  if(m_state == State::Settling)
  {
    if(now - m_shownAt < m_opt.settleMs)
      return m_state;
    m_state = State::Capturing;
    m_waitFrom = now;
    m_sawFrame = false;
  }
  if(m_state != State::Capturing)
    return m_state;

  const bool has = f.rgba && f.width > 0 && f.height > 0;
  const double since = now - m_lastAt;
  uint64_t sig = 0;
  bool fresh = has && (f.serial ? f.serial != m_lastSerial : since >= m_opt.intervalMs);
  if(fresh)
  {
    sig = signature(f);
    fresh = f.serial || since >= m_opt.repeatMs || sig != m_last;
  }
  if(!fresh)
  {
    if(now - m_waitFrom > m_opt.timeoutMs)
      m_state = m_sawFrame ? State::Unchanged : State::NoFrame;
    return m_state;
  }
  m_sawFrame = true;
  if(m_w == 0)
  {
    m_w = f.width;
    m_h = f.height;
  }
  if(f.width != m_w || f.height != m_h)
  {
    m_state = State::SizeChanged;
    return m_state;
  }
  m_lastSerial = f.serial;
  m_lastAt = now;

  if(m_taken == 0 && m_discarded == 0)
  {
    const bool stale = m_opt.requireChange && m_hasPrevious && sig == m_previous;
    const bool waiting = !levelReached(f);
    const double waited = now - m_waitFrom;
    if(stale && !waiting && m_unchanged < m_opt.unchanged
       && waited > std::min(m_opt.unchangedMs, 0.5 * m_opt.timeoutMs))
      m_unchanged++;
    else if(stale || waiting)
    {
      if(waited > m_opt.timeoutMs)
      {
        m_state = State::Unchanged;
        m_unchanged = 0;
      }
      return m_state;
    }
    else
      m_unchanged = 0;
    m_latency = now - m_shownAt;
  }

  if(m_discarded < m_opt.discard)
  {
    m_discarded++;
    m_accepted = true;
    m_last = sig;
    m_waitFrom = now;
    m_sawFrame = false;
    return m_state;
  }
  const std::size_t n = std::size_t(m_w) * m_h;
  if(m_lum.size() != n)
  {
    m_lum.assign(n, 0.f);
    m_clipped.assign(n, 0);
    if(m_opt.rgb)
      m_rgb.assign(n * 3, 0.f);
  }
  for(std::size_t i = 0; i < n; i++)
  {
    const float* p = f.rgba + i * 4;
    m_lum[i] += (linear(0, p[0]) + linear(1, p[1]) + linear(2, p[2])) * (1.f / 3.f);
    if(p[0] >= m_opt.clipLevel || p[1] >= m_opt.clipLevel || p[2] >= m_opt.clipLevel)
      m_clipped[i] = 1;
    if(m_opt.rgb)
      for(int c = 0; c < 3; c++)
        m_rgb[i * 3 + c] += p[c];
  }
  m_accepted = true;
  m_last = sig;
  m_waitFrom = now;
  m_sawFrame = false;
  if(++m_taken < m_opt.frames)
    return m_state;

  const float inv = 1.f / float(m_taken);
  double sum = 0.;
  for(float& v : m_lum)
  {
    v *= inv;
    sum += v;
  }
  for(float& v : m_rgb)
    v *= inv;
  m_mean = n ? float(sum / double(n)) : 0.f;
  keepLevel();
  m_previous = m_last;
  m_hasPrevious = true;
  m_state = State::Done;
  return m_state;
}
}
