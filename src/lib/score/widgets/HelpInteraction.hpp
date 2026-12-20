#pragma once
#include <QAction>
#include <QKeySequence>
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
}
