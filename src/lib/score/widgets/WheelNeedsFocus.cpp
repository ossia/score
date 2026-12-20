#include "WheelNeedsFocus.hpp"

#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QPointer>
#include <QScrollBar>
#include <QWheelEvent>
#include <QWidget>

namespace score
{
namespace
{
constexpr const char* rootProperty = "_score_wheelNeedsFocus";

//! What the wheel would edit. Scroll bars are not: a scroll area hands them
//! the wheel it gets.
bool editsWithWheel(const QWidget& w) noexcept
{
  if(qobject_cast<const QScrollBar*>(&w))
    return false;
  return qobject_cast<const QComboBox*>(&w) || qobject_cast<const QAbstractSpinBox*>(&w)
         || qobject_cast<const QAbstractSlider*>(&w);
}

class WheelNeedsFocusFilter final : public QObject
{
public:
  using QObject::QObject;

  bool eventFilter(QObject* obj, QEvent* event) override
  {
    switch(event->type())
    {
      // QApplication gives the focus to a widget with Qt::WheelFocus before
      // any filter sees the wheel event: take that bit off once the widget is
      // where it is shown, which is after it was moved into the panel.
      case QEvent::Show: {
        if(!obj->isWidgetType())
          break;
        auto& w = *static_cast<QWidget*>(obj);
        if(w.focusPolicy() == Qt::WheelFocus && editsWithWheel(w) && wheelNeedsFocus(w))
          w.setFocusPolicy(Qt::StrongFocus);
        break;
      }

      // Ignored and filtered out, the event goes to the parents: QApplication
      // propagates an ignored wheel event up to the scroll area.
      case QEvent::Wheel: {
        if(!obj->isWidgetType())
          break;
        auto& w = *static_cast<QWidget*>(obj);
        if(!w.hasFocus() && editsWithWheel(w) && wheelNeedsFocus(w))
        {
          event->ignore();
          return true;
        }
        break;
      }

      default:
        break;
    }
    return false;
  }
};
}

bool wheelNeedsFocus(const QWidget& widget) noexcept
{
  for(auto w = &widget; w; w = w->parentWidget())
  {
    if(w->property(rootProperty).toBool())
      return true;
    if(w->isWindow())
      break;
  }
  return false;
}

void setWheelNeedsFocus(QWidget& root)
{
  // One per QApplication: the tests make several in a row.
  static QPointer<WheelNeedsFocusFilter> filter;
  if(!filter && qApp)
  {
    filter = new WheelNeedsFocusFilter{qApp};
    qApp->installEventFilter(filter);
  }

  root.setProperty(rootProperty, true);

  // Those already shown get no Show event until they are hidden and shown again
  for(auto w : root.findChildren<QWidget*>())
    if(w->focusPolicy() == Qt::WheelFocus && editsWithWheel(*w))
      w->setFocusPolicy(Qt::StrongFocus);
}
}
