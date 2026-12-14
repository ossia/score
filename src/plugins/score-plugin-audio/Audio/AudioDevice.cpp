#include "AudioDevice.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DeviceLogging.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioBus.hpp>
#include <Audio/PortGain.hpp>
#include <Audio/RoutingMatrix.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/tools/Bind.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <limits>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataflow::AudioDevice)
namespace Dataflow
{
AudioDevice::AudioDevice(const Device::DeviceSettings& settings)
    : DeviceInterface{settings}
    , m_protocol{new ossia::audio_protocol}
{
  m_protocol->defer_port_changes(true);
  m_dev = std::make_shared<ossia::net::generic_device>(
      std::unique_ptr<ossia::net::protocol_base>(m_protocol), "audio");
  m_capas.canAddNode = true;
  m_capas.canRemoveNode = true;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canRefreshTree = true;
  m_capas.canRefreshValue = false;
  m_capas.hasCallbacks = false;
  m_capas.canListen = true;
  m_capas.canSerialize = true;
  m_capas.buildsOwnTree = true;
  m_capas.nodeKinds = Device::NodeKind::AudioIn | Device::NodeKind::AudioOut;
}

AudioDevice::~AudioDevice() { }

namespace
{
// The audio callback walks the protocol's lists of ports: they change
// between two of its ticks, while the audio goes on.
void betweenTicks(const std::function<void()>& f)
{
  auto& engine
      = score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
  if(engine)
    engine->run_between_ticks(f);
  else
    f();
}

void collectParameters(
    ossia::net::node_base& node, std::vector<ossia::net::parameter_base*>& params)
{
  if(auto p = node.get_parameter())
    params.push_back(p);
  for(auto child : node.children_copy())
    collectParameters(*child, params);
}

//! Whether channels of the sound card, or their masters, are at or under it.
bool holdsCardPort(ossia::net::node_base& node)
{
  std::vector<ossia::net::parameter_base*> params;
  collectParameters(node, params);
  return ossia::any_of(params, [](auto p) {
    return dynamic_cast<ossia::audio_parameter*>(p)
           && !dynamic_cast<ossia::virtual_audio_parameter*>(p);
  });
}
}

// The gain the user gave a port, saved with the document.
static void applyGain(ossia::net::node_base& node, const ossia::extended_attributes& attr)
{
  auto it = attr.find("audio-gain");
  if(it == attr.end())
    return;
  auto p = dynamic_cast<ossia::audio_parameter*>(node.get_parameter());
  if(!p)
    return;
  if(auto g = ossia::any_cast<double>(&it->second))
    p->push_value(float(*g));
}

void AudioDevice::publishPorts(const std::function<void()>& change)
{
  if(!m_protocol)
    return;
  if(m_batching)
  {
    if(change)
      m_batched.push_back(change);
    return;
  }
  // Made here, swapped in there; the previous lists are freed here.
  auto ports = m_protocol->current_ports();
  betweenTicks([&] {
    if(change)
      change();
    m_protocol->swap_ports(ports);
  });
}

void AudioDevice::addNode(const Device::Node& n)
{
  // Published once for the whole subtree: each time waits for a buffer.
  if(m_batching)
  {
    DeviceInterface::addNode(n);
    return;
  }
  {
    m_batching = true;
    auto end = qScopeGuard([this] { m_batching = false; });
    DeviceInterface::addNode(n);
  }
  auto changes = std::move(m_batched);
  m_batched.clear();
  publishPorts([&changes] {
    for(auto& change : changes)
      change();
  });
  portsChanged();
}

void AudioDevice::addAddress(const Device::FullAddressSettings& settings)
{
  using namespace ossia;
  this->m_customAddresses[settings.address.path] = settings;
  if(auto dev = getDevice())
  {
    // Create the node. It is added into the device.
    if(auto node = Device::createNodeFromPath(settings.address.path, *dev))
    {
      publishPorts(setupNode(*node, settings.extendedAttributes));
      // The value saved in the document, e.g. the master volume.
      if(settings.value.valid())
        if(auto p = node->get_parameter())
          p->set_value(settings.value);
      applyGain(*node, settings.extendedAttributes);
    }
  }
  if(!m_batching)
    portsChanged();
}

void AudioDevice::updateAddress(
    const State::Address& currentAddr, const Device::FullAddressSettings& settings)
{
  // The gain may be automated: only what the user changed applies.
  auto savedGain = [](const ossia::extended_attributes& attr) {
    auto it = attr.find("audio-gain");
    auto g = it != attr.end() ? ossia::any_cast<double>(&it->second) : nullptr;
    return g ? *g : 1.;
  };
  const auto saved = m_customAddresses.find(currentAddr.path);
  const bool sameGain
      = saved != m_customAddresses.end()
        && savedGain(saved->second.extendedAttributes)
               == savedGain(settings.extendedAttributes);

  if(settings.address.path != currentAddr.path)
    this->m_customAddresses.erase(currentAddr.path);
  this->m_customAddresses[settings.address.path] = settings;
  if(auto dev = getDevice())
  {
    if(auto node = Device::findNodeFromPath(currentAddr.path, *dev))
    {
      publishPorts(setupNode(*node, settings.extendedAttributes));
      if(!sameGain)
        applyGain(*node, settings.extendedAttributes);

      auto newName = settings.address.path.last();
      if(!latin_compare(newName, node->get_name()))
      {
        renameListening_impl(currentAddr, newName);
        nodeAboutToBeRenamed(node);
        node->set_name(newName.toStdString());
      }
    }
  }
  portsChanged();
}

void AudioDevice::setGain(const State::Address& addr, double gain)
{
  auto& saved = m_customAddresses[addr.path];
  saved.address = addr;
  saved.extendedAttributes["audio-gain"] = gain;
  if(auto dev = getDevice())
  {
    if(auto node = Device::findNodeFromPath(addr.path, *dev))
    {
      auto x = node->get_extended_attributes();
      x["audio-gain"] = gain;
      node->set_extended_attributes(x);
      applyGain(*node, x);
    }
  }
}

score::Command* AudioDevice::valueCommand(
    const State::Address& addr, const ossia::value&, const ossia::value& after) const
{
  auto dev = getDevice();
  if(!dev)
    return nullptr;
  auto node = Device::findNodeFromPath(addr.path, *dev);
  auto p = node ? dynamic_cast<ossia::audio_parameter*>(node->get_parameter()) : nullptr;
  if(!p)
    return nullptr;
  const double before = p->gain();
  const double gain = std::clamp(double(ossia::convert<float>(after)), 0., 1.);
  return new Audio::SetPortGain{addr, before, gain};
}

void AudioDevice::removeNode(const State::Address& currentAddr)
{
  this->m_customAddresses.erase(currentAddr.path);
  // The audio thread holds the ports of the card: only a reconnection takes
  // them away.
  if(auto dev = getDevice())
    if(auto node = Device::findNodeFromPath(currentAddr.path, *dev);
       node && holdsCardPort(*node))
      return;
  DeviceInterface::removeNode(currentAddr);
  portsChanged();
}

void AudioDevice::releaseNode(ossia::net::node_base& node)
{
  if(!m_protocol)
    return;
  // The callback gives a port its buffers until nothing writes to it anymore.
  std::vector<ossia::net::parameter_base*> params;
  collectParameters(node, params);
  for(auto p : params)
  {
    if(auto v = dynamic_cast<ossia::virtual_audio_parameter*>(p))
      m_protocol->unregister_parameter(*v);
  }
  publishPorts();
}

void AudioDevice::disconnect()
{
  setLogging_impl(Device::get_cur_logging(isLogging()));

  // The listening callbacks live in the parameters of the tree destroyed
  // below: remove them while it is alive, and forget the parameters, or the
  // next setListening() (e.g. the explorer restoring its listening on stop)
  // goes through dangling pointers.
  if(m_dev)
    removeListening_impl(m_dev->get_root_node(), State::Address{m_settings.name, {}});
  m_callbacks.clear();

  auto d = std::move(m_dev);
  deviceChanged(d.get(), nullptr);
  m_dev.reset();
  m_protocol = nullptr;
  m_builtFor.reset();
}

bool AudioDevice::reconnect()
{
  auto& engine
      = score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>().audio;

  // The tree depends on the engine and its channels only: when those did not
  // change, e.g. when the device is shown in the explorer while it plays,
  // there is nothing to rebuild, and rebuilding would stop the audio.
  if(m_dev && m_protocol && engine && engine == m_builtFor.lock()
     && engine->effective_inputs == m_builtInputs
     && engine->effective_outputs == m_builtOutputs)
    return true;

  const auto old_dev = m_dev.get();

  struct announce_on_exit
  {
    AudioDevice& self;
    bool rebuilt{};
    ~announce_on_exit()
    {
      // disconnect() already announced old_dev -> nullptr. Not a comparison
      // with old_dev: the new device is routinely allocated at the address of
      // the one disconnect() just freed.
      if(auto new_dev = self.m_dev.get(); rebuilt && new_dev)
      {
        // The new parameters carry no callbacks: listen again to what was
        // listened to. The engine restarts call reconnect() directly, without
        // the restoreListening() of the explorer's own reconnection paths.
        self.restoreListening();
        self.deviceChanged(nullptr, new_dev);
      }
      self.changed();
    }
  } announce{*this};

  // Park the audio thread on the default tick and wait for it to get there:
  // it must not be walking the tree we are about to destroy.
  if(engine)
    engine->set_tick({});

  // The tree is rebuilt: carry the current parameter values over to it.
  std::vector<std::pair<std::string, ossia::value>> values;
  if(old_dev)
  {
    ossia::net::iterate_all_children(
        &old_dev->get_root_node(), [&](ossia::net::parameter_base& p) {
      values.emplace_back(p.get_node().osc_address(), p.value());
    });
  }

  disconnect();
  announce.rebuilt = true;

  try
  {
    m_protocol = new ossia::audio_protocol;
    m_protocol->defer_port_changes(true);
    m_dev = std::make_shared<ossia::net::generic_device>(
        std::unique_ptr<ossia::net::protocol_base>(m_protocol), "audio");
    if(!engine)
      return false;

    if(engine->effective_buffer_size > 0)
      m_protocol->set_max_frames(engine->effective_buffer_size);
    m_protocol->setup_tree(engine->effective_inputs, engine->effective_outputs);
    m_builtFor = engine;
    m_builtInputs = engine->effective_inputs;
    m_builtOutputs = engine->effective_outputs;

    // Recreate the custom addresses that were lost in disconnect()
    for(auto& [k, v] : this->m_customAddresses)
    {
      auto node = Device::findNodeFromPath(k, *m_dev);
      if(node)
      {
        if(auto change = setupNode(*node, v.extendedAttributes))
          change();
      }
      else
      {
        if(k.size() == 2 && (k[0] == "in" || k[0] == "out")
           && ossia::all_of(k[1], [](QChar c) { return c.isDigit(); }))
          continue;

        node = Device::createNodeFromPath(k, *m_dev);
        if(node)
          (void)setupNode(*node, v.extendedAttributes);
      }
      if(!node)
        continue;

      // The value saved in the document, e.g. the master volume, then the
      // gain set since, as in addAddress.
      if(v.value.valid())
        if(auto p = node->get_parameter())
          p->set_value(v.value);
      applyGain(*node, v.extendedAttributes);
    }

    // The output of the metronome and the count-in: the first two outputs
    // until it is routed elsewhere in the explorer
    if(!ossia::net::find_node(m_dev->get_root_node(), Audio::cueBus))
    {
      // Channels the sound card does not have are left out when it plays
      ossia::audio_mapping mapping{0, 1};
      ossia::extended_attributes attr;
      attr["audio-kind"] = std::string("out");
      attr["audio-channels"] = int(mapping.size());
      attr["audio-mapping"] = std::move(mapping);
      if(auto node = Device::createNodeFromPath({"out", "cue"}, *m_dev))
        setupNode(*node, attr);
    }

    for(const auto& [address, value] : values)
      if(auto node = ossia::net::find_node(m_dev->get_root_node(), address))
        if(auto p = node->get_parameter())
          p->set_value(value);

    // Nothing walks the new tree yet: the default tick is running.
    auto ports = m_protocol->current_ports();
    m_protocol->swap_ports(ports);
    setLogging_impl(Device::get_cur_logging(isLogging()));
  }
  catch(std::exception& e)
  {
    qDebug() << "Could not connect: " << e.what();
  }
  catch(...)
  {
    // TODO save the reason of the non-connection.
  }

  return connected();
}

void AudioDevice::recreate(const Device::Node& n)
{
  for(auto& child : n)
  {
    addNode(child);
  }
}

std::function<void()> AudioDevice::setupNode(
    ossia::net::node_base& node, const ossia::extended_attributes& attr)
try
{
  // An existing bus is changed in place: running processes may hold a pointer
  // to it. What the audio callback reads changes between two ticks, in the
  // function returned here; everything else is prepared here.
  if(!Audio::isBus(attr) || holdsCardPort(node))
    return {};
  auto bus = Audio::readBus(attr);
  auto engineMapping = [](ossia::audio_mapping m) {
    for(auto& c : m)
      if(c < 0)
        c = std::numeric_limits<int>::max();
    return m;
  };
  auto inputs = engineMapping(bus.inputs);
  auto outputs = engineMapping(bus.outputs);

  std::function<void()> change;
  auto param = node.get_parameter();
  if(!param)
  {
    auto p = std::make_unique<ossia::virtual_audio_parameter>(bus.channels, node);
    // Not walked by the callback before the next publishPorts.
    p->input_mapping = std::move(inputs);
    p->output_mapping = std::move(outputs);
    node.set_parameter(std::move(p));
  }
  else if(auto virt = dynamic_cast<ossia::virtual_audio_parameter*>(param))
  {
    struct Next
    {
      ossia::virtual_audio_parameter::channels buffers;
      ossia::audio_mapping inputs, outputs;
    };
    auto next = std::make_shared<Next>(
        Next{virt->make_channels(bus.channels), std::move(inputs), std::move(outputs)});
    change = [virt, next] {
      virt->swap_channels(next->buffers);
      std::swap(virt->input_mapping, next->inputs);
      std::swap(virt->output_mapping, next->outputs);
    };
  }

  // A refresh of the explorer reads the bus back from here.
  auto x = node.get_extended_attributes();
  x.erase("audio-mapping");
  x.erase("audio-out-mapping");
  for(auto& e : attr)
  {
    x[e.first] = e.second;
  }
  node.set_extended_attributes(x);
  return change;
}
catch(...)
{
  return {};
}

Device::Node AudioDevice::refresh()
{
  return simple_refresh();
}

QString AudioProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Audio");
}

