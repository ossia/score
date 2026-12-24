#include "InlineEdit.hpp"

#include <QApplication>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QPointer>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::InlineEdit)
namespace score
{
InlineEdit::InlineEdit(
    const QString& text, std::function<bool(End)> onEnd, QWidget* parent)
    : QLineEdit{text, parent}
    , m_initial{text}
    , m_onEnd{std::move(onEnd)}
{
  selectAll();
}

InlineEdit::~InlineEdit() = default;

void InlineEdit::end(End how)
{
  // Closing takes the focus away, which ends it too
  if(m_ended)
    return;
  m_ended = true;
  // What it is told can rebuild the panel it is in
  const QPointer<InlineEdit> self{this};
  const bool close = m_onEnd(how);
  if(!self)
    return;
  if(!close)
  {
    m_ended = false;
    return;
  }
  hide();
  deleteLater();
}

bool InlineEdit::event(QEvent* event)
{
  // These end the edit before being the shortcuts of anything else
  if(event->type() == QEvent::ShortcutOverride)
  {
    const auto key = static_cast<QKeyEvent*>(event)->key();
    if(key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape)
    {
      event->accept();
      return true;
    }
  }
  return QLineEdit::event(event);
}

void InlineEdit::keyPressEvent(QKeyEvent* event)
{
  switch(event->key())
  {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      event->accept();
      end(End::Confirmed);
      break;
    case Qt::Key_Escape:
      event->accept();
      end(End::Cancelled);
      break;
    default:
      QLineEdit::keyPressEvent(event);
      break;
  }
}

void InlineEdit::focusOutEvent(QFocusEvent* event)
{
  QLineEdit::focusOutEvent(event);
  // Its own context menu does not end it
  const auto* popup = QApplication::activePopupWidget();
  if(event->reason() == Qt::PopupFocusReason && popup && popup->parentWidget() == this)
    return;
  end(End::Left);
}
}
