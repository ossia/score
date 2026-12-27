#include "Thumbnail.hpp"

#include <Process/Thumbnail.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/ClipModel.hpp>

#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Clips
{
namespace
{
struct Painted
{
  const Process::ThumbnailPainter* painter{};
  const Process::ProcessModel* proc{};
};

//! What draws the first process that has images.
Painted
findImages(const Process::ThumbnailPainterList& painters, const ClipModel& clip)
{
  for(const auto& proc : clip.content().processes)
    if(const auto painter = painters.find(proc); painter && painter->drawsImages())
      return {painter, &proc};
  return {};
}
}

bool hasThumbnail(const Process::ThumbnailPainterList& painters, const ClipModel& clip)
{
  return ossia::any_of(clip.content().processes, [&](const Process::ProcessModel& proc) {
    return painters.find(proc) != nullptr;
  });
}

std::optional<bool> paintFirstImage(
    QPainter& p, const Process::ThumbnailPainterList& painters, const ClipModel& clip,
    const QRectF& r, Qt::Alignment align)
{
  const auto [painter, proc] = findImages(painters, clip);
  if(!painter)
    return std::nullopt;
  return painter->paintImage(p, *proc, r, clip.settings().contentStart, align);
}

bool hasImage(const Process::ThumbnailPainterList& painters, const ClipModel& clip)
{
  return findImages(painters, clip).painter != nullptr;
}

namespace
{
//! Where the passes of a clip are: the first one until the end of its loop, the
//! others from its start.
struct Passes
{
  double origin{}; //!< Where the content starts, or would
  double begin{};  //!< Of the loop, from there
  double end{};
  bool loops{};

  Passes(const ClipModel& clip, double x, ZoomRatio zoom)
      : loops{clip.settings().end == EndMode::Loop}
  {
    const auto& s = clip.settings();
    const auto whole = clip.contentDuration();
    const auto loop = loops ? s.loop(whole) : ContentLoop{{}, whole};
    const auto start = loops ? loop.fold(s.contentStart) : s.contentStart;
    origin = x - start.toPixelsRaw(zoom);
    begin = loop.start.toPixelsRaw(zoom);
    end = loop.end.toPixelsRaw(zoom);
  }
  double period() const noexcept { return end - begin; }
  double at(int64_t pass) const noexcept
  {
    return pass <= 0 ? origin : origin + end + (pass - 1) * period();
  }
  //! In the content
  double from(int64_t pass) const noexcept { return pass <= 0 ? 0. : begin; }
  int64_t passOf(double x) const noexcept
  {
    const double after = x - origin - end;
    return after < 0. ? 0 : 1 + int64_t(std::floor(after / period()));
  }
};

struct Row
{
  Painted what;
  double top{};
  double height{};
};

//! In the order of the rack
ossia::small_vector<Row, 8>
rows(const Process::ThumbnailPainterList& painters, const ClipModel& clip, double height)
{
  using Crowded = Process::ThumbnailPainter::Crowded;
  ossia::small_vector<Row, 8> res;
  const auto add = [&](const Process::ProcessModel& proc) {
    if(ossia::none_of(res, [&](const Row& r) { return r.what.proc == &proc; }))
      if(const auto painter = painters.find(proc))
        res.push_back({{painter, &proc}, 0., height});
  };
  const auto& processes = clip.content().processes;
  if(processes.size() > 1)
    for(const auto& slot : clip.content().smallView())
      for(const auto& id : slot.processes)
        if(const auto it = processes.find(id); it != processes.end())
          add(*it);
  for(const auto& proc : processes)
    add(proc);
  if(res.size() < 2)
    return res;

  constexpr double lowest = 10.;
  const auto share = [](const Row& r) { return r.what.painter->drawsImages() ? 2. : 1.; };
  double shares = 0.;
  for(const auto& r : res)
    shares += share(r);
  const double gap = height > 90. ? 3. : 2.;
  const double unit = (height - gap * (res.size() - 1)) / shares;
  if(unit >= lowest)
  {
    double top = 0.;
    for(auto& r : res)
    {
      const double bottom = top + unit * share(r);
      r.top = std::round(top);
      r.height = std::round(bottom) - r.top;
      top = bottom + gap;
    }
    return res;
  }

  const auto only = [&](auto pred) {
    const auto it = ossia::find_if(res, pred);
    if(it == res.end())
      return false;
    res = {Row{*it}};
    return true;
  };
  if(only([](const Row& r) { return r.what.painter->drawsImages(); })
     || only([](const Row& r) { return r.what.painter->crowded() == Crowded::Kept; }))
    return res;
  const auto overlaid
      = [](const Row& r) { return r.what.painter->crowded() == Crowded::Overlaid; };
  if(ossia::any_of(res, overlaid))
    ossia::remove_erase_if(res, [&](const Row& r) { return !overlaid(r); });
  else
    res.resize(1);
  return res;
}
}

bool paintThumbnail(
    QPainter& p, const Process::ThumbnailPainterList& painters, const ClipModel& clip,
    const QRectF& r, const QRectF& seen, ZoomRatio zoom, const QBrush& brush,
    const ThumbnailLook& look)
{
  // What follows is in the time of the content.
  zoom *= clip.content().duration.speed();
  if(!(zoom > 0.))
    return true;
  const Passes passes{clip, r.x(), zoom};
  if(passes.period() <= 0.)
    return true;
  const double left = std::max(r.left(), seen.left());
  const double right = std::min(r.right(), seen.right());
  if(right <= left)
    return true;

  const auto shown = rows(painters, clip, r.height());
  for(std::size_t i = 1; i < shown.size(); i++)
  {
    const double from = shown[i - 1].top + shown[i - 1].height;
    if(shown[i].top > from)
      p.fillRect(
          QRectF{left, r.top() + from, right - left, shown[i].top - from}, look.separator);
  }

  // Repetitions of less than a few pixels would all look the same.
  const bool repeats = passes.loops && passes.period() >= 4.;
  const auto first = repeats ? passes.passOf(left) : 0;
  const auto last = repeats ? passes.passOf(right) : 0;
  const auto begins = repeats ? passes.passOf(r.left()) : 0;

  bool complete = true;
  const double opacity = p.opacity();
  for(const auto& [what, top, height] : shown)
  {
    const QRectF row{r.left(), r.top() + top + 1., r.width(), height - 2.};
    if(what.painter->isStill())
    {
      complete &= what.painter->paint(
          p, *what.proc, row, TimeVal::zero(), clip.contentDuration(), brush);
      continue;
    }
    for(int64_t pass = first; pass <= last; pass++)
    {
      const double start = passes.at(pass);
      const double a = std::floor(std::max(r.left(), start));
      const double b = std::min(r.right(), passes.at(pass + 1));
      const double x0 = start - passes.from(pass);
      if(b - a < 1.)
        continue;
      if(look.repeated != 1.)
        p.setOpacity(pass > begins ? opacity * look.repeated : opacity);
      if(what.painter->drawsImages())
      {
        complete &= what.painter->paintStrip(
            p, *what.proc, QRectF{a, row.top(), b - a, row.height()},
            QRectF{left, row.top(), right - left, row.height()},
            TimeVal::fromPixels(std::max(passes.from(pass), a - x0), zoom),
            TimeVal::fromPixels(b - x0, zoom));
        continue;
      }
      // In tiles that do not depend on what is in view: what is painted again has to
      // come out the same
      constexpr double tile = 512.;
      const auto tiles = std::max(int64_t(1), int64_t(std::ceil((b - a - 1.) / tile)));
      const auto tileOf = [&](double x) {
        return std::clamp(int64_t(std::floor((x - a) / tile)), int64_t(0), tiles - 1);
      };
      for(auto i = tileOf(left - 1.), n = tileOf(right + 1.); i <= n; i++)
      {
        const double from = a + i * tile;
        const double to = i == tiles - 1 ? b : from + tile;
        complete &= what.painter->paint(
            p, *what.proc, QRectF{from, row.top(), to - from, row.height()},
            TimeVal::fromPixels(std::max(passes.from(pass), from - x0), zoom),
            TimeVal::fromPixels(to - x0, zoom), brush);
      }
    }
    if(look.repeated != 1.)
      p.setOpacity(opacity);
  }
  return complete;
}

QString missingFile(const Process::ThumbnailPainterList& painters, const ClipModel& clip)
{
  for(const auto& proc : clip.content().processes)
    if(const auto painter = painters.find(proc))
      if(auto path = painter->missingFile(proc); !path.isEmpty())
        return path;
  return {};
}

void paintPasses(
    QPainter& p, const ClipModel& clip, const QRectF& r, const QRectF& seen,
    ZoomRatio zoom, bool turns)
{
  zoom *= clip.content().duration.speed();
  const auto& s = clip.settings();
  const Passes passes{clip, r.x(), zoom};
  const double period = passes.period();
  const double origin = passes.origin;
  const QRectF shown = r & seen;
  if(!(period > 0.) || shown.isEmpty())
    return;
  const auto& skin = score::Skin::instance();
  const auto dim = [&](double from, double to) {
    const QRectF part
        = QRectF{QPointF{std::round(from), r.top()}, QPointF{std::round(to), r.bottom()}}
          & shown;
    if(part.width() < 1.)
      return;
    p.save();
    p.setOpacity(p.opacity() * 0.6);
    p.fillRect(part, skin.Background1.main.brush);
    p.restore();
  };
  const auto line = [&](double x, double opacity) {
    x = std::round(x);
    if(x < shown.left() || x > shown.right())
      return;
    p.save();
    p.setOpacity(p.opacity() * opacity);
    p.fillRect(QRectF{x, r.top(), 1., r.height()}, skin.Light.main.brush);
    p.restore();
  };

  if(origin > r.left() + 1.)
  {
    dim(r.left(), std::min(origin, r.right()));
    line(origin, 0.5);
  }
  if(s.end == EndMode::Loop)
  {
    // Closer than that, they would hide what is repeated.
    if(!turns || period < 6.)
      return;
    constexpr double notch = 4.;
    const bool notches = period >= 24. && r.height() >= 16.;
    const auto first = std::max(int64_t(1), passes.passOf(shown.left()));
    for(int64_t pass = first;; pass++)
    {
      const double x = passes.at(pass);
      if(x >= r.right() - 1. || x > shown.right() + 4.)
        break;
      if(x <= r.left())
        continue;
      line(x, 0.35);
      if(!notches)
        continue;
      const double at = std::round(x) + 0.5;
      const QPointF triangle[3]{
          {at - notch, r.top()}, {at + notch, r.top()}, {at, r.top() + notch}};
      p.save();
      p.setRenderHint(QPainter::Antialiasing, true);
      p.setPen(Qt::NoPen);
      p.setBrush(skin.Light.main.brush);
      p.drawPolygon(triangle, 3);
      p.restore();
    }
  }
  else if(const double end = origin + period; end < r.right() - 1.)
  {
    if(s.end == EndMode::Stop)
      dim(std::max(end, r.left()), r.right());
    line(end, s.end == EndMode::Stop ? 0.8 : 0.35);
  }
}
}
