// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "StateInspectorWidget.hpp"

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/Cohesion/RefreshStates.hpp>
#include <Scenario/Commands/Cohesion/SnapshotParameters.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Event/SplitEvent.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/DuplicateInterval.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Commands/State/RemoveStateProcess.hpp>
#include <Scenario/Commands/TimeSync/SplitTimeSync.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/DialogWidget/MessageTreeView.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModelAlgorithms.hpp>
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>
#include <Scenario/Inspector/ParentLink.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorWidgetBase.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SelectionButton.hpp>
#include <score/widgets/Separator.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TextLabel.hpp>

#include <QAbstractProxyModel>
#include <QButtonGroup>
#include <QHeaderView>
#include <QListView>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableView>
#include <QToolButton>
#include <QWidget>

namespace Scenario
{
class MessageListProxy final : public QAbstractProxyModel
{

public:
  using QAbstractProxyModel::QAbstractProxyModel;
  MessageItemModel* source() const
  {
    return static_cast<MessageItemModel*>(sourceModel());
  }

  void setSourceModel(QAbstractItemModel* model) override
  {
    beginResetModel();
    if(auto* old = sourceModel())
      old->disconnect(this);
    QAbstractProxyModel::setSourceModel(model);
    if(model)
    {
      // The messages only change all at once
      connect(
          model, &QAbstractItemModel::modelAboutToBeReset, this,
          [this] { beginResetModel(); });
      connect(
          model, &QAbstractItemModel::modelReset, this, [this] { endResetModel(); });
    }
    endResetModel();
  }

  QModelIndex index(int row, int column, const QModelIndex& parent) const override
  {
    if(parent == QModelIndex{})
    {
      if(row >= (int)rowCount({}) || row < 0)
        return {};

      if(column >= 2 || column < 0)
        return {};

      if(!source())
        return {};

      if(auto obj = getNthChild(source()->rootNode(), row))
        return createIndex(row, column, obj);
    }
    return {};
  }

  QModelIndex parent(const QModelIndex& child) const override { return {}; }

  QVariant data(const QModelIndex& proxyIndex, int role = Qt::DisplayRole) const override
  {
    auto ptr = proxyIndex.internalPointer();
    if(!ptr)
      return {};
    Process::MessageNode& msg = *static_cast<Process::MessageNode*>(ptr);

    if(proxyIndex.column() == 0)
    {
      if(role == Qt::DisplayRole)
      {
        return Process::address(msg).toString();
      }
    }
    else if(proxyIndex.column() == 1)
    {
      auto val = msg.value();
      if(val)
      {
        return valueColumnData(msg, role);
      }
    }
    return {};
  }
  int rowCount(const QModelIndex& parent) const override
  {
    if(parent == QModelIndex() && source())
    {
      return countNodes(source()->rootNode());
    }
    return 0;
  }
  int columnCount(const QModelIndex& parent) const override { return 2; }
  QModelIndex mapToSource(const QModelIndex& proxyIndex) const override
  {
    auto idx = proxyIndex.internalPointer();
    if(!idx)
      return {};

    auto ptr = static_cast<Process::MessageNode*>(idx);
    auto parent = ptr->parent();
    if(!parent)
      return {};

    return createIndex(parent->indexOfChild(ptr), proxyIndex.column(), ptr);
  }
  QModelIndex mapFromSource(const QModelIndex& sourceIndex) const override
  {
    auto idx = sourceIndex.internalPointer();
    if(!idx)
      return {};

    auto ptr = static_cast<Process::MessageNode*>(idx);
    auto parent = ptr->parent();
    if(!parent)
      return {};

    if(!source())
      return {};

    auto row = getChildIndex(source()->rootNode(), ptr);
    return createIndex(row, sourceIndex.column(), idx);
  }

