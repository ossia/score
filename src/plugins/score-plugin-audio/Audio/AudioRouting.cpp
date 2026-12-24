#include "AudioRouting.hpp"

#include <Device/Node/DeviceNode.hpp>

#include <Process/Dataflow/Port.hpp>

#include <Explorer/Commands/Add/AddAddress.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/RoutingMatrix.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentView.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/name_validation.hpp>

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMainWindow>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

namespace Audio
{
bool isCue(const State::Address& addr)
{
  return '/' + addr.path.join('/') == QLatin1StringView{cueBus.data(), cueBus.size()};
}

namespace
{
Device::Node* addressNode(const score::DocumentContext& ctx, const State::Address& addr)
{
  auto node = Device::try_getNodeFromAddress(
      ctx.plugin<Explorer::DeviceDocumentPlugin>().rootNode(), addr);
  return node && node->is<Device::AddressSettings>() ? node : nullptr;
}

void collectBuses(
    const Device::Node& node, const Dataflow::AudioDevice& dev, std::vector<Bus>& res)
{
  for(auto& child : node)
  {
    if(auto set = child.target<Device::AddressSettings>();
       set && isBus(set->extendedAttributes))
    {
      // Earlier versions could describe a channel of the card as a bus.
      if(auto addr = Device::address(child).address;
         isCue(addr) || dev.canRemoveNode(addr))
        res.push_back({std::move(addr), readBus(set->extendedAttributes)});
    }
    collectBuses(child, dev, res);
  }
}

QString newNameProblem(
    const Dataflow::AudioDevice& dev, const State::Address& bus, const QString& name)
{
  const auto& path = bus.path;
  return path.empty()
             ? QString{}
             : dev.busNameProblem(name, path.first(path.size() - 1), path.back());
}

bool acceptsNewName(
    const Dataflow::AudioDevice& dev, const State::Address& bus, const QString& name)
{
  return !bus.path.empty() && newNameProblem(dev, bus, name).isEmpty();
}

//! The device does not have the buses of the document when no sound card is open.
bool isFreeInExplorer(
    const score::DocumentContext& ctx, const State::Address& bus, const QString& name)
{
  auto node = addressNode(ctx, bus);
  if(!node || !node->parent())
    return true;
  const auto& before = node->get<Device::AddressSettings>();
  auto after = before;
  after.name = name.trimmed();
  return ctx.plugin<Explorer::DeviceDocumentPlugin>().explorer().checkAddressEditable(
      *node->parent(), before, after);
}

template <typename Macro>
void showDevice(
    const score::DocumentContext& ctx, const Dataflow::AudioDevice& dev,
    RedoMacroCommandDispatcher<Macro>& disp)
{
  auto& plug = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  if(!explorerNode(plug, dev))
    disp.submit(new Explorer::Command::LoadDevice{plug, dev.settings()});
}

class RoutingWindow final : public QWidget
{
public:
  RoutingWindow(
      const score::DocumentContext& ctx, Dataflow::AudioDevice& dev, QWidget* parent)
      // A tool window: the shortcuts of the main window, e.g. undo, work in it.
      : QWidget{parent, Qt::Tool}
      , m_context{ctx}
      , m_device{&dev}
      , m_matrix{new RoutingMatrix{this}}
  {
    setObjectName(QStringLiteral("AudioRouting"));
    setWindowTitle(tr("Audio routing"));
    setAttribute(Qt::WA_DeleteOnClose);

    auto lay = new QVBoxLayout{this};
    lay->addWidget(m_matrix);

    m_matrix->onChange = [this](int bus, const BusSettings& s) {
      changeBus(m_context, m_addresses[bus], s);
      refresh();
    };
    m_matrix->onRename = [this](int bus, const QString& name) {
      const auto before = m_addresses[bus];
      renameBus(m_context, before, name);
      // The click that ends the typing routes the bus, or one under it, right
      // after.
      if(!addressNode(m_context, before))
        for(auto& other : m_addresses)
          if(Device::is_parent(before, other))
            other.path[before.path.size() - 1] = name;
      requestRefresh();
    };
    m_matrix->nameProblem = [this](int bus, const QString& name) -> QString {
      if(!m_device || !ossia::valid_index(bus, m_addresses))
        return tr("The audio device is not there");
      auto problem = newNameProblem(*m_device, m_addresses[bus], name);
      if(problem.isEmpty() && !isFreeInExplorer(m_context, m_addresses[bus], name))
        problem = tr("This name is already used");
      return problem;
    };
    m_matrix->onAdd = [this] { select(addBus(m_context), RoutingFocus::BusName); };
    m_matrix->onRemove = [this](int bus) {
      removeBus(m_context, m_addresses[bus]);
      refresh();
    };

    // Undo goes to the document that is shown: this window hides with its own.
    parent->installEventFilter(this);

    auto later = [this] { requestRefresh(); };
    connect(&dev, &Dataflow::AudioDevice::portsChanged, this, later);
    connect(&dev, &Dataflow::AudioDevice::changed, this, later);
    auto& set = m_context.app.settings<Audio::Settings::Model>();
    connect(&set, &Audio::Settings::Model::DefaultInChanged, this, later);
    connect(&set, &Audio::Settings::Model::DefaultOutChanged, this, later);
    refresh();

    const auto size = fittingSize();
    resize(size);
    auto over = parent->window()->frameGeometry();
    over.setSize(over.size() - size);
    move(over.center());
  }

