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
#include <memory>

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

std::optional<RecordedCurve> curveOf(
    const std::vector<ValueTake::Event>& events, int component, int64_t start,
    int64_t end, CurveOptions options)
{
  if(end <= start || component < 0)
    return std::nullopt;
  constexpr double flicks_per_msec = ossia::flicks_per_millisecond<double>;
  const double length = double(end - start) / flicks_per_msec;

  // The points in milliseconds from the start
  std::vector<std::pair<double, double>> points;
  points.reserve(events.size());
  for(const auto& e : events)
  {
    const auto n = numbersOf(e.value);
    if(!n || int(n->size()) <= component)
      continue;
    const double x = std::clamp(double(e.date - start) / flicks_per_msec, 0., length);
    points.emplace_back(x, (*n)[component]);
  }
  if(points.empty())
    return std::nullopt;

  Curve::SegmentData data;
  data.id = Id<Curve::SegmentModel>{0};
  data.start = {0., 0.};
  data.end = {1., 1.};
  data.specificSegmentData = QVariant::fromValue(Curve::PointArraySegmentData{
      0., length, points.front().second, points.front().second,
      std::make_shared<Curve::PointArraySamples>()});
  Curve::PointArraySegment seg{data, nullptr};
  seg.reserve(points.size() * 2 + 2);

  // The first value from the start
  seg.addPoint(0., points.front().second);
  double prev_x = 0., prev_y = points.front().second;
  for(const auto& [x, y] : points)
  {
    // A value holds until just before the next one
    if(options.stepped && x > prev_x)
      seg.addPoint(x - std::min(1., (x - prev_x) / 2.), prev_y);
    seg.addPoint(x, y);
    prev_x = x;
    prev_y = y;
  }
  // The last one up to the end
  if(length > prev_x)
    seg.addPoint(length, prev_y);

  if(options.simplify && options.simplificationRatio > 0.)
    seg.simplify(options.simplificationRatio);

  RecordedCurve c;
  c.min = seg.min();
  c.max = seg.max();
  c.segments = seg.toPowerSegments();
  if(c.segments.empty())
    return std::nullopt;
  return c;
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
  std::vector<std::pair<int64_t, int64_t>> spans;
  for(const auto& e : events)
  {
    const int64_t d = std::clamp(e.date, start, end);
    const int64_t until = std::min(end, d + release);
    if(!spans.empty() && d <= spans.back().second)
      spans.back().second = std::max(spans.back().second, until);
    else
      spans.emplace_back(d, std::max(until, d));
  }
  return spans;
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
  std::vector<std::pair<double, double>> existing;
  for(auto* seg : segs)
  {
    constexpr int steps = 16;
    const double sx = seg->start().x(), ex = seg->end().x();
    for(int i = 0; i <= steps; i++)
    {
      const double x = sx + (ex - sx) * i / steps;
      const double v = i == 0 ? value(seg->start().y())
                       : i == steps ? value(seg->end().y())
                                    : value(seg->valueAt(x));
      existing.emplace_back(x, v);
    }
  }

  std::vector<std::pair<double, double>> pts;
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
    for(const auto& e : events)
    {
      const auto n = numbersOf(e.value);
      if(!n || int(n->size()) <= component)
        continue;
      if(e.date < start)
      {
        if(single || !piece.first)
          before = (*n)[component];
        continue;
      }
      if(e.date > end)
        continue;
      rec.emplace_back(x_in(piece, e.date), (*n)[component]);
    }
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
    for(; next_existing < existing.size() && existing[next_existing].first < x0;
        next_existing++)
      if(existing[next_existing].first > prev_x1)
        pts.push_back(existing[next_existing]);
    pts.emplace_back(x0, existing_at(x0));
    // The values, from the start of the span to its end
    double held = rec.front().second;
    pts.emplace_back(x0, held);
    for(const auto& [x, v] : rec)
    {
      if(options.stepped && x > pts.back().first)
        pts.emplace_back(x, held);
      pts.emplace_back(x, v);
      held = v;
    }
    pts.emplace_back(x1, held);
    pts.emplace_back(x1, existing_at(x1));
    prev_x1 = x1;
  }
  if(!any)
    return std::nullopt;
  for(; next_existing < existing.size(); next_existing++)
    if(existing[next_existing].first > prev_x1)
      pts.push_back(existing[next_existing]);
  // An automation's curve goes from 0 to 1
  if(pts.front().first > 0.)
    pts.insert(pts.begin(), {0., existing_at(0.)});
  if(pts.back().first < 1.)
    pts.emplace_back(1., pts.back().second);

  // The segments no span reaches stay what they are, whatever their kind: the
  // points drawn through them are left out, their ends kept
  std::vector<const Curve::SegmentModel*> kept;
  for(auto* seg : segs)
  {
    const double sx = seg->start().x(), ex = seg->end().x();
    const bool reached = ossia::any_of(
        replaced, [&](const auto& r) { return r.first < ex && r.second > sx; });
    if(!reached && ex > sx)
      kept.push_back(seg);
  }
  const auto kept_over = [&](double a, double b) {
    return ossia::any_of(
        kept, [&](auto* seg) { return seg->start().x() >= a && seg->end().x() <= b; });
  };
  std::erase_if(pts, [&](const auto& pt) {
    return ossia::any_of(kept, [&](auto* seg) {
      return pt.first > seg->start().x() && pt.first < seg->end().x();
    });
  });

  RecordedCurve c;
  c.min = std::min(lo, hi);
  c.max = std::max(lo, hi);
  for(auto& [x, v] : pts)
  {
    c.min = std::min(c.min, v);
    c.max = std::max(c.max, v);
  }
  const double span = c.max > c.min ? c.max - c.min : 1.;
  const auto y_of = [&](double v) { return (v - c.min) / span; };
  for(std::size_t i = 0; i + 1 < pts.size(); i++)
  {
    // Vertical jumps are kept; points at the same place are one
    if(pts[i + 1].first == pts[i].first && pts[i + 1].second == pts[i].second)
      continue;
    // A kept segment goes there
    if(pts[i + 1].first > pts[i].first && kept_over(pts[i].first, pts[i + 1].first))
      continue;
    Curve::SegmentData d;
    d.start = {pts[i].first, y_of(pts[i].second)};
    d.end = {pts[i + 1].first, y_of(pts[i + 1].second)};
    d.type = Metadata<ConcreteKey_k, Curve::LinearSegment>::get();
    d.specificSegmentData = QVariant::fromValue(Curve::LinearSegmentData{});
    c.segments.push_back(std::move(d));
  }
  for(auto* seg : kept)
  {
    // In the range the curve has now: its shape is between its ends
    Curve::SegmentData d = seg->toSegmentData();
    d.start.setY(y_of(value(d.start.y())));
    d.end.setY(y_of(value(d.end.y())));
    c.segments.push_back(std::move(d));
  }
  // One after the other
  std::stable_sort(c.segments.begin(), c.segments.end(), [](const auto& a, const auto& b) {
    return a.start.x() != b.start.x() ? a.start.x() < b.start.x() : a.end.x() < b.end.x();
  });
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
