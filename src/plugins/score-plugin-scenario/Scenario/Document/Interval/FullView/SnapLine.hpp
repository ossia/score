#pragma once
#include <QGraphicsLineItem>
#include <QObject>

namespace Scenario
{
//! Where the magnetism holds what is dragged: a dashed line from the top to the bottom
//! of a view, until the button is released or the gesture is cancelled.
class SnapLine final
    : public QObject
    , public QGraphicsLineItem
{
public:
  explicit SnapLine(QGraphicsItem& over);

  void show(double x);
  void hide();

private:
  bool eventFilter(QObject* watched, QEvent* event) override;
};
}
