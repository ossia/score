#pragma once
#include <QColor>

#include <score_plugin_clips_export.h>

#include <cstdint>
#include <optional>

class QPainter;
class QRectF;
namespace Clips
{
//! What comes when a clip has played
enum class LineEnd : uint8_t
{
  Once,
  Loop,
  //! By its follow action
  Stop,
  Next,
  Previous,
  Elsewhere
};

//! The interval of a clip: a line, over which the time that has passed goes
struct ClipLine
{
  QColor color;
  //! In [0; 1]
  double played{};
  //! Left in the middle, for icons
  double gap{};
  LineEnd end{LineEnd::Once};
  //! Around the ends where it sends something, in the color of their states
  std::optional<QColor> startMessages;
  std::optional<QColor> endMessages;
};

//! From one side of r to the other, in the middle of its height
SCORE_PLUGIN_CLIPS_EXPORT void
paintClipLine(QPainter& p, const QRectF& r, const ClipLine& line);

//! The line of a clip in a track, broken where its content starts again
struct TrackLine
{
  QColor color;
  //! In [0; 1]
  double played{};
  //! Where the content starts again, the first time or before it, and what it
  //! takes to repeat; 0 if it does not
  double origin{};
  double period{};
};

//! Fills r, with the time that has passed over it. Nothing is done outside of
//! `seen`, and the painter is left as it was.
SCORE_PLUGIN_CLIPS_TEST_EXPORT void
paintTrackLine(QPainter& p, const QRectF& r, const QRectF& seen, const TrackLine& line);
}
