#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/StyleSheets.hpp>
#include <score/widgets/TextLabel.hpp>

#include <QApplication>
#include <QFontMetrics>
#include <QGridLayout>
#include <QPushButton>
#include <QSlider>
#include <QWidget>

namespace Scenario
{

SpeedWidget::SpeedWidget(bool withButtons, bool showText, QWidget* parent)
    : QWidget{parent}
{
  setObjectName("SpeedSlider");

  auto lay = new score::MarginLess<QGridLayout>{this};
  lay->setHorizontalSpacing(1);
  lay->setVerticalSpacing(1);

  auto setSpeedFun = [this](double) {
    // Showing the model's speed: the slider's, rounded, must not replace it
    if(m_showing)
      return;
    if(m_model)
    {
      auto& dur = ((IntervalModel&)(*m_model)).duration;
      auto s = m_slider->speed();
      if(dur.speed() != s)
      {
        dur.setSpeed(s);
      }
    }
  };

  if(withButtons)
  {
    // Buttons
    int btn_col = 0;
    for(double factor : {0., 0.5, 1., 2., 5.})
    {
      auto pb = new QPushButton{"× " + QString::number(factor), this};

      pb->setMinimumWidth(score::scaledPixels(35));
      pb->setMaximumWidth(score::scaledPixels(45));
      pb->setFlat(true);
      pb->setContentsMargins(0, 0, 0, 0);

      connect(pb, &QPushButton::clicked, this, [this, factor] {
        m_slider->setSpeed(factor);
      });
      lay->addWidget(pb, 1, btn_col++, 1, 1);
    }
  }

  // Slider
  m_slider = new score::SpeedSlider{this};
  m_slider->showText = showText;
  score::setHelp(
      m_slider, QObject::tr("Tempo (BPM), or speed (×)"),
      QObject::tr("The playback's tempo in beats per minute, or its speed as a "
                  "multiple of the written one. Drag to change it, right-click to "
                  "type it, Ctrl+right-click for the written speed."));

  if(withButtons)
  {
    lay->addWidget(m_slider, 0, 0, 1, 5);

    for(int i = 0; i < 5; i++)
      lay->setColumnStretch(i, 0);
    lay->setColumnStretch(5, 10);
  }
  else
  {
    lay->addWidget(m_slider, 0, 0, 1, 1);
  }
  connect(m_slider, &score::SpeedSlider::valueChanged, this, setSpeedFun);

  // Never narrower than its longest value: the slider's painter elides what
  // does not fit within its width less a padding on each side, and this
  // leaves room for more than those two.
  score::onSkinChange(m_slider, [sl = m_slider, showText] {
    const QFontMetrics fm{score::Skin::instance().SliderFont};
    const int text = std::max(
        fm.horizontalAdvance(
            showText ? QStringLiteral("speed: × 99.99") : QStringLiteral("× 99.99")),
        fm.horizontalAdvance(QStringLiteral("999.9 BPM")));
    sl->setMinimumWidth(text + 5 * score::scaledPixels(4));
  });
}

SpeedWidget::~SpeedWidget() { }

void SpeedWidget::setInterval(const IntervalModel& m)
{
  if(m_model)
  {
    QObject::disconnect(&m_model->duration, nullptr, this, nullptr);
  }

  m_model = &m;
  show(m.duration.speed());

  con(m.duration, &IntervalDurations::speedChanged, this, [this](double s) {
    if(!qFuzzyCompare(s, m_slider->speed()))
      show(s);
  });
}

void SpeedWidget::show(double speed)
{
  m_showing = true;
  m_slider->setSpeed(speed);
  m_showing = false;
}

void SpeedWidget::unsetInterval()
{
  if(m_model)
  {
    QObject::disconnect(&m_model->duration, nullptr, this, nullptr);
  }

  m_model = nullptr;
}

QSize SpeedWidget::sizeHint() const
{
  auto sz = QWidget::sizeHint();
  sz.setWidth(score::scaledPixels(200));
  return sz;
}
}
