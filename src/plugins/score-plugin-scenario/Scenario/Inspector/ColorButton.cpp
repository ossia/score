#include "ColorButton.hpp"

#include <Process/Style/ScenarioStyle.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/FormColumns.hpp>

#include <QFrame>
#include <QGridLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::ColorButton)
namespace Scenario
{
namespace
{
void paintColor(QToolButton& b, QColor first, QColor second, bool chosen)
{
  QPainter p{&b};
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF{b.rect()}.adjusted(1.5, 1.5, -1.5, -1.5);
  QPainterPath shape;
  shape.addRoundedRect(r, 3., 3.);
  p.fillPath(shape, first);
  if(second != first)
  {
    QPainterPath half;
    half.addPolygon(QPolygonF{{r.topRight(), r.bottomRight(), r.bottomLeft()}});
    half.closeSubpath();
    p.fillPath(shape.intersected(half), second);
  }
  p.setPen(QPen{Inspector::raised(b, 0.35), 1.});
  p.drawPath(shape);
  if(chosen || b.hasFocus() || b.underMouse())
  {
    // Two rings: one of them shows on any colour
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen{b.palette().color(QPalette::WindowText), 1.6});
    p.drawRoundedRect(QRectF{b.rect()}.adjusted(0.8, 0.8, -0.8, -0.8), 3.5, 3.5);
    p.setPen(QPen{b.palette().color(QPalette::Window), 1.});
    p.drawRoundedRect(QRectF{b.rect()}.adjusted(2.2, 2.2, -2.2, -2.2), 2.5, 2.5);
  }
}

class PaletteColor final : public QToolButton
{
public:
  PaletteColor(QColor c, const QString& name, bool chosen, QWidget* parent)
      : QToolButton{parent}
      , m_color{c}
      , m_chosen{chosen}
  {
    const int s = score::scaledPixels(18);
    setFixedSize(s, s);
    setAccessibleName(name);
    setToolTip(name);
  }

private:
  void paintEvent(QPaintEvent*) override { paintColor(*this, m_color, m_color, m_chosen); }

  QColor m_color;
  bool m_chosen{};
};
}

ColorButton::ColorButton(QWidget* parent)
    : QToolButton{parent}
{
  const int s = score::scaledPixels(18);
  setFixedSize(s, s);
  setAccessibleName(tr("Color"));
  connect(this, &QToolButton::clicked, this, &ColorButton::openPalette);
}

ColorButton::~ColorButton() = default;

void ColorButton::setColors(QColor first, QColor second)
{
  m_first = first;
  m_second = second;
  update();
}

void ColorButton::paintEvent(QPaintEvent*)
{
  paintColor(*this, m_first, m_second, false);
}

void ColorButton::openPalette()
{
  auto* popup = new QFrame{this, Qt::Popup};
  popup->setObjectName(QStringLiteral("ColorPalette"));
  popup->setAttribute(Qt::WA_DeleteOnClose);
  popup->setFrameShape(QFrame::StyledPanel);
  auto* grid = new QGridLayout{popup};
  grid->setSpacing(score::scaledPixels(3));
  const int margin = score::scaledPixels(8);
  grid->setContentsMargins(margin, margin, margin, margin);

  const auto colors = score::Skin::instance().getDefaultPaletteColors();
  constexpr int columns = 8;
  // The last one stands for the default colour, which has its own button
  const int count = std::max(0, int(colors.size()) - 1);
  for(int i = 0; i < count; i++)
  {
    const auto& [color, name] = colors[i];
    auto* b = new PaletteColor{
        color, name, color == m_first && color == m_second, popup};
    connect(b, &QToolButton::clicked, popup, [this, popup, name = name] {
      popup->close();
      if(const auto col = score::ColorRef::ColorFromString(name))
        colorChosen(*col);
    });
    grid->addWidget(b, i / columns, i % columns);
  }

  auto* def = new QPushButton{tr("Default color"), popup};
  connect(def, &QPushButton::clicked, popup, [this, popup] {
    popup->close();
    colorChosen(&Process::Style::instance().IntervalDefaultBackground());
  });
  grid->addWidget(def, (count + columns - 1) / columns, 0, 1, columns);

  popup->move(mapToGlobal(QPoint{0, height() + 2}));
  popup->show();
}
}
