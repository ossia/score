#include "ScenesWidget.hpp"

#include "SceneList.hpp"
#include "SceneMessagesModel.hpp"
#include "SceneSettingsWidget.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/DialogWidget/MessageTreeView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemDelegate.hpp>
#include <Scenario/Inspector/CommentEdit.hpp>
#include <Scenario/Inspector/Expression/TriggerExpressionWidget.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TextLabel.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

namespace Scenario
{
//! As wide as there is room for, whatever its text
class ElidedLabel final : public QLabel
{
public:
  explicit ElidedLabel(QWidget* parent)
      : QLabel{parent}
  {
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  }

private:
  QSize minimumSizeHint() const override { return {0, fontMetrics().height()}; }
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.drawText(
        rect(), Qt::AlignVCenter | Qt::AlignLeft,
        fontMetrics().elidedText(text(), Qt::ElideRight, width()));
  }
};

namespace
{
class MessagesView final : public MessageView
{
public:
  using MessageView::MessageView;

  void removeSelected() override
  {
    std::vector<int> rows;
    for(const auto& index : selectionModel()->selectedRows())
      rows.push_back(index.row());
    static_cast<SceneMessagesModel*>(model())->remove(std::move(rows));
  }

  void refreshSize()
  {
    const bool empty = model()->rowCount() == 0;
    header()->setVisible(!empty);
    const int rows = std::clamp(model()->rowCount(), 2, 8);
    setFixedHeight(
        rows * (fontMetrics().height() + MessageItemDelegate::padding) + 2 * frameWidth()
        + (empty ? 0 : header()->sizeHint().height()));
    viewport()->update();
  }

private:
  void paintEvent(QPaintEvent* event) override
  {
    MessageView::paintEvent(event);
    if(model()->rowCount() > 0)
      return;
    QPainter p{viewport()};
    p.setPen(palette().color(QPalette::Disabled, QPalette::Text));
    p.drawText(
        viewport()->rect().adjusted(4, 2, -4, -2), Qt::AlignCenter | Qt::TextWordWrap,
        tr("Drop states, controls or processes here"));
  }
};
}

template <typename Cmd, typename... Args>
void ScenesWidget::submit(Args&&... args)
{
  CommandDispatcher<>{m_ctx.commandStack}.submit(
      new Cmd{m_interval, std::forward<Args>(args)...});
}

ScenesWidget::ScenesWidget(
    const IntervalModel& interval, const score::DocumentContext& ctx, QWidget* parent)
    : ScenesWidget{interval, std::optional<Id<Process::Scene>>{}, ctx, parent}
{
}

ScenesWidget::ScenesWidget(
    const IntervalModel& interval, const Id<Process::Scene>& only,
    const score::DocumentContext& ctx, QWidget* parent)
    : ScenesWidget{interval, std::optional{only}, ctx, parent}
{
}

