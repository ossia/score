#include "MessagesInspector.hpp"

#include <Device/Address/AddressSettings.hpp>

#include <Process/Dataflow/AddressAccessorEditWidget.hpp>

#include <Explorer/Explorer/ValueEditors.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <Messages/LaneTargets.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesDialog.hpp>
#include <Messages/MessagesEdit.hpp>

namespace Messages
{
namespace
{
enum Column
{
  Address,
  Holds,
  Muted
};
constexpr int laneRole = Qt::UserRole;
}

InspectorWidget::InspectorWidget(
    const ProcessModel& model, const score::DocumentContext& doc, QWidget* parent)
    : InspectorWidgetDelegate_T{model, parent}
    , m_context{doc}
    , m_alive{&model}
{
  setObjectName("MessagesInspectorWidget");
  auto* lay = new QVBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(2);

  m_count = new QLabel{this};
  lay->addWidget(m_count);

  m_lanes = new QTreeWidget{this};
  m_lanes->setHeaderLabels({tr("Address"), tr("Holds"), tr("Mute")});
  m_lanes->setRootIsDecorated(false);
  m_lanes->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_lanes->header()->setStretchLastSection(false);
  m_lanes->header()->setSectionResizeMode(Address, QHeaderView::Stretch);
  m_lanes->header()->setSectionResizeMode(Holds, QHeaderView::ResizeToContents);
  m_lanes->header()->setSectionResizeMode(Muted, QHeaderView::ResizeToContents);
  score::setHelp(
      m_lanes,
      tr("The addresses messages are sent to. Those which hold their value get the "
         "latest one when playback starts in the middle or when they are unmuted; the "
         "messages of the others only happen at their date. A change applies to all the selected addresses."));
  lay->addWidget(m_lanes);

  auto* actions = new QHBoxLayout;
  auto* thin = new QPushButton{tr("Thin out"), this};
  score::setHelp(
      thin, tr("In the selected addresses, or all of them: removes the repeated values "
               "and keeps 30 values a second at most"));
  auto* remove = new QPushButton{tr("Remove"), this};
  score::setHelp(remove, tr("Removes the selected addresses and their messages"));
  actions->addWidget(thin);
  actions->addWidget(remove);
  lay->addLayout(actions);

  m_add = new Process::AddressAccessorEditWidget{doc, this};
  m_add->setPlaceholderText(tr("Add an address"));
  score::setHelp(m_add, tr("Adds an address"));
  lay->addWidget(m_add);

  connect(m_lanes, &QTreeWidget::itemChanged, this, &InspectorWidget::on_itemChanged);
  connect(remove, &QPushButton::clicked, this, &InspectorWidget::removeSelected);
  connect(thin, &QPushButton::clicked, this, [this] {
    auto lanes = selectedLanes();
    if(lanes.empty())
      for(const auto& l : process().lanes())
        lanes.push_back(l.id);
    submit(thinOut(process(), lanes, 30.));
  });
  connect(
      m_add, &Process::AddressAccessorEditWidget::addressChanged, this,
      [this](const Device::FullAddressAccessorSettings& a) {
    if(a.address.address.path.isEmpty())
      return;
    submit(addLane(process(), a.address, defaultKind(a.value), true));
    m_add->setAddress({});
  });

  makeSelection(*lay);

  con(process(), &ProcessModel::lanesChanged, this, &InspectorWidget::refresh);
  con(process(), &ProcessModel::messagesChanged, this, &InspectorWidget::refreshCount);
  m_targets = new LaneTargets{model, doc, this};
  connect(m_targets, &LaneTargets::changed, this, [this] {
    refreshProblems();
    // It offers the scenes there were
    m_valueType = ossia::val_type::NONE;
    m_selectionChanged.start();
  });
  refresh();
}

InspectorWidget::~InspectorWidget() = default;

void InspectorWidget::submit(Change c)
{
  Messages::submit(m_context, process(), std::move(c));
}

void InspectorWidget::makeSelection(QLayout& lay)
{
  m_selection = new QWidget{this};
  m_selectionLayout = new QFormLayout{m_selection};
  m_selectionLayout->setContentsMargins(0, 6, 0, 0);
  m_selectionLayout->setSpacing(2);
  m_selectionLayout->setHorizontalSpacing(6);
  m_selected = new QLabel{m_selection};
  m_selected->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_selectionLayout->addRow(tr("Selected"), m_selected);
  m_date = new score::TimeSpinBox{m_selection};
  score::setHelp(
      m_date, tr("When the message is sent, from the start of the process. Several "
                 "selected messages move together, by their first one."));
  m_selectionLayout->addRow(tr("Date"), m_date);
  lay.addWidget(m_selection);

  connect(
      m_date, &score::TimeSpinBox::editingFinished, this, &InspectorWidget::commitDate);
  m_valueEdited.setSingleShot(true);
  m_valueEdited.setInterval(400);
  connect(&m_valueEdited, &QTimer::timeout, this, [this] {
    if(QApplication::mouseButtons() != Qt::NoButton)
      m_valueEdited.start();
    else
      commitValue();
  });

  // Once for all the messages a rectangle goes over
  m_selectionChanged.setSingleShot(true);
  m_selectionChanged.setInterval(0);
  connect(
      &m_selectionChanged, &QTimer::timeout, this, &InspectorWidget::refreshSelection);
  const auto changed = [this] {
    m_valueEdited.stop();
    m_selectionChanged.start();
  };
  con(process(), &ProcessModel::selectedMessagesChanged, this, [this, changed] {
    // What was typed is for the messages that were selected then
    if(m_valueEdited.isActive() && m_value && !m_edited.empty())
      m_pending = setValue(process(), m_edited, m_value->get());
    changed();
  });
  con(process(), &ProcessModel::lanesChanged, this, changed);
  con(process(), &ProcessModel::messagesChanged, this, [this] {
    m_edited.clear();
    m_pending.reset();
  });
  refreshSelection();
}

void InspectorWidget::refreshSelection()
{
  if(!m_alive)
    return;
  if(m_pending)
  {
    const auto shown = process().selectedMessages();
    submit(*std::exchange(m_pending, std::nullopt));
    const_cast<ProcessModel&>(process()).selectMessages(shown);
  }
  const auto& places = process().selectedMessages();
  m_selection->setVisible(!places.empty());
  if(places.empty())
    return;

  const auto& all = process().messages();
  const auto& first = all[places.front()];
  std::vector<int32_t> lanes;
  bool sameType = true;
  for(auto i : places)
  {
    if(!ossia::contains(lanes, all[i].lane))
      lanes.push_back(all[i].lane);
    sameType = sameType && all[i].value.get_type() == first.value.get_type();
  }
  const auto* lane = process().lane(first.lane);
  if(!lane)
    return;

  const auto address = lane->address.toString_unsafe();
  const auto text
      = places.size() == 1 ? address
        : lanes.size() == 1
            ? tr("%n messages to %1", nullptr, int(places.size())).arg(address)
            : tr("%1 messages to %2 addresses").arg(places.size()).arg(lanes.size());
  m_selected->setText(
      m_selected->fontMetrics().elidedText(text, Qt::ElideMiddle, m_selected->width()));
  m_selected->setToolTip(text);
  m_date->setTime(first.date);

  const bool edited = sameType && first.value.get_type() != ossia::val_type::IMPULSE;
  if(m_value
     && (!edited || m_valueAddress != lane->address
         || m_valueType != first.value.get_type()))
    m_selectionLayout->removeRow(std::exchange(m_value, nullptr));
  if(!edited)
    return;
  if(m_value)
  {
    if(m_value->get() != first.value)
      m_value->set(first.value);
    return;
  }
  m_value = makeValueEditor(m_context, lane->address, first.value, m_selection);
  if(!m_value)
    return;
  m_valueAddress = lane->address;
  m_valueType = first.value.get_type();
  m_selectionLayout->addRow(tr("Value"), m_value);
  connect(m_value, &Explorer::AddressValueWidget::valueEdited, this, [this] {
    m_edited = process().selectedMessages();
    m_valueEdited.start();
  });
  connect(m_value, &Explorer::AddressValueWidget::editingFinished, this, [this] {
    if(m_valueEdited.isActive())
    {
      m_valueEdited.stop();
      commitValue();
    }
  });
}

void InspectorWidget::resizeEvent(QResizeEvent* event)
{
  InspectorWidgetDelegate_T::resizeEvent(event);
  m_selectionChanged.start();
}

void InspectorWidget::commitValue()
{
  if(m_alive && m_value && !process().selectedMessages().empty())
    submit(setValue(process(), process().selectedMessages(), m_value->get()));
}

void InspectorWidget::commitDate()
{
  if(!m_alive)
    return;
  const auto& places = process().selectedMessages();
  if(places.empty())
    return;
  const auto delta = m_date->time() - process().messages()[places.front()].date;
  if(delta != TimeVal::zero())
    submit(
        moveMessages(process(), places, boundedDelta(process(), places, delta), false));
}

void InspectorWidget::refreshCount()
{
  m_count->setText(tr("%n message(s)", nullptr, int(process().messages().size())));
}

void InspectorWidget::refresh()
{
  const QScopedValueRollback guard{m_refreshing, true};
  const auto selected = selectedLanes();
  m_lanes->clear();
  for(const auto& l : process().lanes())
  {
    auto* item = new QTreeWidgetItem{m_lanes};
    item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
    item->setData(Address, laneRole, l.id);
    item->setText(Address, l.address.toString_unsafe());
    item->setCheckState(Holds, l.kind == Kind::State ? Qt::Checked : Qt::Unchecked);
    item->setCheckState(Muted, l.muted ? Qt::Checked : Qt::Unchecked);
    item->setSelected(ossia::contains(selected, l.id));
  }
  // The rows that are gone would stay drawn
  m_lanes->viewport()->update();
  refreshCount();
  refreshProblems();
}

void InspectorWidget::refreshProblems()
{
  if(!m_alive || m_lanes->topLevelItemCount() != std::ssize(process().lanes()))
    return;
  const QScopedValueRollback guard{m_refreshing, true};
  for(int i = 0; i < m_lanes->topLevelItemCount(); i++)
  {
    auto* item = m_lanes->topLevelItem(i);
    const auto problem = m_targets->problem(i);
    item->setData(
        Address, Qt::ForegroundRole,
        problem.isEmpty() ? QVariant{} : QBrush{score::Skin::instance().Warn2.color()});
    const auto text = process().lanes()[i].address.toString_unsafe();
    item->setToolTip(Address, problem.isEmpty() ? text : text + '\n' + problem);
  }
}

std::vector<int32_t> InspectorWidget::selectedLanes() const
{
  std::vector<int32_t> r;
  for(const auto* item : m_lanes->selectedItems())
    r.push_back(item->data(Address, laneRole).toInt());
  return r;
}

void InspectorWidget::on_itemChanged(QTreeWidgetItem* item, int column)
{
  if(m_refreshing)
    return;
  const int32_t id = item->data(Address, laneRole).toInt();
  auto lanes = selectedLanes();
  if(!ossia::contains(lanes, id))
    lanes = {id};
  const bool on = item->checkState(column) == Qt::Checked;
  Change c;
  switch(column)
  {
    case Address:
      if(const auto a = State::parseAddressAccessor(item->text(Address)))
        c = setAddress(process(), id, *a);
      break;
    case Holds:
      c = setKind(process(), lanes, on ? Kind::State : Kind::Event);
      break;
    case Muted:
      c = setMuted(process(), lanes, on);
      break;
  }
  // The list is made again by the edit, or shows the model's state again: not
  // from within the signal of one of its items
  QMetaObject::invokeMethod(this, [this, c = std::move(c)]() mutable {
    if(!m_alive)
      return;
    if(c.empty())
      refresh();
    else
      submit(std::move(c));
  }, Qt::QueuedConnection);
}

void InspectorWidget::removeSelected()
{
  submit(removeLanes(process(), selectedLanes()));
}
}
