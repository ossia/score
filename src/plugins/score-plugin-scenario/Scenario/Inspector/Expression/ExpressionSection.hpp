#pragma once
#include <State/Expression.hpp>

#include <Scenario/Inspector/Expression/ExpressionMenu.hpp>

#include <score/widgets/InspectorSection.hpp>

#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace score
{
struct DocumentContext;
}
class QCheckBox;
class QToolButton;

namespace Scenario
{
class EventModel;
class ExpressionEditorWidget;
class TriggerStateLabel;

/**
 * @brief An expression that something can have, laid out as the trigger of a sync:
 * whether there is one, what it does now, then its terms.
 *
 * What it shows is given with setExpression; what the user asks for is only told.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ExpressionSection final : public Inspector::Section
{
  W_OBJECT(ExpressionSection)
public:
  ExpressionSection(
      const QString& title, const QString& help, const score::DocumentContext& ctx,
      QWidget* parent);
  ~ExpressionSection() override;

  //! None if it is empty
  void setExpression(const State::Expression& e);
  //! Of several objects, which do not have the same
  void setMixed();
  //! What is said of it while there is one
  void setState(const QString& text, bool waiting = false);

  //! For the header of the inspector: does what the box "Enabled" does, and shows it
  void setButton(QToolButton& button);

  [[nodiscard]] ExpressionEditorWidget& editor() const noexcept { return *m_editor; }

  void enabled() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, enabled)
  void disabled() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, disabled)
  void edited(State::Expression e) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, edited, e)

private:
  void edit(State::Expression e);
  void refresh();
  //! An address dropped anywhere else than on one, if the drops are accepted
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;

  State::Expression m_expression;
  QString m_text;
  ExpressionMenu m_menu;
  QCheckBox* m_enabled{};
  QPointer<QToolButton> m_button;
  TriggerStateLabel* m_state{};
  ExpressionEditorWidget* m_editor{};
  QWidget* m_buttons{};
  bool m_mixed{};
  bool m_waiting{};
};

//! The condition of an event, in the inspector of what starts with it
SCORE_PLUGIN_SCENARIO_EXPORT ExpressionSection* makeConditionSection(
    const EventModel& event, const QString& help, const score::DocumentContext& ctx,
    QWidget* parent);
}