ScenesWidget::ScenesWidget(
    const IntervalModel& interval, std::optional<Id<Process::Scene>> only,
    const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_interval{interval}
    , m_ctx{ctx}
    , m_only{std::move(only)}
    , m_named{ctx.commandStack}
{
  setObjectName(QStringLiteral("Scenes"));
  auto lay = new QVBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(3);

  const auto button = [&](const char* name, QHBoxLayout& in, const QString& help) {
    auto b = new QToolButton{this};
    b->setObjectName(QLatin1String(name));
    b->setAutoRaise(true);
    score::setHelp(b, help);
    in.addWidget(b);
    return b;
  };

  auto buttons = new QHBoxLayout;
  buttons->setContentsMargins(0, 0, 0, 0);
  lay->addLayout(buttons);
  auto add = button(
      "AddScene", *buttons,
      tr("Add a scene to this interval: a named set of values that starts on "
         "demand, on time"));
  add->setText(tr("+ Scene"));
  Process::showAsAdd(*add);
  m_remove = button("RemoveScene", *buttons, tr("Remove the selected scene (Delete)"));
  m_remove->setText(QStringLiteral("-"));
  m_status = new ElidedLabel{this};
  m_status->setObjectName(QStringLiteral("SceneStatus"));
  buttons->addWidget(m_status, 1);

  m_details = new QWidget{this};
  auto details = new QVBoxLayout{m_details};
  details->setContentsMargins(0, 0, 0, 0);
  details->setSpacing(3);
  lay->addWidget(m_details);

  const auto addSettings = [&](const char* name) {
    auto w = new SceneSettingsWidget{interval, ctx, m_details};
    w->setObjectName(QLatin1String(name));
    static_cast<QFormLayout*>(w->layout())->setLabelAlignment(Qt::AlignRight);
    details->addWidget(w);
    return w;
  };
  if(!m_only)
    addSettings("SceneSettings");

  m_list = new SceneList{interval, m_details};
  m_list->setObjectName(QStringLiteral("SceneList"));
  score::setHelp(
      m_list, tr("The scenes of this interval. The triangle launches one. "
                 "Double-click to rename, drag to reorder, right-click for more."));
  m_list->setToolTip({});
  details->addWidget(m_list);

  m_selected = new ElidedLabel{m_details};
  m_selected->setObjectName(QStringLiteral("SceneTitle"));
  auto bold = m_selected->font();
  bold.setBold(true);
  m_selected->setFont(bold);
  details->addWidget(m_selected);
  if(m_only)
  {
    for(auto w : std::initializer_list<QWidget*>{add, m_remove, m_status, m_list, m_selected})
      w->hide();
    m_name = new QLineEdit{m_details};
    m_name->setObjectName(QStringLiteral("SceneName"));
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
      const auto s = scene(m_list->currentRow());
      const auto name = m_name->text().trimmed();
      if(!s || name.isEmpty())
        showSelected();
      else if(name != s->name)
        submit<Command::RenameScene>(Id<Process::Scene>{s->id}, name);
    });
    details->addWidget(m_name);
  }
  m_comment = new CommentEdit{{}, m_details};
  m_comment->setObjectName(QStringLiteral("SceneComment"));
  m_comment->setAcceptRichText(false);
  m_comment->setMaximumHeight(50);
  m_comment->setPlaceholderText(tr("Comments"));
  connect(
      m_comment, &CommentEdit::editingFinished, &interval, [this] { submitComment(); });
  details->addWidget(m_comment);
  m_launch = addSettings("SceneLaunch");
  m_launch->setScene({});

  m_trigger = new TriggerExpressionWidget{ctx, m_details};
  m_trigger->setObjectName(QStringLiteral("SceneTrigger"));
  m_trigger->setAcceptDrops(true);
  score::setHelp(
      m_trigger, tr("Launches the selected scene when it becomes true, as a click does. "
                    "An address can be dropped here, or on a scene of the list."));
  details->addWidget(new TextLabel{tr("Trigger"), m_details});
  details->addWidget(m_trigger);

  auto sent = new QHBoxLayout;
  m_sent = new ElidedLabel{m_details};
  m_sent->setObjectName(QStringLiteral("SceneSent"));
  sent->addWidget(m_sent, 1);
  m_update = button(
      "UpdateSceneMessages", *sent,
      tr("Replace the values below with the current ones"));
  m_update->setIcon(makeIcons(
      QStringLiteral(":/icons/snapshot_on.png"),
      QStringLiteral(":/icons/snapshot_hover.png"),
      QStringLiteral(":/icons/snapshot_off.png"),
      QStringLiteral(":/icons/snapshot_disabled.png")));
  score::setSkinIconSize(m_update, 16);
  m_forget = button("RemoveSceneMessage", *sent, tr("Remove the selected lines"));
  m_forget->setText(QStringLiteral("-"));
  details->addLayout(sent);

  m_model = new SceneMessagesModel{interval, ctx, this};
  auto messages = new MessagesView{m_details};
  m_messages = messages;
  m_messages->setObjectName(QStringLiteral("SceneMessages"));
  messages->setMessages(*m_model);
  m_messages->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_messages->setDragDropMode(QAbstractItemView::DropOnly);
  m_messages->setDropIndicatorShown(false);
  score::setHelp(
      m_messages, tr("What the scene sends each time it starts. Drop states, controls or "
                     "processes here."));
  details->addWidget(m_messages);
  m_processes = new QListWidget{m_details};
  m_processes->setObjectName(QStringLiteral("SceneProcesses"));
  m_processes->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
  m_processes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  score::setHelp(m_processes, tr("What runs each time the scene starts"));
  details->addWidget(m_processes);
  connect(m_processes, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
    const auto s = scene(m_list->currentRow());
    const auto model = s ? m_interval.sceneModel(s->id) : nullptr;
    if(!model)
      return;
    const auto it = model->processes.find(
        Id<Process::ProcessModel>{item->data(Qt::UserRole).toInt()});
    if(it != model->processes.end())
      score::SelectionDispatcher{m_ctx.selectionStack}.select(*it);
  }, Qt::QueuedConnection);
  con(m_interval, &IntervalModel::sceneProcessesChanged, this,
      [this] { showProcesses(); });

  connect(add, &QToolButton::clicked, this, [this] {
    const auto s = m_interval.scenes();
    const int n = s ? int(s->scenes.size()) : 0;
    auto cmd = Command::AddScene::inTime(m_interval, {});
    m_added = cmd->scene();
    m_named.add(std::move(cmd));
    if(auto item = m_list->item(n))
    {
      m_list->setCurrentRow(n);
      m_list->setFocus();
      m_list->editItem(item);
    }
    else
    {
      m_named.finish();
    }
  });
  connect(
      m_list->itemDelegate(), &QAbstractItemDelegate::closeEditor, this,
      [this] { m_named.finish(); });
  connect(m_remove, &QToolButton::clicked, this, [this] { remove(m_list->currentRow()); });
  m_list->launch = [this](int row) { launchScene(m_interval, row); };
  m_list->remove = [this](int row) { remove(row); };
  m_list->tell = [this](const QString& text) {
    if(text.isEmpty())
      return refreshStatus();
    m_status->setText(text.simplified());
    m_status->setToolTip(text);
  };
  m_list->move = [this](int row, int to) { move(row, to); };
  m_list->menu = [this](int row, QPoint global) { showMenu(row, global); };
  m_list->color = [this](int row, QPoint global) {
    auto menu = new QMenu{this};
    menu->setAttribute(Qt::WA_DeleteOnClose);
    addColors(*menu, row);
    menu->popup(global);
  };
  m_list->drop = [this](int row, const QMimeData& mime) {
    const auto s = scene(row);
    if(!s)
      return;
    m_list->setCurrentRow(row);
    if(auto e = draggedTrigger(mime))
      setTrigger(row, *std::move(e));
    else
      dropInScene(m_interval, Id<Process::Scene>{s->id}, mime, m_ctx);
  };
  connect(m_trigger, &TriggerExpressionWidget::enabled, this, [this] {
    enableTrigger(m_list->currentRow(), true);
  });
  connect(m_trigger, &TriggerExpressionWidget::disabled, this, [this] {
    enableTrigger(m_list->currentRow(), false);
  });
  connect(
      m_trigger, &TriggerExpressionWidget::edited, this, [this](State::Expression e) {
    // Not under the editor, which is made again; another scene may be selected
    // by then.
    if(auto s = scene(m_list->currentRow()))
      QMetaObject::invokeMethod(this, [this, id = s->id, e = std::move(e)] {
        setSceneTrigger(m_interval, id, e);
      }, Qt::QueuedConnection);
  });
  connect(m_list, &QListWidget::currentRowChanged, this, [this] {
    if(!m_refreshing)
      showSelected();
  });
  connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
    if(item && !m_refreshing)
      renamed(*item);
  });
  connect(m_update, &QToolButton::clicked, this, [this] {
    updateValues(m_list->currentRow());
  });
  connect(m_forget, &QToolButton::clicked, messages, &MessageView::removeSelected);
  const auto messagesChanged = [this, messages] {
    messages->refreshSize();
    m_update->setEnabled(m_model->rowCount() > 0);
    m_forget->setEnabled(m_messages->selectionModel()->hasSelection());
  };
  connect(m_model, &QAbstractItemModel::modelReset, this, messagesChanged);
  connect(
      m_messages->selectionModel(), &QItemSelectionModel::selectionChanged, this,
      messagesChanged);
  con(interval, &IntervalModel::scenesChanged, this, [this] { refresh(); });
  con(interval, &IntervalModel::sceneStatusChanged, this, [this] { refreshStatus(); });
  refresh();
  messagesChanged();
}

