#pragma once
#include <Process/TimeValue.hpp>

#include <QAbstractButton>

#include <score_plugin_scenario_export.h>

#include <functional>

namespace Scenario
{
/**
 * At the right of the overview, after the furthest place its end can be dragged to:
 * one lets the view go half as far again, the other as far as the content goes. The
 * score itself does not change.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT OverviewButton final : public QAbstractButton
{
public:
  enum Kind : uint8_t
  {
    Extend,
    FitContent
  };
  explicit OverviewButton(Kind kind, QWidget* parent = nullptr);

  //! `length`: how far the view goes after `action`
  void setAction(std::function<void()> action, std::function<TimeVal()> length);

  QSize sizeHint() const override;

private:
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent*) override;
  void updateHelp();

  std::function<TimeVal()> m_length;
  Kind m_kind;
};
}
