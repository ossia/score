#pragma once
#include <QRectF>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>
#include <score_lib_process_export.h>

class QMenu;
class QPainter;

namespace Process
{
class LayerView;
//! What a lane or a pad sets with a bar. The values are those of the models:
//! a linear gain, -1 (left) to 1 (right), 0 to 1.
enum class Level : uint8_t
{
  Volume,
  Pan,
  Mix
};

[[nodiscard]] SCORE_LIB_PROCESS_EXPORT double defaultLevel(Level level) noexcept;

//! On the bar, from 0 to 1
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT double
levelToPosition(Level level, double value) noexcept;
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT double
positionToLevel(Level level, double position) noexcept;

//! "-6.0 dB", "L 30", "C", "50 %"
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QString levelToText(Level level, double value);
//! Within the range of the level; nothing if it is not one
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT std::optional<double>
levelFromText(Level level, const QString& text);

SCORE_LIB_PROCESS_EXPORT QString levelHelp(Level level, double value);

SCORE_LIB_PROCESS_EXPORT void
paintLevel(QPainter& p, const QRectF& bar, Level level, double value);

//! The entry that types the value over its bar
SCORE_LIB_PROCESS_EXPORT void addLevelAction(
    QMenu& menu, LayerView& view, const QRectF& bar, Level level, double value,
    std::function<void(double)> done);

/**
 * @brief The drag of a level along its bar.
 *
 * Relative: a press alone changes nothing, wherever it is on the bar.
 */
class SCORE_LIB_PROCESS_EXPORT LevelDrag
{
public:
  //! How far the mouse goes, either way, before it counts
  static constexpr double threshold = 3.;
  //! From one end to the other, at least: on a short bar a pixel would be
  //! several decibels.
  static constexpr double min_travel = 120.;

  void start(Level level, double x, double width, double value) noexcept;
  [[nodiscard]] double move(double x) const noexcept;
  //! Back where it was: there is nothing to undo.
  [[nodiscard]] bool isBack(float value) const noexcept
  {
    return value == float(m_value);
  }

private:
  double m_x{};
  double m_travel{min_travel};
  double m_value{};
  Level m_level{};
};
}
