#include <Curve/Settings/CurveSettingsModel.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>
#include "RecordedCurves.hpp"

#include <Curve/CurveModel.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Segment/Linear/LinearSegment.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Automation/AutomationModel.hpp>

#include <Recording/Takes/RecordedValues.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>

namespace Recording
{
CurveOptions CurveOptions::from(const Curve::Settings::Model& settings)
{
  CurveOptions c;
  c.stepped = settings.getCurveMode() == Curve::Settings::Mode::Parameter;
  c.simplify = settings.getSimplify();
  c.simplificationRatio = settings.getSimplificationRatio();
  return c;
}

namespace
{
//! `number(e)`: the number of the event e a curve goes through, if any
template <typename Number>
std::optional<RecordedCurve> curveOfNumbers(
    const std::vector<ValueTake::Event>& events, int64_t start, int64_t end,
    CurveOptions options, Number number)
{
  constexpr double flicks_per_msec = ossia::flicks_per_millisecond<double>;
  const double length = double(end - start) / flicks_per_msec;

  // In the order of their dates: values of one tick may come in another.
  // Most takes are in order already, and are read as they are.
  std::vector<const ValueTake::Event*> sorted;
  if(!std::ranges::is_sorted(events, {}, &ValueTake::Event::date))
  {
    sorted.reserve(events.size());
    for(const auto& e : events)
      sorted.push_back(&e);
    std::ranges::stable_sort(sorted, {}, [](const ValueTake::Event* e) { return e->date; });
  }
  const auto for_each_event = [&](auto&& f) {
    if(sorted.empty())
      for(const auto& e : events)
        f(e);
    else
      for(const auto* e : sorted)
        f(*e);
  };

  // The points in milliseconds from the start, read from the values as they
  // go into the segment: they are not copied before
  std::size_t count = 0;
  std::optional<double> first;
  for_each_event([&](const ValueTake::Event& e) {
    // Not a number, or not a finite one: no point there
    if(const auto v = number(e))
      if(count++ == 0)
        first = *v;
  });
  if(!first)
    return std::nullopt;

  Curve::SegmentData data;
  data.id = Id<Curve::SegmentModel>{0};
  data.start = {0., 0.};
  data.end = {1., 1.};
  data.specificSegmentData = QVariant::fromValue(Curve::PointArraySegmentData{
      0., length, *first, *first, std::make_shared<Curve::PointArraySamples>()});
  Curve::PointArraySegment seg{data, nullptr};
  seg.reserve((options.stepped ? count * 2 : count) + 2);

  // The first value from the start
  seg.addPoint(0., *first);
  double prev_x = 0., prev_y = *first;
  for_each_event([&](const ValueTake::Event& e) {
    const auto v = number(e);
    if(!v)
      return;
    const double x = std::clamp(double(e.date - start) / flicks_per_msec, 0., length);
    // A value holds until just before the next one, which plays from its date
    if(options.stepped && x > prev_x)
      if(const double before = std::nextafter(x, prev_x); before > prev_x)
        seg.addPoint(before, prev_y);
    seg.addPoint(x, *v);
    prev_x = x;
    prev_y = *v;
  });
  // The last one up to the end
  if(length > prev_x)
    seg.addPoint(length, prev_y);

  if(options.simplify && options.simplificationRatio > 0.)
    seg.simplify(options.simplificationRatio);

  RecordedCurve c;
  c.min = seg.min();
  c.max = seg.max();
  // As a curve imported from a file: segments that can be edited, or one
  // sampled segment for more points than can be edited one by one, which is
  // this one, its samples handed over
  if(seg.points().size() > options.editableMax)
  {
    c.segments.push_back(seg.sharedSegmentData());
    return c;
  }
  auto pts = seg.mappedPoints();
  // Points apart in milliseconds can be at the same place of [0, 1]: a jump
  // there, made as a sampled curve makes it, so that the value after plays
  // from that place on and not one step later.
  {
    std::size_t out = 0;
    for(std::size_t i = 0; i < pts.size(); i++)
    {
      if(out > 0 && pts[out - 1].x() >= pts[i].x())
      {
        const double before
            = std::nextafter(pts[i].x(), -std::numeric_limits<double>::infinity());
        if(out == 1 || pts[out - 2].x() >= before)
        {
          pts[out - 1].setY(pts[i].y());
          continue;
        }
        pts[out - 1].setX(before);
      }
      pts[out++] = pts[i];
    }
    pts.resize(out);
  }
  c.segments = Curve::curveFromPoints(
      pts, options.editableMax, Curve::EditableSegments::Power);
  if(c.segments.empty())
    return std::nullopt;
  return c;
}
}

std::optional<RecordedCurve> curveOf(
    const std::vector<ValueTake::Event>& events, int component, int64_t start,
    int64_t end, CurveOptions options)
{
  if(end <= start || component < 0)
    return std::nullopt;
  return curveOfNumbers(events, start, end, options, [component](const ValueTake::Event& e) {
    return numberOf(e.value, component);
  });
}

std::optional<RecordedCurve> curveOf(
    const std::vector<ValueTake::Event>& events, std::span<const std::size_t> counts,
    int component, int64_t start, int64_t end, CurveOptions options)
{
  if(end <= start || component < 0 || counts.size() != events.size())
    return std::nullopt;
  const auto* first = events.data();
  return curveOfNumbers(
      events, start, end, options, [component, counts, first](const ValueTake::Event& e) {
    return numberOf(e.value, component, counts[std::size_t(&e - first)]);
  });
}

std::optional<RecordedCurve> spliceCurve(
    const Automation::ProcessModel& into, const std::vector<ValueTake::Event>& events,
    int component, int64_t start, int64_t end, CurveOptions options)
{
  return spliceCurve(into, events, component, {{start, end}}, options);
}

std::vector<std::pair<int64_t, int64_t>> touchedSpans(
    const std::vector<ValueTake::Event>& events, int64_t start, int64_t end,
    int64_t release)
{
  // In the order of their dates: values of one tick may come in another
  std::vector<int64_t> dates;
  dates.reserve(events.size());
  for(const auto& e : events)
    dates.push_back(e.date);
  std::sort(dates.begin(), dates.end());
  std::vector<std::pair<int64_t, int64_t>> spans;
  for(const int64_t date : dates)
  {
    const int64_t d = std::clamp(date, start, end);
    const int64_t until = std::min(end, d + release);
    if(!spans.empty() && d <= spans.back().second)
      spans.back().second = std::max(spans.back().second, until);
    else
      spans.emplace_back(d, std::max(until, d));
  }
  return spans;
}

namespace
{
//! Of a segment of a curve whose values `lo + y * (hi - lo)` become
//! `(value - min) / span`: y' = a * y + b. A sampled segment's samples are
//! mapped through its own range, which is changed rather than the samples.
void rescale(Curve::SegmentData& d, double a, double b)
{
  d.start.setY(a * d.start.y() + b);
  d.end.setY(a * d.end.y() + b);
  if(d.type != Metadata<ConcreteKey_k, Curve::PointArraySegment>::get())
    return;
  if(std::abs(a) < 1e-15)
  {
    // From a range of a single value: its samples all play it
    d.type = Metadata<ConcreteKey_k, Curve::LinearSegment>::get();
    d.specificSegmentData = QVariant::fromValue(Curve::LinearSegmentData{});
    return;
  }
  auto dat = d.specificSegmentData.value<Curve::PointArraySegmentData>();
  const double span = dat.max_y - dat.min_y;
  if(std::abs(span) < 1e-15)
    return;
  // (v - min') / span' = a (v - min) / span + b
  const double newSpan = span / a;
  dat.min_y = dat.min_y - b * newSpan;
  dat.max_y = dat.min_y + newSpan;
  d.specificSegmentData = QVariant::fromValue(std::move(dat));
}
}

std::optional<RecordedCurve> spliceCurve(
    const Automation::ProcessModel& into, const std::vector<ValueTake::Event>& events,
    int component, std::vector<std::pair<int64_t, int64_t>> spans, CurveOptions options)
{
  const double duration = double(into.duration().impl);
  std::erase_if(spans, [](auto& sp) { return sp.second < sp.first; });
  if(duration <= 0. || spans.empty() || component < 0)
    return std::nullopt;
  std::sort(spans.begin(), spans.end());
  const bool loops = into.loops() && into.loopDuration().impl > 0;
  const int64_t loop = into.loopDuration().impl;
  const int64_t offset = into.startOffset().impl;
  // A single span takes what came before it, held from its start
  const bool single = spans.size() == 1;

  // In a loop, a date and one a loop later are the same place of the curve:
  // the last loop's worth of what was recorded is kept, the latest at each
  // place, cut where the loop wraps. Each piece is dated in its own lap.
  struct Piece
  {
    int64_t start{}, end{};
    int64_t lap{};
    //! It starts where its span does
    bool first{};
  };
  std::vector<Piece> pieces;
  {
    const int64_t from = loops ? spans.back().second - loop : spans.front().first;
    for(std::size_t k = 0; k < spans.size(); k++)
    {
      int64_t a = std::max(spans[k].first, from);
      const int64_t b = spans[k].second;
      if(b < a)
        continue;
      do
      {
        // The start of the lap a is in, below it for a negative date too
        const int64_t lap
            = !loops ? 0 : (a >= 0 ? a / loop : -((-a + loop - 1) / loop)) * loop;
        const int64_t e = loops ? std::min(b, lap + loop) : b;
        pieces.push_back({a, e, lap, a == spans[k].first});
        a = e;
      } while(loops && a < b);
    }
  }
  const auto x_in = [&](const Piece& p, int64_t date) {
    return std::clamp(double(date - p.lap + offset) / duration, 0., 1.);
  };
  std::sort(pieces.begin(), pieces.end(), [&](const Piece& l, const Piece& r) {
    return x_in(l, l.start) < x_in(r, r.start);
  });

  // The automation's curve, as values
  const double lo = into.min(), hi = into.max();
  const auto value = [&](double y) { return lo + y * (hi - lo); };
  const auto& segs = into.curve().sortedSegments();
  const auto existing_at = [&](double x) {
    for(auto* seg : segs)
      if(x >= seg->start().x() && x <= seg->end().x())
        return value(seg->valueAt(x));
    if(!segs.empty())
      return x < segs.front()->start().x() ? value(segs.front()->start().y())
                                           : value(segs.back()->end().y());
    return lo;
  };

  //! A point the new curve goes through. `run`: a recorded value or a sample
  //! of a sampled segment, which a run of may become a sampled segment again
  struct Point
  {
    double x{}, v{};
    bool run{};
  };
  // The existing curve, as points: a sampled segment by its samples, so that
  // what a span does not reach of it keeps every one of them
  std::vector<Point> existing;
  for(auto* seg : segs)
  {
    const double sx = seg->start().x(), ex = seg->end().x();
    if(auto* sampled = qobject_cast<const Curve::PointArraySegment*>(seg))
    {
      existing.push_back({sx, value(seg->start().y()), false});
      for(const auto& p : sampled->mappedPoints())
        if(p.x() > sx && p.x() < ex)
          existing.push_back({p.x(), value(p.y()), true});
      existing.push_back({ex, value(seg->end().y()), false});
      continue;
    }
    constexpr int steps = 16;
    for(int i = 0; i <= steps; i++)
    {
      const double x = sx + (ex - sx) * i / steps;
      const double v = i == 0 ? value(seg->start().y())
                       : i == steps ? value(seg->end().y())
                                    : value(seg->valueAt(x));
      existing.push_back({x, v, false});
    }
  }

  std::vector<Point> pts;
  pts.reserve(existing.size() + events.size() * 2 + 8);
  const auto add = [&](double x, double v, bool run) {
    // The same point twice is one
    if(!pts.empty() && pts.back().x == x && pts.back().v == v)
    {
      pts.back().run = pts.back().run && run;
      return;
    }
    pts.push_back({x, v, run});
  };
  // Where the values replace the curve
  std::vector<std::pair<double, double>> replaced;
  std::size_t next_existing = 0;
  bool any = false;
  double prev_x1 = -1.;
  for(const auto& piece : pieces)
  {
    const int64_t start = piece.start, end = piece.end;
    // The recorded values of this piece, in the automation's time; the first
    // piece of a single span holds what came before it
    std::vector<std::pair<double, double>> rec;
    std::optional<double> before;
    int64_t beforeDate = std::numeric_limits<int64_t>::lowest();
    for(const auto& e : events)
    {
      const auto v = numberOf(e.value, component);
      if(!v)
        continue;
      if(e.date < start)
      {
        // The latest before the span, whatever order they came in
        if((single || !piece.first) && e.date >= beforeDate)
        {
          before = *v;
          beforeDate = e.date;
        }
        continue;
      }
      if(e.date > end)
        continue;
      rec.emplace_back(x_in(piece, e.date), *v);
    }
    // In the order of their dates: values of one tick may come in another
    std::stable_sort(rec.begin(), rec.end(), [](auto& l, auto& r) { return l.first < r.first; });
    // Cut from a span: it goes on with the value it had there
    if(before && (rec.empty() || rec.front().first > x_in(piece, start)))
      rec.insert(rec.begin(), {x_in(piece, start), *before});
    if(rec.empty())
      continue;
    double x0 = x_in(piece, start), x1 = x_in(piece, end);
    if(x0 < prev_x1)
      x0 = prev_x1;
    any = true;
    replaced.emplace_back(x0, x1);

    // The curve up to the span
    for(; next_existing < existing.size() && existing[next_existing].x < x0;
        next_existing++)
      if(existing[next_existing].x > prev_x1)
        add(existing[next_existing].x, existing[next_existing].v,
            existing[next_existing].run);
    add(x0, existing_at(x0), false);
    // The values, from the start of the span to its end: the first one from
    // the start if it comes later
    double held = rec.front().second;
    if(rec.front().first > x0)
      add(x0, held, true);
    for(const auto& [x, v] : rec)
    {
      if(options.stepped && x > pts.back().x)
        add(x, held, true);
      add(x, v, true);
      held = v;
    }
    add(x1, held, true);
    add(x1, existing_at(x1), false);
    prev_x1 = x1;
  }
  if(!any)
    return std::nullopt;
  for(; next_existing < existing.size(); next_existing++)
    if(existing[next_existing].x > prev_x1)
      add(existing[next_existing].x, existing[next_existing].v, existing[next_existing].run);
  // An automation's curve goes from 0 to 1
  if(pts.front().x > 0.)
    pts.insert(pts.begin(), Point{0., existing_at(0.), false});
  if(pts.back().x < 1.)
    add(1., pts.back().v, false);

  // The segments no span reaches stay what they are, whatever their kind: the
  // points drawn through them are left out, their ends kept. In the order of
  // the curve, as the points are.
  std::vector<const Curve::SegmentModel*> kept;
  for(auto* seg : segs)
  {
    const double sx = seg->start().x(), ex = seg->end().x();
    const bool reached = ossia::any_of(
        replaced, [&](const auto& r) { return r.first < ex && r.second > sx; });
    if(!reached && ex > sx)
      kept.push_back(seg);
  }
  {
    std::size_t out = 0, k = 0;
    for(std::size_t i = 0; i < pts.size(); i++)
    {
      const double x = pts[i].x;
      while(k < kept.size() && kept[k]->end().x() <= x)
        k++;
      if(k < kept.size() && x > kept[k]->start().x() && x < kept[k]->end().x())
        continue;
      pts[out++] = pts[i];
    }
    pts.resize(out);
  }

  RecordedCurve c;
  c.min = std::min(lo, hi);
  c.max = std::max(lo, hi);
  for(auto& p : pts)
  {
    c.min = std::min(c.min, p.v);
    c.max = std::max(c.max, p.v);
  }
  const double span = c.max > c.min ? c.max - c.min : 1.;
  const auto y_of = [&](double v) { return (v - c.min) / span; };
  const auto linear = [&](const Point& a, const Point& b) {
    // Vertical jumps are kept; points at the same place are one
    if(a.x == b.x && a.v == b.v)
      return;
    Curve::SegmentData d;
    d.start = {a.x, y_of(a.v)};
    d.end = {b.x, y_of(b.v)};
    d.type = Metadata<ConcreteKey_k, Curve::LinearSegment>::get();
    d.specificSegmentData = QVariant::fromValue(Curve::LinearSegmentData{});
    c.segments.push_back(std::move(d));
  };
  // A kept segment, in the range the curve has now
  const double ka = (hi - lo) / span, kb = (lo - c.min) / span;

  std::size_t k = 0;
  for(std::size_t i = 0; i + 1 < pts.size();)
  {
    const double a = pts[i].x, b = pts[i + 1].x;
    while(k < kept.size() && kept[k]->end().x() <= a)
      k++;
    // Kept segments go there
    if(b > a && k < kept.size() && kept[k]->start().x() >= a && kept[k]->end().x() <= b)
    {
      for(; k < kept.size() && kept[k]->end().x() <= b; k++)
      {
        Curve::SegmentData d = kept[k]->toSegmentData();
        rescale(d, ka, kb);
        c.segments.push_back(std::move(d));
      }
      i++;
      continue;
    }
    // A run of recorded values or samples: one sampled segment past what can
    // be edited one by one, as curveOf makes, else segments
    if(pts[i].run && pts[i + 1].run)
    {
      std::size_t j = i + 1;
      while(j + 1 < pts.size() && pts[j + 1].run)
        j++;
      if(j - i + 1 > options.editableMax)
      {
        // Read where they are: the samples are the only copy
        auto sampled = Curve::curveFromPoints(
            Curve::PointsRef::of(
                j - i + 1,
                [&, i](std::size_t m) { return QPointF{pts[i + m].x, y_of(pts[i + m].v)}; }),
            options.editableMax);
        if(sampled.size() == 1)
        {
          c.segments.push_back(std::move(sampled.front()));
          i = j;
          continue;
        }
      }
      for(std::size_t m = i; m < j; m++)
        linear(pts[m], pts[m + 1]);
      i = j;
      continue;
    }
    linear(pts[i], pts[i + 1]);
    i++;
  }

  // One after the other, in the order they were made
  for(std::size_t i = 0; i < c.segments.size(); i++)
  {
    c.segments[i].id = Id<Curve::SegmentModel>{int(i)};
    c.segments[i].previous = i > 0 ? OptionalId<Curve::SegmentModel>{Id<Curve::SegmentModel>{int(i - 1)}}
                                   : OptionalId<Curve::SegmentModel>{};
    c.segments[i].following
        = i + 1 < c.segments.size()
              ? OptionalId<Curve::SegmentModel>{Id<Curve::SegmentModel>{int(i + 1)}}
              : OptionalId<Curve::SegmentModel>{};
  }
  if(c.segments.empty())
    return std::nullopt;
  return c;
}
}
