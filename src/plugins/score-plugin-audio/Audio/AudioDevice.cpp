#include "AudioDevice.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DeviceLogging.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioBus.hpp>
#include <Audio/AudioRouting.hpp>
#include <Audio/RoutingMatrix.hpp>

#include <score/tools/Bind.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/name_validation.hpp>
#include <ossia/network/common/node_visitor.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <functional>

#include <QDialogButtonBox>
#include <QFormLayout>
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
  m_capas.canListen = false;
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

std::vector<ossia::net::parameter_base*> parametersUnder(ossia::net::node_base& node)
{
  std::vector<ossia::net::parameter_base*> params;
  ossia::net::visit_parameters(
      node, [&](auto&, ossia::net::parameter_base& p) { params.push_back(&p); });
  return params;
}

//! The addresses of the channels of the sound card and of their masters, which
//! are there or not depending on the card that is open.
bool isCardAddress(const QStringList& path)
{
  if(path.empty() || path.size() > 2 || (path[0] != "in" && path[0] != "out"))
    return false;
  return path.size() == 1 || path[1] == "main"
         || (!path[1].isEmpty()
             && ossia::all_of(path[1], [](QChar c) { return c.isDigit(); }));
}

//! Whether channels of the sound card, or their masters, are at or under it.
bool holdsCardPort(ossia::net::node_base& node)
{
  return ossia::any_of(parametersUnder(node), [](auto p) {
    return dynamic_cast<ossia::audio_parameter*>(p)
           && !dynamic_cast<ossia::virtual_audio_parameter*>(p);
  });
}
}

// The gain the user gave a port, saved with the document.
static std::optional<double> savedGain(const ossia::extended_attributes& attr)
{
  return ossia::get_optional_attribute<double>(attr, "audio-gain");
}

static void saveGain(ossia::net::node_base& node, double gain)
{
  auto x = node.get_extended_attributes();
  x["audio-gain"] = gain;
  node.set_extended_attributes(x);
}

static void applyGain(ossia::net::node_base& node, const ossia::extended_attributes& attr)
{
  auto p = dynamic_cast<ossia::audio_parameter*>(node.get_parameter());
  if(const auto g = savedGain(attr); g && p)
  {
    p->push_value(float(*g));
    // A refresh of the explorer reads it back from here.
    saveGain(node, *g);
  }
}

//! Documents of earlier versions only have the gain as the value of the port.
static bool completeGain(Device::FullAddressSettings& s)
{
  if(!s.value.valid() || savedGain(s.extendedAttributes))
    return false;
  s.extendedAttributes["audio-gain"]
      = std::clamp(ossia::convert<double>(s.value), 0., 1.);
  return true;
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
  batch([&] { DeviceInterface::addNode(n); });
}

void AudioDevice::addNodes(const Device::Node& parent)
{
  if(!parent.hasChildren())
    return;
  batch([&] { DeviceInterface::addNodes(parent); });
}

