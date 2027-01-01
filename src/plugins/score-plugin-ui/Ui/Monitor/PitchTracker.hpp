#pragma once
#include <ossia/math/safe_math.hpp>

#include <cmath>

#include <algorithm>
#include <numbers>
#include <span>
#include <vector>

namespace Ui::Monitor
{
//! YIN for the tuner. Each frame must stand on its own: a minimum near the
//! previous period is also a minimum when the player goes up an octave.
class PitchTracker
{
public:
  //! YIN compares two half windows. 85 ms leaves room for two periods of
  //! a flat low B, including the low-pass filter's end margins.
  static std::size_t frameSize(double rate) noexcept
  {
    return std::size_t(std::ceil(rate * 85. / 1000.));
  }

  double operator()(std::span<const float> frame, double rate, double fmax = 2000.)
  {
    if(!ossia::safe_isfinite(rate) || rate <= 0. || frame.size() < 64)
      return 0.;

    // Keep the quadratic search independent of the device rate. Filter
    // before decimating so high partials don't fold into the tuning range.
    const double step = std::max(1., std::round(rate / 16000.));
    if(2 * filterRadius * step + 1 > frame.size())
      return 0.;
    const int stride = int(step);
    if(stride != m_stride)
      designFilter(stride);
    m_decimated.resize(1 + (frame.size() - m_filter.size()) / stride);
    for(std::size_t i = 0; i < m_decimated.size(); ++i)
    {
      float sum = 0.f;
      for(std::size_t j = 0; j < m_filter.size(); ++j)
        sum += frame[i * stride + j] * m_filter[j];
      m_decimated[i] = sum;
    }

    const double period = findPeriod(m_decimated);
    if(period <= 0.)
      return 0.;
    const double hz = rate / stride / period;
    return hz <= fmax ? hz : 0.;
  }

private:
  static double findPeriod(std::span<const float> frame) noexcept
  {
    // Compare the newest half against progressively older samples. Gate
    // on AC energy (-70 dBFS RMS), not on the input's DC offset.
    const std::size_t n = frame.size() / 2;
    if(n < 4)
      return 0.;
    const auto tail = frame.last(n);
    double sum = 0., squares = 0.;
    for(const double v : tail)
    {
      sum += v;
      squares += v * v;
    }
    const double energy = squares - sum * sum / n;
    if(!ossia::safe_isfinite(energy) || energy < n * 1e-7)
      return 0.;

    const auto difference = [](std::span<const float> x, std::size_t lag) {
      const auto* earlier = x.data() - lag;
      float d = 0.f;
      for(std::size_t i = 0; i < x.size(); ++i)
      {
        const float diff = x[i] - earlier[i];
        d += diff * diff;
      }
      return double(d);
    };
    const auto offset
        = [](double a, double b, double c) { return 0.5 * (a - c) / (a + c - 2. * b); };
    double a = 0., b = 0.;
    double cumulative = 0.;
    double threshold = 0.1;
    double period = 0.;
    for(std::size_t lag = 1; lag <= n; ++lag)
    {
      const double c = difference(tail, lag);
      const auto k = lag - 1;
      cumulative += b;
      // YIN's cumulative mean normalized difference at a local minimum.
      // Reject aperiodic frames instead of falling back to the least bad lag.
      if(k >= 2 && b < a && b <= c && cumulative > 0.)
      {
        const double shift = offset(a, b, c);
        const double score = (b - 0.25 * (a - c) * shift) * k / cumulative;
        if(score < threshold)
        {
          period = k + shift;
          // Prefer the first good period, unless a dominant harmonic hid a
          // substantially better match at the fundamental. For short periods
          // the sampling error alone can give a multiple the better score.
          if(score < 0.01 || k < 24)
            break;
          threshold = score * 0.25;
        }
      }
      a = b;
      b = c;
    }
    if(!ossia::safe_isfinite(period) || period < 1.)
      return 0.;

    // Short periods have few samples per cycle. Refine over several cycles
    // to reduce the cents error of parabolic interpolation at high notes.
    // Keep both spans within the newest half: reaching further back than
    // the original match can pull the estimate towards the previous note.
    const auto recent = tail.last(n / 2);
    const double limit = std::min(256., double(n / 2 - 1));
    for(int cycles = 2; cycles * period < limit; cycles *= 2)
    {
      const auto k = std::size_t(std::round(cycles * period));
      const double left = difference(recent, k - 1);
      const double mid = difference(recent, k);
      const double right = difference(recent, k + 1);
      if(mid < left && mid <= right)
        period = (k + offset(left, mid, right)) / cycles;
    }
    return period;
  }

  static constexpr int filterRadius = 6;
  void designFilter(int stride)
  {
    m_stride = stride;
    const int radius = filterRadius * stride;
    m_filter.resize(2 * radius + 1);
    // Hann-windowed sinc, cutoff at 40% of the new Nyquist frequency.
    constexpr double pi = std::numbers::pi;
    for(int i = -radius; i <= radius; ++i)
    {
      const double sinc = i ? std::sin(0.4 * pi * i / stride) / (pi * i) : 0.4 / stride;
      m_filter[i + radius] = sinc * (0.5 + 0.5 * std::cos(pi * i / radius));
    }
  }

  std::vector<float> m_filter, m_decimated;
  int m_stride{};
};
}
