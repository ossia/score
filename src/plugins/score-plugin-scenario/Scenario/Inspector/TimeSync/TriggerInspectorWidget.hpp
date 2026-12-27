#pragma once

#include <State/Expression.hpp>

#include <Scenario/Inspector/Expression/ExpressionMenu.hpp>

#include <score/widgets/InspectorSection.hpp>

#include <QPointer>

#include <score_plugin_scenario_export.h>

namespace score
{
struct DocumentContext;
}
namespace Inspector
{
class InspectorWidgetBase;
}
class QCheckBox;
class QToolButton;

namespace Scenario
{
class ExpressionEditorWidget;
class TimeSyncModel;
class TriggerStateLabel;
namespace Command
{
class TriggerCommandFactoryList;
}
//! The Trigger section: whether there is one, what it does, its expression
class SCORE_PLUGIN_SCENARIO_EXPORT TriggerInspectorWidget final : public Inspector::Section
{
public:
  TriggerInspectorWidget(
      const score::DocumentContext&, const Command::TriggerCommandFactoryList& fact,
      const TimeSyncModel& object, Inspector::InspectorWidgetBase* parent);

  void on_triggerChanged();

  //! For the header of the inspector: does what the box "Enabled" does, and shows it
  void setButton(QToolButton& button);

  void createTrigger();
  void removeTrigger();

  void on_triggerActiveChanged();
  void showState();

  void updateExpression(const State::Expression&);

private:
  const Command::TriggerCommandFactoryList& m_triggerCommandFactory;
  const TimeSyncModel& m_model;

  Inspector::InspectorWidgetBase* m_parent{};

  QCheckBox* m_enabled{};
  QPointer<QToolButton> m_button;
  TriggerStateLabel* m_state{};
  QWidget* m_buttons{};
  ExpressionMenu m_menu;

  ExpressionEditorWidget* m_exprEditor{};
};
}
