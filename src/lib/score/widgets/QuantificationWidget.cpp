#include <score/model/Skin.hpp>
#include <score/widgets/QuantificationWidget.hpp>

#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>

#include <cmath>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::QuantificationWidget)

namespace score
{
namespace
{
static int indexForQuantification(double d) noexcept
{
  if(d == -1.)
    return 0;
  if(d == 0.)
    return 1;
  if(d == 0.125)
    return 2;
  if(d == 0.250)
    return 3;
  if(d == 0.500)
    return 4;
  if(d == 1)
    return 5;
  if(d == 2)
    return 6;
  if(d == 4)
    return 7;
  if(d == 8)
    return 8;
  if(d == 16)
    return 9;
  if(d == 32)
    return 10;

  return 0;
}

static double quantificationForIndex(int d) noexcept
{
  switch(d)
  {
    case 0:
      return -1.;
    case 1:
      return 0.;
    case 2:
      return 0.125;
    case 3:
      return 0.250;
    case 4:
      return 0.500;
    case 5:
      return 1.;
    case 6:
      return 2.;
    case 7:
      return 4.;
    case 8:
      return 8.;
    case 9:
      return 16.;
    case 10:
      return 32.;
    default:
      return 0.;
  }
}
}

QIcon glyphIcon(const std::function<void(QPainter&, const QColor&)>& paint)
{
  const auto& skin = Skin::instance();
  QIcon res;
  for(const auto& [mode, color] :
      {std::pair{QIcon::Normal, skin.LightGray.color()},
       {QIcon::Selected, skin.Light.color()},
       {QIcon::Disabled, skin.Gray.color()}})
    for(const double ratio : {1., 2.})
    {
      QPixmap pix{QSize{16, 16} * ratio};
      pix.setDevicePixelRatio(ratio);
      pix.fill(Qt::transparent);
      {
        QPainter p{&pix};
        paint(p, color);
      }
      res.addPixmap(pix, mode);
    }
  return res;
}

void paintQuantization(QPainter& p, QPointF at, double rate, const QColor& color)
{
  const double x = std::round(at.x()), y = std::round(at.y());
  p.save();
  const bool waits = rate > 0.;
  const double head = x + (waits ? 9. : 11.5);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{x + 1., y + 7., head - x - 2., 2.}, color);
  if(waits && rate <= 1.)
  {
    p.fillRect(QRectF{x + 11., y + 2., 1., 12.}, color);
    p.fillRect(QRectF{x + 13., y + 2., 1., 12.}, color);
  }
  else if(waits)
  {
    p.fillRect(QRectF{x + 11., y + 5., 1., 6.}, color);
  }
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen{color, 1.4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin});
  const QPointF arrow[3]{
      {head - 3.5, y + 4.5}, {head, y + 8.}, {head - 3.5, y + 11.5}};
  p.drawPolyline(arrow, 3);
  p.restore();
}

QIcon quantizationIcon(double rate)
{
  if(rate < 0.)
    return {};
  return glyphIcon([rate](QPainter& p, const QColor& color) {
    paintQuantization(p, {}, rate, color);
  });
}

QuantificationWidget::QuantificationWidget(QWidget* parent)
    : QComboBox{parent}
{
  for(const auto& [name, rate] : choices())
    addItem(quantizationIcon(rate), name);
  connect(this, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    quantificationChanged(quantificationForIndex(idx));
  });
}

std::vector<std::pair<QString, double>> QuantificationWidget::choices()
{
  const QString names[]{
      tr("Parent"), tr("Free"),   tr("8 bars"), tr("4 bars"), tr("2 bars"), tr("1 bar "),
      tr("1/2   "), tr("1/4   "), tr("1/8   "), tr("1/16  "), tr("1/32  ")};
  std::vector<std::pair<QString, double>> res;
  res.reserve(std::size(names));
  for(int i = 0; i < std::ssize(names); i++)
    res.emplace_back(names[i], quantificationForIndex(i));
  return res;
}

double QuantificationWidget::quantification() const noexcept
{
  return quantificationForIndex(currentIndex());
}

void QuantificationWidget::setQuantification(double d)
{
  const QSignalBlocker block{this};
  setCurrentIndex(indexForQuantification(d));
}

TimeSignatureWidget::TimeSignatureWidget()
{
  setContentsMargins(0, 0, 0, 0);
}

void TimeSignatureWidget::setSignature(std::optional<ossia::time_signature> t)
{
  if(t)
  {
    setText(QStringLiteral("%1/%2").arg(t->upper).arg(t->lower));
  }
  else
  {
    setText(QStringLiteral("0/0"));
  }
}

std::optional<ossia::time_signature> TimeSignatureWidget::signature() const
{
  return ossia::get_time_signature(this->text().toStdString());
}

}
