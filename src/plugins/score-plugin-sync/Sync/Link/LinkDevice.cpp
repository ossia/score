#include "LinkDevice.hpp"

#include <Audio/BridgeStatus.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_parameter.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/audio/audio_bridge.hpp>
#include <ossia/audio/bridged_audio_parameter.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/sync/link_endpoint.hpp>

#include <Audio/AudioTick.hpp>
#include <Audio/EngineFormat.hpp>

#include <score/application/ApplicationContext.hpp>

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QTimerEvent>

#include <array>
#include <atomic>
#include <span>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Sync::Link::LinkDevice)

namespace Sync::Link
{
QString ProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Ableton Link");
}

QString ProtocolFactory::category() const noexcept
{
  return StandardCategories::util;
}

::Device::DeviceInterface* ProtocolFactory::makeDevice(
    const ::Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin&,
    const score::DocumentContext&)
{
  return new LinkDevice{settings};
}

::Device::ProtocolSettingsWidget* ProtocolFactory::makeSettingsWidget()
{
  return new SettingsWidget;
}

::Device::AddressDialog* ProtocolFactory::makeAddAddressDialog(
    const ::Device::DeviceInterface&, const score::DocumentContext&, QWidget*)
{
  return nullptr;
}

::Device::AddressDialog* ProtocolFactory::makeEditAddressDialog(
    const ::Device::AddressSettings&, const ::Device::DeviceInterface&,
    const score::DocumentContext&, QWidget*)
{
  return nullptr;
}

const ::Device::DeviceSettings& ProtocolFactory::defaultSettings() const noexcept
{
  static const ::Device::DeviceSettings settings = [&] {
    ::Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "link";
    s.deviceSpecificSettings = QVariant::fromValue(Settings{});
    s.sync = {{QStringLiteral("link"), true, false, {}}};
    return s;
  }();
  return settings;
}

void ProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<Settings>(data, visitor);
}

QVariant ProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<Settings>(visitor);
}

bool ProtocolFactory::checkCompatibility(
    const ::Device::DeviceSettings&, const ::Device::DeviceSettings&) const noexcept
{
  return false;
}

struct link_receive
{
  std::string id;
  std::unique_ptr<ossia::sync::link_audio_receiver> rx;
  ossia::bridged_audio_input_parameter* param{};
  ossia::net::node_base* node{};
};

class link_protocol final : public ossia::net::protocol_base
{
public:
  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override
  {
    return false;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }
  struct send
  {
    std::unique_ptr<ossia::sync::link_audio_sender> tx;
    ossia::bridged_audio_output_parameter* param{};
    std::vector<float> left, right;
  };

  static constexpr int max_receives = 64;
  std::array<std::atomic<link_receive*>, max_receives> receives{};
  std::vector<std::unique_ptr<send>> sends;
  double quantum{4.};
  //! Seconds from a tick to when its audio is heard
  double latency{};
  std::atomic<int64_t> ticks{};

  void pre_tick(std::size_t frames) override
  {
    const double rate = Audio::execution_sample_rate.load(std::memory_order_relaxed);
    for(auto& slot : receives)
      if(auto r = slot.load(std::memory_order_acquire))
      {
        r->param->bridge().set_reader_rate(rate);
        r->param->pre_tick(int(frames));
      }
  }

  void post_tick(std::size_t frames) override
  {
    const double rate = Audio::execution_sample_rate.load(std::memory_order_relaxed);
    for(auto& s : sends)
    {
      auto& bridge = s->param->bridge();
      bridge.set_writer_rate(rate);
      bridge.set_reader_rate(rate);
      s->param->post_tick(int(frames));
      const int n = std::min<int>(int(frames), int(s->left.size()));
      float* ptrs[2]{s->left.data(), s->right.data()};
      bridge.read(std::span<float* const>(ptrs, 2), n);
      s->tx->send(std::span<float* const>(ptrs, 2), n, rate, quantum, latency);
    }
    ticks.fetch_add(1, std::memory_order_release);
  }
};

struct LinkDevice::Nodes
{
  ossia::net::parameter_base* tempo{};
  ossia::net::parameter_base* playing{};
  ossia::net::parameter_base* quantum{};
  ossia::net::parameter_base* beat{};
  ossia::net::parameter_base* phase{};
  ossia::net::parameter_base* peers{};
};

