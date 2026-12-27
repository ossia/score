#include "Level.hpp"

#include <Process/LayerView.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Volume.hpp>
#include <Process/TextEditor.hpp>

#include <ossia/math/safe_math.hpp>

#include <QCoreApplication>
#include <QMenu>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Process
{
static QString trLevel(const char* text)
{
  return QCoreApplication::translate("Process::Level", text);
}

double defaultLevel(Level level) noexcept
{
  return level == Level::Pan ? 0. : 1.;
}

double levelToPosition(Level level, double value) noexcept
{
  switch(level)
  {
    case Level::Volume:
      return volumeScale.gainToPosition(value);
    case Level::Pan:
      return std::clamp(0.5 + value / 2., 0., 1.);
    case Level::Mix:
      break;
  }
  return std::clamp(value, 0., 1.);
}

double positionToLevel(Level level, double position) noexcept
{
  position = std::clamp(position, 0., 1.);
  switch(level)
  {
    case Level::Volume:
      return volumeScale.positionToGain(position);
    case Level::Pan:
      return position * 2. - 1.;
    case Level::Mix:
      break;
  }
  return position;
}

QString levelToText(Level level, double value)
{
  const int percent = std::lround(value * 100.);
  switch(level)
  {
    case Level::Volume:
      return score::gainToText(value);
    case Level::Pan:
      return percent == 0  ? QStringLiteral("C")
             : percent < 0 ? QStringLiteral("L %1").arg(-percent)
                           : QStringLiteral("R %1").arg(percent);
    case Level::Mix:
      break;
  }
  return QStringLiteral("%1 %").arg(percent);
}

std::optional<double> levelFromText(Level level, const QString& text)
{
  if(level == Level::Volume)
  {
    const auto gain = score::gainFromText(text);
    return gain ? std::optional{boundedVolume(*gain)} : std::nullopt;
  }

  auto t = text.simplified().toUpper().remove(u' ').remove(u'%').replace(u',', u'.');
  double sign = 1.;
  if(level == Level::Pan)
  {
    if(t == u"C" || t == u"CENTER")
      return 0.;
    const auto side = [&](QChar c) {
      if(!t.startsWith(c) && !t.endsWith(c))
        return false;
      t.remove(t.startsWith(c) ? 0 : t.size() - 1, 1);
      return true;
    };
    const bool left = side(u'L');
    if((left || side(u'R')) && (t.startsWith(u'-') || t.startsWith(u'+')))
      return std::nullopt;
    if(left)
      sign = -1.;
  }
  bool ok{};
  const double v = t.toDouble(&ok) / 100.;
  if(!ok || !ossia::safe_isfinite(v))
    return std::nullopt;
  return std::clamp(sign * v, level == Level::Pan ? -1. : 0., 1.);
}

QString levelHelp(Level level, double value)
{
  const auto text = levelToText(level, value);
  switch(level)
  {
    case Level::Volume:
      return trLevel("Volume: %1. Double-click for 0 dB, right-click to type a value.")
          .arg(text);
    case Level::Pan:
      return trLevel("Pan: %1. Double-click for the center, right-click to type a value.")
          .arg(text);
    case Level::Mix:
      break;
  }
  return trLevel("Mix: %1. Double-click for 100 %, right-click to type a value.")
      .arg(text);
}

void paintLevel(QPainter& p, const QRectF& bar, Level level, double value)
{
  const auto& style = GridStyle::instance();
  style.slider(
      p, bar, level == Level::Pan ? 0.5 : 0., levelToPosition(level, value));
  if constexpr(constexpr double unity = volumeScale.unityPosition(); unity < 1.)
    if(level == Level::Volume)
      p.fillRect(
          QRectF{std::round(bar.x() + bar.width() * unity), bar.y(), 1., bar.height()},
          style.background);
}

void addLevelAction(
    QMenu& menu, LayerView& view, const QRectF& bar, Level level, double value,
    std::function<void(double)> done)
{
  menu.addAction(
      trLevel("Type a value..."), &view,
      [&view, bar, level, value, done = std::move(done)] {
    QRectF r{0., bar.center().y() - 9., std::max(bar.width(), 64.), 18.};
    r.moveLeft(std::max(0., std::min(bar.x(), view.width() - r.width())));
    const auto before = levelToText(level, value);
    editText(view, r, before, [done, level, before](const QString& text) {
      if(text == before)
        return;
      if(const auto typed = levelFromText(level, text))
        done(*typed);
    });
  });
}

void LevelDrag::start(Level level, double x, double width, double value) noexcept
{
  m_level = level;
  m_x = x;
  m_travel = std::max(width, min_travel);
  m_value = value;
}

double LevelDrag::move(double x) const noexcept
{
  const double by = x - m_x;
  if(std::abs(by) <= threshold)
    return m_value;
  const double to = levelToPosition(m_level, m_value)
                    + (by - std::copysign(threshold, by)) / m_travel;
  // The center is easy to find again.
  if(m_level == Level::Pan && std::abs(to - 0.5) < 0.015)
    return 0.;
  return positionToLevel(m_level, to);
}
}