  void select(const State::Address& bus, RoutingFocus focus)
  {
    if(bus.path.isEmpty())
      return;
    refresh();
    const int i = ossia::index_in_container(m_addresses, bus);
    if(i < 0)
      return;
    if(focus == RoutingFocus::BusName)
      m_matrix->editName(i);
    else
      m_matrix->setCurrentBus(i);
    m_matrix->showRoutes(i);
  }

protected:
  bool event(QEvent* e) override
  {
    // The buses that are added or unfolded show, while there is room.
    if(e->type() == QEvent::LayoutRequest)
    {
      const bool res = QWidget::event(e);
      resize(size().expandedTo(fittingSize()));
      if(const auto s = screen())
      {
        const auto frame = frameGeometry();
        if(const int beyond = frame.bottom() - s->availableGeometry().bottom(); beyond > 0)
          move(x(), std::max(s->availableGeometry().top(), y() - beyond));
      }
      return res;
    }
    // The help panel is in the main window, and status tips stay in theirs.
    if(e->type() == QEvent::StatusTip)
      if(auto win = m_context.app.mainWindow)
        return QCoreApplication::sendEvent(win, e);
    return QWidget::event(e);
  }

  bool eventFilter(QObject* obj, QEvent* e) override
  {
    if(obj == parent() && !e->spontaneous())
    {
      if(e->type() == QEvent::Hide)
        hide();
      else if(e->type() == QEvent::Show)
        show();
    }
    return QWidget::eventFilter(obj, e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    if(e->key() == Qt::Key_Escape)
      close();
    else
      QWidget::keyPressEvent(e);
  }

private:
  QSize fittingSize() const
  {
    const auto s = screen();
    return s ? sizeHint().boundedTo(s->availableSize() * 3 / 4) : sizeHint();
  }

  void requestRefresh()
  {
    if(m_refreshPending)
      return;
    m_refreshPending = true;
    QTimer::singleShot(0, this, [this] {
      m_refreshPending = false;
      refresh();
    });
  }

  void refresh()
  {
    if(!m_device)
      return;
    auto all = buses(m_context);
    std::vector<RoutingMatrix::Bus> rows;
    rows.reserve(all.size());
    m_addresses.clear();
    m_addresses.reserve(all.size());
    for(auto& bus : all)
    {
      rows.push_back(
          {bus.address.path.join('/'), std::move(bus.settings), isCue(bus.address)});
      m_addresses.push_back(std::move(bus.address));
    }
    const auto [in, out] = routableChannels();
    const auto [openIn, openOut] = openChannels();
    m_matrix->setCardChannels(in, out);
    m_matrix->setOpenChannels(openIn, openOut);
    m_matrix->setBuses(std::move(rows));
  }

  const score::DocumentContext& m_context;
  QPointer<Dataflow::AudioDevice> m_device;
  RoutingMatrix* m_matrix{};
  std::vector<State::Address> m_addresses;
  bool m_refreshPending{};
};
}

UpdateBus::UpdateBus(
    const score::DocumentContext& ctx, State::Address address,
    Device::AddressSettings before, Device::AddressSettings after)
    : m_address{std::move(address)}
    , m_before{std::move(before)}
    , m_after{std::move(after)}
{
  if(m_before.name == m_after.name)
    return;
  for(auto port : ctx.document.model().findChildren<Process::Port*>())
    if(const auto& addr = port->address().address;
       addr.device == m_address.device && Device::is_parent(m_address, addr))
      m_ports.emplace_back(*port);
}

void UpdateBus::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_after.name, m_before);
}

void UpdateBus::redo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_before.name, m_after);
}

void UpdateBus::apply(
    const score::DocumentContext& ctx, const QString& current,
    const Device::AddressSettings& settings) const
{
  auto address = m_address;
  address.path.back() = current;
  if(auto node = addressNode(ctx, address))
    ctx.plugin<Explorer::DeviceDocumentPlugin>().updateProxy.updateAddress(
        Device::NodePath{*node}, settings);

  const auto renamed = m_address.path.size() - 1;
  for(const auto& path : m_ports)
  {
    if(auto port = path.try_find(ctx))
    {
      auto next = port->address();
      next.address.path[renamed] = settings.name;
      port->setAddress(next);
    }
  }
}

void UpdateBus::serializeImpl(DataStreamInput& s) const
{
  s << m_address << m_before << m_after << m_ports;
}

