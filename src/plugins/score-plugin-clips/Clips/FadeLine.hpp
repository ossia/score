#pragma once
#include <Clips/ClipModel.hpp>

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include <score_plugin_clips_export.h>

#include <cmath>
#include <cstdint>
#include <optional>

class QPainter;
class QPen;
namespace Clips
{
struct Placement;

//! What the mouse takes of the gain of a clip: its fades, how they bend, its volume
enum class FadePoint : int8_t
{
  None,
  In,
  Out,
  InBend,
  OutBend,
  Volume
};

//! Those which there is room for
enum class FadePoints : int8_t
{
  Nothing,
  Ends,
  All
};
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT FadePoints fadePoints(QSizeF clip) noexcept;
//! What dragging it does
[[nodiscard]] QString helpOf(FadePoint point);

/**
 * @brief The gain of a clip as one line: fade in, volume, fade out.
 *
 * It has the look of an automation (Automation::Colors).
 *
 * Wherever a clip is drawn along the time: its settings, and where its window
 * goes from its start to its end, with 0 dB at the top and silence at the bottom.
 */
class SCORE_PLUGIN_CLIPS_EXPORT FadeLine
{
public:
  FadeLine(const ClipSettings& s, const QRectF& area, ZoomRatio zoom) noexcept;

  //! Nothing is changed by it.
  [[nodiscard]] bool flat() const noexcept;
  [[nodiscard]] double gain(double x) const noexcept;
  [[nodiscard]] double y(double gain) const noexcept
  {
    return m_area.bottom() - gain * m_area.height();
  }
  //! The level between the fades is on whole pixels
  [[nodiscard]] QPointF at(double x) const noexcept
  {
    const double at = y(gain(x));
    return {x, x >= inEnd() && x <= outStart() ? std::round(at) : at};
  }

  [[nodiscard]] std::optional<QPointF>
  point(FadePoint point, FadePoints shown = FadePoints::All) const noexcept;
  //! The nearest one, 7 pixels around
  [[nodiscard]] FadePoint hit(QPointF pos, FadePoints shown) const noexcept;
  //! The slope that the line has there
  [[nodiscard]] FadePoint slope(QPointF pos) const noexcept;
  //! What to add to the bend of a slope that is dragged `by` pixels lower: as much
  //! as for the segment of a curve
  [[nodiscard]] double bend(FadePoint slope, double by) const noexcept;

  //! What is not heard. With `other`, what neither of both plays, where they
  //! are both there.
  void paintSilence(
      QPainter& p, double from, double to, const FadeLine* other = nullptr) const;
  void paintLine(QPainter& p, double from, double to) const;
  //! The part of the line that a point changes, as it is while it is dragged
  void paintLit(QPainter& p, FadePoint point, double from, double to) const;
  static void paintPoint(QPainter& p, QPointF at, bool lit);

  [[nodiscard]] const QRectF& area() const noexcept { return m_area; }

private:
  //! x of the ends of the slopes
  [[nodiscard]] double inEnd() const noexcept { return m_area.left() + m_in; }
  [[nodiscard]] double outStart() const noexcept { return m_area.right() - m_out; }
  void stroke(QPainter& p, double from, double to, const QPen& pen) const;
  //! Each x that a line through the gain needs. Up to `shared`, all are close.
  template <typename F>
  void walk(double from, double to, double shared, const F& add) const;

  ClipSettings m_settings;
  QRectF m_area;
  double m_in{};
  double m_out{};
};

//! Where the fade out of the first one crosses the fade in of the other
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QPointF
crossing(const FadeLine& out, const FadeLine& in) noexcept;

//! What a drag of a point adds to a clip, or to each of several.
struct FadeDrag
{
  FadePoint point{};
  //! Later
  TimeVal time{};
  double bend{};
  double gain{};
};
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT ClipSettings
dragged(ClipSettings s, const FadeDrag& drag) noexcept;
//! The point is where it is in a new clip.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT ClipSettings
withFirstValue(ClipSettings s, FadePoint point) noexcept;
//! What Delete does to what is selected of the line: a slope goes with its fade
[[nodiscard]] FadePoint removedWith(FadePoint point) noexcept;

//! Whole fades which cross: `in` comes over `out`.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool
crossfades(const Placement& out, const Placement& in) noexcept;
//! Moves the start of `in` and the end of `out`: their fades keep going from one
//! to the other.
SCORE_PLUGIN_CLIPS_EXPORT void moveCrossfade(
    Placement& out, Placement& in, const ClipModel& comesIn, TimeVal start,
    TimeVal end) noexcept;
}