QString AudioProtocolFactory::category() const noexcept
{
  return StandardCategories::audio;
}

QUrl AudioProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/audio-device.html");
}

Device::DeviceEnumerators
AudioProtocolFactory::getEnumerators(const score::DocumentContext& ctx) const
{
  return {};
}

Device::DeviceInterface* AudioProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  auto doc = ctx.findPlugin<Explorer::DeviceDocumentPlugin>();
  if(doc)
  {
    auto cur = doc->list().audioDevice();
    if(cur)
    {
      // Showing the device in the explorer hands its own settings back: that
      // must not reconnect it, which would stop the audio while it plays.
      if(!(cur->settings() == settings))
        cur->updateSettings(settings);
      return cur;
    }
    else
    {
      auto dev = new Dataflow::AudioDevice(settings);
      doc->list().setAudioDevice(dev);
      return dev;
    }
  }
  else
    return new Dataflow::AudioDevice(settings);
}

const Device::DeviceSettings& AudioProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "audio";
    return s;
  }();
  return settings;
}

class AudioAddressDialog final : public Device::AddressDialog
{
public:
  AudioAddressDialog(
      Dataflow::AudioDevice& dev, const score::DocumentContext& ctx, QWidget* parent)
      : Device::AddressDialog{parent}
      , m_device{dev}
      , m_layout{this}
      , m_nameEdit{this}
      , m_channels{this}
      , m_help{new QLabel{this}}
      , m_nameTaken{new QLabel{tr("Another port has this name."), this}}
      , m_inputs{new Audio::RoutingMatrix{Audio::RoutingMatrix::Direction::FromCard, this}}
      , m_outputs{new Audio::RoutingMatrix{Audio::RoutingMatrix::Direction::ToCard, this}}
      , m_buttons{
            QDialogButtonBox::StandardButton::Ok
                | QDialogButtonBox::StandardButton::Cancel,
            this}
  {
    this->setMinimumWidth(500);
    m_layout.addRow(tr("Name"), &m_nameEdit);
    m_layout.addRow(m_nameTaken);
    m_nameTaken->hide();
    m_layout.addRow(tr("Channels"), &m_channels);
    m_help->setWordWrap(true);
    m_help->setText(
        tr("A bus sums what the processes set to output to it send, for the "
           "processes set to read it. It can also take channels of the sound card, "
           "and send to others. With both, it monitors the inputs it takes while the "
           "score plays.\n")
        + Audio::RoutingMatrix::help());
    m_layout.addRow(m_help);
    for(auto [m, title] :
        {std::pair{m_inputs, tr("From the sound card")},
         std::pair{m_outputs, tr("To the sound card")}})
    {
      m->setMinimumHeight(120);
      m_layout.addRow(new QLabel{title, this});
      m_layout.addRow(m);
    }
    m_layout.addWidget(&m_buttons);

    connect(&m_buttons, &QDialogButtonBox::accepted, this, &AudioAddressDialog::accept);
    connect(&m_buttons, &QDialogButtonBox::rejected, this, &AudioAddressDialog::reject);

    m_channels.setRange(1, 127);
    m_channels.setValue(2);

    auto& set = score::AppContext().settings<Audio::Settings::Model>();
    // The channels the device has, not only the counts saved in the settings:
    // with "Default device" they are those of the system's default device. An
    // engine without outputs does not hide those a document is prepared for.
    auto& audio = score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto [inputs, outputs] = audio.channels();
    m_inputs->setCardChannels(std::max(inputs, set.getDefaultIn()));
    m_outputs->setCardChannels(std::max(outputs, set.getDefaultOut()));

    con(m_channels, SignalUtils::QSpinBox_valueChanged_int(), this,
        [this] { updatePorts(); });
    con(m_nameEdit, &QLineEdit::textChanged, this, [this] {
      updatePorts();
      const bool taken = nameTaken();
      m_nameTaken->setVisible(taken);
      m_buttons.button(QDialogButtonBox::Ok)->setDisabled(taken);
    });

    updatePorts();
  }

