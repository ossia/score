#pragma once
#include <QPointer>
#include <QWidget>

#include <memory>

#include <score_plugin_scenario_export.h>

#include <vector>

class QToolButton;
class OngoingCommandDispatcher;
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

  //! What is done with the slider is not undone, as what the play tool does
  void setInterval(const IntervalModel&);
  //! Each gesture is an undo step
  void setInterval(const IntervalModel&, const score::DocumentContext&);
  void unsetInterval();

private:
  QSize sizeHint() const override;
  //! Shows a speed of the model, which is not written back
  void show(double speed);
  void showPreset();
  void commit();
  QPointer<const IntervalModel> m_model;
  std::unique_ptr<OngoingCommandDispatcher> m_edit;
  score::SpeedSlider* m_slider{};
  std::vector<QToolButton*> m_presets;
  bool m_showing{};
};
}
