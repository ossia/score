#pragma once
#include <State/Expression.hpp>

#include <Scenario/Inspector/ExpressionValidator.hpp>

#include <QPointer>
#include <QString>
#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace score
{
struct DocumentContext;
}
/* ****************************************************************
 * This class contain an aggregation of simples expressions.
 *
 * We assume that the global expression is "linear"
 * (without parenthesis)
 *
 * ****************************************************************/

class QVBoxLayout;
class QMenu;
class QToolButton;

namespace Scenario
{
class SimpleExpressionEditorWidget;

// TODO move in State lib
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT ExpressionEditorWidget : public QWidget
{
  W_OBJECT(ExpressionEditorWidget)
public:
  explicit ExpressionEditorWidget(
      const score::DocumentContext& doc, QWidget* parent = nullptr);

  State::Expression expression();
  void setExpression(State::Expression e);
  void setMenu(QMenu* btn);

  //! The buttons that add a condition and open the menu, for the header of the
  //! section the expression is in
  QWidget* makeHeaderButtons(QWidget* parent);

  void addNewTerm();
  void addNewTermAndFinish();
  void on_editFinished();

public:
  void editingFinished() W_SIGNAL(editingFinished);
  void resetExpression() W_SIGNAL(resetExpression);

private:
  //	void on_operatorChanged(int i);
  // TODO on_modelChanged()

  void exploreExpression(State::Expression e);

  QString currentExpr();
  void removeTerm(int index);
  void removeTermAndFinish(int index);
  void updateButtons();

  const score::DocumentContext& m_context;
  std::vector<SimpleExpressionEditorWidget*> m_relations;

  QVBoxLayout* m_mainLayout{};

  QMenu* m_menu{};
  QPointer<QToolButton> m_add;

  QString m_expression{};
};
}
