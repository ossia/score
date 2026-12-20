#pragma once
#include <score_lib_base_export.h>

class QWidget;

namespace score
{
/**
 * @brief The mouse wheel edits the values under @p root only once they have
 * the focus.
 *
 * Combo boxes, spin boxes and sliders inside @p root (at any depth, also those
 * added later) take the wheel only while they have the keyboard focus, and the
 * wheel no longer gives it to them. Over an unfocused one, the wheel goes to
 * what contains it: scrolling a panel over its fields edits none of them.
 *
 * One event filter for the whole application, installed on the first call.
 */
SCORE_LIB_BASE_EXPORT
void setWheelNeedsFocus(QWidget& root);

//! Whether @p widget is in a part of the interface given to setWheelNeedsFocus.
SCORE_LIB_BASE_EXPORT
bool wheelNeedsFocus(const QWidget& widget) noexcept;
}
