#include "PatternCapture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace Threedim
{
namespace
{
float linearOf(const CameraTable* table, int c, float v) noexcept
{
  if(!table)
    return v;
  const auto& t = (*table)[c];
  if(t.size() < 2)
    return std::clamp(v, 0.f, 1.f);
  const float x = std::clamp(v, 0.f, 1.f) * float(t.size() - 1);
  const std::size_t i = std::min(std::size_t(x), t.size() - 2);
  const float f = x - float(i);
  return t[i] + (t[i + 1] - t[i]) * f;
}

float luminanceOf(const CameraTable* t, const float* p) noexcept
{
  return (linearOf(t, 0, p[0]) + linearOf(t, 1, p[1]) + linearOf(t, 2, p[2])) * (1.f / 3.f);
}

//! Adds a frame to the sum of its luminance, and marks its clipped pixels.
void addLuminance(
    const CameraTable* table, const CameraFrame& f, float clip, std::vector<float>& lum,
    std::vector<uint8_t>& clipped)
{
  const std::size_t n = std::size_t(f.width) * f.height;
  float* l = lum.data();
  uint8_t* c = clipped.data();
  const float* p = f.rgba;
  if(table && (*table)[0].empty() && (*table)[1].empty() && (*table)[2].empty())
  {
    for(std::size_t i = 0; i < n; i++, p += 4)
    {
      const float r = std::min(std::max(p[0], 0.f), 1.f);
      const float g = std::min(std::max(p[1], 0.f), 1.f);
      const float b = std::min(std::max(p[2], 0.f), 1.f);
      l[i] += (r + g + b) * (1.f / 3.f);
      c[i] |= uint8_t((p[0] >= clip) | (p[1] >= clip) | (p[2] >= clip));
    }
    return;
  }
  for(std::size_t i = 0; i < n; i++, p += 4)
  {
    l[i] += luminanceOf(table, p);
    c[i] |= uint8_t((p[0] >= clip) | (p[1] >= clip) | (p[2] >= clip));
  }
}
}

CameraTable PatternCapture::gammaTable(float gamma, int size)
{
  CameraTable t;
  const float g = gamma > 0.f ? gamma : 1.f;
  if(g == 1.f)
    return t;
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
  m_lit = {};
  m_lastSample.clear();
  m_change.clear();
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
  m_lastSample.clear();
  m_change.clear();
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
    v.push_back(luminanceOf(m_opt.linearise, p));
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
  if(m_opt.level == Level::Fall && !m_lit.pixels.empty())
  {
    const auto v = sample(f);
    if(m_lit.pixels.back() >= v.size())
      return true;
    double sum = 0.;
    for(std::size_t i : m_lit.pixels)
      sum += v[i];
    return sum / double(m_lit.pixels.size()) < m_middle;
  }
  return true;
}

void PatternCapture::keepLevel()
{
  if(m_opt.level != Level::Dark && m_opt.level != Level::Rise)
    return;
  std::vector<float> v;
  const std::size_t step = sampleStep(m_lum.size());
  for(std::size_t i = 0; i < m_lum.size(); i += step)
    v.push_back(m_lum[i]);
  m_lit = {};
  if(m_opt.level == Level::Dark)
  {
    m_dark = std::move(v);
    return;
  }
  if(v.size() != m_dark.size())
    return;
  double sum = 0., span = 0., change = 0.;
  for(std::size_t i = 0; i < v.size(); i++)
    if(v[i] - m_dark[i] > m_opt.levelChange)
    {
      m_lit.pixels.push_back(i);
      m_lit.dark.push_back(m_dark[i]);
      m_lit.bright.push_back(v[i]);
      sum += 0.5 * (v[i] + m_dark[i]);
      span += v[i] - m_dark[i];
      if(i < m_change.size())
        change += m_change[i];
    }
  m_middle = m_lit.pixels.empty() ? 0.f : float(sum / double(m_lit.pixels.size()));
  m_lit.noise = m_change.empty() || !(span > 0.) ? 0.f : float(change / span);
}

void PatternCapture::keepNoise(const CameraFrame& f)
{
  if(m_opt.level != Level::Rise)
    return;
  auto v = sample(f);
  if(v.size() == m_lastSample.size())
  {
    m_change.resize(v.size());
    for(std::size_t i = 0; i < v.size(); i++)
      m_change[i] = std::abs(v[i] - m_lastSample[i]);
  }
  m_lastSample = std::move(v);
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

  keepNoise(f);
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
  addLuminance(m_opt.linearise, f, m_opt.clipLevel, m_lum, m_clipped);
  if(m_opt.rgb)
    for(std::size_t i = 0; i < n; i++)
      for(int c = 0; c < 3; c++)
        m_rgb[i * 3 + c] += f.rgba[i * 4 + c];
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

namespace
{
//! How much of b is in f, whose own image is a, as measured on all pixels:
//! 0 = none.
double share(
    const std::vector<float>& f, const std::vector<float>& a, const std::vector<float>& b)
{
  double num = 0., den = 0.;
  for(std::size_t i = 0; i < a.size(); i++)
  {
    const double d = double(b[i]) - a[i];
    num += (double(f[i]) - a[i]) * d;
    den += d * d;
  }
  return den > 0. ? num / den : 0.;
}

//! How much more of b the frame f holds than the mean of n frames. Measured from
//! the mean of them all, which the noise of f - mean does not correlate with.
double added(
    const std::vector<float>& mean, std::size_t n, const std::vector<float>& f,
    const std::vector<float>& b)
{
  std::vector<float> all(mean.size());
  for(std::size_t i = 0; i < all.size(); i++)
    all[i] = mean[i] + (f[i] - mean[i]) / float(n + 1);
  return share(f, all, b) * double(n + 1) / double(n);
}
}

bool mayBeInverse(
    const LitPixels& lit, const std::vector<float>& a, const std::vector<float>& b,
    bool waves)
{
  const std::size_t n = a.size(), step = sampleStep(n);
  if(b.size() != n)
    return false;
  // Weighted by the light a pixel gets: a dim one is mostly noise and stray light.
  double m = 0., same = 0., sx = 0., sy = 0., sxx = 0., syy = 0., sxy = 0.;
  for(std::size_t j = 0; j < lit.pixels.size(); j++)
  {
    const std::size_t i = lit.pixels[j] * step;
    if(i >= n)
      return false;
    const float span = lit.bright[j] - lit.dark[j];
    const float x = a[i] - lit.dark[j], y = b[i] - lit.dark[j];
    const double w = double(span) * span, p = x / span, q = y / span;
    if((p > 0.88 && q > 0.88) || (p < 0.12 && q < 0.12))
      same += w;
    m += w;
    sx += w * p;
    sy += w * q;
    sxx += w * p * p;
    syy += w * q * q;
    sxy += w * p * q;
  }
  if(same > 0.05 * m)
    return false;
  return !waves
         || m * sxy - sx * sy < -0.5 * std::sqrt((m * sxx - sx * sx) * (m * syy - sy * sy));
}

float quarterError(
    const LitPixels& lit, const std::array<const std::vector<float>*, 4>& waves)
{
  const std::size_t n = waves[0]->size(), step = sampleStep(n);
  for(auto* w : waves)
    if(w->size() != n)
      return 1e9f;
  // Of c = 0 - 2, s = 1 - 3 and r = (0 + 2) - (1 + 3): r is 0 unless one of the four
  // is brighter, or holds some of another.
  double m = 0., c = 0., s = 0., r = 0., cc = 0., ss = 0., cs = 0., rc = 0., rs = 0.;
  for(std::size_t j = 0; j < lit.pixels.size(); j++)
  {
    const std::size_t i = lit.pixels[j] * step;
    if(i >= n)
      return 1e9f;
    const float span = lit.bright[j] - lit.dark[j];
    const double w = double(span) * span;
    double p[4];
    for(int k = 0; k < 4; k++)
      p[k] = ((*waves[k])[i] - lit.dark[j]) / span;
    const double C = p[0] - p[2], S = p[1] - p[3], R = p[0] + p[2] - p[1] - p[3];
    m += w;
    c += w * C;
    s += w * S;
    r += w * R;
    cc += w * C * C;
    ss += w * S * S;
    cs += w * C * S;
    rc += w * R * C;
    rs += w * R * S;
  }
  if(!(m > 0.))
    return 0.f;
  const double vc = cc / m - c * c / (m * m), vs = ss / m - s * s / (m * m),
               vcs = cs / m - c * s / (m * m), vrc = rc / m - r * c / (m * m),
               vrs = rs / m - r * s / (m * m), det = vc * vs - vcs * vcs;
  if(!(det > 1e-3 * (vc + vs) * (vc + vs)))
    return 1e9f;
  const double onC = (vrc * vs - vrs * vcs) / det, onS = (vrs * vc - vrc * vcs) / det;
  const double amplitude = std::sqrt(vc + vs);
  const double offset = r / m / amplitude, gain = std::log(vc / vs) / 2.;
  return float(std::max({std::abs(offset), std::hypot(onC, onS), std::abs(gain)}));
}

void PatternStream::begin(const LitPixels& lit, const Options& o)
{
  m_opt = o;
  m_opt.frames = std::max(1, o.frames);
  m_opt.hold = std::max({4, m_opt.frames + 1, o.hold});
  m_lit = lit;
  double span = 0.;
  for(std::size_t i = 0; i < lit.pixels.size(); i++)
    span += lit.bright[i] - lit.dark[i];
  m_span = float(std::max(span, 1e-9));
  m_state = lit.pixels.empty() ? State::Broken : State::Running;
  m_reason = lit.pixels.empty() ? "no pixel is lit" : "";
  m_w = m_h = 0;
  m_shown.clear();
  m_captured.clear();
  m_before = {};
  m_before.id = -1;
  m_before.placed = true;
  m_before.sum = lit.dark;
  m_before.count = 1;
  m_now = {};
  m_previous = lit.dark;
  m_finished = m_measured = false;
  m_reads = m_unchanged = m_gaps = 0;
  m_serial = 0;
  m_lastAt = m_interval = m_latency = m_lag = 0.;
}

void PatternStream::shown(int id, double now, Need need)
{
  m_shown.push_back({id, now, need.share});
  m_hold = std::max(m_opt.hold, need.hold);
  m_shownAt = now;
  m_reads = 0;
  m_finished = false;
}

bool PatternStream::wantsNext() const noexcept
{
  return m_state == State::Running && m_reads >= m_hold;
}

void PatternStream::fail(const char* why)
{
  m_state = State::Broken;
  m_reason = why;
}

std::vector<float> PatternStream::sample(const CameraFrame& f) const
{
  const std::size_t n = std::size_t(f.width) * f.height, step = sampleStep(n);
  std::vector<float> v;
  v.reserve(m_lit.pixels.size());
  for(std::size_t i : m_lit.pixels)
    v.push_back(i * step < n ? luminanceOf(m_opt.linearise, f.rgba + i * step * 4) : 0.f);
  return v;
}

float PatternStream::distance(const std::vector<float>& a, const std::vector<float>& b) const
{
  double d = 0.;
  for(std::size_t i = 0; i < a.size(); i++)
    d += std::abs(a[i] - b[i]);
  return float(d / m_span);
}

bool PatternStream::complete(const Piece& p) const noexcept
{
  // The first frame is only known to be whole from the second one.
  return p.placed && int(p.samples.size()) >= std::max(2, m_opt.frames);
}

void PatternStream::open(double now, const CameraFrame& f, std::vector<float> s)
{
  std::vector<float> lum = std::move(m_now.luminance);
  std::vector<uint8_t> clipped = std::move(m_now.clipped);
  const bool same = !m_now.samples.empty() && !m_now.placed;
  const double from = same ? m_now.from : now;
  m_now = {};
  m_now.from = from;
  m_now.whole = now;
  m_now.luminance = std::move(lum);
  m_now.clipped = std::move(clipped);
  take(f, std::move(s));
}

void PatternStream::take(const CameraFrame& f, std::vector<float> s)
{
  const std::size_t n = std::size_t(m_w) * m_h;
  auto& p = m_now;
  if(p.samples.empty())
  {
    p.luminance.assign(n, 0.f);
    p.clipped.assign(n, 0);
    p.sum.assign(s.size(), 0.f);
    p.count = 0;
  }
  if(p.count < m_opt.frames)
  {
    addLuminance(m_opt.linearise, f, m_opt.clipLevel, p.luminance, p.clipped);
    p.count++;
  }
  for(std::size_t i = 0; i < s.size(); i++)
    p.sum[i] += (s[i] - p.sum[i]) / float(p.samples.size() + 1);
  p.samples.push_back(std::move(s));
}

bool PatternStream::place()
{
  if(m_shown.empty())
  {
    fail("the image changed with no new pattern");
    return false;
  }
  // A longer change may hide a whole pattern.
  if(m_now.whole - m_now.from > 0.75 * m_opt.hold * m_interval)
  {
    fail("the image kept changing");
    return false;
  }
  const double lag = m_now.from - m_shown.front().at;
  if(!m_measured)
  {
    float level = 0.f, middle = 0.f;
    for(std::size_t i = 0; i < m_now.sum.size(); i++)
    {
      level += m_now.sum[i];
      middle += 0.5f * (m_lit.bright[i] + m_lit.dark[i]);
    }
    if(!(level > middle) || lag <= 0. || lag > m_opt.maxLatencyMs)
    {
      fail("the bright pattern did not come");
      return false;
    }
    m_measured = true;
    m_latency = m_lag = lag;
  }
  else if(std::abs(lag - m_lag) > 0.45 * m_opt.hold * m_interval)
  {
    fail("a pattern came early or late");
    return false;
  }
  else
    m_lag += 0.25 * (lag - m_lag);
  m_now.id = m_shown.front().id;
  m_now.share = m_shown.front().share;
  m_now.placed = true;
  m_shown.pop_front();
  return true;
}

void PatternStream::deliver(Piece& p)
{
  if(p.id >= 0 && p.missed)
    m_captured.push_back({p.id, true, {}, {}});
  else if(p.id >= 0)
  {
    const float inv = 1.f / float(std::max(1, p.count));
    for(float& v : p.luminance)
      v *= inv;
    m_captured.push_back({p.id, false, std::move(p.luminance), std::move(p.clipped)});
  }
  p.id = -1;
}

bool PatternStream::follow(float still)
{
  if(distance(m_now.sum, m_before.sum) <= 2.f * still)
  {
    fail("the image flickered");
    return false;
  }
  if(!place())
    return false;
  m_unchanged = 0;
  // Nor of the one after.
  if(m_before.id >= 0)
    for(const auto& t : m_before.samples)
      if(std::abs(share(t, m_before.sum, m_now.sum)) > m_before.share)
        m_before.missed = true;
  deliver(m_before);
  return true;
}

void PatternStream::feed(double now, const CameraFrame& f)
{
  if(m_state != State::Running)
    return;
  if(!f.rgba || f.width <= 0 || f.height <= 0 || f.serial == m_serial)
  {
    if(now - std::max(m_lastAt, m_shownAt) > m_opt.timeoutMs)
      fail("no camera frame");
    return;
  }
  if(m_w == 0)
  {
    m_w = f.width;
    m_h = f.height;
  }
  if(f.width != m_w || f.height != m_h)
    return fail("the camera size changed");
  if(m_lastAt > 0.)
  {
    const double gap = now - m_lastAt;
    m_interval += (gap - m_interval) / std::min(++m_gaps, 10);
  }
  m_serial = f.serial;
  m_lastAt = now;
  m_reads++;

  auto s = sample(f);
  const float still = std::min(0.08f, 2.5f * m_lit.noise + 0.003f);
  const bool moved = distance(s, m_previous) > still;
  m_previous = s;

  if(moved)
  {
    if(!m_now.placed && m_now.still > 0)
    {
      // It never settled.
      if(!follow(still))
        return;
      m_now.missed = true;
    }
    if(m_now.placed)
    {
      m_now.missed = m_now.missed || !complete(m_now);
      m_before = std::exchange(m_now, {});
    }
    open(now, f, std::move(s));
    return;
  }

  if(m_now.samples.empty())
  {
    // Still the dark image from before the first pattern.
    if(!m_shown.empty() && !m_measured && now - m_shown.front().at > m_opt.maxLatencyMs)
      fail("the bright pattern did not come");
    return;
  }

  // The frames of a pattern hold nothing of the one before.
  m_now.still++;
  const float limit = m_now.placed      ? m_now.share
                      : m_shown.empty() ? Need{}.share
                                        : m_shown.front().share;
  if(!complete(m_now)
     && std::abs(added(m_now.sum, m_now.samples.size(), s, m_before.sum)) > limit)
  {
    const Piece p{
        .id = m_now.id, .from = m_now.from, .whole = m_now.whole, .still = m_now.still,
        .share = m_now.share, .placed = m_now.placed, .unchanged = m_now.unchanged};
    open(now, f, std::move(s));
    m_now.id = p.id;
    m_now.from = p.from;
    m_now.whole = p.whole;
    m_now.still = p.still;
    m_now.share = p.share;
    m_now.placed = p.placed;
    m_now.unchanged = p.unchanged;
    return;
  }
  if(!complete(m_now))
    take(f, std::move(s));

  if(!m_now.placed && m_now.samples.size() >= 2)
  {
    if(!follow(still))
      return;
  }
  if(!complete(m_now))
    return;
  if(m_shown.empty())
  {
    if(m_finished)
      deliver(m_now);
    return;
  }
  // A pattern may look like the one before from where the camera is.
  if(m_measured && now >= m_shown.front().at + m_lag + m_interval)
  {
    if(++m_unchanged > m_opt.unchanged)
      return fail("the image stopped changing");
    deliver(m_now);
    m_now = {};
    open(now, f, m_previous);
    m_now.id = m_shown.front().id;
    m_now.share = m_shown.front().share;
    m_now.placed = m_now.unchanged = true;
    m_shown.pop_front();
  }
}
}