  AudioAddressDialog(
      const Device::AddressSettings& addr, Dataflow::AudioDevice& dev,
      const score::DocumentContext& ctx, QWidget* parent)
      : AudioAddressDialog{dev, ctx, parent}
  {
    m_original = addr;
    m_nameEdit.setText(addr.name);
    const auto bus = Audio::readBus(addr.extendedAttributes);
    m_channels.setValue(bus.channels);
    m_routes[0] = bus.inputs;
    m_routes[1] = bus.outputs;
    showRoutes();
  }

  bool nameTaken() const
  {
    auto n = m_nameEdit.text().trimmed();
    while(n.startsWith('/'))
      n.remove(0, 1);
    if(n.isEmpty() || n == m_original.name)
      return false;
    // The channels of the card are under these, even with no card opened yet.
    if(n == "in" || n == "out")
      return true;
    auto dev = m_device.getDevice();
    return dev && dev->get_root_node().find_child(n.toStdString());
  }

  QString portName() const
  {
    auto n = m_nameEdit.text().trimmed();
    return n.isEmpty() ? tr("Bus") : n;
  }

  void updatePorts()
  {
    // The routes of the channels past the count are kept: typing 12 over 8
    // goes through 1.
    std::size_t i = 0;
    for(auto m : {m_inputs, m_outputs})
    {
      auto& routes = m_routes[i++];
      if(m->ports().empty())
        continue;
      const auto& shown = m->ports().front().mapping;
      if(routes.size() < shown.size())
        routes.resize(shown.size(), Audio::unrouted);
      std::copy(shown.begin(), shown.end(), routes.begin());
    }
    showRoutes();
  }