ScenesWidget::~ScenesWidget() = default;

const Process::Scene* ScenesWidget::scene(int row) const
{
  const auto s = m_interval.scenes();
  return s && ossia::valid_index(row, s->scenes) ? &s->scenes[row] : nullptr;
}

void ScenesWidget::refresh()
{
  const auto s = m_interval.scenes();
  m_refreshing = true;
  const int n = s ? int(s->scenes.size()) : 0;
  int row = m_list->currentRow();
  if(const auto selected = m_model->scene(); s && selected)
    if(const auto it = ossia::find_if(
           s->scenes, [&](const Process::Scene& e) { return e.id == *selected; });
       it != s->scenes.end())
      row = int(it - s->scenes.begin());
  m_list->refresh();
  if(m_only)
    row = s ? s->indexOf(*m_only) : -1;
  else
    row = n > 0 ? std::clamp(row, 0, n - 1) : -1;
  m_list->setCurrentRow(row);
  m_refreshing = false;
  m_details->setVisible(m_only ? row >= 0 : s != nullptr);
  m_remove->setVisible(s && !m_only);
  showSelected();
  refreshStatus();
}

void ScenesWidget::showSelected()
{
  const auto shown = scene(m_list->currentRow());
  const auto id = shown ? std::optional{shown->id} : std::nullopt;
  m_model->setScene(id);
  // What was typed for another one is submitted, which replaces the scenes
  if(m_commented && m_commented != id)
    submitComment();
  m_launch->setScene(id);
  const auto s = scene(m_list->currentRow());
  const bool other = std::exchange(m_commented, id) != id;
  m_comment->setVisible(s);
  if(const auto text = s ? s->comment : QString{};
     (other || !m_comment->isEdited()) && m_comment->toPlainText() != text)
    m_comment->setPlainText(text);
  m_remove->setEnabled(s);
  const auto name
      = s ? Process::sceneText(m_list->currentRow(), s->name) : QString{};
  m_selected->setText(name);
  if(m_name && m_name->text() != (s ? s->name : QString{}))
    m_name->setText(s ? s->name : QString{});
  m_selected->setToolTip(m_selected->text());
  m_sent->setText(s ? tr("Sent when %1 starts").arg(name) : QString{});
  m_sent->setToolTip(m_sent->text());
  m_trigger->setVisible(s);
  m_trigger->setExpression(s ? s->trigger : State::Expression{});
  m_trigger->setActive(s && s->launchedByTrigger());
  showProcesses();
}

