#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/Sound/SoundThumbnail.hpp>
#include <Media/WaveformSummary.hpp>

#include <QPainter>

#include <cmath>

namespace Media::Sound
{
bool ThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, ProcessModel>::get();
}

bool ThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush& brush) const
{
  auto& sound = static_cast<const ProcessModel&>(proc);
  const auto& file = sound.file();
  if(!file || file->channels() < 1 || file->sampleRate() < 1)
    return true;
  bool pending{};
  const auto overview = AudioFile::overview(file, pending);
  if(!overview)
    return !pending;

  const int64_t frames = overview->frames;
  const int columns = int(rect.width());
  if(columns < 1 || frames < 1)
    return true;

  // A bar per pixel. In seconds of the file, as fileTempoRatio() says.
  const double window = sound.materialTimeRatio();
  const double first = sound.startOffset().sec() * window;
  const double loop = sound.loops() ? sound.loopDuration().sec() * window : 0.;
  const double speed = sound.fileTempoRatio();
  const double origin = begin.sec() * speed;
  const double step = (end.sec() - begin.sec()) * speed / columns;
  const double rate = file->sampleRate();
  if(!(step > 0.))
    return true;

  static thread_local QList<QRectF> bars;
  bars.clear();
  bars.reserve(columns);
  const double middle = rect.center().y();
  const double half = rect.height() / 2.;
  for(int i = 0; i < columns; i++)
  {
    double t = origin + i * step;
    if(t < 0.)
      continue;
    if(loop > 0.)
      t = std::fmod(t, loop);
    const auto from = int64_t((first + t) * rate);
    const auto to = std::max(from + 1, int64_t((first + t + step) * rate));
    if(from < 0 || from >= frames)
      continue;

    // A line where it is silent, for the sound to be told from its absence
    const double h = std::max(0.5, std::min(1., double(overview->peak(from, to))) * half);
    bars.push_back({rect.x() + i, middle - h, 1., 2. * h});
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(brush);
  painter.drawRects(bars);
  return true;
}

QString ThumbnailPainter::missingFile(const Process::ProcessModel& proc) const
{
  auto& sound = static_cast<const ProcessModel&>(proc);
  const auto& file = sound.file();
  if(file && (!file->empty() || !file->finishedDecoding()))
    return {};
  return sound.userFilePath();
}
}
