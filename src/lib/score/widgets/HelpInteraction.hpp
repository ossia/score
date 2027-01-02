#pragma once
#include <QAction>
#include <QCoreApplication>
#include <QKeySequence>
#include <QMenu>
#include <QStatusTipEvent>
#include <QWidget>

namespace score
{
//! A name with the keys that do the same, as the menus show them: "Zoom in (Ctrl++)"
inline QString withShortcut(const QString& txt, const QKeySequence& keys)
{
  if(keys.isEmpty())
    return txt;
  return QStringLiteral("%1 (%2)").arg(txt, keys.toString(QKeySequence::NativeText));
}

inline void setHelp(QWidget* widg, const QString& shorttxt, const QString& txt)
{
  widg->setToolTip(shorttxt);
  widg->setStatusTip(txt);
  widg->setWhatsThis(txt);
}
inline void setHelp(QAction* widg, const QString& shorttxt, const QString& txt)
{
  widg->setToolTip(shorttxt);
  widg->setStatusTip(txt);
  widg->setWhatsThis(txt);
}
inline void setHelp(QWidget* widg, const QString& txt)
{
  widg->setToolTip(txt);
  widg->setStatusTip(txt);
  widg->setWhatsThis(txt);
}
inline void setHelp(QAction* widg, const QString& txt)
{
  widg->setToolTip(txt);
  widg->setStatusTip(txt);
  widg->setWhatsThis(txt);
}

//! In its parent, as Qt does for the menus of the menu bar alone.
inline void showHelpOfEntries(QMenu& menu)
{
  QObject::connect(&menu, &QMenu::hovered, &menu, [&menu](const QAction* act) {
    if(auto w = menu.parentWidget())
    {
      QStatusTipEvent ev{act->statusTip()};
      QCoreApplication::sendEvent(w, &ev);
    }
  });
}
}