void ScenesWidget::showProcesses()
{
  const auto s = scene(m_list->currentRow());
  const auto model = s ? m_interval.sceneModel(s->id) : nullptr;
  m_processes->clear();
  if(model)
    for(const auto& process : model->processes)
    {
      auto item = new QListWidgetItem{
          Process::getCategoryIcon(process.category()), Process::nameInHost(process),
          m_processes};
      item->setData(Qt::UserRole, process.id().val());
    }
  m_processes->setVisible(m_processes->count() > 0);
}

void ScenesWidget::submitComment()
{
  const auto all = m_interval.scenes();
  const auto s = all && m_commented ? all->find(*m_commented) : nullptr;
  if(auto text = m_comment->toPlainText(); s && s->comment != text)
    submit<Command::SetSceneComment>(Id<Process::Scene>{s->id}, std::move(text));
}

void ScenesWidget::enableTrigger(int row, bool enabled)
{
  const auto s = scene(row);
  if(!s)
    return;
  if(s->trigger.hasChildren())
    submit<Command::SetSceneTriggerActive>(Id<Process::Scene>{s->id}, enabled);
  else if(enabled)
    setTrigger(row, State::defaultFalseExpression());
}

void ScenesWidget::setTrigger(int row, State::Expression e)
{
  if(auto s = scene(row))
    setSceneTrigger(m_interval, Id<Process::Scene>{s->id}, std::move(e));
}

void ScenesWidget::refreshStatus()
{
  m_status->setText(
      m_interval.sceneStatus() == Process::SceneStatus{} ? QString{}
                                                         : sceneStatusText(m_interval));
  m_status->setToolTip(sceneStatusHelp(m_interval));
}

void ScenesWidget::renamed(QListWidgetItem& item)
{
  const auto s = scene(m_list->row(&item));
  if(!s || s->name == item.text())
    return;
  if(item.text().trimmed().isEmpty())
    return refresh();
  auto cmd
      = std::make_unique<Command::RenameScene>(m_interval, s->id, item.text().trimmed());
  if(s->id == m_added)
    m_named.name(m_named.current(), std::move(cmd));
  else
    CommandDispatcher<>{m_ctx.commandStack}.submit(cmd.release());
}

void ScenesWidget::remove(int row)
{
  if(auto s = scene(row))
    submit<Command::RemoveScene>(Id<Process::Scene>{s->id});
}

