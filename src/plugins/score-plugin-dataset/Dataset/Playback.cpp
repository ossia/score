#include "Playback.hpp"

#include <limits>

#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <vector>

namespace Dataset::Playback
{
int64_t medianInterval(const Rows& t, int64_t first, int64_t last)
{
  // Rows at a rate: one row apart, a range of one row too
  if(t.time.empty())
  {
    const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;
    return std::llround(1e9 / rate);
  }
  const int64_t n = last - first;
  if(n <= 0)
    return 0;

  constexpr int64_t max_samples = 65536;
  const int64_t step = std::max<int64_t>(1, n / max_samples);
  std::vector<int64_t> d;
  d.reserve(n / step + 1);
  for(int64_t r = first; r < last; r += step)
    d.push_back(calendar::span(t.time[r], t.time[r + 1], t.calendar));
  auto mid = d.begin() + d.size() / 2;
  std::nth_element(d.begin(), mid, d.end());
  return *mid;
}

Span computeSpan(const Rows& t, RowRange range)
{
  Span s;
  if(t.rows <= 0)
    return s;
  s.first = std::clamp<int64_t>(range.first, 0, t.rows - 1);
  s.last = (range.last < 0 || range.last >= t.rows) ? t.rows - 1 : range.last;
  if(s.last < s.first)
    return Span{};

  // The times of the rows played, relative to the first, and their loop are
  // int64 nanoseconds: a span they do not fit in (292 years; 146 for rows at
  // a rate) plays nothing.
  if(t.time.empty())
  {
    const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;
    s.nsPerRow = 1e9 / rate;
    if(!(double(s.last - s.first + 1) * s.nsPerRow < 0x1p62))
      return Span{};
  }
  else
  {
    s.t0 = t.time[s.first];
    s.shift0 = calendar::shift(s.t0, t.calendar);
    int64_t d{};
    if(subOverflows(t.time[s.last], s.t0, d))
      return Span{};
  }
  s.dataNs = rowTime(t, s, s.last);

  int64_t interval = medianInterval(t, s.first, s.last);
  if(interval <= 0)
  {
    // Rows at the same time: a period that still separates the loops
    const int64_t n = s.last - s.first;
    interval = (n > 0 && s.dataNs > 0) ? std::max<int64_t>(1, s.dataNs / n)
                                       : int64_t(1'000'000'000);
  }
  if(addOverflows(s.dataNs, interval, s.loopNs))
    return Span{};
  return s;
}

int64_t lowerBound(const Rows& t, const Span& s, double ns) noexcept
{
  int64_t lo = s.first, hi = s.last + 1;
  while(lo < hi)
  {
    const int64_t mid = lo + (hi - lo) / 2;
    if(double(rowTime(t, s, mid)) < ns)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

int64_t upperBound(const Rows& t, const Span& s, double ns) noexcept
{
  int64_t lo = s.first, hi = s.last + 1;
  while(lo < hi)
  {
    const int64_t mid = lo + (hi - lo) / 2;
    if(double(rowTime(t, s, mid)) <= ns)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

bool missing(const Rows& t, std::size_t col, int64_t row) noexcept
{
  const auto& c = t.column(col);
  switch(c.storage)
  {
    case Storage::Numeric:
      for(float f : t.numeric(col, row))
        if(!ossia::safe_isnan(f))
          return false;
      return true;
    case Storage::Ragged:
      return t.list(col, row).empty();
    case Storage::Generic: {
      const auto* v = t.any(col, row);
      return !v || !v->valid();
    }
  }
  return true;
}

int64_t findValid(
    const Rows& t, const Span& s, std::size_t col, int64_t row, int dir,
    int64_t limit, Lookback* lb) noexcept
{
  limit = std::min(limit, maxMissingScan);
  // Backwards from a row after the last look back of the column: the rows up
  // to it, then what it found, if still within the limit
  int64_t stop = std::numeric_limits<int64_t>::min();
  const bool cached = lb && dir < 0 && limit == maxMissingScan && lb->col == col
                      && lb->from >= 0 && row >= lb->from;
  if(cached)
    stop = lb->from;
  const int64_t start = row;
  int64_t res = -1;
  bool found = false;
  int64_t k = 0;
  for(; k < limit && row >= s.first && row <= s.last && row > stop; k++, row += dir)
  {
    if(!missing(t, col, row))
    {
      res = row;
      found = true;
      break;
    }
  }
  if(cached && !found && row == stop)
    res = (lb->found >= 0 && start - lb->found < limit) ? lb->found : -1;
  if(lb)
    lb->scanned += k + found;
  if(lb && dir < 0 && limit == maxMissingScan)
  {
    lb->col = col;
    lb->from = start;
    lb->found = res;
  }
  return res;
}

int64_t heldRow(
    const Rows& t, const Span& s, std::size_t col, int64_t row,
    MissingPolicy policy, Lookback* lb) noexcept
{
  if(row < s.first || row > s.last)
    return -1;
  if(!missing(t, col, row))
    return row;
  switch(policy)
  {
    case MissingPolicy::Hold:
    case MissingPolicy::Interpolate:
      return findValid(t, s, col, row - 1, -1, maxMissingScan, lb);
    default:
      return -1;
  }
}

namespace
{
void copyCell(
    const Rows& t, std::size_t col, int64_t row, std::span<float> out) noexcept
{
  const auto v = t.numeric(col, row);
  std::copy_n(v.begin(), std::min(v.size(), out.size()), out.begin());
}

//! The cell of @p row as it is, @p row in @p copied
bool copyRow(
    const Rows& t, std::size_t col, int64_t row, std::span<float> out,
    int64_t* copied) noexcept
{
  copyCell(t, col, row, out);
  if(copied)
    *copied = row;
  return true;
}

//! Linear in time between rows a and b, at time ns.
void between(
    const Rows& t, const Span& s, std::size_t col, int64_t a, int64_t b, double ns,
    std::span<float> out) noexcept
{
  const double ta = double(rowTime(t, s, a));
  const double tb = double(rowTime(t, s, b));
  const float u = tb > ta ? float(std::clamp((ns - ta) / (tb - ta), 0., 1.)) : 0.f;
  const auto va = t.numeric(col, a);
  const auto vb = t.numeric(col, b);
  for(std::size_t k = 0; k < out.size(); k++)
    out[k] = lerp(va[k], vb[k], u);
}

//! The valid row after `from` that ends a gap of at most `maxGap` missing
//! rows after the valid row `a`; -1 when the gap is longer. Looks at no more
//! rows than the gap allows.
int64_t gapEnd(
    const Rows& t, const Span& s, std::size_t col, int64_t a, int64_t from,
    int64_t maxGap) noexcept
{
  const int64_t limit = a + std::clamp<int64_t>(maxGap, 0, maxMissingScan) + 2 - from;
  return limit > 0 ? findValid(t, s, col, from, +1, limit) : -1;
}
}

bool cell(
    const Rows& t, const Span& s, std::size_t col, int64_t row, MissingPolicy policy,
    std::span<float> out, int64_t maxGap, Lookback* lb, int64_t* copied) noexcept
{
  if(copied)
    *copied = -1;
  if(row < s.first || row > s.last || t.column(col).storage != Storage::Numeric)
    return false;
  if(!missing(t, col, row))
    return copyRow(t, col, row, out, copied);

  switch(policy)
  {
    case MissingPolicy::Hold: {
      const int64_t a = findValid(t, s, col, row - 1, -1, maxMissingScan, lb);
      if(a < 0)
        return false;
      return copyRow(t, col, a, out, copied);
    }
    case MissingPolicy::Interpolate: {
      const int64_t a = findValid(t, s, col, row - 1, -1, maxMissingScan, lb);
      if(a < 0)
        return false;
      const int64_t b = gapEnd(t, s, col, a, row + 1, maxGap);
      if(b < 0)
        return copyRow(t, col, a, out, copied);
      between(t, s, col, a, b, double(rowTime(t, s, row)), out);
      return true;
    }
    default:
      return false;
  }
}

bool sample(
    const Rows& t, const Span& s, std::size_t col, double ns, Interpolation interp,
    MissingPolicy policy, std::span<float> out, int64_t maxGap, Lookback* lb,
    int64_t* copied) noexcept
{
  if(copied)
    *copied = -1;
  const auto& c = t.column(col);
  if(c.storage != Storage::Numeric || s.empty())
    return false;

  const int64_t i = rowAt(t, s, ns);
  if(i < s.first)
    return false;

  const bool i_missing = missing(t, col, i);
  if(i_missing
     && (policy == MissingPolicy::Skip || policy == MissingPolicy::Flag
         || policy == MissingPolicy::Hold))
  {
    // Skip and Flag emit nothing for the row; Hold keeps what came before
    if(policy != MissingPolicy::Hold)
      return false;
    const int64_t a = findValid(t, s, col, i - 1, -1, maxMissingScan, lb);
    if(a < 0)
      return false;
    return copyRow(t, col, a, out, copied);
  }

  const int64_t a = i_missing ? findValid(t, s, col, i - 1, -1, maxMissingScan, lb) : i;
  if(a < 0)
    return false;

  const bool step
      = interp == Interpolation::Step || c.type == ossia::val_type::BOOL || i >= s.last;
  if(step)
  {
    if(i_missing)
      return cell(t, s, col, i, policy, out, maxGap, lb, copied);
    return copyRow(t, col, a, out, copied);
  }

  // Across missing rows, as cell(): at most maxGap of them
  int64_t b = i + 1;
  if(i_missing || b > s.last || missing(t, col, b))
    b = policy == MissingPolicy::Interpolate ? gapEnd(t, s, col, a, i + 1, maxGap) : -1;
  if(b < 0)
    return copyRow(t, col, a, out, copied);

  if(interp != Interpolation::Cubic)
  {
    // Linear, or a step over a missing cell being interpolated
    between(t, s, col, a, b, ns, out);
    return true;
  }

  // Neighbours that are missing or at the same time as the segment's ends:
  // the tangent there is the slope of the segment
  const int64_t p0 = (a > s.first && !missing(t, col, a - 1)) ? a - 1 : a;
  const int64_t p3 = (b < s.last && !missing(t, col, b + 1)) ? b + 1 : b;
  const double t0 = double(rowTime(t, s, p0));
  const double ta = double(rowTime(t, s, a));
  const double tb = double(rowTime(t, s, b));
  const double t3 = double(rowTime(t, s, p3));
  const auto va = t.numeric(col, a), vb = t.numeric(col, b);
  if(tb <= ta)
    return copyRow(t, col, a, out, copied);
  const double h = tb - ta;
  const double u = std::clamp((ns - ta) / h, 0., 1.);
  const bool before = ta > t0;
  const bool after = t3 > tb;
  const auto v0 = t.numeric(col, p0), v3 = t.numeric(col, p3);
  for(std::size_t k = 0; k < out.size(); k++)
  {
    const double d = (double(vb[k]) - double(va[k])) / h;
    const double ma = before ? monotoneTangent(
                          (double(va[k]) - double(v0[k])) / (ta - t0), ta - t0, d, h)
                             : d;
    const double mb = after ? monotoneTangent(
                          d, h, (double(v3[k]) - double(vb[k])) / (t3 - tb), t3 - tb)
                            : d;
    out[k] = float(hermite(va[k], vb[k], ma, mb, h, u));
  }
  return true;
}
}
