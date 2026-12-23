#pragma once
#include <ossia/detail/small_vector.hpp>

#include <QBrush>
#include <QColor>
#include <QLinearGradient>
#include <QRectF>
#include <QString>

#include <score_lib_base_export.h>

#include <vector>

class QFont;
class QPainter;

/**
 * How the levels of a signal are drawn, wherever they are shown: the Audio
 * meter object, the strips of the mixer.
 */
namespace score::metering
{
struct Tick
{
  double value{};
  QString label;
  bool major{true};
};

//! What a bar is read against, in the units of the meter: the range shown,
//! where the colour turns yellow and red, and the marks.
struct Scale
{
  double lo{}, hi{};
  double warn{}, over{};
  QString unit;
  std::vector<Tick> ticks;
};

//! Marks in decibels between lo and hi.
SCORE_LIB_BASE_EXPORT std::vector<Tick> decibelTicks(double lo, double hi);
SCORE_LIB_BASE_EXPORT Scale dbfsScale(double floor, double ceiling);

inline QColor background()
{
  return QColor(18, 18, 20);
}
inline QColor textColor()
{
  return QColor(170, 170, 175);
}
inline QColor overColor()
{
  return QColor(235, 45, 40);
}

//! Level colours of a bar meter: green, then yellow from `warn`, red from
//! `over` (all in the meter's own units).
SCORE_LIB_BASE_EXPORT QColor zoneColor(double v, double warn, double over);

/**
 * The zone colours of zoneColor() as a vertical gradient, `lo` at y_lo and
 * `hi` at y_hi, with the given opacity: a bar of any height is one fill.
 */
SCORE_LIB_BASE_EXPORT QLinearGradient zoneGradient(
    double y_lo, double y_hi, double lo, double hi, double warn, double over,
    double alpha = 1.);

//! Draws `text` in `r`, `flags` as for QPainter::drawText. A single line that
//! does not fit is left out.
SCORE_LIB_BASE_EXPORT void drawLabel(
    QPainter& p, const QRectF& r, int flags, const QString& text, const QColor& c,
    const QFont& font);

//! The levels of a channel, in the units of the scale.
struct Bar
{
  //! The dimmed bar over the whole width.
  double wide{};
  //! The bright one inside it.
  double thin{};
  double hold{};
  //! Without it `thin` is alone and takes the whole width.
  bool has_wide{true};
};

//! Vertical bars over an area, all on the same scale.
class SCORE_LIB_BASE_EXPORT BarPainter
{
public:
  BarPainter(QPainter& p, const Scale& scale, const QRectF& area);

  double y(double value) const noexcept;

  //! The labels of the scale between x and x + width: as many as fit, above
  //! `bottom`. The bars drawn after it have a faint line at each.
  void drawScale(double x, double width, double bottom, const QFont& font);
  void drawBar(double x, double width, const Bar& levels);
  void drawClipMark(const QRectF& r, bool clipped);

private:
  void fill(double x, double width, double value, const QBrush& brush);

  QPainter& m_painter;
  const Scale& m_scale;
  QRectF m_area;
  QBrush m_dimmed;
  QBrush m_bright;
  ossia::small_vector<double, 16> m_marks;
};
}
