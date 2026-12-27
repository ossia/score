#include "FilePicture.hpp"

#if defined(SCORE_HAS_MEDIA)
#include <Process/Thumbnail.hpp>

#include <Media/MediaFileHandle.hpp>
#include <Media/WaveformSummary.hpp>

#include <QPainter>

#include <algorithm>
#endif

namespace NoteRack
{
#if defined(SCORE_HAS_MEDIA)
bool FilePicture::paint(
    QPainter& p, const QString& path, const QRectF& rect, const QBrush& brush)
{
  if(path != m_path)
  {
    m_path = path;
    m_file = path.isEmpty() ? nullptr : Media::AudioFileManager::instance().get(path, -1);
  }
  if(!m_file)
    return true;
  bool pending{};
  const auto overview = Media::AudioFile::overview(m_file, pending);
  if(!overview)
    return !pending;

  const int columns = int(rect.width());
  if(columns < 1 || overview->frames < 1)
    return true;
  const double middle = rect.center().y();
  const double half = rect.height() / 2.;
  const double step = double(overview->frames) / columns;
  static thread_local QList<QRectF> bars;
  bars.clear();
  bars.reserve(columns);
  for(int i = 0; i < columns; i++)
  {
    const auto from = int64_t(i * step);
    const auto to = std::max(from + 1, int64_t((i + 1) * step));
    const double h = std::clamp(double(overview->peak(from, to)) * half, 0.5, half);
    bars.push_back({rect.x() + i, middle - h, 1., 2. * h});
  }
  Process::fillPixels(p, bars, brush);
  return true;
}
#else
bool FilePicture::paint(QPainter&, const QString&, const QRectF&, const QBrush&)
{
  return true;
}
#endif
}