void ScenesWidget::move(int row, int to)
{
  const auto s = scene(row);
  if(!s || !scene(to))
    return;
  submit<Command::MoveScene>(Id<Process::Scene>{s->id}, to);
  m_list->setCurrentRow(to);
}

void ScenesWidget::duplicate(int row)
{
  const auto s = scene(row);
  if(!s)
    return;
  Command::Macro m{new Command::DuplicateSceneMacro, m_ctx};
  Command::duplicateScene(m, m_interval, Id<Process::Scene>{s->id});
  m.commit();
  m_list->setCurrentRow(row + 1);
}

void ScenesWidget::updateValues(int row)
{
  const auto s = scene(row);
  if(!s)
    return;
  const auto& proxy = m_ctx.plugin<Explorer::DeviceDocumentPlugin>().updateProxy;
  auto messages = s->messages;
  for(auto& m : messages)
    if(!launchedInterval(m.address.address, m_ctx))
      if(auto v = proxy.try_refreshRemotePart(m.address); v && v->valid())
        m.value = *std::move(v);
  if(messages != s->messages)
    submit<Command::SetSceneMessages>(Id<Process::Scene>{s->id}, std::move(messages));
}

void ScenesWidget::addColors(QMenu& menu, int row)
{
  const auto s = scene(row);
  if(!s)
    return;
  for(const auto& [color, name] : score::Skin::instance().getDefaultPaletteColors())
    if(const auto ref = score::ColorRef::ColorFromString(name))
      connect(
          menu.addAction(sceneIcon(color), name), &QAction::triggered, this,
          [this, id = s->id, ref = *ref] { submit<Command::SetSceneColor>(id, ref); });
}

void ScenesWidget::showMenu(int row, QPoint global)
{
  auto menu = new QMenu{this};
  menu->setObjectName(QStringLiteral("SceneMenu"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setToolTipsVisible(true);
  const auto s = scene(row);
  if(!s)
  {
    connect(menu->addAction(tr("Add a scene")), &QAction::triggered, this, [this] {
      findChild<QToolButton*>(QStringLiteral("AddScene"))->click();
    });
    menu->popup(global);
    return;
  }

  // What it is about may have moved by the time an entry is chosen
  const auto entry = [&](const QString& text, auto f) {
    auto act = menu->addAction(text);
    connect(act, &QAction::triggered, this, [this, f, id = s->id] {
      if(const auto all = m_interval.scenes())
        if(const int i = all->indexOf(id); i >= 0)
          f(i);
    });
    return act;
  };
  const bool running = m_interval.sceneStatus().running;
  auto launch = entry(tr("Launch"), [this](int i) { launchScene(m_interval, i); });
  launch->setEnabled(running);
  if(!running)
    score::setHelp(
        launch, tr("The interval does not play: start it to launch its scenes"));
  addLaunchAndMove(*menu, m_interval, s->id);
  entry(tr("Play (Messages)"), [this](int i) {
    if(const auto s = scene(i))
      m_ctx.app.guiApplicationPlugin<ScenarioApplicationPlugin>()
          .execution()
          .playMessages(s->messages);
  })->setEnabled(!s->messages.empty());
  menu->addSeparator();
  entry(tr("Rename"), [this](int i) {
    m_list->setCurrentRow(i);
    m_list->editItem(m_list->item(i));
  })->setShortcut(Qt::Key_F2);
  entry(tr("Duplicate"), [this](int i) { duplicate(i); });
  addColors(*menu->addMenu(tr("Color")), row);
  if(s->trigger.hasChildren())
    entry(
        s->triggerActive ? tr("Disable trigger") : tr("Enable trigger"),
        [this, enable = !s->triggerActive](int i) { enableTrigger(i, enable); });
  auto update = entry(
      tr("Update with the current values"), [this](int i) { updateValues(i); });
  update->setEnabled(!s->messages.empty());
  score::setHelp(update, tr("Replace the values it sends with the current ones"));
  menu->addSeparator();
  entry(tr("Move up"), [this](int i) { move(i, i - 1); })->setEnabled(row > 0);
  entry(tr("Move down"), [this](int i) {
    move(i, i + 1);
  })->setEnabled(row + 1 < m_list->count());
  menu->addSeparator();
  entry(tr("Remove"), [this](int i) { remove(i); })->setShortcut(Qt::Key_Delete);
  menu->popup(global);
}
}