void AudioDevice::batch(const std::function<void()>& f)
{
  // Published once for all the nodes: each time waits for a buffer.
  if(m_batching)
  {
    f();
    return;
  }
  {
    m_batching = true;
    auto end = qScopeGuard([this] { m_batching = false; });
    f();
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
  auto saved = settings;
  const bool completed = completeGain(saved);
  this->m_customAddresses[settings.address.path] = saved;
  if(auto dev = getDevice())
  {
    // Create the node. It is added into the device.
    if(auto node = Device::createNodeFromPath(settings.address.path, *dev))
    {
      publishPorts(setupNode(*node, saved.extendedAttributes));
      applyGain(*node, saved.extendedAttributes);
      completeSettings(settings.address, *node);
    }
  }
  if(completed)
  {
    Device::AddressSettings shown;
    static_cast<Device::AddressSettingsCommon&>(shown)
        = m_customAddresses[settings.address.path];
    shown.name = settings.address.path.back();
    pathUpdated(settings.address, shown);
  }
  if(!m_batching)
    portsChanged();
}

// Documents of earlier versions do not say what the gain of a port is, nor
// that it can be edited. The value of the node is not enough: it follows
// automations, which the document does not keep.
void AudioDevice::completeSettings(
    const State::Address& addr, ossia::net::node_base& node)
{
  auto& saved = m_customAddresses[addr.path];
  auto p = dynamic_cast<ossia::audio_parameter*>(node.get_parameter());
  if(!p || (saved.ioType && saved.value.valid() && savedGain(saved.extendedAttributes)))
    return;
  if(!savedGain(saved.extendedAttributes))
    saveGain(node, p->gain());
  auto settings = getNodeWithoutChildren(addr).get<Device::AddressSettings>();
  static_cast<Device::AddressSettingsCommon&>(saved) = settings;
  pathUpdated(addr, settings);
}

void AudioDevice::updateAddress(
    const State::Address& currentAddr, const Device::FullAddressSettings& settings)
{
  // The gain may be automated: only what the user changed applies.
  const auto saved = m_customAddresses.find(currentAddr.path);
  const bool sameGain = saved != m_customAddresses.end()
                        && savedGain(saved->second.extendedAttributes).value_or(1.)
                               == savedGain(settings.extendedAttributes).value_or(1.);

  if(settings.address.path != currentAddr.path)
  {
    // What is under it moves with it.
    std::vector<std::pair<State::Address, Reported>> reported;
    ossia::erase_if(m_reported, [&](const auto& r) {
      if(!Device::is_parent(currentAddr, r.first))
        return false;
      reported.push_back(r);
      return true;
    });
    for(auto& [addr, r] : reported)
    {
      addr.path[currentAddr.path.size() - 1] = settings.address.path.back();
      m_reported[addr] = r;
    }

    std::vector<Device::FullAddressSettings> moved;
    for(auto it = m_customAddresses.begin(); it != m_customAddresses.end();)
    {
      if(!Device::is_parent(currentAddr, it->second.address))
      {
        ++it;
        continue;
      }
      moved.push_back(std::move(it->second));
      it = m_customAddresses.erase(it);
    }
    for(auto& s : moved)
    {
      s.address.path[currentAddr.path.size() - 1] = settings.address.path.back();
      const auto path = s.address.path;
      m_customAddresses[path] = std::move(s);
    }
    renameListening_impl(currentAddr, settings.address.path.back());
  }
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
        nodeAboutToBeRenamed(node);
        node->set_name(newName.toStdString());
      }
    }
  }
  portsChanged();
}

void AudioDevice::setGain(const State::Address& addr, double gain)
{
  auto dev = getDevice();
  auto node = dev ? Device::findNodeFromPath(addr.path, *dev) : nullptr;
  auto [it, added] = m_customAddresses.try_emplace(addr.path);
  auto& saved = it->second;
  // What the device made itself is made again from here: with all it is, not
  // only its gain.
  if(added && node)
    saved.extendedAttributes = node->get_extended_attributes();
  saved.address = addr;
  saved.extendedAttributes["audio-gain"] = gain;
  if(node)
    applyGain(*node, saved.extendedAttributes);
}

void AudioDevice::sendMessage(const State::Address& addr, const ossia::value& v)
{
  DeviceInterface::sendMessage(addr, v);
  // The port may not take the value as it is, e.g. above 0 dB.
  if(auto p = portAt(addr))
  {
    const auto gain = float(p->gain());
    if(auto it = m_reported.find(addr); it != m_reported.end())
      it->second.gain = gain;
    valueUpdated(addr, gain);
  }
}

ossia::audio_parameter* AudioDevice::portAt(const State::Address& addr) const
{
  auto dev = getDevice();
  auto node = dev ? Device::findNodeFromPath(addr.path, *dev) : nullptr;
  return node ? dynamic_cast<ossia::audio_parameter*>(node->get_parameter()) : nullptr;
}

bool AudioDevice::listen_impl(const State::Address& addr, bool b, bool report)
{
  if(!b)
    return m_reported.erase(addr) > 0;
  auto p = portAt(addr);
  if(!p)
    return false;
  const auto gain = float(p->gain());
  m_reported[addr] = {p, gain};
  if(report)
    valueUpdated(addr, gain);
  return true;
}

std::vector<State::Address> AudioDevice::listening() const
{
  auto res = DeviceInterface::listening();
  res.reserve(res.size() + m_reported.size());
  for(const auto& [addr, reported] : m_reported)
    res.push_back(addr);
  return res;
}

void AudioDevice::reportGains()
{
  for(auto& [addr, reported] : m_reported)
  {
    if(const auto gain = float(reported.port->gain()); gain != reported.gain)
    {
      reported.gain = gain;
      valueUpdated(addr, gain);
    }
  }
}

