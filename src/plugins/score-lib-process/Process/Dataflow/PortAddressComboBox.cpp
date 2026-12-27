#include "PortAddressComboBox.hpp"

#include <State/MessageListSerialization.hpp>

#include <Device/Node/DeviceNode.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QAbstractItemView>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QStandardItemModel>
#include <QTimer>

#include <algorithm>
#include <utility>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Process::PortAddressComboBox)

namespace Process
{
Device::NodeKind nodeKindOf(PortType type, bool inlet) noexcept
{
  using K = Device::NodeKind;
  switch(type)
  {
    case PortType::Message:
      return K::Value;
    case PortType::Audio:
      return inlet ? K::AudioIn : K::AudioOut;
    case PortType::Midi:
      return inlet ? K::MidiIn : K::MidiOut;
    case PortType::Texture:
      return inlet ? K::TextureIn : K::TextureOut;
    case PortType::Geometry:
      return inlet ? K::GeometryIn : K::GeometryOut;
  }
  return K::None;
}

namespace
{
// Three cases for an audio node: a pure input (usable by inlets), a pure
// output (usable by outlets), or a virtual port which goes both ways.
bool audioMatches(
    const ossia::net::node_base& n, const ossia::net::parameter_base& p,
    bool inlet) noexcept
{
  if(dynamic_cast<const ossia::virtual_audio_parameter*>(&p))
    return true;

  // The hardware ports libossia sets up (/in/N, /in/main, /out/N...) are told
  // apart by where they sit.
  for(auto node = &n; node; node = node->get_parent())
  {
    if(auto parent = node->get_parent(); parent && !parent->get_parent())
    {
      const auto& top = node->get_name();
      if(top == "in")
        return inlet;
      if(top == "out")
        return !inlet;
      break;
    }
  }

  // The streams of other devices (libav, gstreamer...) follow the device's
  // declared kinds.
  return true;
}

// A texture or geometry an address provides can only be read (a camera, a
// window's touch/history), one an output shows only written (the window).
bool accessMatches(const ossia::net::parameter_base& p, bool inlet) noexcept
{
  return p.get_access() != (inlet ? ossia::access_mode::SET : ossia::access_mode::GET);
}

bool nodeMatches(const ossia::net::node_base& n, PortType type, bool inlet) noexcept
{
  auto p = n.get_parameter();
  if(!p)
    return false;

  switch(type)
  {
    case PortType::Audio:
      return p->get_type() == ossia::parameter_type::AUDIO && audioMatches(n, *p, inlet);
    case PortType::Texture:
      return p->get_type() == ossia::parameter_type::TEXTURE && accessMatches(*p, inlet);
    case PortType::Geometry:
      return p->get_type() == ossia::parameter_type::GEOMETRY && accessMatches(*p, inlet);
    default:
      return false;
  }
}

void walk(
    const ossia::net::node_base& n, State::Address& addr, PortType type, bool inlet,
    std::vector<State::Address>& out)
{
  if(nodeMatches(n, type, inlet))
    out.push_back(addr);

  for(auto child : n.children_copy())
  {
    addr.path.push_back(QString::fromStdString(child->get_name()));
    walk(*child, addr, type, inlet, out);
    addr.path.pop_back();
  }
}
}

std::vector<State::Address>
listPortAddresses(Device::DeviceInterface& dev, PortType type, bool inlet)
{
  std::vector<State::Address> out;
  if(!Device::carries(dev.capabilities().nodeKinds, nodeKindOf(type, inlet)))
    return out;

  auto ossia_dev = dev.getDevice();
  if(!ossia_dev)
    return out;

  auto& root = ossia_dev->get_root_node();
  State::Address addr{dev.name(), {}};

  if(type == PortType::Midi)
  {
    out.push_back(addr);
    for(auto child : root.children_copy())
    {
      addr.path = {QString::fromStdString(child->get_name())};
      out.push_back(addr);
    }
    return out;
  }

  walk(root, addr, type, inlet, out);
  return out;
}

std::vector<State::Address>
listPortAddresses(Device::DeviceList& devices, PortType type, bool inlet)
{
  std::vector<State::Address> out;
  devices.apply([&](Device::DeviceInterface& dev) {
    auto addrs = listPortAddresses(dev, type, inlet);
    out.insert(out.end(), addrs.begin(), addrs.end());
  });
  return out;
}

bool acceptsAudioAddress(
    Device::DeviceList& devices, const State::Address& address, bool inlet)
{
  auto dev = devices.findDevice(address.device);
  auto ossia_dev = dev ? dev->getDevice() : nullptr;
  if(!ossia_dev)
    return true;
  auto node = ossia::net::find_node(
      ossia_dev->get_root_node(), '/' + address.path.join('/').toStdString());
  auto p = node ? node->get_parameter() : nullptr;
  return !p || p->get_type() != ossia::parameter_type::AUDIO
         || audioMatches(*node, *p, inlet);
}

namespace
{
//! Whether the device is there without this address.
bool isMissing(Device::DeviceList& devices, const State::Address& address)
{
  auto dev = devices.findDevice(address.device);
  auto ossia_dev = dev && dev->connected() ? dev->getDevice() : nullptr;
  return ossia_dev
         && !ossia::net::find_node(
             ossia_dev->get_root_node(), '/' + address.path.join('/').toStdString());
}
}

PortAddressComboBox::PortAddressComboBox(
    Device::DeviceList& devices, PortType type, bool inlet, QWidget* parent)
    : QComboBox{parent}
    , m_devices{&devices}
    , m_type{type}
    , m_inlet{inlet}
{
  setEditable(true);
  setInsertPolicy(QComboBox::NoInsert);
  setAcceptDrops(true);
  // Addresses can be long: never let the widest one dictate the panel's width
  setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  setMinimumContentsLength(8);
  lineEdit()->setPlaceholderText(tr("None"));

  connect(this, qOverload<int>(&QComboBox::activated), this, [this](int i) {
    const int action = actionAt(i);
    if(action < 0)
      return commitText();
    showAddress();
    if(std::exchange(m_clickedAction, -1) == action)
      std::function{m_actions[action].run}();
  });
  connect(lineEdit(), &QLineEdit::editingFinished, this, &PortAddressComboBox::commitText);

  devices.apply([this](Device::DeviceInterface& dev) { watch(dev); });
  connect(
      &devices, &Device::DeviceList::deviceAdded, this,
      [this](Device::DeviceInterface* dev) {
    watch(*dev);
    scheduleReload();
      });
  connect(
      &devices, &Device::DeviceList::deviceRemoved, this,
      [this](Device::DeviceInterface*) { scheduleReload(); });

  reload();
}

PortAddressComboBox::~PortAddressComboBox() { }

void PortAddressComboBox::watch(Device::DeviceInterface& dev)
{
  // A device may start carrying our kind when it reconnects (libav flips
  // between input and output), so the coarse events are followed everywhere;
  // the per-node ones only on devices already worth walking.
  auto reload = [this] { scheduleReload(); };
  connect(&dev, &Device::DeviceInterface::deviceChanged, this, reload);
  connect(&dev, &Device::DeviceInterface::namespaceUpdated, this, reload);
  connect(&dev, &Device::DeviceInterface::addressesChanged, this, reload);
  connect(&dev, &Device::DeviceInterface::connectionChanged, this, reload);

  if(Device::carries(dev.capabilities().nodeKinds, nodeKindOf(m_type, m_inlet)))
  {
    connect(&dev, &Device::DeviceInterface::pathAdded, this, reload);
    connect(&dev, &Device::DeviceInterface::pathRemoved, this, reload);
    connect(&dev, &Device::DeviceInterface::pathUpdated, this, reload);
  }
}

void PortAddressComboBox::scheduleReload()
{
  if(m_reloadPending)
    return;
  m_reloadPending = true;
  QTimer::singleShot(0, this, [this] {
    m_reloadPending = false;
    reload();
  });
}

void PortAddressComboBox::reload()
{
  if(!m_devices)
    return;

  const QSignalBlocker block{this};
  clear();
  addItem(tr("None"));
  auto addresses = listPortAddresses(*m_devices, m_type, m_inlet);
  // The buses and the main output, before the hundreds of channels a card can have
  if(m_type == PortType::Audio)
    std::stable_partition(
        addresses.begin(), addresses.end(), [](const State::Address& addr) {
      bool channel{};
      if(addr.path.size() == 2 && (addr.path[0] == "in" || addr.path[0] == "out"))
        addr.path[1].toInt(&channel);
      return !channel;
    });
  for(const auto& addr : addresses)
    addItem(addr.toString());
  m_shownActions = availableActions();
  for(const int action : m_shownActions)
    addItem(m_actions[action].name);
  enableActions(view()->isVisible());
  showAddress();
}

std::vector<int> PortAddressComboBox::availableActions() const
{
  std::vector<int> res;
  res.reserve(m_actions.size());
  for(int i = 0; i < std::ssize(m_actions); i++)
    if(const auto& a = m_actions[i]; !a.available || a.available())
      res.push_back(i);
  return res;
}

int PortAddressComboBox::actionAt(int row) const
{
  const int i = row - (count() - int(m_shownActions.size()));
  return row >= 0 && ossia::valid_index(i, m_shownActions) ? m_shownActions[i] : -1;
}

void PortAddressComboBox::enableActions(bool enabled)
{
  if(auto items = qobject_cast<QStandardItemModel*>(model()))
    for(int i = count() - int(m_shownActions.size()); i < count(); i++)
      if(auto item = items->item(i))
        item->setEnabled(enabled);
}

void PortAddressComboBox::showPopup()
{
  m_clickedAction = -1;
  // A device does not always announce that an address has a new name.
  reload();
  // The wheel and the arrows go over what is disabled
  enableActions(true);
  QComboBox::showPopup();
}

void PortAddressComboBox::hidePopup()
{
  QComboBox::hidePopup();
  enableActions(false);
}

bool PortAddressComboBox::eventFilter(QObject* obj, QEvent* event)
{
  if(event->type() == QEvent::KeyPress)
    m_clickedAction = -1;
  else if(event->type() == QEvent::MouseButtonRelease && obj == view()->viewport())
  {
    const auto e = static_cast<QMouseEvent*>(event);
    m_clickedAction = e->button() == Qt::LeftButton
                          ? actionAt(view()->indexAt(e->position().toPoint()).row())
                          : -1;
  }
  return QComboBox::eventFilter(obj, event);
}

void PortAddressComboBox::addAction(
    const QString& name, std::function<void()> action, std::function<bool()> available)
{
  if(m_actions.empty())
  {
    view()->installEventFilter(this);
    view()->viewport()->installEventFilter(this);
  }
  m_actions.push_back({name, std::move(action), std::move(available)});
  reload();
}

void PortAddressComboBox::showAddress()
{
  const QSignalBlocker block{this};
  const auto txt
      = m_address.address.device.isEmpty() ? QString{} : m_address.toString_unsafe();
  if(int idx = findText(txt); idx >= 0)
    setCurrentIndex(idx);
  else
    setCurrentIndex(0);
  // Still shown when it is not in the list (device down, typed by hand...)
  setEditText(shownText());
  lineEdit()->setCursorPosition(0);

  const bool missing = !txt.isEmpty() && m_type == PortType::Audio && m_devices
                       && isMissing(*m_devices, m_address.address);
  score::setInputValidity(
      *this, missing ? score::InputValidity::Invalid : score::InputValidity::Valid);
  setToolTip(missing ? tr("%1 does not exist").arg(txt) : txt);
}

void PortAddressComboBox::setShort(bool b)
{
  m_short = b;
  showAddress();
}

QString PortAddressComboBox::shownText() const
{
  if(m_address.address.device.isEmpty())
    return {};
  auto txt = m_address.toString_unsafe();
  if(m_short && !lineEdit()->hasFocus())
    txt = txt.section(QStringLiteral(":/"), 1);
  return txt;
}

// QComboBox gives these to its line edit without an event filter seeing them.
bool PortAddressComboBox::event(QEvent* e)
{
  switch(e->type())
  {
    case QEvent::FocusIn:
    case QEvent::FocusOut:
      // The whole address is there to be edited. What was typed is read first.
      QTimer::singleShot(0, this, [this] {
        if(currentText() != shownText())
          showAddress();
      });
      break;
    case QEvent::ShortcutOverride: {
      // With nothing typed, undo is that of the document: the address just
      // chosen, for instance.
      auto& key = *static_cast<QKeyEvent*>(e);
      if((key.matches(QKeySequence::Undo) || key.matches(QKeySequence::Redo))
         && currentText() == shownText())
      {
        key.ignore();
        return true;
      }
      break;
    }
    default:
      break;
  }
  return QComboBox::event(e);
}

void PortAddressComboBox::setAddress(const State::AddressAccessor& addr)
{
  m_address = addr;
  showAddress();
}

void PortAddressComboBox::commitText()
{
  const auto txt = currentText().trimmed();
  if(m_short && txt == m_address.toString_unsafe().section(QStringLiteral(":/"), 1))
    return;
  if(txt.isEmpty() || txt == itemText(0))
  {
    commit({});
    return;
  }

  if(auto addr = State::parseAddressAccessor(txt);
     addr && (*addr == m_address || accepts(*addr)))
    commit(std::move(*addr));
  else
    showAddress(); // not an address for this port: back to what it has
}

void PortAddressComboBox::commit(State::AddressAccessor addr)
{
  if(addr == m_address)
  {
    showAddress();
    return;
  }
  m_address = std::move(addr);
  showAddress();
  addressChanged(m_address);
}

void PortAddressComboBox::dragEnterEvent(QDragEnterEvent* event)
{
  const auto& formats = event->mimeData()->formats();
  if(formats.contains(score::mime::messagelist())
     || formats.contains(score::mime::nodelist()))
    event->acceptProposedAction();
}

bool PortAddressComboBox::accepts(const State::AddressAccessor& addr) const
{
  return m_type != PortType::Audio || !m_devices
         || acceptsAudioAddress(*m_devices, addr.address, m_inlet);
}

void PortAddressComboBox::dropEvent(QDropEvent* event)
{
  auto& mime = *event->mimeData();
  if(mime.hasFormat(score::mime::nodelist()))
  {
    Mime<Device::FreeNodeList>::Deserializer des{mime};
    if(auto res = Device::addressOfDroppedNodes(des.deserialize(), m_address);
       res && accepts(res->address))
      commit(std::move(res->address));
    event->acceptProposedAction();
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    Mime<State::MessageList>::Deserializer des{mime};
    auto ml = des.deserialize();
    if(!ml.empty() && accepts(ml.front().address))
      commit(ml.front().address);
    event->acceptProposedAction();
  }
}

PortAddressComboBox* makePortAddressCombo(
    const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent)
{
  auto& devices = ctx.plugin<Explorer::DeviceDocumentPlugin>().list();
  const bool inlet = qobject_cast<const Process::Inlet*>(&port) != nullptr;

  auto edit = new PortAddressComboBox{devices, port.type(), inlet, parent};
  edit->setAddress(port.address());

  QObject::connect(
      &port, &Process::Port::addressChanged, edit,
      [edit](const State::AddressAccessor& addr) {
    if(addr != edit->address())
      edit->setAddress(addr);
      });

  QObject::connect(
      edit, &PortAddressComboBox::addressChanged, parent,
      [&port, &ctx](const State::AddressAccessor& addr) {
    if(addr == port.address())
      return;

    CommandDispatcher<>{ctx.dispatcher}.submit(
        new Process::ChangePortAddress{port, addr});
      });

  return edit;
}
}
