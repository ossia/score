#pragma once
#include <QPointer>
#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <vector>

class QToolButton;
namespace score
{
struct DocumentContext;
struct SpeedSlider;
}

namespace Scenario
{
class IntervalModel;
class SCORE_PLUGIN_SCENARIO_EXPORT SpeedWidget final : public QWidget
{
public:
  SpeedWidget(bool withButtons, bool showText, QWidget* parent);
  ~SpeedWidget() override;

  void setInterval(const IntervalModel&);
  void unsetInterval();

private:
  QSize sizeHint() const override;
  //! Shows a speed of the model, which is not written back
  void show(double speed);
  void showPreset();
  QPointer<const IntervalModel> m_model;
  score::SpeedSlider* m_slider{};
  std::vector<QToolButton*> m_presets;
  bool m_showing{};
};
}
