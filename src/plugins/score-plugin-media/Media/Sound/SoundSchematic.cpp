#include <Process/Schematic.hpp>

#include <Media/WaveformSummary.hpp>
#include <Media/Sound/SoundFactory.hpp>

#include <score/model/Skin.hpp>

#include <QPainter>

namespace Media::Sound
{
QColor LayerFactory::schematicColor(const Process::ProcessModel&) const
{
  return score::Skin::instance().Waveform1.color();
}

void LayerFactory::paintSchematic(
    QPainter& p, const Process::ProcessModel& proc, const QRectF& rect,
    const TimeVal& duration) const
{
  const auto& sound = static_cast<const Sound::ProcessModel&>(proc);
  const QColor color = schematicColor(proc);
  QColor fill = color;
  fill.setAlphaF(0.18);
  p.fillRect(rect, fill);

  // Once the file is read, from the min/max summary the waveform threads
  // build: before, or without one, a block
  const auto& file = sound.file();
  if(!file || file->empty() || !file->finishedDecoding())
    return;
  const auto summary = file->builtWaveformSummary();
  if(!summary || summary->bucket <= 0 || summary->bucketCount <= 0 || summary->channels <= 0)
    return;

  // How fast the file goes by when its tempo is not the score's, as in the
  // timeline's own waveform
  const double tempoRatio = sound.fileTempoRatio();
  if(tempoRatio <= 0.)
    return;

  // A column per pixel, from where the clip starts in the file
  const int columns = std::max(1, int(rect.width()));
  const double rate = file->sampleRate() * tempoRatio;
  const double startFrame = sound.startOffset().msec() / 1000. * rate;
  const double framesPerColumn = duration.msec() / 1000. * rate / columns;
  const double mid = rect.center().y();
  const double half = rect.height() / 2.;
  p.save();
  p.setPen(QPen{color, 1.});
  for(int i = 0; i < columns; i++)
  {
    const auto a = int64_t((startFrame + i * framesPerColumn) / summary->bucket);
    const auto b = std::max(
        a + 1, int64_t((startFrame + (i + 1) * framesPerColumn) / summary->bucket));
    if(a < 0)
      continue;
    if(a >= summary->bucketCount)
      break;
    float level = 0.f;
    for(int c = 0; c < summary->channels; c++)
    {
      const FloatPair* chan = summary->channel(c);
      for(int64_t k = a; k < std::min(b, summary->bucketCount); k++)
        level = std::max({level, std::abs(chan[k].first), std::abs(chan[k].second)});
    }
    const double h = std::clamp(double(level), 0., 1.) * half;
    const double x = rect.left() + i + 0.5;
    p.drawLine(QPointF{x, mid - h}, QPointF{x, mid + h});
  }
  p.restore();
}
}
