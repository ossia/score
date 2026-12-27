#include "TriggerStateLabel.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/FormColumns.hpp>

#include <QPainter>

namespace Scenario
{
TriggerStateLabel::TriggerStateLabel(QWidget* parent)
    : QLabel{parent}
{
  setObjectName(QStringLiteral("TriggerState"));
  setFixedHeight(score::scaledPixels(22));
  setContentsMargins(score::scaledPixels(6), 0, 0, 0);
}

void TriggerStateLabel::setWaiting(bool b)
{
  m_waiting = b;
  update();
}

void TriggerStateLabel::paintEvent(QPaintEvent* event)
{
  {
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    QColor back = palette().color(m_waiting ? QPalette::Highlight : QPalette::Base);
    if(m_waiting)
      back.setAlphaF(0.22);
    p.setBrush(back);
    p.setPen(Inspector::raised(*this, 0.12));
    p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
  }
  QLabel::paintEvent(event);
}
}
