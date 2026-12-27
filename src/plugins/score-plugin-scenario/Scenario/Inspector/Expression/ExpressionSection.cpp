#include "ExpressionSection.hpp"

#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>
#include <Scenario/Inspector/Expression/TriggerStateLabel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <QCheckBox>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QSignalBlocker>
#include <QToolButton>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::ExpressionSection)

namespace Scenario
{
ExpressionSection::ExpressionSection(
    const QString& title, const QString& help, const score::DocumentContext& ctx,
    QWidget* parent)
    : Inspector::Section{title, parent}
    , m_text{tr("Armed")}
    , m_menu{[this] { return m_expression; }, this}
    , m_enabled{new QCheckBox}
    , m_state{new TriggerStateLabel}
    , m_editor{new ExpressionEditorWidget{ctx, this}}
{
  m_enabled->setObjectName(QStringLiteral("ExpressionEnabled"));
  score::setHelp(m_enabled, title, title + QLatin1Char('\n') + help);
  score::setHelp(this, help);
  rows().addRow(tr("Enabled"), m_enabled, m_state);
  m_editor->setMenu(m_menu.menu);
  m_editor->setExpression(m_expression);
  rows().addRow(m_editor);
  m_buttons = m_editor->makeHeaderButtons(this);
  addHeaderWidget(m_buttons);
  refresh();

  connect(m_enabled, &QCheckBox::clicked, this, [this](bool b) {
    // What is shown follows what the objects take
    refresh();
    if(b)
      enabled();
    else
      disabled();
  });
  connect(m_menu.deleteAction, &QAction::triggered, this, [this] { disabled(); });
  connect(m_editor, &ExpressionEditorWidget::editingFinished, this, [this] {
    edit(m_editor->expression());
  });
  con(m_menu, &ExpressionMenu::expressionChanged, this, [this](const QString& str) {
    auto e = State::parseExpression(str);
    edit(e ? *std::move(e) : State::defaultTrueExpression());
  });
}

ExpressionSection::~ExpressionSection() = default;

void ExpressionSection::setExpression(const State::Expression& e)
{
  m_mixed = false;
  // The editor is made again: not under the widget which changed it
  if(e != m_expression)
  {
    m_expression = e;
    m_editor->setExpression(e);
  }
  refresh();
}

void ExpressionSection::setMixed()
{
  setExpression({});
  m_mixed = true;
  refresh();
}

void ExpressionSection::setState(const QString& text, bool waiting)
{
  m_text = text;
  m_waiting = waiting;
  refresh();
}

void ExpressionSection::setButton(QToolButton& button)
{
  m_button = &button;
  button.setCheckable(true);
  connect(&button, &QToolButton::clicked, m_enabled, &QCheckBox::click);
  refresh();
}

void ExpressionSection::refresh()
{
  const bool active = m_expression.hasChildren();
  if(m_button)
    m_button->setChecked(active);
  {
    const QSignalBlocker block{m_enabled};
    m_enabled->setTristate(m_mixed);
    m_enabled->setCheckState(
        m_mixed ? Qt::PartiallyChecked : active ? Qt::Checked : Qt::Unchecked);
  }
  m_state->setEnabled(active || m_mixed);
  m_state->setText(m_mixed ? tr("Mixed") : active ? m_text : tr("Off"));
  m_state->setWaiting(active && m_waiting);
  m_editor->setVisible(active);
  m_buttons->setVisible(active);
}

void ExpressionSection::edit(State::Expression e)
{
  if(m_mixed || e != m_expression)
    edited(std::move(e));
}

void ExpressionSection::dragEnterEvent(QDragEnterEvent* event)
{
  if(canDropExpression(*event->mimeData()))
    event->accept();
}

void ExpressionSection::dropEvent(QDropEvent* event)
{
  if(auto e = droppedExpression(*event->mimeData()))
  {
    edit(*std::move(e));
    event->accept();
  }
}

ExpressionSection* makeConditionSection(
    const EventModel& event, const QString& help, const score::DocumentContext& ctx,
    QWidget* parent)
{
  auto section
      = new ExpressionSection{ExpressionSection::tr("Condition"), help, ctx, parent};
  section->setObjectName(QStringLiteral("ConditionSection"));
  section->setState(ExpressionSection::tr("Checked at the start"));
  section->setExpression(event.condition());
  const auto set = [&event, &ctx](State::Expression e) {
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Command::SetCondition{event, std::move(e)});
  };
  QObject::connect(section, &ExpressionSection::enabled, &event, [set] {
    set(State::defaultTrueExpression());
  });
  QObject::connect(section, &ExpressionSection::disabled, &event, [set] { set({}); });
  QObject::connect(section, &ExpressionSection::edited, &event, set);
  QObject::connect(
      &event, &EventModel::conditionChanged, section, &ExpressionSection::setExpression,
      Qt::QueuedConnection);
  return section;
}
}
