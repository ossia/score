#include "SecondaryAudioDevice.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Device/Protocol/DeviceSettings.hpp>

#include <Explorer/DeviceLogging.hpp>

#include <Audio/AudioDevice.hpp>
#include <Audio/EngineFormat.hpp>
#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/View.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/SettingsCommandDispatcher.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/bridged_audio_protocol.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QComboBox>
#include <QFormLayout>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QVBoxLayout>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Audio::SecondaryAudioDevice)

namespace Audio
{
namespace
{
using Key = AudioFactory::ConcreteKey;

//! Back-ends that cannot run beside the engine's, or whose graph already
//! moves audio between cards on its own.
bool unsupportedAsSecondary(const Key& k)
{
  using namespace std::literals;
  static const Key excluded[] = {
      Key::fromString("7ff2af00-f2f5-4930-beec-0e2d21eda195"s), // JACK
      Key::fromString("687d49cf-b58d-430f-8358-ec02cb50be36"s), // PipeWire
      Key::fromString("28b88e91-c5f0-4f13-834f-aa333d14aa81"s), // SDL
      Key::fromString("a2e8b688-521c-4755-b0b2-4e3d01807b8e"s), // Web
  };
  return ossia::contains(excluded, k);
}

bool isAsio(const Key& k)
{
  using namespace std::literals;
  return k == Key::fromString("6b34c6dd-8201-448f-859c-d014f8d01448"s);
}

//! An audio settings model of its own, which saves nowhere.
struct private_model
{
  QTemporaryDir dir;
  QSettings settings{dir.filePath("audio.ini"), QSettings::IniFormat};
  Settings::Model model;

  explicit private_model(const score::ApplicationContext& ctx)
      : model{{}, settings, ctx}
  {
    model.setPersistent(false);
  }

  void apply(const SecondaryAudioSettings& s)
  {
    model.setDriver(s.driver);
    model.setCardIn(s.cardIn);
    model.setCardOut(s.cardOut);
    if(s.rate > 0)
      model.setRate(s.rate);
    if(s.bufferSize > 0)
      model.setBufferSize(s.bufferSize);
    model.setDefaultIn(s.inputs);
    model.setDefaultOut(s.outputs);
  }

