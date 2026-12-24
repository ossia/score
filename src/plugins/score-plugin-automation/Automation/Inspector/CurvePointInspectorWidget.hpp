#pragma once

#include <Process/TimeValue.hpp>

#include <Curve/Palette/CommandObjects/MovePointCommandObject.hpp>

#include <Inspector/InspectorWidgetBase.hpp>

#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <QPointer>

#include <score_plugin_automation_export.h>

class QDoubleSpinBox;
class QWidget;
namespace score
{
class TimeSpinBox;
}
namespace Inspector
{
class CheckedField;
class Layout;
}
namespace Curve
{
class PointModel;
class SCORE_PLUGIN_AUTOMATION_EXPORT PointInspectorWidget
    : public Inspector::InspectorWidgetBase
{
public:
  explicit PointInspectorWidget(
      const Curve::PointModel& model, const score::DocumentContext& context,
      QWidget* parent);

protected:
  //! Shows the position of the point, wherever it was changed from
  virtual void updateDisplayedValues();

  QPointer<const Curve::PointModel> m_model;

  Inspector::Layout* m_layout{};
  score::TimeSpinBox* m_XBox{};
  Inspector::CheckedField* m_timeField{};
  TimeVal m_duration{};
};
}

namespace Automation
{
class ProcessModel;
class PointInspectorWidget final : public Curve::PointInspectorWidget
{
public:
  explicit PointInspectorWidget(
      const Curve::PointModel& model, const score::DocumentContext& context,
      QWidget* parent);

private:
  void updateDisplayedValues() override;
  void showRange();
  void movePointTo(double x);
  void on_pointYChanged(double);
  void on_editXFinished();
  void on_editYFinished();
  Curve::StateBase* m_moveState{};
  Curve::MovePointCommandObject m_moveX;
  OngoingCommandDispatcher& m_dispatcher;

  QDoubleSpinBox* m_YBox{};
  const Automation::ProcessModel& m_automation;
  double m_yFactor{};
  double m_Ymin{};
  bool m_startedEditing{};
};
}
