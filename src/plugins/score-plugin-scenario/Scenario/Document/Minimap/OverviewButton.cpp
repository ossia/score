#include "OverviewButton.hpp"

#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <QCoreApplication>
#include <QEvent>
#include <QPainter>
#include <QStatusTipEvent>

#include <cmath>

namespace Scenario
{
OverviewButton::OverviewButton(Kind kind, QWidget* parent)
    : QAbstractButton{parent}
    , m_kind{kind}
{
  setObjectName(
      kind == Extend ? QStringLiteral("ExtendOverview") : QStringLiteral("FitOverview"));
  setFocusPolicy(Qt::NoFocus);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
  setAttribute(Qt::WA_Hover);
  setAccessibleName(kind == Extend ? tr("See further") : tr("Up to the end"));
  score::onSkinChange(this, [this] {
    updateGeometry();
    update();
  });
}

void OverviewButton::setAction(
    std::function<void()> action, std::function<TimeVal()> length)
{
  m_length = std::move(length);
  disconnect(this, &QAbstractButton::clicked, nullptr, nullptr);
  connect(this, &QAbstractButton::clicked, this, [this, action = std::move(action)] {
    action();
    updateHelp();
  });
}

QSize OverviewButton::sizeHint() const
{
  // Two of them are as wide as the strip under them
  return {score::scaledPixels(56) / 2, 20};
}

void OverviewButton::updateHelp()
{
  if(!m_length)
    return;
  const auto text = m_kind == Extend
                        ? tr("The view goes half as far again: up to %1. The score "
                             "stays as it is.")
                        : tr("The view goes as far as the interval and what it holds: "
                             "up to %1. The score stays as it is.");
  score::setHelp(this, accessibleName(), text.arg(m_length().toString()));
  if(underMouse())
  {
    QStatusTipEvent shown{statusTip()};
    QCoreApplication::sendEvent(this, &shown);
  }
}

bool OverviewButton::event(QEvent* event)
{
  if(event->type() == QEvent::Enter)
    updateHelp();
  return QAbstractButton::event(event);
}

void OverviewButton::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  const auto& ground = Process::Style::instance().MinimapBackground();
  p.fillRect(rect(), ground);
  const auto tile = isDown()       ? score::ButtonTile::Pressed
                    : underMouse() ? score::ButtonTile::Hovered
                                   : score::ButtonTile::None;
  if(m_kind == Extend)
    return Process::GridStyle::instance().add(p, rect(), tile);

  // The end, brought to the one of the content
  const double x = std::round(width() / 2.), y = std::round(height() / 2.);
  score::paintButtonTile(
      p, QRectF{x - 8., y - 8., 16., 16.}, score::Skin::instance().WidgetPalette, tile);
  const auto color = Process::iconColor(Process::IconState::On, ground.color());
  p.fillRect(QRectF{x - 6., y - 5., 1., 10.}, color);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(QRectF{x - 1., y - .5, 6., 1.}, color);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawPolygon(QPolygonF{{x - 4.5, y}, {x - .5, y - 4.}, {x - .5, y + 4.}});
}
}
