#include "TriggerExpressionWidget.hpp"

#include <State/MessageListSerialization.hpp>

#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SetIcons.hpp>

#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QMimeData>
#include <QToolButton>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::TriggerExpressionWidget)

namespace Scenario
{
TriggerExpressionWidget::TriggerExpressionWidget(
    const score::DocumentContext& doc, QWidget* parent, const QString& enable)
    : QWidget{parent}
    , m_enable{new QToolButton{this}}
    , m_menu{[this] { return m_expression; }, this}
    , m_editor{new ExpressionEditorWidget{doc, this}}
{
  auto lay = new score::MarginLess<QHBoxLayout>{this};
  m_editor->setMenu(m_menu.menu);
  m_editor->setExpression(m_expression);
  m_enable->setIcon(makeIcons(
      QStringLiteral(":/icons/trigger_on.png"),
      QStringLiteral(":/icons/trigger_hover.png"),
      QStringLiteral(":/icons/trigger_off.png"),
      QStringLiteral(":/icons/trigger_disabled.png")));
  m_enable->setAutoRaise(true);
  m_enable->setAccessibleName(enable);
  score::setSkinIconSize(m_enable, 28);
  score::setHelp(m_enable, enable);
  lay->addWidget(m_enable, 0, Qt::AlignLeft);
  lay->addWidget(m_editor);
  setActive(false);

  connect(m_enable, &QToolButton::clicked, this, [this] {
    setActive(true);
    enabled();
  });
  connect(m_menu.deleteAction, &QAction::triggered, this, [this] {
    setActive(false);
    disabled();
  });
  connect(m_editor, &ExpressionEditorWidget::editingFinished, this, [this] {
    edit(m_editor->expression());
  });
  con(m_menu, &ExpressionMenu::expressionChanged, this, [this](const QString& str) {
    auto e = State::parseExpression(str);
    edit(e ? *std::move(e) : State::defaultTrueExpression());
  });
}

TriggerExpressionWidget::~TriggerExpressionWidget() = default;

QSize TriggerExpressionWidget::sizeHint() const
{
  return {minimumSizeHint().width(), QWidget::sizeHint().height()};
}

void TriggerExpressionWidget::setActive(bool active)
{
  m_editor->setVisible(active);
  m_enable->setVisible(!active);
}

void TriggerExpressionWidget::setExpression(const State::Expression& e)
{
  // The editor is made again: not under the widget which changed it
  const bool same = e == m_expression;
  m_expression = e;
  if(!same)
    m_editor->setExpression(e);
}

void TriggerExpressionWidget::edit(State::Expression e)
{
  if(e != m_expression)
    edited(std::move(e));
}

void TriggerExpressionWidget::dragEnterEvent(QDragEnterEvent* event)
{
  if(event->mimeData()->hasFormat(score::mime::messagelist()))
    event->accept();
}

void TriggerExpressionWidget::dropEvent(QDropEvent* event)
{
  if(auto e = draggedTrigger(*event->mimeData()))
  {
    edit(*std::move(e));
    event->accept();
    return;
  }
  Mime<State::MessageList>::Deserializer des{*event->mimeData()};
  const State::MessageList messages = des.deserialize();
  if(messages.empty())
    return;
  if(auto e = State::parseExpression(
         "{" + State::toString(State::Pulse{messages[0].address.address}) + "}"))
    edit(*std::move(e));
  event->accept();
}
}