  void showRoutes()
  {
    std::size_t i = 0;
    for(auto m : {m_inputs, m_outputs})
    {
      auto mapping = m_routes[i++];
      mapping.resize(m_channels.value(), Audio::unrouted);
      m->setPorts({{portName(), std::move(mapping)}});
    }
  }

  Device::AddressSettings getSettings() const override
  {
    Device::AddressSettings addr = m_original;
    addr.name = m_nameEdit.text();
    // The value of a port is its gain, which the explorer edits.
    if(!addr.ioType)
      addr.ioType = ossia::access_mode::BI;
    if(!addr.value.valid())
    {
      addr.value = 1.f;
      addr.domain = ossia::make_domain(0.f, 1.f);
    }
    Audio::BusSettings bus;
    bus.channels = m_channels.value();
    if(!m_inputs->ports().empty())
      bus.inputs = m_inputs->ports().front().mapping;
    if(!m_outputs->ports().empty())
      bus.outputs = m_outputs->ports().front().mapping;
    Audio::writeBus(addr.extendedAttributes, bus);
    return addr;
  }

  AudioDevice& m_device;

  QFormLayout m_layout;
  State::AddressFragmentLineEdit m_nameEdit;
  QSpinBox m_channels;
  QLabel* m_help{};
  QLabel* m_nameTaken{};
  Audio::RoutingMatrix* m_inputs{};
  Audio::RoutingMatrix* m_outputs{};
  //! From the card, then to it.
  std::array<ossia::int_vector, 2> m_routes;
  QDialogButtonBox m_buttons;
  Device::AddressSettings m_original;
};