  QVariant headerData(int section, Qt::Orientation orientation, int role) const override
  {
    if(orientation == Qt::Vertical)
      return {};

    if(role == Qt::DisplayRole)
      return (section == 0) ? tr("Address") : tr("Value");
    else
      return QAbstractProxyModel::headerData(section, orientation, role);
  }
};

StateInspectorWidget::StateInspectorWidget(
    const StateModel& object, const score::DocumentContext& doc, QWidget* parent)
    : Inspector::
        InspectorWidgetBase{object, doc, parent, tr("State")}
    , m_model{object}
    , m_context{doc}
    , m_commandDispatcher{m_context.commandStack}
{
  setObjectName("StateInspectorWidget");
  setParent(parent);

  auto metadata
      = new MetadataWidget{m_model.metadata(), m_context.commandStack, &m_model, this};
  metadata->setupConnections(m_model);
  addHeader(metadata);
  auto showKind = [this] {
    header().setIcon(QIcon{
        m_model.messages().rootNode().hasChildren()
            ? QStringLiteral(":/icons/state.png")
            : QStringLiteral(":/icons/state_empty.png")});
  };
  showKind();
  con(m_model, &StateModel::sig_statesUpdated, this, showKind);

  std::vector<QWidget*> properties;
  SCORE_ASSERT(dynamic_cast<ScenarioInterface*>(m_model.parent()));

  // State setup
  {
    auto splitEvent = new QToolButton;
    splitEvent->setIcon(makeIcons(
        QStringLiteral(":/icons/split_condition_on.png"),
        QStringLiteral(":/icons/split_condition_hover.png"),
        QStringLiteral(":/icons/split_condition_off.png"),
        QStringLiteral(":/icons/split_condition_off.png")));
    score::setHelp(splitEvent, tr("Split condition"));

    splitEvent->setAutoRaise(true);
    score::setSkinIconSize(splitEvent, 28);
    m_splitEvent = splitEvent;
    connect(
        splitEvent, &QPushButton::clicked, this, &StateInspectorWidget::splitFromEvent);
  }

  auto desynchronize = new QToolButton;
  {
    desynchronize->setIcon(makeIcons(
        QStringLiteral(":/icons/desynchronize_on.png"),
        QStringLiteral(":/icons/desynchronize_hover.png"),
        QStringLiteral(":/icons/desynchronize_off.png"),
        QStringLiteral(":/icons/desynchronize_off.png")));
    score::setHelp(desynchronize, tr("Desynchronize"));

    desynchronize->setAutoRaise(true);
    score::setSkinIconSize(desynchronize, 28);


    connect(
        desynchronize, &QPushButton::clicked, this,
        &StateInspectorWidget::splitFromNode);
  }
  auto snapshot = new QToolButton;
  {
    snapshot->setShortcut(tr("Ctrl+L"));
    score::setHelp(snapshot, tr("Snapshot (Ctrl+L)"));
    snapshot->setIcon(makeIcons(
        QStringLiteral(":/icons/snapshot_on.png"),
        QStringLiteral(":/icons/snapshot_hover.png"),
        QStringLiteral(":/icons/snapshot_off.png"),
        QStringLiteral(":/icons/snapshot_disabled.png")));
    score::setSkinIconSize(snapshot, 28);
    snapshot->setAutoRaise(true);

    connect(snapshot, &QToolButton::clicked, this, [this] {
      SnapshotParametersInStates(this->context());
    });
  }
  auto refresh = new QToolButton;
  {
    refresh->setShortcut(tr("Ctrl+U"));
    score::setHelp(refresh, tr("Refresh (Ctrl+U)"));
    refresh->setIcon(makeIcons(
        QStringLiteral(":/icons/refresh_on.png"),
        QStringLiteral(":/icons/refresh_hover.png"),
        QStringLiteral(":/icons/refresh_off.png"),
        QStringLiteral(":/icons/refresh_disabled.png")));
    score::setSkinIconSize(refresh, 28);
    refresh->setAutoRaise(true);

    connect(refresh, &QToolButton::clicked, this, [this] {
      Scenario::Command::RefreshStates(this->context());
    });
  }
  {
    auto trigger = new QToolButton;
    trigger->setCheckable(true);
    score::setHelp(trigger, tr("Trigger (T)"));
    trigger->setIcon(makeIcons(
        QStringLiteral(":/icons/trigger_on.png"),
        QStringLiteral(":/icons/trigger_hover.png"),
        QStringLiteral(":/icons/trigger_off.png"),
        QStringLiteral(":/icons/trigger_disabled.png")));
    trigger->setAutoRaise(true);
    score::setSkinIconSize(trigger, 28);

    connect(trigger, &QToolButton::clicked, this, &StateInspectorWidget::setTrigger);
    m_trigger = trigger;
  }
  {
    auto condition = new QToolButton;
    condition->setCheckable(true);
    score::setHelp(condition, tr("Condition (C)"));
    condition->setIcon(makeIcons(
        QStringLiteral(":/icons/condition_on.png"),
        QStringLiteral(":/icons/condition_hover.png"),
        QStringLiteral(":/icons/condition_off.png"),
        QStringLiteral(":/icons/condition_disabled.png")));
    score::setSkinIconSize(condition, 28);
    condition->setAutoRaise(true);

    connect(condition, &QToolButton::clicked, this, &StateInspectorWidget::setCondition);
    m_condition = condition;
  }
  /* TODO play state ?
  {
    auto play = new QToolButton;
    play->setShortcut(tr("Ctrl+P"));
    play->setToolTip(tr("Ctrl+P"));
    play->setIcon(makeIcons(
        QStringLiteral(":/icons/play_on.png"),
        QStringLiteral(":/icons/play_off.png"),
        QStringLiteral(":/icons/play_disabled.png")));
    connect(play, &QToolButton::clicked, this, [this] {
      {
        auto ossia_state = Engine::score_to_ossia::state(*state, r_ctx);
        ossia_state.launch();
      }
    }
    });
  }
  */

  {
    const score::SelectionDispatcher disp{m_context.selectionStack};
    auto section = new Inspector::Section{tr("Belongs to"), this};
    m_event = new ParentLink{QStringLiteral("ParentEvent"), disp};
    m_sync = new ParentLink{QStringLiteral("ParentSync"), disp};
    section->rows().addRow(tr("Condition"), m_event);
    section->rows().addRow(tr("Sync"), m_sync);
    properties.push_back(section);
  }

  watchParents();
  con(m_model, &StateModel::eventChanged, this, &StateInspectorWidget::watchParents,
      Qt::QueuedConnection);

  // The ones that say something first, those that take apart last
  for(auto* b : {m_trigger, m_condition, snapshot, refresh, m_splitEvent, desynchronize})
    header().buttons()->addWidget(b);

  {
    auto section = new Inspector::Section{tr("Messages"), this};
    auto stack = new QStackedWidget;
    // list view

    auto lv = new QTableView{this};
    lv->verticalHeader()->hide();
    lv->setAlternatingRowColors(true);
    lv->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    lv->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    lv->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    lv->verticalHeader()->setDefaultSectionSize(14);

    auto proxy = new MessageListProxy{this};
    proxy->setSourceModel(&m_model.messages());
    lv->setModel(proxy);
    lv->setItemDelegate(new ValueItemDelegate{1, lv});
    setupMessageColumns(*lv, *lv->horizontalHeader());

    // tree view
    auto tv = new MessageTreeView{m_model, this};
    tv->setAlternatingRowColors(true);
    tv->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    tv->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    tv->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);

    stack->addWidget(tv);
    stack->addWidget(lv);
    section->addWidget(stack);

    // The two views of the messages, in the header of the section
    auto views = new QWidget;
    auto viewsLay = new score::MarginLess<QHBoxLayout>{views};
    viewsLay->setSpacing(0);
    auto group = new QButtonGroup{views};
    int index = 0;
    for(const auto& [name, object] :
        {std::pair{tr("Tree"), QStringLiteral("MessageTree")},
         std::pair{tr("List"), QStringLiteral("MessageList")}})
    {
      auto b = new Inspector::ChoiceButton{name};
      b->setObjectName(object);
      b->setFixedHeight(score::scaledPixels(20));
      b->setChecked(index == 0);
      group->addButton(b, index++);
      viewsLay->addWidget(b);
    }
    connect(group, &QButtonGroup::idClicked, stack, &QStackedWidget::setCurrentIndex);
    section->addHeaderWidget(views);

    properties.push_back(section);
  }
  updateAreaLayout(properties);
}

