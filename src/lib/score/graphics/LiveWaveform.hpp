#pragma once

#include <score/model/Skin.hpp>

#include <QImage>
#include <QPainter>

#include <algorithm>
#include <span>
#include <vector>

namespace score
{
//! The min/max raster of both decoded files and live mono envelopes. Positive
//! samples are above the centre (ratio is negative). Include both endpoints:
//! even an isolated full-scale transient or a flat signal occupies a pixel.
struct WaveformRaster
{
  int centre;
  double ratio;
  QRgb color;

  void column(QImage& image, int x, float low, float high) const noexcept
  {
    const auto y = [&](float sample) {
      return std::clamp(centre + int(sample * ratio), 0, image.height() - 1);
    };
    auto* data = reinterpret_cast<QRgb*>(image.bits());
    const int stride = image.bytesPerLine() / sizeof(QRgb);
    const int end = y(low);
    for(int row = y(high); row <= end; ++row)
      data[x + row * stride] = color;
  }
};

//! GUI-owned image of an immutable peak snapshot. Moving a playhead or
//! changing a selection doesn't invalidate the recording behind it.
class LiveWaveform
{
public:
  void setPeaks(std::span<const float> lower, std::span<const float> upper)
  {
    const auto n = std::min(lower.size(), upper.size());
    if(n == m_lower.size() && std::equal(m_lower.begin(), m_lower.end(), lower.begin())
       && std::equal(m_upper.begin(), m_upper.end(), upper.begin()))
      return;
    m_lower.assign(lower.begin(), lower.begin() + n);
    m_upper.assign(upper.begin(), upper.begin() + n);
    m_dirty = true;
  }

  void draw(QPainter& painter, const QRectF& rect, qreal dpr)
  {
    if(m_lower.empty() || rect.isEmpty())
      return;
    const QSize size{std::clamp(qRound(rect.width() * dpr), 1, 8192),
                     std::clamp(qRound(rect.height() * dpr), 2, 2048)};
    const QRgb color = Skin::instance().Waveform1.color().rgba();
    if(m_dirty || m_image.size() != size || color != m_color)
    {
      if(m_image.size() != size)
        m_image = QImage{size, QImage::Format_ARGB32};
      if(m_image.isNull())
        return;
      m_image.fill(Qt::transparent);
      WaveformRaster raster{size.height() / 2, dpr - .5 * size.height(), color};
      const auto n = m_lower.size();
      for(int x = 0; x < size.width(); ++x)
      {
        const auto first = x * n / size.width();
        const auto last = std::max(first + 1, (x + 1) * n / size.width());
        raster.column(
            m_image, x,
            *std::min_element(m_lower.begin() + first, m_lower.begin() + last),
            *std::max_element(m_upper.begin() + first, m_upper.begin() + last));
      }
      m_color = color;
      m_dirty = false;
    }
    painter.drawImage(rect, m_image);
  }

private:
  std::vector<float> m_lower, m_upper;
  QImage m_image;
  QRgb m_color{};
  bool m_dirty{};
};
}