Device::AddressDialog* AudioProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
    QWidget* parent)
{
  return new AudioAddressDialog{
      (AudioDevice&)safe_cast<const AudioDevice&>(dev), ctx, parent};
}

Device::AddressDialog* AudioProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& set, const Device::DeviceInterface& dev,
    const score::DocumentContext& ctx, QWidget* parent)
{
  return new AudioAddressDialog{
      set, (AudioDevice&)safe_cast<const AudioDevice&>(dev), ctx, parent};
}

Device::ProtocolSettingsWidget* AudioProtocolFactory::makeSettingsWidget()
{
  return new AudioSettingsWidget;
}

QVariant
AudioProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return {};
}

void AudioProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
}

bool AudioProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  return true;
}

AudioSettingsWidget::AudioSettingsWidget(QWidget* parent)
    : ProtocolSettingsWidget(parent)
{
  m_deviceNameEdit = new State::AddressFragmentLineEdit{this};
  m_deviceNameEdit->setEnabled(false);
  checkForChanges(m_deviceNameEdit);

  auto layout = new QFormLayout;
  layout->addRow(tr("Name"), m_deviceNameEdit);

  setLayout(layout);

  setDefaults();
}

void AudioSettingsWidget::setDefaults()
{
  m_deviceNameEdit->setText("audio");
}

Device::DeviceSettings AudioSettingsWidget::getSettings() const
{
  Device::DeviceSettings s;
  s.name = m_deviceNameEdit->text();
  s.protocol = AudioProtocolFactory::static_concreteKey();
  return s;
}

void AudioSettingsWidget::setSettings(const Device::DeviceSettings& settings)
{
  m_deviceNameEdit->setText(settings.name);
}
}