LinkDevice::LinkDevice(const ::Device::DeviceSettings& settings)
    : OwningDeviceInterface{settings}
{
  m_capas.canRefreshTree = true;
  m_capas.canAddNode = false;
  m_capas.canRemoveNode = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canSerialize = false;
}

LinkDevice::~LinkDevice()
{
  disconnect();
}

Settings LinkDevice::linkSettings() const
{
  return settings().deviceSpecificSettings.value<Settings>();
}

bool LinkDevice::reconnect()
{
  disconnect();
  const auto set = linkSettings();
  m_session = ossia::sync::link_session::instance();
  m_session->set_start_stop_sync(set.startStopSync);

  auto proto = std::make_unique<link_protocol>();
  m_protocol = proto.get();
  m_protocol->quantum = set.quantum;
  m_protocol->latency = set.latencyMs / 1000.;
  auto dev = std::make_unique<ossia::net::generic_device>(
      std::move(proto), settings().name.toStdString());
  auto& root = dev->get_root_node();
  auto make = [&](const char* name, ossia::val_type t, ossia::access_mode a) {
    auto p = ossia::net::find_or_create_node(root, name).create_parameter(t);
    p->set_access(a);
    return p;
  };
  m_nodes = std::make_unique<Nodes>();
  m_nodes->tempo = make("tempo", ossia::val_type::FLOAT, ossia::access_mode::BI);
  m_nodes->playing = make("playing", ossia::val_type::BOOL, ossia::access_mode::BI);
  m_nodes->quantum = make("quantum", ossia::val_type::FLOAT, ossia::access_mode::GET);
  m_nodes->beat = make("beat", ossia::val_type::FLOAT, ossia::access_mode::GET);
  m_nodes->phase = make("phase", ossia::val_type::FLOAT, ossia::access_mode::GET);
  m_nodes->peers = make("peers", ossia::val_type::INT, ossia::access_mode::GET);
  m_nodes->quantum->set_value(float(set.quantum));

  m_nodes->tempo->add_callback([s = m_session](const ossia::value& v) {
    const double bpm = ossia::convert<float>(v);
    if(bpm >= 20. && bpm <= 999. && std::abs(bpm - s->tempo()) > 0.001)
      s->set_tempo(bpm);
  });
  m_nodes->playing->add_callback([s = m_session](const ossia::value& v) {
    const bool b = ossia::convert<bool>(v);
    if(b != s->playing())
      s->set_playing(b);
  });

  m_session->enable_audio(set.audio);
  if(set.audio)
  {
    const auto fmt = Audio::engineFormat(score::AppContext());
    for(int i = 1; i <= std::clamp(set.sends, 0, 16); i++)
    {
      auto& node = ossia::net::find_or_create_node(root, "audio/send/" + std::to_string(i));
      auto bridge = std::make_shared<ossia::audio_bridge>();
      bridge->prepare(
          2, fmt.rate, fmt.rate, fmt.max_block, fmt.max_block,
          {.mode = ossia::audio_bridge_mode::back_pressure, .max_latency_ms = 100.});
      auto param = std::make_unique<ossia::bridged_audio_output_parameter>(
          node, bridge, fmt.max_block);
      Audio::addBridgeStatus(node, bridge);
      auto s = std::make_unique<link_protocol::send>();
      s->param = param.get();
      s->left.resize(fmt.max_block);
      s->right.resize(fmt.max_block);
      s->tx = std::make_unique<ossia::sync::link_audio_sender>(
          m_session, settings().name.toStdString() + " " + std::to_string(i), 2,
          fmt.max_block);
      node.set_parameter(std::move(param));
      m_protocol->sends.push_back(std::move(s));
    }
  }

  m_dev = std::move(dev);
  deviceChanged(nullptr, m_dev.get());
  enableCallbacks();
  if(set.audio)
    updateChannels();
  m_timer.start(50, this);
  return connected();
}

void LinkDevice::disconnect()
{
  m_timer.stop();
  if(m_protocol)
    for(auto& slot : m_protocol->receives)
      slot.store(nullptr);
  m_received.clear();
  m_protocol = nullptr;
  OwningDeviceInterface::disconnect();
  m_nodes.reset();
  m_session.reset();
}

