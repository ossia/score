#pragma once
#include <QAction>
#include <QIcon>

#include <score_lib_base_export.h>

SCORE_LIB_BASE_EXPORT
void setIcons(
    QAction* action, const QString& iconOn, const QString& iconOff,
    const QString& iconDisable, bool enableHover = true);

SCORE_LIB_BASE_EXPORT
void setIcons(
    QAction* action, const QString& iconOn, const QString& iconHover,
    const QString& iconOff, const QString& iconDisable);

SCORE_LIB_BASE_EXPORT
QIcon makeIcon(const QString& icon);

//! The icon in the skin's colours: its orange in the accent, its greys
//! between the window colour and the text. The helpers here already do it.
SCORE_LIB_BASE_EXPORT
QIcon tintedIcon(QIcon icon);

SCORE_LIB_BASE_EXPORT
QIcon makeIcons(
    const QString& iconOn, const QString& iconOff, const QString& iconDisabled);

SCORE_LIB_BASE_EXPORT
QIcon makeIcons(
    const QString& iconOn, const QString& iconHover, const QString& iconOff,
    const QString& iconDisabled);

SCORE_LIB_BASE_EXPORT
QIcon genIconFromPixmaps(
    const QString& iconOn, const QString& iconOff, const QString& iconDisabled);

SCORE_LIB_BASE_EXPORT
QIcon genIconFromPixmaps(
    const QString& iconOn, const QString& iconHover, const QString& iconOff,
    const QString& iconDisabled);
