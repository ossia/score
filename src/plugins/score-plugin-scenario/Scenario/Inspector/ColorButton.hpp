#pragma once
#include <score/model/ColorReference.hpp>

#include <QColor>
#include <QToolButton>

#include <verdigris>

namespace Scenario
{
//! The colour of an object, or of several, and the palette to change it
class ColorButton final : public QToolButton
{
  W_OBJECT(ColorButton)
public:
  explicit ColorButton(QWidget* parent = nullptr);
  ~ColorButton() override;

  void setColor(QColor c) { setColors(c, c); }
  //! Half and half, for objects that do not have the same
  void setColors(QColor first, QColor second);

  void colorChosen(score::ColorRef arg) W_SIGNAL(colorChosen, arg);

private:
  void openPalette();
  void paintEvent(QPaintEvent* event) override;

  QColor m_first;
  QColor m_second;
};
}
