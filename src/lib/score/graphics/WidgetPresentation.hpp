#pragma once
#include <QFont>
#include <QGraphicsItem>
#include <QString>
#include <QStyleOptionGraphicsItem>

#include <score_lib_base_export.h>

namespace score
{
//! Control widget size, relative to its default
enum class ControlSize
{
  Normal,
  Small,
  Large
};

//! data() key: show the value only while hovered or dragged
inline constexpr int ValueOnHoverDataKey = 0x5C0E;

//! Whether to draw the value text. Called on every paint, must stay cheap.
inline bool showsValue(
    const QGraphicsItem& item, bool grabbed,
    const QStyleOptionGraphicsItem* option) noexcept
{
  if(grabbed || !item.acceptHoverEvents() || !item.data(ValueOnHoverDataKey).toBool())
    return true;
  return option && (option->state & QStyle::State_MouseOver);
}

//! The font and the text with which a control draws its value in `width`
//! pixels: the usual font if it fits, else smaller ones, else the smallest
//! with the end cut off. Decided from the number of characters and the width
//! of a digit, which is cheap enough for every paint.
struct FittedText
{
  const QFont* font{};
  QString text;
};
SCORE_LIB_BASE_EXPORT FittedText
fitValueText(const QFont& font, const QString& text, qreal width);

//! data() key: where a knob draws its value under it, as a Qt::Alignment
inline constexpr int ValueAlignmentDataKey = 0x5C0F;

//! Where a knob draws its value under it: Qt::AlignLeft puts it at the knob's
//! left edge. No-op for widgets other than knobs.
SCORE_LIB_BASE_EXPORT void setValueAlignment(QGraphicsItem& control, Qt::Alignment align);

//! data() key: the number is the value that plays, not the edited one
inline constexpr int ExecutedNumberDataKey = 0x5C11;

inline void setExecutedNumber(QGraphicsItem& control, bool executed)
{
  if(control.data(ExecutedNumberDataKey).toBool() == executed)
    return;
  control.setData(ExecutedNumberDataKey, executed);
  control.update();
}

//! The value to write under a control: the edited one while it is dragged.
template <typename T>
T shownNumber(
    const QGraphicsItem& control, T value, T executed, bool hasExecuted,
    bool grabbed) noexcept
{
  return hasExecuted && !grabbed && control.data(ExecutedNumberDataKey).toBool()
             ? executed
             : value;
}

//! No-op for widgets other than knobs and sliders
SCORE_LIB_BASE_EXPORT void setValueOnHover(QGraphicsItem& control, bool onHover);

//! No-op for widgets other than knobs and sliders
SCORE_LIB_BASE_EXPORT void setControlSize(QGraphicsItem& control, ControlSize size);
}