  void read(SecondaryAudioSettings& s) const
  {
    s.driver = model.getDriver();
    s.cardIn = model.getCardIn();
    s.cardOut = model.getCardOut();
    s.rate = model.getRate();
    s.bufferSize = model.getBufferSize();
  }
};
}

std::shared_ptr<ossia::audio_engine> makeSecondaryEngine(
    const SecondaryAudioSettings& set, const score::ApplicationContext& ctx,
    QString& error)
{
  error.clear();
  auto& factories = ctx.interfaces<AudioFactoryList>();
  auto factory = factories.get(set.driver);
  if(!factory || !factory->available())
  {
    error = QObject::tr("This audio back-end is not available");
    return {};
  }
  if(unsupportedAsSecondary(set.driver))
  {
    error = QObject::tr("%1 cannot open a second card: add channels to the audio "
                        "device instead")
                .arg(factory->prettyName());
    return {};
  }

  auto& main = ctx.settings<Settings::Model>();
  if(isAsio(set.driver) && isAsio(main.getDriver()))
  {
    error = QObject::tr("ASIO opens one driver at a time, and the audio engine "
                        "uses it");
    return {};
  }
  if(set.driver == main.getDriver() && set.cardIn == main.getCardIn()
     && set.cardOut == main.getCardOut())
  {
    error = QObject::tr("The audio engine already uses this card");
    return {};
  }

  private_model m{ctx};
  m.apply(set);
  if(set.rate <= 0)
    m.model.setRate(engineFormat(ctx).rate);
  if(set.bufferSize <= 0)
    m.model.setBufferSize(engineFormat(ctx).buffer_size);
  try
  {
    factory->initialize(m.model, ctx);
    auto engine = factory->make_engine(m.model, ctx);
    if(!engine)
      error = QObject::tr("The card could not be opened");
    return engine;
  }
  catch(const std::exception& e)
  {
    error = QString::fromUtf8(e.what());
  }
  catch(...)
  {
    error = QObject::tr("The card could not be opened");
  }
  return {};
}

SecondaryAudioDevice::SecondaryAudioDevice(
    const Device::DeviceSettings& settings, const score::ApplicationContext& ctx)
    : DeviceInterface{settings}
    , m_ctx{ctx}
{
  m_capas.canAddNode = true;
  m_capas.canRemoveNode = true;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canRefreshTree = true;
  m_capas.canRefreshValue = false;
  m_capas.hasCallbacks = false;
  m_capas.canListen = true;
  m_capas.canSerialize = true;
  m_capas.nodeKinds = Device::NodeKind::AudioIn | Device::NodeKind::AudioOut;

  m_statusTimer.setInterval(250);
  QObject::connect(&m_statusTimer, &QTimer::timeout, this, [this] { updateStatus(); });
}

SecondaryAudioDevice::~SecondaryAudioDevice()
{
  disconnect();
}

int SecondaryAudioDevice::inputs() const noexcept
{
  return m_protocol ? m_protocol->inputs() : 0;
}

int SecondaryAudioDevice::outputs() const noexcept
{
  return m_protocol ? m_protocol->outputs() : 0;
}

void SecondaryAudioDevice::addAddress(const Device::FullAddressSettings& settings)
{
  m_customAddresses[settings.address.path] = settings;
  if(auto dev = getDevice())
  {
    if(auto node = Device::createNodeFromPath(settings.address.path, *dev))
    {
      Dataflow::setupAudioNode(*node, settings.extendedAttributes);
      if(settings.value.valid())
        if(auto p = node->get_parameter())
          p->set_value(settings.value);
    }
  }
}

void SecondaryAudioDevice::updateAddress(
    const State::Address& currentAddr, const Device::FullAddressSettings& settings)
{
  m_customAddresses[settings.address.path] = settings;
  if(auto dev = getDevice())
  {
    if(auto node = Device::findNodeFromPath(currentAddr.path, *dev))
    {
      Dataflow::setupAudioNode(*node, settings.extendedAttributes);
      auto newName = settings.address.path.last();
      if(!latin_compare(newName, node->get_name()))
      {
        renameListening_impl(currentAddr, newName);
        node->set_name(newName.toStdString());
      }
    }
  }
}

void SecondaryAudioDevice::removeNode(const State::Address& currentAddr)
{
  m_customAddresses.erase(currentAddr.path);
  DeviceInterface::removeNode(currentAddr);
}

void SecondaryAudioDevice::disconnect()
{
  m_statusTimer.stop();
  if(m_engine)
  {
    m_engine->set_tick({});
    m_engine->stop();
    m_engine.reset();
  }

  if(m_dev)
    removeListening_impl(m_dev->get_root_node(), State::Address{m_settings.name, {}});
  m_callbacks.clear();
  m_status = {};

  auto d = std::move(m_dev);
  if(d)
    deviceChanged(d.get(), nullptr);
  d.reset();
  m_protocol = nullptr;
}

void SecondaryAudioDevice::createStatusNodes()
{
  auto& root = m_dev->get_root_node();
  auto make = [&](const char* path, ossia::val_type t) {
    auto& node = ossia::net::create_node(root, path);
    auto p = node.create_parameter(t);
    p->set_access(ossia::access_mode::GET);
    return p;
  };
  m_status.input_latency = make("/status/input_latency", ossia::val_type::FLOAT);
  m_status.output_latency = make("/status/output_latency", ossia::val_type::FLOAT);
  m_status.drift = make("/status/drift", ossia::val_type::FLOAT);
  m_status.underruns = make("/status/underruns", ossia::val_type::INT);
  m_status.overruns = make("/status/overruns", ossia::val_type::INT);
}

void SecondaryAudioDevice::updateStatus()
{
  if(!m_protocol || !m_status.drift)
    return;
  auto& in = m_protocol->input_bridge()->stats();
  auto& out = m_protocol->output_bridge()->stats();
  m_status.input_latency->push_value(in.latency_ms.load());
  m_status.output_latency->push_value(out.latency_ms.load());
  m_status.drift->push_value(
      inputs() > 0 ? in.ratio_ppm.load() : -out.ratio_ppm.load());
  m_status.underruns->push_value(int(in.underruns.load() + out.underruns.load()));
  m_status.overruns->push_value(int(in.overruns.load() + out.overruns.load()));
}

bool SecondaryAudioDevice::reconnect()
{
  disconnect();

  const auto set = m_settings.deviceSpecificSettings.value<SecondaryAudioSettings>();
  auto engine = makeSecondaryEngine(set, m_ctx, m_error);
  if(!engine)
  {
    qDebug() << "Audio interface" << m_settings.name << ":" << m_error;
    return false;
  }

  m_protocol = new ossia::bridged_audio_protocol;
  m_dev = std::make_shared<ossia::net::generic_device>(
      std::unique_ptr<ossia::net::protocol_base>(m_protocol),
      m_settings.name.toStdString());

  const int ins = engine->effective_inputs;
  const int outs = engine->effective_outputs;
  const double device_rate
      = engine->effective_sample_rate > 0 ? engine->effective_sample_rate : 48000.;
  const int device_block = std::max(4 * engine->effective_buffer_size, 4096);
  const auto fmt = engineFormat(m_ctx);

  m_protocol->setup_tree(ins, outs);
  m_protocol->prepare(
      ins, outs, device_rate, device_block, fmt.rate, fmt.max_block,
      set.bridge.config());
  createStatusNodes();

  for(auto& [k, v] : m_customAddresses)
  {
    auto node = Device::findNodeFromPath(k, *m_dev);
    if(!node)
    {
      if(k.size() == 2 && (k[0] == "in" || k[0] == "out")
         && ossia::all_of(k[1], [](QChar c) { return c.isDigit(); }))
        continue;
      node = Device::createNodeFromPath(k, *m_dev);
    }
    if(node)
    {
      Dataflow::setupAudioNode(*node, v.extendedAttributes);
      if(v.value.valid())
        if(auto p = node->get_parameter())
          p->set_value(v.value);
    }
  }

  engine->set_tick([proto = m_protocol, keep = m_dev](const ossia::audio_tick_state& st) {
    proto->device_tick(st);
  });
  m_engine = std::move(engine);

  setLogging_impl(Device::get_cur_logging(isLogging()));
  restoreListening();
  deviceChanged(nullptr, m_dev.get());
  m_statusTimer.start();
  return connected();
}

void SecondaryAudioDevice::recreate(const Device::Node& n)
{
  for(auto& child : n)
    addNode(child);
}

Device::Node SecondaryAudioDevice::refresh()
{
  return simple_refresh();
}

QString SecondaryAudioProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Audio interface");
}

