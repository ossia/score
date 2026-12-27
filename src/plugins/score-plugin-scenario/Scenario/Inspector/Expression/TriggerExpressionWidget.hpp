#pragma once
#include <State/Expression.hpp>

#include <Scenario/Inspector/Expression/ExpressionMenu.hpp>

#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace score
{
struct DocumentContext;
}
class QToolButton;

namespace Scenario
{
class ExpressionEditorWidget;

//! The expression of what can be triggered: a button to have one, then its editor
//! and its menu.
class SCORE_PLUGIN_SCENARIO_EXPORT TriggerExpressionWidget final : public QWidget
{
  W_OBJECT(TriggerExpressionWidget)
public:
  TriggerExpressionWidget(
      const score::DocumentContext& doc, QWidget* parent,
      const QString& enable = tr("Enable trigger"));
  ~TriggerExpressionWidget() override;

  void setActive(bool active);
  void setExpression(const State::Expression& e);

  //! The address takes what is left: an inspector is not made wider for it.
  QSize sizeHint() const override;

  void enabled() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, enabled)
  void disabled() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, disabled)
  void edited(State::Expression e) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, edited, e)

private:
  void edit(State::Expression e);
  //! An address dropped anywhere else than on one, if the drops are accepted
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;

  State::Expression m_expression;
  QToolButton* m_enable{};
  ExpressionMenu m_menu;
  ExpressionEditorWidget* m_editor{};
};
}
