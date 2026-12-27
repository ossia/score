#pragma once
#include <QRectF>

#include <score_lib_process_export.h>

class QColor;
class QPainter;
namespace Process
{
//! The mute and the solo at the right of the card of a lane or of a pad. Those that
//! are on go before its name: they are in sight whatever its size.
struct SCORE_LIB_PROCESS_EXPORT MuteSolo
{
  //! Where the buttons that are asked for go, at the top of the card or in its middle:
  //! none when there is not room for all of them
  [[nodiscard]] static MuteSolo
  place(const QRectF& card, bool top, bool mute, bool solo) noexcept;

  //! For those that are on and have no button: a mark on the corner of the card
  void paintMarks(QPainter& p, const QRectF& card, bool muteOn, bool soloOn) const;
  static void paintSoloMark(QPainter& p, const QRectF& card, const QColor& c);

  //! What is left of the card for its name ends there.
  [[nodiscard]] double left(const QRectF& card, bool muteOn, bool soloOn) const noexcept;

  QRectF mute;
  QRectF solo;
};
}
