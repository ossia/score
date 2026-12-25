#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <QPalette>
#include <QWidget>

namespace score
{
namespace
{
const char* const validityProperty = "score_input_validity";

void applyValidity(QWidget& w, InputValidity v)
{
  if(w.testAttribute(Qt::WA_SetPalette))
    w.setPalette({});
  if(v == InputValidity::Valid)
    return;

  QPalette p;
  auto& skin = Skin::instance();
  const QColor field = w.palette().color(QPalette::Base);
  // The text is dark on a light field: only a tint of the color there
  const auto base = [&](const Brush& brush) {
    return field.lightness() < 128 ? brush.darker.brush.color()
                                   : mix(field, brush.color(), 0.2);
  };
  switch(v)
  {
    case InputValidity::Valid:
      break;
    case InputValidity::Unknown:
      p.setColor(QPalette::Base, base(skin.Warn2));
      p.setColor(QPalette::Light, skin.Warn3.color());
      p.setColor(QPalette::Midlight, skin.Warn3.darker.brush.color());
      break;
    case InputValidity::Invalid:
      p.setColor(QPalette::Base, base(skin.Warn3));
      p.setColor(QPalette::Light, skin.Warn3.color());
      p.setColor(QPalette::Midlight, skin.Warn3.darker300.brush.color());
      break;
  }
  w.setPalette(p);
}
}

void setInputValidity(QWidget& w, InputValidity v)
{
  const bool first = !w.property(validityProperty).isValid();
  w.setProperty(validityProperty, static_cast<int>(v));

  if(first)
  {
    QObject::connect(&Skin::instance(), &Skin::changed, &w, [&w] {
      applyValidity(w, static_cast<InputValidity>(w.property(validityProperty).toInt()));
    });
  }

  applyValidity(w, v);
}
}
