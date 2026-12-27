#include <QPainter>

#include <Messages/MessagesModel.hpp>
#include <Messages/MessagesThumbnail.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Messages
{
bool ThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, ProcessModel>::get();
}

bool ThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush& brush) const
{
  auto& process = static_cast<const ProcessModel&>(proc);
  const auto& all = process.messages();
  const double length = double((end - begin).impl);
  const int lanes = int(process.lanes().size());
  if(all.empty() || lanes == 0 || !(length > 0.) || rect.height() < 1.)
    return true;

  const double scale = rect.width() / length;
  const int rows = std::clamp(lanes, 1, std::max(1, int(rect.height() / 3.)));
  const double row = rect.height() / rows;
  const double gap = row >= 5. ? 1. : 0.;

  static thread_local QList<QRectF> marks;
  static thread_local std::vector<double> last;
  marks.clear();
  last.assign(rows, -1.);

  const int64_t offset = process.startOffset().impl;
  const int64_t period = process.loops() ? process.loopDuration().impl : 0;
  const int64_t first = period > 0 ? std::max<int64_t>(0, begin.impl / period) : 0;
  // Past a few hundred, repetitions are narrower than a pixel
  const int64_t passes
      = period > 0 ? std::min(end.impl / period + 1, first + 512) : first + 1;
  for(int64_t pass = first; pass < passes; pass++)
  {
    // The dates of the pass in the content
    const int64_t shift = pass * period - offset;
    const int64_t from = std::max(begin.impl - shift, offset);
    const int64_t to = std::min(
        end.impl - shift, period > 0 ? offset + period - 1 : process.playedEnd().impl);
    for(auto i = process.firstAt(TimeVal{from});
        i < std::ssize(all) && all[i].date.impl <= to; i++)
    {
      const int lane = process.laneIndex(all[i].lane);
      if(lane < 0 || process.lanes()[lane].muted)
        continue;
      const int r = std::min(rows - 1, lane * rows / lanes);
      const double x = std::min(
          rect.right() - 1.,
          std::floor(rect.x() + double(all[i].date.impl + shift - begin.impl) * scale));
      if(std::exchange(last[r], x) != x)
        marks.push_back({x, rect.y() + r * row + gap, 1.5, row - 2. * gap});
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(brush);
  painter.drawRects(marks);
  return true;
}
}
