// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "AddressAccessorEditWidget.hpp"

#include <LocalTree/ScriptableReference.hpp>

#include <State/Widgets/UnitWidget.hpp>

#include <Device/ItemModels/NodeBasedItemModel.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>
#include <Device/Widgets/DeviceCompleter.hpp>
#include <Device/Widgets/DeviceModelProvider.hpp>

#include <Process/Dataflow/AddressLineEdit.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SetIcons.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/value/format_value.hpp>

#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QPointer>
#include <QMenuView/qmenuview.h>
#include <QVBoxLayout>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::AddressAccessorEditWidget)
namespace Process
{
//! Nothing without an address: the placeholder is seen
static QString shownAddress(const State::AddressAccessor& a)
{
  return a == State::AddressAccessor{} ? QString{} : a.toString_unsafe();
}

AddressAccessorEditWidget::AddressAccessorEditWidget(
    const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_ctx{ctx}
{
  {
    auto& plist = ctx.app.interfaces<Device::DeviceModelProviderList>();
    if(auto provider = plist.getBestProvider(ctx))
    {
      m_model = provider->getNodeModel(ctx);
    }
  }

  using line_edit_t = Process::AddressAccessorLineEdit<AddressAccessorEditWidget>;
  setAcceptDrops(true);
  auto lay = new score::MarginLess<QVBoxLayout>{this};
  lay->setSpacing(0);
  m_lineEdit = new line_edit_t{m_model, this};
  m_lineEdit->setLocalCheck(
      [&ctx](const State::Address& a) { return LocalTree::published(a, ctx); });

  m_qualifiers = new State::DestinationQualifierWidget{this};
  connect(
      m_qualifiers, &State::DestinationQualifierWidget::qualifiersChanged, this,
      [this](const auto& qual) {
    if(m_address.address.qualifiers != qual)
    {
      m_address.address.qualifiers = qual;
      m_lineEdit->setText(shownAddress(m_address.address));
      m_lineEdit->updatePalette(m_lineEdit->text());
      addressChanged(m_address);
    }
    const auto ad = shownAddress(m_address.address);
    if(m_lineEdit->text() != ad)
    {
      m_lineEdit->blockSignals(true);
      m_lineEdit->setText(ad);
      m_lineEdit->updatePalette(m_lineEdit->text());
      m_lineEdit->blockSignals(false);
    }
      });

  auto act = new QAction{tr("Show Unit selector"), this};
  score::setHelp(act, tr("Show the unit selector"));
  setIcons(
      act, QStringLiteral(":/icons/port_address_unit_on.png"),
      QStringLiteral(":/icons/port_address_unit.png"),
      QStringLiteral(":/icons/port_address_unit.png"));

  m_lineEdit->addAction(act, QLineEdit::TrailingPosition);

  connect(act, &QAction::triggered, [this]() { m_qualifiers->chooseQualifier(); });

  connect(m_lineEdit, &QLineEdit::editingFinished, [this, &ctx]() {
    auto res = State::parseAddressAccessor(m_lineEdit->text());
    if(!res && !m_lineEdit->text().trimmed().isEmpty())
    {
      // Not an address: back to the one it had
      m_lineEdit->setText(m_address.address.toString_unsafe());
      m_lineEdit->updatePalette(m_lineEdit->text());
      return;
    }

    m_address = Device::FullAddressAccessorSettings{};
    if(res)
      m_address = Device::makeFullAddressAccessorSettings(*res, ctx, 0., 1., 0.5);

    addressChanged(m_address);
  });

  m_lineEdit->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(
      m_lineEdit, &QLineEdit::customContextMenuRequested, this,
      &AddressAccessorEditWidget::customContextMenuEvent);

  if(m_model)
    m_lineEdit->setCompleter(new Device::DeviceCompleter{*m_model, this});

  lay->addWidget(m_lineEdit);
  lay->addWidget(m_qualifiers);
}

void AddressAccessorEditWidget::setAddress(const State::AddressAccessor& addr)
{
  m_address = Device::FullAddressAccessorSettings{};
  m_address.address = addr;
  m_lineEdit->setText(shownAddress(m_address.address));
}
void AddressAccessorEditWidget::setFullAddress(
    Device::FullAddressAccessorSettings&& addr)
{
  m_address = std::move(addr);
  m_lineEdit->setText(shownAddress(m_address.address));
}

const Device::FullAddressAccessorSettings& AddressAccessorEditWidget::address() const
{
  return m_address;
}

QString AddressAccessorEditWidget::addressString() const
{
  return m_address.address.toString();
}

void AddressAccessorEditWidget::setPlaceholderText(const QString& text)
{
  m_lineEdit->setPlaceholderText(text);
}

void AddressAccessorEditWidget::dragEnterEvent(QDragEnterEvent* event)
{
  const auto& formats = event->mimeData()->formats();
  if(formats.contains(score::mime::messagelist()))
  {
    event->accept();
  }
}

namespace
{
struct AddressComparator
{
  bool operator()(const State::Address& lhs, const State::Address& rhs) const noexcept
  {
    return lhs.toString() < rhs.toString();
  }
};

class LearnWidget : public QListWidget
{
public:
  using map_type = ossia::flat_map<::State::Address, ossia::value, AddressComparator>;
  Device::NodeBasedItemModel& m_model;
  explicit LearnWidget(Device::NodeBasedItemModel& model, QWidget* parent = nullptr)
      : QListWidget{parent}
      , m_model{model}
  {
    connect(
        &model, &QAbstractItemModel::dataChanged, this, &LearnWidget::on_dataChanged);
  }

  void on_dataChanged(const QModelIndex& first, const QModelIndex& second)
  {
    auto& node = m_model.nodeFromModelIndex(first);
    auto as = node.target<Device::AddressSettings>();
    if(!as)
      return;
    auto addr = address(node);
    if(addr.address.toString().isEmpty())
    {
      return;
    }

    auto it = messages.find(addr.address);
    if(it == messages.end())
    {
      const auto& [emplaced_it, value] = messages.emplace(addr.address, as->value);
      auto dist = std::distance(messages.begin(), emplaced_it);
      auto new_item = new QListWidgetItem{textFromMessage(addr.address, as->value)};
      this->insertItem(dist, new_item);
      this->scrollToBottom();

      // The first message is the one learned unless another is picked: it is
      // made current, which is what OK reads, and not only selected
      if(messages.size() == 1)
      {
        this->setCurrentItem(new_item);
      }
    }
    else
    {
      auto dist = std::distance(messages.begin(), it);
      it->second = as->value;
      this->item(dist)->setText(textFromMessage(addr.address, as->value));
    }
  }

  static QString textFromMessage(const ::State::Address& addr, const ossia::value& value)
  {
    return QStringLiteral("%1: %2")
        .arg(addr.toString())
        .arg(QString::fromStdString(fmt::format("{}", value)));
  }

  map_type messages;
};

class LearnDialog : public QDialog
{
public:
  QVBoxLayout m_layout;
  LearnWidget m_learn;
  QDialogButtonBox m_buttons;
  LearnDialog(Device::NodeBasedItemModel& model, QWidget* parent = nullptr)
      : QDialog{parent}
      , m_layout{this}
      , m_learn{model, this}
      , m_buttons{
            QDialogButtonBox::StandardButton::Ok
            | QDialogButtonBox::StandardButton::Cancel}
  {
    m_layout.addWidget(&m_learn);
    m_layout.addWidget(&m_buttons);
    connect(&m_buttons, &QDialogButtonBox::accepted, this, &LearnDialog::on_accept);
    connect(&m_buttons, &QDialogButtonBox::rejected, this, &LearnDialog::reject);
  }

  void on_accept()
  {
    auto selected = m_learn.currentRow();
    if(ossia::valid_index(selected, m_learn.messages))
    {
      selectedAddress = m_learn.messages.tree().get_sequence_cref()[selected].first;
      accept();
    }
    else
    {
      reject();
    }
  }

  std::optional<State::Address> selectedAddress;
};
}
//! \p listening keeps the devices listening to the addresses the model does
//! not otherwise get the values of, for as long as the dialog is open.
static std::optional<Device::FullAddressAccessorSettings> learnAddress(
    Device::NodeBasedItemModel& model, std::shared_ptr<void> listening,
    QWidget* parent)
{
  // On the heap: its parent, or the document the model belongs to, may be
  // deleted while the dialog runs its own event loop
  QPointer<Device::NodeBasedItemModel> modelGuard = &model;
  QPointer<LearnDialog> dialog = new LearnDialog{model, parent};
  dialog->setWindowTitle(QObject::tr("Learn"));
  dialog->exec();
  listening.reset();
  if(!dialog)
    return std::nullopt;
  const auto picked = dialog->selectedAddress;
  delete dialog;

  // The explorer may have lost the node while the dialog was open
  if(picked && modelGuard)
    if(auto node = Device::try_getNodeFromAddress(model.rootNode(), *picked))
      return makeFullAddressAccessorSettings(*node);
  return std::nullopt;
}

std::optional<Device::FullAddressAccessorSettings>
learnAddress(const score::DocumentContext& ctx, QWidget* parent)
{
  auto& plist = ctx.app.interfaces<Device::DeviceModelProviderList>();
  if(auto provider = plist.getBestProvider(ctx))
    if(auto model = provider->getNodeModel(ctx))
      return learnAddress(*model, provider->listenToAllAddresses(ctx), parent);
  return std::nullopt;
}

void AddressAccessorEditWidget::startLearn()
{
  QPointer<AddressAccessorEditWidget> self = this;
  auto res = learnAddress(m_ctx, this);
  if(!self)
    return;
  if(res)
  {
    setFullAddress(std::move(*res));
    addressChanged(m_address);
  }
}

void AddressAccessorEditWidget::customContextMenuEvent(const QPoint& p)
{
  if(m_model)
  {
    auto m = new QMenu;
    // Allow to learn whenever a value change
    auto act = m->addAction(tr("Learn"));
    connect(act, &QAction::triggered, this, &AddressAccessorEditWidget::startLearn);

    // Show the menu with all the device explorer nodes
    auto device_menu = new QMenuView{m_lineEdit};
    device_menu->setTitle("Devices");
    device_menu->setModel(m_model);

    m->addMenu(device_menu);
    connect(device_menu, &QMenuView::triggered, this, [&](const QModelIndex& m) {
      if(m.isValid())
      {
        setFullAddress(makeFullAddressAccessorSettings(m_model->nodeFromModelIndex(m)));

        addressChanged(m_address);
      }
    });

    m->exec(m_lineEdit->mapToGlobal(p));
    m->deleteLater();
    device_menu->deleteLater();
  }
}

void AddressAccessorEditWidget::dropEvent(QDropEvent* ev)
{
  auto& mime = *ev->mimeData();

  // TODO refactor this with AutomationPresenter and AddressLineEdit
  if(mime.hasFormat(score::mime::nodelist()))
  {
    Mime<Device::FreeNodeList>::Deserializer des{mime};
    auto res = Device::addressOfDroppedNodes(des.deserialize(), m_address.address);
    if(!res)
      return;

    if(res->settings)
    {
      Device::FullAddressSettings as;
      static_cast<Device::AddressSettingsCommon&>(as) = *res->settings;
      as.address = res->address.address;
      setFullAddress(Device::FullAddressAccessorSettings{std::move(as)});
    }
    else
    {
      // A device root: an address without settings
      setAddress(res->address);
    }
    addressChanged(m_address);
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    Mime<State::MessageList>::Deserializer des{mime};
    State::MessageList ml = des.deserialize();
    if(!ml.empty())
    {
      // TODO if multiple addresses are selected we could instead show a
      // selection dialog.
      setAddress(ml[0].address);
      addressChanged(m_address);
    }
  }
}
}