QString SecondaryAudioProtocolFactory::category() const noexcept
{
  return StandardCategories::audio;
}

QUrl SecondaryAudioProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/audio-interface-device.html");
}

Device::DeviceInterface* SecondaryAudioProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin&,
    const score::DocumentContext& ctx)
{
  return new SecondaryAudioDevice{settings, ctx.app};
}

const Device::DeviceSettings&
SecondaryAudioProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "card";
    s.deviceSpecificSettings = QVariant::fromValue(SecondaryAudioSettings{});
    return s;
  }();
  return settings;
}

Device::AddressDialog* SecondaryAudioProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext&, QWidget* parent)
{
  auto& d = safe_cast<const SecondaryAudioDevice&>(dev);
  return Dataflow::makeAudioAddressDialog(nullptr, d, d.inputs(), d.outputs(), parent);
}

Device::AddressDialog* SecondaryAudioProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& addr, const Device::DeviceInterface& dev,
    const score::DocumentContext&, QWidget* parent)
{
  auto& d = safe_cast<const SecondaryAudioDevice&>(dev);
  return Dataflow::makeAudioAddressDialog(&addr, d, d.inputs(), d.outputs(), parent);
}

Device::ProtocolSettingsWidget* SecondaryAudioProtocolFactory::makeSettingsWidget()
{
  return new SecondaryAudioSettingsWidget;
}

QVariant SecondaryAudioProtocolFactory::makeProtocolSpecificSettings(
    const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<SecondaryAudioSettings>(visitor);
}

void SecondaryAudioProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<SecondaryAudioSettings>(data, visitor);
}

bool SecondaryAudioProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  auto sa = a.deviceSpecificSettings.value<SecondaryAudioSettings>();
  auto sb = b.deviceSpecificSettings.value<SecondaryAudioSettings>();
  return a.name != b.name
         && !(sa.driver == sb.driver && sa.cardIn == sb.cardIn
              && sa.cardOut == sb.cardOut);
}

struct SecondaryAudioSettingsWidget::impl
{
  private_model model;
  Settings::View view;
  score::SettingsCommandDispatcher dispatcher;
  explicit impl(const score::ApplicationContext& ctx)
      : model{ctx}
  {
  }
};