void LinkDevice::updateChannels()
{
  if(!m_protocol || !m_dev)
    return;
  auto& root = m_dev->get_root_node();
  const auto channels = m_session->channels();
  const auto fmt = Audio::engineFormat(score::AppContext());

  for(auto it = m_received.begin(); it != m_received.end();)
  {
    auto& r = **it;
    const bool alive = ossia::any_of(
        channels, [&](const ossia::sync::link_channel& c) { return c.id == r.id; });
    if(alive)
    {
      ++it;
      continue;
    }
    for(auto& slot : m_protocol->receives)
      if(slot.load() == &r)
        slot.store(nullptr);
    if(auto parent = r.node->get_parent())
      parent->remove_child(*r.node);
    m_releasing.push_back({std::move(*it), m_protocol->ticks.load(), ossia::sync::host_now_ns()});
    it = m_received.erase(it);
  }

  for(const auto& c : channels)
  {
    if(ossia::any_of(m_received, [&](const auto& r) { return r->id == c.id; }))
      continue;
    auto r = std::make_unique<link_receive>();
    r->id = c.id;
    const auto set = linkSettings();
    r->rx = std::make_unique<ossia::sync::link_audio_receiver>(
        m_session, c.id, fmt.rate, fmt.max_block, set.beatDelayMs, set.quantum);
    if(!r->rx->bridge())
      continue;
    auto& node = ossia::net::find_or_create_node(
        root, "audio/recv/" + c.peer + "/" + c.name);
    auto param = std::make_unique<ossia::bridged_audio_input_parameter>(
        node, r->rx->bridge(), fmt.max_block);
    r->param = param.get();
    r->node = &node;
    node.set_parameter(std::move(param));
    Audio::addBridgeStatus(node, r->rx->bridge());
    for(auto& slot : m_protocol->receives)
    {
      link_receive* expected{};
      if(slot.compare_exchange_strong(expected, r.get()))
        break;
    }
    m_received.push_back(std::move(r));
  }
}

void LinkDevice::timerEvent(QTimerEvent*)
{
  if(!m_nodes || !m_session)
    return;
  if(linkSettings().audio && m_session->take_channels_changed())
    updateChannels();
  if(m_protocol)
  {
    const auto ticks = m_protocol->ticks.load();
    const auto now = ossia::sync::host_now_ns();
    std::erase_if(m_releasing, [&](const Releasing& r) {
      return ticks >= r.ticks + 2 || (ticks == r.ticks && now - r.ns > 200'000'000);
    });
  }
  const double quantum = linkSettings().quantum;
  auto set = [](ossia::net::parameter_base* p, ossia::value v) {
    if(p->value() != v)
      p->push_value(std::move(v));
  };
  set(m_nodes->tempo, float(m_session->tempo()));
  set(m_nodes->playing, m_session->playing());
  set(m_nodes->beat, float(m_session->beat(quantum)));
  set(m_nodes->phase, float(m_session->phase(quantum)));
  set(m_nodes->peers, int(m_session->peers()));
}

SettingsWidget::SettingsWidget(QWidget* parent)
    : ::Device::ProtocolSettingsWidget{parent}
{
  auto lay = new QFormLayout{this};
  m_name = new QLineEdit{this};
  lay->addRow(tr("Name"), m_name);
  m_startStop = new QCheckBox{this};
  lay->addRow(tr("Start/stop sync"), m_startStop);
  m_quantum = new QDoubleSpinBox{this};
  m_quantum->setRange(1., 64.);
  m_quantum->setDecimals(0);
  lay->addRow(tr("Quantum"), m_quantum);
  m_latency = new QDoubleSpinBox{this};
  m_latency->setRange(-500., 500.);
  m_latency->setSuffix(QStringLiteral(" ms"));
  lay->addRow(tr("Latency offset"), m_latency);
  m_audio = new QCheckBox{this};
  lay->addRow(tr("Audio"), m_audio);
  m_sends = new QSpinBox{this};
  m_sends->setRange(0, 16);
  lay->addRow(tr("Audio sends"), m_sends);
  m_sends->setEnabled(false);
  connect(m_audio, &QCheckBox::toggled, m_sends, &QWidget::setEnabled);
  m_beatDelay = new QDoubleSpinBox{this};
  m_beatDelay->setRange(0., 500.);
  m_beatDelay->setDecimals(0);
  m_beatDelay->setSuffix(QStringLiteral(" ms"));
  m_beatDelay->setSpecialValueText(tr("Off"));
  lay->addRow(tr("Beat delay"), m_beatDelay);
  m_beatDelay->setEnabled(false);
  connect(m_audio, &QCheckBox::toggled, m_beatDelay, &QWidget::setEnabled);
}