void UpdateBus::deserializeImpl(DataStreamOutput& s)
{
  s >> m_address >> m_before >> m_after >> m_ports;
}

std::vector<Bus> buses(const score::DocumentContext& ctx)
{
  std::vector<Bus> res;
  auto dev = audioDevice(ctx);
  if(!dev)
    return res;

  // The explorer has the buses of the document even when no sound card is
  // open, and the device those that the explorer does not show yet.
  if(auto node = explorerNode(ctx.plugin<Explorer::DeviceDocumentPlugin>(), *dev))
  {
    collectBuses(*node, *dev, res);
  }
  else if(auto proto = dev->getProtocol())
  {
    for(auto port : proto->virtaudio)
    {
      auto& n = port->get_node();
      if(auto addr = State::Address::fromString(
             dev->settings().name + ':' + QString::fromStdString(n.osc_address())))
        res.push_back({std::move(*addr), readBus(n.get_extended_attributes())});
    }
  }
  std::stable_partition(
      res.begin(), res.end(), [](const Bus& b) { return isCue(b.address); });
  return res;
}

std::pair<int, int> openChannels()
{
  return score::GUIAppContext()
      .guiApplicationPlugin<Audio::ApplicationPlugin>()
      .channels();
}

std::pair<int, int> routableChannels()
{
  auto& set = score::GUIAppContext().settings<Audio::Settings::Model>();
  const auto [in, out] = openChannels();
  return {std::max(in, set.getDefaultIn()), std::max(out, set.getDefaultOut())};
}

void changeBus(
    const score::DocumentContext& ctx, const State::Address& address,
    const BusSettings& settings)
{
  auto dev = audioDevice(ctx);
  if(!dev)
    return;
  RedoMacroCommandDispatcher<ChangeRouting> disp{ctx.commandStack};
  showDevice(ctx, *dev, disp);
  if(auto node = addressNode(ctx, address))
  {
    auto next = node->get<Device::AddressSettings>();
    describeBus(next, settings);
    disp.submit(new UpdateBus{ctx, address, node->get<Device::AddressSettings>(), next});
  }
  disp.commit();
}

void renameBus(
    const score::DocumentContext& ctx, const State::Address& address,
    const QString& name)
{
  auto dev = audioDevice(ctx);
  if(!dev || !acceptsNewName(*dev, address, name) || !isFreeInExplorer(ctx, address, name))
    return;
  RedoMacroCommandDispatcher<ChangeRouting> disp{ctx.commandStack};
  showDevice(ctx, *dev, disp);
  if(auto node = addressNode(ctx, address))
  {
    auto next = node->get<Device::AddressSettings>();
    next.name = name;
    disp.submit(new UpdateBus{ctx, address, node->get<Device::AddressSettings>(), next});
  }
  disp.commit();
}

void removeBus(const score::DocumentContext& ctx, const State::Address& address)
{
  auto dev = audioDevice(ctx);
  if(!dev)
    return;
  RedoMacroCommandDispatcher<ChangeRouting> disp{ctx.commandStack};
  showDevice(ctx, *dev, disp);
  if(auto node = addressNode(ctx, address))
    disp.submit(new Explorer::Command::Remove{
        ctx.plugin<Explorer::DeviceDocumentPlugin>(), Device::NodePath{*node}});
  disp.commit();
}

State::Address addBus(const score::DocumentContext& ctx)
{
  auto dev = audioDevice(ctx);
  if(!dev)
    return {};
  auto& plug = ctx.plugin<Explorer::DeviceDocumentPlugin>();

  RedoMacroCommandDispatcher<Explorer::Command::AddAddresses> disp{ctx.commandStack};
  showDevice(ctx, *dev, disp);
  auto root = explorerNode(plug, *dev);
  if(!root)
    return {};

  std::vector<std::string> names;
  for(auto& n : *root)
    names.push_back(n.displayName().toStdString());

  Device::AddressSettings settings;
  settings.name = QString::fromStdString(ossia::net::sanitize_name("bus", names));
  describeBus(settings, {});
  disp.submit(new Explorer::Command::AddAddress{
      plug, Device::NodePath{*root}, InsertMode::AsChild, settings});
  disp.commit();
  return {dev->settings().name, {settings.name}};
}

void showAudioRouting(
    const score::DocumentContext& ctx, const State::Address& bus, RoutingFocus focus)
{
  auto dev = audioDevice(ctx);
  auto view = ctx.document.view();
  auto parent = dev && view ? view->viewDelegate().getWidget() : nullptr;
  if(!parent)
    return;

  auto w = static_cast<RoutingWindow*>(parent->findChild<QWidget*>(
      QStringLiteral("AudioRouting"), Qt::FindDirectChildrenOnly));
  if(!w)
    w = new RoutingWindow{ctx, *dev, parent};
  w->show();
  w->raise();
  w->activateWindow();
  w->select(bus, focus);
}
}