SecondaryAudioSettingsWidget::SecondaryAudioSettingsWidget(QWidget* parent)
    : ProtocolSettingsWidget{parent}
    , m_impl{std::make_unique<impl>(score::AppContext())}
{
  auto& ctx = score::AppContext();
  auto lay = new QFormLayout{this};

  m_name = new State::AddressFragmentLineEdit{this};
  checkForChanges(m_name);
  lay->addRow(tr("Name"), m_name);

  m_driver = new QComboBox{this};
  for(auto& f : ctx.interfaces<AudioFactoryList>())
    if(f.available() && !unsupportedAsSecondary(f.concreteKey()))
      m_driver->addItem(f.prettyName(), QVariant::fromValue(f.concreteKey()));
  lay->addRow(tr("Back-end"), m_driver);

  auto area = new QWidget{this};
  m_driverArea = new QVBoxLayout{area};
  m_driverArea->setContentsMargins(0, 0, 0, 0);
  lay->addRow(area);

  m_inputs = new QSpinBox{this};
  m_inputs->setRange(0, 256);
  m_inputs->setValue(2);
  lay->addRow(tr("Inputs"), m_inputs);
  m_outputs = new QSpinBox{this};
  m_outputs->setRange(0, 256);
  m_outputs->setValue(2);
  lay->addRow(tr("Outputs"), m_outputs);

  m_bridge = new BridgeSettingsWidget{this};
  lay->addRow(tr("Buffering"), m_bridge);

  auto& model = m_impl->model.model;
  auto& view = m_impl->view;
  QObject::connect(&view, &Settings::View::BufferSizeChanged, this, [&model](int v) {
    model.setBufferSize(v);
  });
  QObject::connect(&view, &Settings::View::RateChanged, this, [&model](int v) {
    model.setRate(v);
  });

  connect(
      m_driver, SignalUtils::QComboBox_currentIndexChanged_int(), this, [this](int i) {
    setDriver(m_driver->itemData(i).value<AudioFactory::ConcreteKey>());
  });

  m_name->setText("card");
  const auto fmt = engineFormat(ctx);
  model.setRate(fmt.rate);
  model.setBufferSize(fmt.buffer_size);
  if(m_driver->count() > 0)
    setDriver(m_driver->itemData(0).value<AudioFactory::ConcreteKey>());
}

SecondaryAudioSettingsWidget::~SecondaryAudioSettingsWidget()
{
  delete m_driverWidget;
}

void SecondaryAudioSettingsWidget::setDriver(AudioFactory::ConcreteKey k)
{
  delete m_driverWidget;
  m_driverWidget = nullptr;

  auto& model = m_impl->model.model;
  model.setDriver(k);
  auto& ctx = score::AppContext();
  if(auto f = ctx.interfaces<AudioFactoryList>().get(k))
  {
    m_driverWidget = f->make_settings(model, m_impl->view, m_impl->dispatcher, this);
    if(m_driverWidget)
      m_driverArea->addWidget(m_driverWidget);
  }
}

Device::DeviceSettings SecondaryAudioSettingsWidget::getSettings() const
{
  m_impl->dispatcher.commit();

  SecondaryAudioSettings set;
  m_impl->model.read(set);
  set.inputs = m_inputs->value();
  set.outputs = m_outputs->value();
  set.bridge = m_bridge->settings();

  Device::DeviceSettings s;
  s.name = m_name->text();
  s.protocol = SecondaryAudioProtocolFactory::static_concreteKey();
  s.deviceSpecificSettings = QVariant::fromValue(set);
  return s;
}

void SecondaryAudioSettingsWidget::setSettings(const Device::DeviceSettings& settings)
{
  m_name->setText(settings.name);
  const auto set = settings.deviceSpecificSettings.value<SecondaryAudioSettings>();
  m_impl->model.apply(set);
  m_inputs->setValue(set.inputs);
  m_outputs->setValue(set.outputs);
  m_bridge->setSettings(set.bridge);
  if(int i = m_driver->findData(QVariant::fromValue(set.driver)); i >= 0)
  {
    QSignalBlocker b{m_driver};
    m_driver->setCurrentIndex(i);
  }
  setDriver(set.driver);
}
}

template <>
void DataStreamReader::read(const Audio::SecondaryAudioSettings& n)
{
  m_stream << n.driver << n.cardIn << n.cardOut << n.rate << n.bufferSize << n.inputs
           << n.outputs;
  readFrom(n.bridge);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Audio::SecondaryAudioSettings& n)
{
  m_stream >> n.driver >> n.cardIn >> n.cardOut >> n.rate >> n.bufferSize >> n.inputs
      >> n.outputs;
  writeTo(n.bridge);
  checkDelimiter();
}

template <>
void JSONReader::read(const Audio::SecondaryAudioSettings& n)
{
  obj["Driver"] = n.driver;
  obj["CardIn"] = n.cardIn;
  obj["CardOut"] = n.cardOut;
  obj["Rate"] = n.rate;
  obj["BufferSize"] = n.bufferSize;
  obj["Inputs"] = n.inputs;
  obj["Outputs"] = n.outputs;
  obj["Buffering"] = n.bridge;
}

template <>
void JSONWriter::write(Audio::SecondaryAudioSettings& n)
{
  n.driver <<= obj["Driver"];
  n.cardIn <<= obj["CardIn"];
  n.cardOut <<= obj["CardOut"];
  n.rate <<= obj["Rate"];
  n.bufferSize <<= obj["BufferSize"];
  n.inputs <<= obj["Inputs"];
  n.outputs <<= obj["Outputs"];
  if(auto v = obj.tryGet("Buffering"))
    n.bridge <<= *v;
}
