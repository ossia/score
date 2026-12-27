#include "PatternThumbnail.hpp"

#include <Scenario/Document/Interval/TimeGrid.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/detail/math.hpp>

#include <QPainter>

#include <Patternist/PatternGrid.hpp>
#include <Patternist/PatternModel.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Patternist
{
struct ThumbnailPainter::Steps
{
  explicit Steps(const ProcessModel& proc)
      : process{proc}
      , grid{proc, nullptr}
  {
    using Model = Process::ProcessModel;
    const auto changed = [this] { upToDate = false; };
    con(proc, &ProcessModel::patternsChanged, &grid, changed);
    con(proc, &ProcessModel::shownPatternChanged, &grid, changed);
    con(proc, &Model::durationChanged, &grid, changed);
    con(proc, &ProcessModel::timeGridChanged, &grid,
        &Scenario::TimeGridWatcher::update);
    con(grid, &Scenario::TimeGridWatcher::changed, &grid, changed);
  }

  struct Hit
  {
    double start{};
    double end{};
  };

  void make()
  {
    upToDate = true;
    rows.clear();
    const int shown = process.shownPattern();
    if(!ossia::valid_index(shown, process.patterns()))
      return;

    // Of each lane: after that, there are more steps than anyone can see.
    constexpr std::size_t most_steps = 20000;
    const auto& pattern = process.patterns()[shown];
    const bool solo = anySolo(pattern);
    for(const auto& lane : pattern.lanes)
    {
      const int length = laneLength(pattern, lane), division = laneDivision(pattern, lane);
      if(isControlLane(lane) || length <= 0 || division <= 0)
        continue;
      const double unit = 4. / division * ossia::quarter_duration<double>;
      const double width
          = std::min(double(process.duration().impl), unit * (most_steps - 1.));
      std::vector<Hit> hits;
      for(const auto& slot :
          timelineSlots(length, division, grid.grid(), 1., width, most_steps))
      {
        const auto note = audibleNote(pattern, lane, slot.step, solo);
        if(note == Note::Legato && !hits.empty() && hits.back().end == slot.x0)
          hits.back().end = slot.x1;
        else if(note != Note::Rest)
          hits.push_back({slot.x0, slot.x1});
      }
      if(!hits.empty())
        rows.push_back(std::move(hits));
    }
  }

  const ProcessModel& process;
  Scenario::TimeGridWatcher grid;
  std::vector<std::vector<Hit>> rows;
  bool upToDate{};
};

ThumbnailPainter::ThumbnailPainter() = default;
ThumbnailPainter::~ThumbnailPainter() = default;

bool ThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, ProcessModel>::get();
}

const ThumbnailPainter::Steps& ThumbnailPainter::stepsOf(const ProcessModel& proc) const
{
  auto& steps = m_steps[&proc];
  if(!steps)
  {
    steps = std::make_unique<Steps>(proc);
    QObject::connect(&proc, &QObject::destroyed, &m_context, [this, p = &proc] {
      m_steps.erase(p);
    });
  }
  if(!steps->upToDate)
    steps->make();
  return *steps;
}

bool ThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush& brush) const
{
  const auto& rows = stepsOf(static_cast<const ProcessModel&>(proc)).rows;
  const double length = double((end - begin).impl);
  if(rows.empty() || !(length > 0.))
    return true;

  // A few at least, or a single lane would fill the clip.
  const double row = rect.height() / std::max<std::size_t>(rows.size(), 4);
  const double top
      = rect.y() + (rect.height() - row * double(rows.size())) / 2.;
  const double scale = rect.width() / length;
  static thread_local QList<QRectF> boxes;
  boxes.clear();
  for(std::size_t r = 0; r < rows.size(); r++)
  {
    double last = rect.left() - 1.;
    auto it = std::ranges::upper_bound(
        rows[r], double(begin.impl), {}, &Steps::Hit::end);
    for(; it != rows[r].end() && it->start < double(end.impl); ++it)
    {
      const double x0 = std::max(rect.x(), rect.x() + (it->start - double(begin.impl)) * scale);
      const double x1
          = std::min(rect.right(), rect.x() + (it->end - double(begin.impl)) * scale);
      // Narrower than a pixel, several are one.
      if(x1 <= last)
        continue;
      const double width = x1 - x0;
      last = std::max(x1, x0 + 1.);
      boxes.push_back(
          {x0, top + double(r) * row, std::max(1., width >= 4. ? width - 1. : width),
           std::max(1., row >= 3. ? row - 1. : row)});
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(brush);
  painter.drawRects(boxes);
  return true;
}
}
