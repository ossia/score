#include <Midi/MidiProcess.hpp>
#include <Midi/MidiThumbnail.hpp>

#include <QPainter>

#include <algorithm>

namespace Midi
{
bool ThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, ProcessModel>::get();
}

bool ThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush& brush) const
{
  auto& midi = static_cast<const ProcessModel&>(proc);
  // The notes are in fractions of what repeats.
  const double period = double((midi.loops() ? midi.loopDuration() : midi.duration()).impl);
  const double length = double((end - begin).impl);
  if(midi.notes.empty() || !(period > 0.) || !(length > 0.))
    return true;

  int low = 127, high = 0;
  for(const Note& n : midi.notes)
  {
    low = std::min(low, int(n.pitch()));
    high = std::max(high, int(n.pitch()));
  }
  // An octave at least, or a single note would fill the clip.
  while(high - low < 12)
  {
    high = std::min(127, high + 1);
    low = std::max(0, low - 1);
  }

  static thread_local QList<QRectF> boxes;
  boxes.clear();
  const double row = rect.height() / (high - low + 1);
  const double scale = rect.width() / length;
  const double unit = double(midi.duration().impl);
  const double offset = double(midi.startOffset().impl);
  const auto passes = midi.loops() ? int64_t(double(end.impl) / period) + 1 : 1;
  const auto first = midi.loops() ? std::max(int64_t(0), int64_t(double(begin.impl) / period)) : 0;
  // Past a few hundred, repetitions are narrower than a pixel.
  for(int64_t pass = first; pass < std::min(passes, first + 512); pass++)
  {
    for(const Note& n : midi.notes)
    {
      double s = n.start() * unit - offset;
      double e = n.end() * unit - offset;
      if(midi.loops())
      {
        if(e <= 0. || s >= period)
          continue;
        s = std::max(s, 0.);
        e = std::min(e, period);
      }
      const double x0
          = rect.x() + std::max(0., (pass * period + s - double(begin.impl)) * scale);
      const double x1 = std::min(
          rect.right(), rect.x() + (pass * period + e - double(begin.impl)) * scale);
      if(x1 <= rect.left() || x0 >= rect.right())
        continue;
      boxes.push_back(
          {x0, rect.y() + (high - n.pitch()) * row, std::max(1., x1 - x0),
           std::max(1., row - 0.5)});
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(brush);
  painter.drawRects(boxes);
  return true;
}
}
