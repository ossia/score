#include "DoubleSpinBox.hpp"

#include <QKeyEvent>
bool score::SpinboxWithEnter::event(QEvent* event)
{
  switch(event->type())
  {
    case QEvent::ShortcutOverride: {
      QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
      switch(keyEvent->key())
      {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
          editingFinished();
          keyEvent->accept();
          break;
        default:
          break;
      }
      break;
    }

    case QEvent::KeyPress: {
      QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
      switch(keyEvent->key())
      {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
          editingFinished();
          keyEvent->accept();
          break;
        default:
          return QSpinBox::event(event);
      }

      // Tracking the keyboard, Return sends the value shown even if it is not
      // edited, and that one is rounded
      const bool tracking = keyboardTracking();
      setKeyboardTracking(false);
      const bool ok = QSpinBox::event(event);
      setKeyboardTracking(tracking);
      return ok;
    }

    case QEvent::FocusOut: {
      editingFinished();
      break;
    }

    default:
      break;
  }

  return QSpinBox::event(event);
}

bool score::DoubleSpinboxWithEnter::event(QEvent* event)
{
  switch(event->type())
  {
    case QEvent::ShortcutOverride: {
      QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
      switch(keyEvent->key())
      {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
          editingFinished();
          keyEvent->accept();
          break;
        default:
          break;
      }
      break;
    }

    case QEvent::KeyPress: {
      QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
      switch(keyEvent->key())
      {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
          editingFinished();
          keyEvent->accept();
          break;
        default:
          return QDoubleSpinBox::event(event);
      }

      // Tracking the keyboard, Return sends the value shown even if it is not
      // edited, and that one is rounded
      const bool tracking = keyboardTracking();
      setKeyboardTracking(false);
      const bool ok = QDoubleSpinBox::event(event);
      setKeyboardTracking(tracking);
      return ok;
    }

    case QEvent::FocusOut: {
      editingFinished();
      break;
    }

    default:
      break;
  }

  return QDoubleSpinBox::event(event);
}
