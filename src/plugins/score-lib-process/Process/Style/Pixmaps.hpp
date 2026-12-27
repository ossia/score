#pragma once
#include <QColor>
#include <QPixmap>
#include <QPointF>

#include <cstdint>
#include <score_lib_process_export.h>

class QAbstractButton;
class QPainter;

namespace Process
{
//! The icons of the headers of nodes and slots are 16x16, centred in it
inline constexpr double headerIconSize = 16.;
//! From one to the next
inline constexpr double headerIconPitch = 17.;

enum class IconState : uint8_t
{
  //! Also what is not available
  Off,
  //! Also what can only be pressed, and, blinking, what waits
  On
};
//! Of the buttons on the score: the same everywhere, unless it does not read there
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QColor
iconColor(IconState state, const QColor& ground) noexcept;

//! Of every "+" that adds something: that of what can be dropped. Its text is as others,
//! and in this colour while it is pointed at or something is dragged over it
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QColor addColor(const QColor& ground) noexcept;
//! The same for a button in a panel, whose text is "+" or "+ What", whatever the skin
//! becomes
SCORE_LIB_PROCESS_EXPORT void showAsAdd(QAbstractButton& button);
//! In 11 pixels, `center` is that of a pixel. Two links: what follows the scenes, or not
SCORE_LIB_PROCESS_EXPORT void
paintLinked(QPainter& p, QPointF center, const QColor& color, bool linked);
//! A clapperboard: shut, the scenes start at their markers
SCORE_LIB_PROCESS_EXPORT void
paintClapper(QPainter& p, QPointF center, const QColor& color, bool shut);

// TODO consider to change them into images,
// since it is a tiny bit more efficient on the raster paint backend
// TODO reconsider that with RHI in Qt6...
struct SCORE_LIB_PROCESS_EXPORT Pixmaps
{
  static const Pixmaps& instance() noexcept;

  QPixmap show_ui_off;
  QPixmap show_ui_on;

  QPixmap full_view;
  QPixmap full_view_off;
  QPixmap full_view_on;

  QPixmap leave_full_view_off;
  QPixmap leave_full_view_on;

  QPixmap show_script_off;
  QPixmap show_script_on;

  QPixmap preset;

  QPixmap record_off;
  QPixmap record_on;
  QPixmap recording;

  QPixmap snapshot_off;
  QPixmap snapshot_on;

  QPixmap close_off;
  QPixmap close_on;

  QPixmap nodal_off;
  QPixmap nodal_on;

  QPixmap timeline_off;
  QPixmap timeline_on;

  QPixmap unmuted;
  QPixmap muted;

  //! The states of a process
  QPixmap node_on;
  QPixmap node_muted;
  QPixmap node_bypassed;

  //! What a slot is dragged by
  QPixmap grip;

  QPixmap play;
  QPixmap stop;

  QPixmap unroll;
  QPixmap unroll_selected;
  QPixmap roll;
  QPixmap roll_selected;

  QPixmap unroll_small;
  QPixmap roll_small;

  QPixmap loop_off;
  QPixmap loop_on;

  //! Of the buttons that are on, and off: see iconColor
  QColor on;
  QColor off;
  //! Of what adds something: see addColor
  QColor plus;

  QPixmap add;
  QPixmap interval_play;
  QPixmap interval_stop;

  QPixmap metricHandle;

  QPixmap portHandleClosed;
  QPixmap portHandleOpen;

private:
  Pixmaps() noexcept;
  ~Pixmaps();

  //! The resource icons pick their @2x variant from the device pixel ratio,
  //! and their cyan the skin's.
  void reloadIcons();
  //! metricHandle and the port handles are drawn with the skin, at that ratio.
  void reloadSkin();

  int m_loadIndex{-1};
  //! The skin colours the header buttons' tint is made of: the skin editor
  //! changes them without loading a skin
  QRgb m_tintBackground{};
  QRgb m_tintEmphasis{};
};
}
