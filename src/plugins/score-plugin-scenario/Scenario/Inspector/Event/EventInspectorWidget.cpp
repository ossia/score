// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "EventInspectorWidget.hpp"

#include <State/Expression.hpp>

#include <Process/TimeValue.hpp>

#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>
#include <Scenario/Inspector/TimeSync/TriggerInspectorWidget.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/ObjectLink.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>

#include <score/model/Skin.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QString>
#include <QToolButton>
#include <QWidget>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Scenario::EventInspectorWidget)
namespace Scenario
{
EventInspectorWidget::EventInspectorWidget(
    const EventModel& object, const score::DocumentContext& doc, QWidget* parent)
    : Inspector::
        InspectorWidgetBase{object, doc, parent, tr("Event")}
    , m_model{&object}
    , m_context{doc}
    , m_commandDispatcher{doc.commandStack}
    , m_selectionDispatcher{doc.selectionStack}
    , m_menu{[&] { return object.condition(); }, this}
{
  setObjectName("EventInspectorWidget");
  setParent(parent);

  auto scenar = dynamic_cast<ScenarioInterface*>(object.parent());
  SCORE_ASSERT(scenar);

  con(object, &EventModel::statesChanged, this,
      &EventInspectorWidget::updateDisplayedValues, Qt::QueuedConnection);

  ////// HEADER
  // metadata
  m_metadata = new MetadataWidget{object.metadata(), doc.commandStack, &object, this};
  m_metadata->setupConnections(object);
  addHeader(m_metadata);
  header().setIcon(QIcon{QStringLiteral(":/icons/cond.png")});

  ////// BODY
  // Condition
  {
    auto button = new QToolButton;
    button->setObjectName(QStringLiteral("EventCondition"));
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setIcon(makeIcons(
        QStringLiteral(":/icons/condition_on.png"),
        QStringLiteral(":/icons/condition_hover.png"),
        QStringLiteral(":/icons/condition_off.png"),
        QStringLiteral(":/icons/condition_disabled.png")));
    score::setSkinIconSize(button, 28);
    score::setHelp(
        button, tr("Condition"),
        tr("Condition\nWhat follows this event plays only if the expression is true "
           "when it is reached."));
    button->setChecked(object.active());
    con(object, &EventModel::conditionChanged, button,
        [button, &object] { button->setChecked(object.active()); });
    connect(button, &QToolButton::clicked, this, [this](bool b) {
      if(m_model && b != m_model->active())
        m_commandDispatcher.submit(new Command::SetCondition{
            *m_model, b ? State::defaultTrueExpression() : State::Expression{}});
    });
    header().buttons()->addWidget(button);
  }

  auto condition = new Inspector::Section{tr("Condition"), this};
  m_properties.push_back(condition);
  {
    m_exprEditor = new ExpressionEditorWidget{m_context, this};
    connect(
        m_exprEditor, &ExpressionEditorWidget::editingFinished, this,
        &EventInspectorWidget::on_conditionChanged);
    connect(
        m_exprEditor, &ExpressionEditorWidget::resetExpression, this,
        &EventInspectorWidget::on_conditionReset);
    con(object, &EventModel::conditionChanged, m_exprEditor,
        &ExpressionEditorWidget::setExpression, Qt::QueuedConnection);

    m_exprEditor->setMenu(m_menu.menu);

    con(m_menu, &ExpressionMenu::expressionChanged, this, [this](const QString& str) {
      if(!m_model)
        return;
      auto cond = State::parseExpression(str);
      if(!cond)
      {
        cond = State::defaultTrueExpression();
      }

      if(*cond != m_model->condition())
      {
        auto cmd = new Scenario::Command::SetCondition{*m_model, std::move(*cond)};
        m_commandDispatcher.submit(cmd);
      }
    });

    connect(m_menu.deleteAction, &QAction::triggered, this, [this] {
      auto cmd = new Scenario::Command::SetCondition{*m_model, State::Expression{}};
      m_commandDispatcher.submit(cmd);
    });
    condition->rows().addRow(m_exprEditor);
    condition->addHeaderWidget(m_exprEditor->makeHeaderButtons(condition));
  }

  // Scriptable
  {
    auto scriptable = Inspector::Header::makeScriptableButton();
    scriptable->setObjectName(QStringLiteral("EventScriptable"));
    scriptable->setChecked(object.scriptable());
    score::setHelp(
        scriptable, tr("Scriptable"),
        tr("Scriptable\nPublish a boolean for this condition in the local device, under "
           "score:/conditions, so that states, scripts and remote controllers "
           "decide it by name."));
    auto showAddress = [scriptable, &object] {
      scriptable->setToolTip(
          tr("Scriptable") + QLatin1Char('\n')
          + LocalTree::scriptableAddress(object).toString());
    };
    showAddress();
    connect(scriptable, &QToolButton::toggled, this, [this, &object](bool b) {
      Command::setEventScriptable(object, b, m_context);
    });
    con(object, &EventModel::scriptableChanged, this,
        [scriptable, showAddress](bool b) {
      if(b != scriptable->isChecked())
        scriptable->setChecked(b);
      showAddress();
    });
    con(object.metadata(), &score::ModelMetadata::NameChanged, this,
        [showAddress](const QString&) { showAddress(); });
    header().buttons()->addWidget(scriptable);
  }

  // Offset
  {
    m_offsetBehavior = new QComboBox;
    m_offsetBehavior->addItem(tr("True"), QVariant::fromValue(OffsetBehavior::True));
    m_offsetBehavior->addItem(tr("False"), QVariant::fromValue(OffsetBehavior::False));
    m_offsetBehavior->addItem(
        tr("Expression"), QVariant::fromValue(OffsetBehavior::Expression));

    m_offsetBehavior->setCurrentIndex((int)object.offsetBehavior());
    con(object, &EventModel::offsetBehaviorChanged, this,
        [this](OffsetBehavior b) { m_offsetBehavior->setCurrentIndex((int)b); });
    connect(
        m_offsetBehavior, SignalUtils::QComboBox_currentIndexChanged_int(), this,
        [this](int idx) {
      if(!m_model)
        return;
      if(idx != (int)m_model->offsetBehavior())
      {
        CommandDispatcher<> c{this->m_context.commandStack};
        c.submit(new Command::SetOffsetBehavior{*m_model, (OffsetBehavior)idx});
      }
        });

    score::setHelp(
        m_offsetBehavior, tr("Offset behaviour"),
        tr("Offset behaviour\nThe offset behaviour is used when playing a score from "
           "the middle. \nThis allows to choose the value that the event will "
           "take, \nsince one may want to try multiple branches of conditions "
           "easily.\n"
           "Choosing 'Expression' will instead evaluate the expression."));
    condition->rows().addRow(tr("Offset"), m_offsetBehavior);
  }

  // The sync the event is in
  {
    auto section = new Inspector::Section{tr("Sync"), this};
    auto holder = new QWidget;
    auto holderLay = new score::MarginLess<QHBoxLayout>{holder};
    auto show = [this, holderLay] {
      // Called late: the event can be gone
      if(!m_model)
        return;
      const auto* scenar = dynamic_cast<const ScenarioInterface*>(m_model->parent());
      if(!scenar)
        return;
      while(auto* item = holderLay->takeAt(0))
      {
        delete item->widget();
        delete item;
      }
      auto* sync = scenar->findTimeSync(m_model->timeSync());
      if(!sync)
        return;
      auto link
          = new Inspector::ObjectLink{sync->metadata(), *sync, m_selectionDispatcher};
      link->setObjectName(QStringLiteral("ParentSync"));
      holderLay->addWidget(link);
    };
    show();
    // Once the command that moves the event is done with both syncs
    con(object, &EventModel::timeSyncChanged, holder, show, Qt::QueuedConnection);
    section->rows().addRow(tr("Belongs to"), holder);
    m_properties.push_back(section);
  }

  updateDisplayedValues();

  updateAreaLayout(m_properties);
}

void EventInspectorWidget::updateDisplayedValues()
{
  // Cleanup
  if(!m_model || !m_model->parent())
    return;

  m_exprEditor->setExpression(m_model->condition());
}

void EventInspectorWidget::on_conditionChanged()
{
  if(!m_model)
    return;
  auto cond = m_exprEditor->expression();

  if(cond != m_model->condition())
  {
    auto cmd = new Scenario::Command::SetCondition{*m_model, std::move(cond)};
    m_commandDispatcher.submit(cmd);
  }
}
void EventInspectorWidget::on_conditionReset()
{
  if(!m_model)
    return;
  auto cmd = new Scenario::Command::SetCondition{*m_model, State::Expression{}};
  m_commandDispatcher.submit(cmd);
}
}