void StateInspectorWidget::watchParents()
{
  delete m_parents;
  m_parents = nullptr;

  // Called late: the state can be gone
  if(!m_alive)
    return;
  auto* scenar = dynamic_cast<ScenarioInterface*>(m_model.parent());
  if(!scenar)
    return;
  const auto* event = scenar->findEvent(m_model.eventId());
  if(!event)
    return;
  const auto* sync = scenar->findTimeSync(event->timeSync());
  if(!sync)
    return;

  m_event->setParentObject(event);
  m_sync->setParentObject(sync);
  m_parents = new QObject{this};
  // Only when there is another state to split from
  auto showStates = [this, event] {
    const bool can = event->states().size() > 1;
    m_splitEvent->setEnabled(can);
    score::setHelp(
        m_splitEvent, can ? tr("Split condition")
                          : tr("Split condition: this event has only one state"));
  };
  auto showCondition = [this, event] { m_condition->setChecked(event->active()); };
  auto showTrigger = [this, sync] { m_trigger->setChecked(sync->active()); };
  showStates();
  showCondition();
  showTrigger();
  con(*event, &EventModel::statesChanged, m_parents, showStates);
  con(*event, &EventModel::conditionChanged, m_parents, showCondition);
  con(*sync, &TimeSyncModel::activeChanged, m_parents, showTrigger);
  // Queued: it deletes the receiver of these connections
  con(*event, &EventModel::timeSyncChanged, this, &StateInspectorWidget::watchParents,
      Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
}

void StateInspectorWidget::setTrigger(bool enabled)
{
  const auto& scenar = dynamic_cast<ScenarioInterface&>(*m_model.parent());
  const auto& sync = parentTimeSync(m_model, scenar);
  if(enabled == sync.active())
    return;

  auto* cmd = m_context.app.interfaces<Command::TriggerCommandFactoryList>().make(
      enabled ? &Command::TriggerCommandFactory::make_addTriggerCommand
              : &Command::TriggerCommandFactory::make_removeTriggerCommand,
      sync);
  if(!cmd)
  {
    m_trigger->setChecked(sync.active());
    return;
  }
  m_commandDispatcher.submit(cmd);

  // To write its expression, as with the Trigger command of the menu
  if(enabled)
    score::SelectionDispatcher{m_context.selectionStack}.select(sync);
}

void StateInspectorWidget::setCondition(bool enabled)
{
  const auto& scenar = dynamic_cast<ScenarioInterface&>(*m_model.parent());
  const auto& event = parentEvent(m_model, scenar);
  if(enabled != event.active())
    m_commandDispatcher.submit(new Command::SetCondition{
        event, enabled ? State::defaultTrueExpression() : State::Expression{}});
}

void StateInspectorWidget::splitFromEvent()
{
  auto scenar = dynamic_cast<const Scenario::ProcessModel*>(m_model.parent());
  if(scenar)
  {
    auto& parentEvent = scenar->events.at(m_model.eventId());
    if(parentEvent.states().size() > 1)
    {
      auto cmd = new Scenario::Command::SplitEvent{
          *scenar, m_model.eventId(), {m_model.id()}};

      m_commandDispatcher.submit(cmd);
    }
  }
}

void StateInspectorWidget::splitFromNode()
{
  auto scenar = dynamic_cast<const Scenario::ProcessModel*>(m_model.parent());
  if(scenar)
  {
    auto& ev = Scenario::parentEvent(m_model, *scenar);
    auto& tn = Scenario::parentTimeSync(m_model, *scenar);
    if(ev.states().size() > 1)
    {
      MacroCommandDispatcher<Command::SplitStateMacro> disp{m_commandDispatcher.stack()};

      auto cmd = new Scenario::Command::SplitEvent{
          *scenar, m_model.eventId(), {m_model.id()}};
      disp.submit(cmd);
      auto cmd2 = new Scenario::Command::SplitTimeSync{tn, {cmd->newEvent()}};
      disp.submit(cmd2);
      disp.commit();
    }
    else if(ev.states().size() == 1)
    {
      if(tn.events().size() > 1)
      {
        auto cmd = new Scenario::Command::SplitTimeSync{tn, {m_model.eventId()}};
        m_commandDispatcher.submit(cmd);
      }
      else if(tn.events().size() == 1)
      {
        Scenario::Command::Macro m{new Command::SplitStateMacro, m_context};
        auto create_ev = new Scenario::Command::CreateEvent_State{
            *scenar, tn.id(), m_model.heightPercentage() + 0.01};
        m.submit(create_ev);
        const auto& new_state = create_ev->createdState();

        if(auto& next_itv = m_model.nextInterval())
        {
          auto& itv = scenar->intervals.at(*next_itv);
          auto& s = scenar->states.at(new_state);
          m.submit(new Command::ChangeStartState{itv, s});
        }

        m.submit(new Scenario::Command::SplitTimeSync{tn, {create_ev->createdEvent()}});

        m.commit();
      }
    }
  }
}
}
