#include "SingleLineEditorKeys.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLineEdit>

namespace score
{
bool isSingleLineEditorKey(const QKeyEvent& e) noexcept
{
  const auto mods = e.modifiers() & ~Qt::KeypadModifier;
  if(mods != Qt::NoModifier)
    return false;
  switch(e.key())
  {
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Escape:
      return true;
    default:
      return false;
  }
}

namespace
{
//! The widget that has the focus edits a single line of text or a number
bool isSingleLineEditor(const QObject& obj) noexcept
{
  if(auto e = qobject_cast<const QLineEdit*>(&obj))
    return !e->isReadOnly();
  if(auto s = qobject_cast<const QAbstractSpinBox*>(&obj))
    return !s->isReadOnly();
  if(auto c = qobject_cast<const QComboBox*>(&obj))
    return c->isEditable();
  return false;
}

class SingleLineEditorKeys final : public QObject
{
public:
  using QObject::QObject;

  bool eventFilter(QObject* obj, QEvent* event) override
  {
    // Accepted, and still delivered: the editor and its own filters see it as
    // before, the shortcut map does not run.
    if(event->type() == QEvent::ShortcutOverride)
    {
      auto& e = *static_cast<QKeyEvent*>(event);
      if(isSingleLineEditorKey(e) && isSingleLineEditor(*obj))
        e.accept();
    }
    return false;
  }
};
}

void claimSingleLineEditorKeys(QObject& owner)
{
  if(auto app = QCoreApplication::instance())
    app->installEventFilter(new SingleLineEditorKeys{&owner});
}
}
