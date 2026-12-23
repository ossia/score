#include "LevelMeter.hpp"

#include <score/graphics/Metering.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/dataspace/gain.hpp>

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

namespace score
{
namespace
{
constexpr qint64 layout_ms = 2000;

const metering::Scale& scale()
{
  static const auto s = metering::dbfsScale(-60., 0.);
  return s;
}

// What is above the top of the scale stays there: it would take as long to
// fall back in sight, and forever from an infinite value.
double displayed(float linear) noexcept
{
  return ossia::safe_isfinite(linear) ? std::clamp(linear, 0.f, 1.f) : 1.;
}

double to_db(double linear) noexcept
{
  return ossia::detail::LinearGainToDecibels(std::max(linear, 1e-10));
}
}

LevelMeter::LevelMeter(QWidget* parent)
    : QWidget{parent}
{
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  score::setHelp(
      this, tr("Peak and RMS level in dBFS.\nClick to clear the clip marks."));
  m_clock.start();
}

LevelMeter::~LevelMeter() = default;

void LevelMeter::resizeChannels(std::size_t n)
{
  const auto prev = m_channels.size();
  m_channels.resize(n);
  // Fed in milliseconds
  for(std::size_t c = prev; c < n; c++)
  {
    m_channels[c].peak.prepare(1000., 0.);
    m_channels[c].rms.prepare(1000., 0.);
    m_channels[c].hold.prepare(1000.);
  }
}

void LevelMeter::setLevels(std::span<const Channel> channels)
{
  const qint64 now = m_clock.elapsed();
  const int elapsed = m_active ? int(now - m_last) : 0;
  m_last = now;
  m_active = true;

  const std::size_t n = channels.size();
  if(n >= m_channels.size() || (n > 0 && now - m_widestSince > layout_ms))
  {
    resizeChannels(n);
    m_widestSince = now;
  }

  for(std::size_t c = 0; c < m_channels.size(); c++)
  {
    auto& s = m_channels[c];
    const Channel in = c < n ? channels[c] : Channel{};
    const double peak = displayed(in.peak);
    s.clipped |= in.clipped || !ossia::safe_isfinite(in.peak);
    s.peak.feed(peak, elapsed);
    s.rms.feed(displayed(in.rms), elapsed);
    s.hold.feed(peak, elapsed);
  }
  update();
}

void LevelMeter::setInactive()
{
  if(!m_active)
    return;
  m_active = false;
  for(auto& s : m_channels)
    s.peak.value = s.rms.value = s.hold.value = 0.;
  update();
}

bool LevelMeter::anyClipped() const noexcept
{
  return ossia::any_of(m_channels, [](const State& s) { return s.clipped; });
}

void LevelMeter::resetClips()
{
  for(auto& s : m_channels)
    s.clipped = false;
  update();
}

void LevelMeter::setScaleVisible(bool b)
{
  m_scale = b;
  update();
}

QSize LevelMeter::sizeHint() const
{
  return {score::scaledPixels(24), score::scaledPixels(120)};
}

QSize LevelMeter::minimumSizeHint() const
{
  return {score::scaledPixels(6), score::scaledPixels(60)};
}

void LevelMeter::mousePressEvent(QMouseEvent* e)
{
  if(e->button() != Qt::LeftButton)
  {
    QWidget::mousePressEvent(e);
    return;
  }
  resetClips();
  e->accept();
}

void LevelMeter::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  const double clip_h = scaledPixels(4);
  const bool with_scale = m_scale && width() >= scaledPixels(30);
  const double scale_w = with_scale ? scaledPixels(18) : 0.;
  const QRectF area = QRectF{rect()}.adjusted(scale_w, clip_h + 1., 0., 0.);
  if(area.width() < 1. || area.height() < 1.)
    return;

  if(!m_active)
    p.setOpacity(0.35);
  metering::BarPainter bars{p, scale(), area};
  if(with_scale)
  {
    // No label that would not show whole.
    const auto& font = Skin::instance().SansFontSmall;
    bars.drawScale(
        0., scale_w - 3., area.bottom() - (font.pixelSize() + 1.) / 2., font);
  }

  const int n = int(m_channels.size());
  if(n == 0)
  {
    bars.drawBar(area.left(), area.width(), {.wide = -200., .thin = -200., .hold = -200.});
    return;
  }

  const int columns = std::clamp(int(area.width() / 3.), 1, n);
  const double spacing = area.width() >= 3. * columns ? 1. : 0.;
  const double w = (area.width() - (columns - 1) * spacing) / columns;
  for(int col = 0; col < columns; col++)
  {
    double peak{}, rms{}, hold{};
    bool clipped{};
    for(int c = col * n / columns, end = (col + 1) * n / columns; c < end; c++)
    {
      const auto& s = m_channels[c];
      peak = std::max(peak, s.peak.value);
      rms = std::max(rms, s.rms.value);
      hold = std::max(hold, s.hold.value);
      clipped |= s.clipped;
    }
    const double x = area.left() + col * (w + spacing);
    bars.drawBar(x, w, {.wide = to_db(rms), .thin = to_db(peak), .hold = to_db(hold)});
    bars.drawClipMark(QRectF{x, 0., w, clip_h}, clipped);
  }
}
}