bool AudioDevice::acceptsBusName(
    const QString& name, const QStringList& parentPath, const QString& current) const
{
  const auto n = name.trimmed();
  const auto utf8 = n.toStdString();
  if(n.isEmpty() || ossia::net::sanitize_name(utf8) != utf8)
    return false;
  if(!current.isEmpty() && n == current)
    return true;
  if(isCardAddress(parentPath + QStringList{n}))
    return false;
  auto dev = getDevice();
  if(!dev)
    return true;
  auto parent = parentPath.isEmpty() ? &dev->get_root_node()
                                     : Device::findNodeFromPath(parentPath, *dev);
  return !parent || !parent->find_child(utf8);
}

bool AudioDevice::canRemoveNode(const State::Address& addr) const
{
  // With no card open, its ports are not in the device: the document has them.
  if(isCardAddress(addr.path) && !portAt(addr))
    return false;
  auto dev = getDevice();
  auto node = dev ? Device::findNodeFromPath(addr.path, *dev) : nullptr;
  return !node || !holdsCardPort(*node);
}

void AudioDevice::removeNode(const State::Address& currentAddr)
{
  // The audio thread holds the ports of the card: only a reconnection takes
  // them away.
  if(!canRemoveNode(currentAddr))
    return;
  ossia::erase_if(m_customAddresses, [&](const auto& saved) {
    return Device::is_parent(currentAddr, saved.second.address);
  });
  ossia::erase_if(m_reported, [&](const auto& r) {
    return Device::is_parent(currentAddr, r.first);
  });
  DeviceInterface::removeNode(currentAddr);
  portsChanged();
}