::Device::DeviceSettings SettingsWidget::getSettings() const
{
  auto s = m_settings;
  s.name = m_name->text();
  Settings set;
  set.startStopSync = m_startStop->isChecked();
  set.quantum = m_quantum->value();
  set.latencyMs = m_latency->value();
  set.audio = m_audio->isChecked();
  set.sends = m_sends->value();
  set.beatDelayMs = m_beatDelay->value();
  s.deviceSpecificSettings = QVariant::fromValue(set);
  return s;
}

void SettingsWidget::setSettings(const ::Device::DeviceSettings& settings)
{
  m_settings = settings;
  m_name->setText(settings.name);
  const auto set = settings.deviceSpecificSettings.value<Settings>();
  m_startStop->setChecked(set.startStopSync);
  m_quantum->setValue(set.quantum);
  m_latency->setValue(set.latencyMs);
  m_audio->setChecked(set.audio);
  m_sends->setValue(set.sends);
  m_beatDelay->setValue(set.beatDelayMs);
}

QString EndpointFactory::kind() const
{
  return QStringLiteral("link");
}
QString EndpointFactory::prettyName() const
{
  return QObject::tr("Ableton Link");
}
QString EndpointFactory::shortName() const
{
  return QStringLiteral("Link");
}
bool EndpointFactory::isClock() const
{
  return true;
}
ossia::sync::time_domain EndpointFactory::domain() const
{
  return ossia::sync::time_domain::quarters;
}
bool EndpointFactory::supports(const UuidKey<::Device::ProtocolFactory>& p) const
{
  return p == ProtocolFactory::static_concreteKey();
}

std::shared_ptr<ossia::sync::endpoint>
EndpointFactory::make(::Device::DeviceInterface& dev, const ::Device::SyncEndpointSettings& s) const
{
  auto link = dynamic_cast<LinkDevice*>(&dev);
  if(!link || !link->session())
    return {};
  const auto set = link->linkSettings();
  ossia::sync::link_options o;
  o.receive = s.receive;
  o.send = s.send;
  o.quantum = set.quantum;
  o.latency_ms = set.latencyMs;
  return std::make_shared<ossia::sync::link_endpoint>(link->session(), o);
}
}

template <>
void DataStreamReader::read(const Sync::Link::Settings& n)
{
  m_stream << n.startStopSync << n.quantum << n.latencyMs << n.audio << n.sends
           << n.beatDelayMs;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Sync::Link::Settings& n)
{
  m_stream >> n.startStopSync >> n.quantum >> n.latencyMs >> n.audio >> n.sends
      >> n.beatDelayMs;
  checkDelimiter();
}

template <>
void JSONReader::read(const Sync::Link::Settings& n)
{
  obj["StartStopSync"] = n.startStopSync;
  obj["Quantum"] = n.quantum;
  obj["LatencyMs"] = n.latencyMs;
  obj["Audio"] = n.audio;
  obj["Sends"] = n.sends;
  obj["BeatDelayMs"] = n.beatDelayMs;
}

template <>
void JSONWriter::write(Sync::Link::Settings& n)
{
  if(auto v = obj.tryGet("StartStopSync"))
    n.startStopSync = v->toBool();
  if(auto v = obj.tryGet("Quantum"))
    n.quantum = v->toDouble();
  if(auto v = obj.tryGet("LatencyMs"))
    n.latencyMs = v->toDouble();
  if(auto v = obj.tryGet("Audio"))
    n.audio = v->toBool();
  if(auto v = obj.tryGet("Sends"))
    n.sends = v->toInt();
  if(auto v = obj.tryGet("BeatDelayMs"))
    n.beatDelayMs = v->toDouble();
}
