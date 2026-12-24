// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TriggerInspectorWidget.hpp"

#include <Scenario/Commands/TimeSync/SetTrigger.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>

#include <Inspector/InspectorWidgetBase.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/Skin.hpp>
#include <score/model/path/Path.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <QCheckBox>
#include <QLabel>
#include <QPainter>
#include <QSignalBlocker>

namespace Scenario
{

namespace
{
//! Off, armed, or waiting for its expression to be true during playback
class TriggerState final : public QLabel
{
public:
  using QLabel::QLabel;

  void setWaiting(bool b)
  {
    m_waiting = b;
    update();
  }

private:
  void paintEvent(QPaintEvent* event) override
  {
    {
      QPainter p{this};
      p.setRenderHint(QPainter::Antialiasing);
      QColor back = palette().color(m_waiting ? QPalette::Highlight : QPalette::Base);
      if(m_waiting)
        back.setAlphaF(0.22);
      p.setBrush(back);
      p.setPen(Inspector::raised(*this, 0.12));
      p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    }
    QLabel::paintEvent(event);
  }

  bool m_waiting{};
};
}

TriggerInspectorWidget::TriggerInspectorWidget(
    const score::DocumentContext& doc, const Command::TriggerCommandFactoryList& fact,
    const TimeSyncModel& object, Inspector::InspectorWidgetBase* parent)
    : Inspector::Section{tr("Trigger"), parent}
    , m_triggerCommandFactory{fact}
    , m_model{object}
    , m_parent{parent}
    , m_menu{[&] { return m_model.expression(); }, this}
{
  m_enabled = new QCheckBox;
  m_enabled->setObjectName(QStringLiteral("TriggerEnabled"));
  score::setHelp(
      m_enabled, tr("Trigger"),
      tr("Trigger\nPlayback waits here until the expression is true."));
  connect(m_enabled, &QCheckBox::toggled, this, [this](bool b) {
    if(b == m_model.active())
      return;
    if(b)
      createTrigger();
    else
      removeTrigger();
    // What the model did with it
    on_triggerActiveChanged();
  });

  m_state = new TriggerState;
  m_state->setObjectName(QStringLiteral("TriggerState"));
  m_state->setFixedHeight(score::scaledPixels(22));
  m_state->setContentsMargins(score::scaledPixels(6), 0, 0, 0);
  rows().addRow(tr("Enabled"), m_enabled, m_state);

  m_exprEditor = new ExpressionEditorWidget{doc, this};
  connect(
      m_exprEditor, &ExpressionEditorWidget::editingFinished, this,
      &TriggerInspectorWidget::on_triggerChanged);
  con(m_model, &TimeSyncModel::triggerChanged, m_exprEditor,
      &ExpressionEditorWidget::setExpression, Qt::QueuedConnection);

  m_exprEditor->setMenu(m_menu.menu);
  rows().addRow(m_exprEditor);
  m_buttons = m_exprEditor->makeHeaderButtons(this);
  addHeaderWidget(m_buttons);

  on_triggerActiveChanged();

  connect(
      m_menu.deleteAction, &QAction::triggered, this,
      &TriggerInspectorWidget::removeTrigger);
  con(m_menu, &ExpressionMenu::expressionChanged, this, [this](const QString& str) {
    auto trig = State::parseExpression(str);
    if(!trig)
    {
      trig = State::defaultTrueExpression();
    }

    if(*trig != m_model.expression())
    {
      auto cmd = new Scenario::Command::SetTrigger{m_model, std::move(*trig)};
      m_parent->commandDispatcher()->submit(cmd);
    }
  });
  con(m_model, &TimeSyncModel::activeChanged, this,
      &TriggerInspectorWidget::on_triggerActiveChanged);
  con(m_model, &TimeSyncModel::waitingChanged, this,
      &TriggerInspectorWidget::showState);
}

void TriggerInspectorWidget::on_triggerChanged()
{
  auto trig = m_exprEditor->expression();

  if(trig != m_model.expression())
  {
    auto cmd = new Scenario::Command::SetTrigger{m_model, std::move(trig)};
    m_parent->commandDispatcher()->submit(cmd);
  }
}

void TriggerInspectorWidget::createTrigger()
{
  auto cmd = m_triggerCommandFactory.make(
      &Scenario::Command::TriggerCommandFactory::make_addTriggerCommand, m_model);
  if(cmd)
    m_parent->commandDispatcher()->submit(cmd);
}

void TriggerInspectorWidget::removeTrigger()
{
  auto cmd = m_triggerCommandFactory.make(
      &Scenario::Command::TriggerCommandFactory::make_removeTriggerCommand, m_model);
  if(cmd)
    m_parent->commandDispatcher()->submit(cmd);
}

void TriggerInspectorWidget::on_triggerActiveChanged()
{
  const bool v = m_model.active();
  {
    const QSignalBlocker block{m_enabled};
    m_enabled->setChecked(v);
  }
  m_exprEditor->setVisible(v);
  m_buttons->setVisible(v);
  showState();
}

void TriggerInspectorWidget::showState()
{
  const bool active = m_model.active();
  const bool waiting = active && m_model.waiting();
  m_state->setEnabled(active);
  m_state->setText(waiting ? tr("Waiting") : active ? tr("Armed") : tr("Off"));
  static_cast<TriggerState*>(m_state)->setWaiting(waiting);
}

void TriggerInspectorWidget::updateExpression(const State::Expression& expr)
{
  m_exprEditor->setExpression(expr);
}
}