void AudioDevice::releaseNode(ossia::net::node_base& node)
{
  if(!m_protocol)
    return;
  // The callback gives a port its buffers until nothing writes to it anymore.
  for(auto p : parametersUnder(node))
    if(auto v = dynamic_cast<ossia::virtual_audio_parameter*>(p))
      m_protocol->unregister_parameter(*v);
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
  m_reported.clear();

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
        if(isCardAddress(k) && !Audio::isBus(v.extendedAttributes))
          continue;

        node = Device::createNodeFromPath(k, *m_dev);
        if(node)
          (void)setupNode(*node, v.extendedAttributes);
      }
      if(!node)
        continue;

      applyGain(*node, v.extendedAttributes);
    }

    // The output of the metronome and the count-in: the first two outputs
    // until it is routed elsewhere in the explorer
    const State::Address cue{m_settings.name, {"out", "cue"}};
    if(!portAt(cue))
    {
      auto& saved = m_customAddresses[cue.path];
      saved.address = cue;
      // Channels the sound card does not have are left out when it plays
      Audio::writeBus(saved.extendedAttributes, {.channels = 2, .outputs = {0, 1}});
      auto node = Device::findNodeFromPath(cue.path, *m_dev);
      if(!node)
        node = Device::createNodeFromPath(cue.path, *m_dev);
      if(node)
      {
        (void)setupNode(*node, saved.extendedAttributes);
        applyGain(*node, saved.extendedAttributes);
      }
    }

    // The explorer shows the gain as the value of the port, which may follow
    // an automation: what the document holds is always told apart.
    ossia::net::iterate_all_children(
        &m_dev->get_root_node(), [](ossia::net::parameter_base& p) {
      if(auto audio = dynamic_cast<ossia::audio_parameter*>(&p);
         audio && !savedGain(p.get_node().get_extended_attributes()))
        saveGain(p.get_node(), audio->gain());
    });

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
  addNodes(n);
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
  std::function<void()> change;
  auto param = node.get_parameter();
  if(!param)
  {
    auto p = std::make_unique<ossia::virtual_audio_parameter>(bus.channels, node);
    // Not walked by the callback before the next publishPorts.
    p->input_mapping = std::move(bus.inputs);
    p->output_mapping = std::move(bus.outputs);
    node.set_parameter(std::move(p));
  }
  else if(auto virt = dynamic_cast<ossia::virtual_audio_parameter*>(param))
  {
    struct Next
    {
      ossia::virtual_audio_parameter::channels buffers;
      ossia::audio_mapping inputs, outputs;
    };
    auto next = std::make_shared<Next>(Next{
        virt->make_channels(bus.channels), std::move(bus.inputs),
        std::move(bus.outputs)});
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
      const Device::AddressSettings& addr, bool adding, const Dataflow::AudioDevice& dev,
      QWidget* parent)
      : Device::AddressDialog{parent}
      , m_device{dev}
      , m_layout{this}
      , m_nameEdit{this}
      , m_channels{this}
      , m_routing{new Audio::RoutingMatrix{Audio::RoutingMatrix::Edition::Routes, this}}
      , m_buttons{
            QDialogButtonBox::StandardButton::Ok
                | QDialogButtonBox::StandardButton::Cancel,
            this}
      , m_original{addr}
      , m_adding{adding}
  {
    setWindowTitle(adding ? tr("Add bus") : tr("Edit bus"));
    m_layout.addRow(tr("Name"), &m_nameEdit);
    m_layout.addRow(tr("Channels"), &m_channels);
    m_layout.addRow(m_routing);
    m_layout.addWidget(&m_buttons);

    connect(&m_buttons, &QDialogButtonBox::accepted, this, [this] {
      m_channels.interpretText();
      accept();
    });
    connect(&m_buttons, &QDialogButtonBox::rejected, this, &AudioAddressDialog::reject);

    m_channels.setRange(1, Audio::max_bus_channels);
    // Typing 12 over 8 does not go through 1, which would drop the routes.
    m_channels.setKeyboardTracking(false);

    // A channel of the card has a name and a gain only.
    const bool bus = adding || Audio::isBus(addr.extendedAttributes);
    m_channels.setEnabled(bus);
    m_routing->setVisible(bus);

    const auto settings = Audio::readBus(addr.extendedAttributes);
    const auto [in, out] = Audio::routableChannels();
    const auto [openIn, openOut] = Audio::openChannels();
    m_nameEdit.setText(addr.name);
    m_channels.setValue(settings.channels);
    m_routing->setCardChannels(in, out);
    m_routing->setOpenChannels(openIn, openOut);
    m_routing->setBuses({{addr.name, settings}});

    con(m_channels, SignalUtils::QSpinBox_valueChanged_int(), this, [this](int n) {
      auto s = routes();
      s.setChannels(n);
      m_routing->setBuses({{m_nameEdit.text(), s}});
    });
    con(m_nameEdit, &QLineEdit::textChanged, this, [this] { updateName(); });
    updateName();
  }

  const Audio::BusSettings& routes() const { return m_routing->buses().front().settings; }

  void updateName()
  {
    const auto name = m_nameEdit.text().trimmed();
    const bool ok = (!name.isEmpty() && name == m_original.name && !m_adding)
                    || m_device.acceptsBusName(
                        name, m_parentPath, m_adding ? QString{} : m_original.name);
    score::setInputValidity(
        m_nameEdit, ok ? score::InputValidity::Valid : score::InputValidity::Invalid);
    m_buttons.button(QDialogButtonBox::Ok)->setEnabled(ok);
    m_routing->setBuses({{name, routes()}});
  }

  void setAddress(const State::Address& address) override
  {
    m_parentPath = address.path;
    if(!m_parentPath.isEmpty())
      m_parentPath.removeLast();
    updateName();
  }

  void setParentAddress(const State::Address& address) override
  {
    m_parentPath = address.path;
    updateName();
  }

  Device::AddressSettings getSettings() const override
  {
    Device::AddressSettings addr = m_original;
    addr.name = m_nameEdit.text().trimmed();
    if(!m_routing->isHidden())
      Audio::describeBus(addr, routes());
    return addr;
  }

private:
  const AudioDevice& m_device;

  QFormLayout m_layout;
  State::AddressFragmentLineEdit m_nameEdit;
  QSpinBox m_channels;
  Audio::RoutingMatrix* m_routing{};
  QDialogButtonBox m_buttons;
  Device::AddressSettings m_original;
  QStringList m_parentPath;
  bool m_adding{};
};

Device::AddressDialog* AudioProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
    QWidget* parent)
{
  Device::AddressSettings proposed;
  proposed.name = QStringLiteral("bus");
  return new AudioAddressDialog{
      proposed, true, safe_cast<const AudioDevice&>(dev), parent};
}

Device::AddressDialog* AudioProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& set, const Device::DeviceInterface& dev,
    const score::DocumentContext& ctx, QWidget* parent)
{
  return new AudioAddressDialog{set, false, safe_cast<const AudioDevice&>(dev), parent};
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
