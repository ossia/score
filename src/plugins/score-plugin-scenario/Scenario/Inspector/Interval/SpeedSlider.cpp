#include <Scenario/Commands/Interval/SetIntervalSpeed.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>

#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/FormColumns.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/StyleSheets.hpp>
#include <score/widgets/TextLabel.hpp>

#include <QApplication>
#include <QFontMetrics>
#include <QGridLayout>
#include <QSlider>
#include <QToolButton>
#include <QWidget>

#include <array>
#include <cmath>

namespace Scenario
{
static constexpr std::array<double, 5> speed_presets{0.01, 0.5, 1., 2., 5.};

SpeedWidget::SpeedWidget(bool withButtons, bool showText, QWidget* parent)
    : QWidget{parent}
{
  setObjectName("SpeedSlider");

  auto lay = new score::MarginLess<QGridLayout>{this};
  lay->setHorizontalSpacing(0);
  lay->setVerticalSpacing(0);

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
        if(m_edit)
          m_edit->submit<Command::SetIntervalSpeed>(*m_model, s);
        else
          dur.setSpeed(s);
      }
      showPreset();
    }
  };

  if(withButtons)
  {
    // The presets under the slider, the one in use lit
    int btn_col = 0;
    m_presets.reserve(speed_presets.size());
    for(double factor : speed_presets)
    {
      auto pb = new Inspector::ChoiceButton{
          QStringLiteral("× ") + QString::number(factor), QString::number(factor), this};
      pb->setAccessibleName(QObject::tr("Speed × %1").arg(factor));
      pb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      score::onSkinChange(pb, [pb, factor] {
        pb->setMinimumWidth(
            pb->fontMetrics().horizontalAdvance(QString::number(factor))
            + score::scaledPixels(6));
      });

      connect(pb, &QToolButton::clicked, this, [this, factor] {
        m_slider->setSpeed(factor);
        commit();
        showPreset();
      });
      lay->addWidget(pb, 1, btn_col++, 1, 1);
      m_presets.push_back(pb);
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
    lay->addWidget(m_slider, 0, 0, 1, int(speed_presets.size()));
    for(int i = 0; i < int(speed_presets.size()); i++)
      lay->setColumnStretch(i, 1);
  }
  else
  {
    lay->addWidget(m_slider, 0, 0, 1, 1);
  }
  connect(m_slider, &score::SpeedSlider::valueChanged, this, setSpeedFun);
  connect(m_slider, &score::SpeedSlider::sliderReleased, this, [this] { commit(); });

  // Never narrower than its longest value: the slider's painter elides what
  // does not fit within its width less a padding on each side, and this
  // leaves room for more than those two. In the inspector it has the width of
  // the other fields.
  if(!withButtons)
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

void SpeedWidget::commit()
{
  if(m_edit)
    m_edit->commit();
}

void SpeedWidget::setInterval(
    const IntervalModel& m, const score::DocumentContext& ctx)
{
  setInterval(m);
  m_edit = std::make_unique<OngoingCommandDispatcher>(ctx.commandStack);
}

void SpeedWidget::setInterval(const IntervalModel& m)
{
  commit();
  m_edit.reset();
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
  showPreset();
}

void SpeedWidget::showPreset()
{
  if(!m_model)
    return;
  const double speed = m_model->duration.speed();
  for(std::size_t i = 0; i < m_presets.size(); i++)
  {
    // The slider stops at a hundredth
    m_presets[i]->setChecked(std::abs(std::max(speed, 0.01) - speed_presets[i]) < 1e-3);
  }
}

void SpeedWidget::unsetInterval()
{
  commit();
  m_edit.reset();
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
