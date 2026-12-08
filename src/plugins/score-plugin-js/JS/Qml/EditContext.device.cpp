#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <JS/Qml/DeviceEnumerator.hpp>
#include <JS/Qml/EditContext.hpp>
#include <Protocols/OSC/OSCProtocolFactory.hpp>
#include <Protocols/OSCQuery/OSCQueryProtocolFactory.hpp>
#include <Protocols/OSCQuery/OSCQuerySpecificSettings.hpp>

#include <score/application/ApplicationContext.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QQmlContext>
#include <QQmlEngine>

#include <ossia-config.hpp>
#if defined(OSSIA_PROTOCOL_WEBSOCKETS)
#include <Protocols/WS/WSProtocolFactory.hpp>
#include <Protocols/WS/WSSpecificSettings.hpp>
#endif

#if defined(OSSIA_PROTOCOL_SERIAL)
#include <Protocols/Serial/SerialInfo.hpp>
#include <Protocols/Serial/SerialProtocolFactory.hpp>
#include <Protocols/Serial/SerialSpecificSettings.hpp>
#endif

// #include <Protocols/OSC/OSCProtocolFactory.hpp>
// #include <Protocols/OSC/OSCSpecificSettings.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/AddAddress.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/Commands/RemoveNodes.hpp>
#include <Explorer/Commands/Update/UpdateAddressSettings.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/common/complex_type.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/value/format_value.hpp>
#include <ossia/preset/preset.hpp>

#include <QJsonDocument>
#include <QTimer>
namespace JS
{

//! Whether a device of that name is already in the document -- in the device
//! list, or as a node of the explorer tree (a device that failed to connect is
//! still a node, and still owns the name).
static bool deviceNameTaken(Explorer::DeviceDocumentPlugin& plug, const QString& name)
{
  if(plug.list().findDevice(name))
    return true;

  for(const auto& node : plug.rootNode().children())
  {
    if(node.is<Device::DeviceSettings>() && node.displayName() == name)
      return true;
  }
  return false;
}

//! An enumerator handed to a script must be owned by C++, for the same reason
//! device() opts out of JavaScriptOwnership just below: a QObject returned
//! from an invokable with no QObject parent defaults to JavaScriptOwnership,
//! and a signal connection does not root the sender, so the natural script
//! shape (`let en = Score.enumerateDevices(uuid); en.deviceAdded.connect(…)`
//! inside a function) lets the collector take it. ~GlobalDeviceEnumerator
//! destroys the protocol-side enumerators, so an asynchronous backend (NDI,
//! Spout) would silently never report. Enumerating is a subscription: it
//! lives until the scripting context does.
static void ownEnumerator(EditJsContext& self, GlobalDeviceEnumerator& e)
{
  e.setParent(&self);
  QQmlEngine::setObjectOwnership(&e, QQmlEngine::CppOwnership);
}

QObject* EditJsContext::device(QString name)
{
  auto doc = ctx();
  if(!doc)
    return nullptr;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  auto* dev = plug.list().findDevice(name);

  // The device belongs to Explorer::DeviceList, which deletes it in
  // removeDevice(). A QObject returned from an invokable with no QObject parent
  // defaults to QQmlEngine::JavaScriptOwnership, so without this the QML
  // garbage collector is free to delete a live device out from under the
  // document -- and it does: calling Score.device("Window") twice in a script
  // that has played is enough to turn a clean exit into a crash in
  // Gfx::GfxContext::NodeCommand::~NodeCommand() destroying a
  // std::unique_ptr<score::gfx::Node>. Reading the device list must not be able
  // to destroy it.
  if(dev)
    QQmlEngine::setObjectOwnership(dev, QQmlEngine::CppOwnership);
  return dev;
}

GlobalDeviceEnumerator* EditJsContext::enumerateDevices()
{
  auto doc = ctx();
  if(!doc)
    return nullptr;

  auto e = new GlobalDeviceEnumerator{};
  ownEnumerator(*this, *e);
  e->setContext(doc);
  // e->setEnumerate(true);
  return e;
}

//! `protocol` is either a protocol's user-visible name ("OSC", "DMX",
//! "Camera") or its factory UUID; only that protocol's enumerators run.
GlobalDeviceEnumerator* EditJsContext::enumerateDevices(const QString& protocol)
{
  return enumerateDevices(QStringList{protocol});
}

GlobalDeviceEnumerator* EditJsContext::enumerateDevices(const QStringList& protocols)
{
  auto doc = ctx();
  if(!doc)
    return nullptr;

  auto e = new GlobalDeviceEnumerator{};
  ownEnumerator(*this, *e);
  e->setDeviceTypes(protocols);
  e->setContext(doc);
  return e;
}

void EditJsContext::setDeviceLearn(const QString& name, bool fun)
{
  auto doc = ctx();
  if(!doc)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();

  // FIXME: put learned things in a command
  // auto cmd = new Explorer::Command::RemoveNodes;
  for(auto& node : plug.explorer().rootNode().children())
  {
    if(node.is<Device::DeviceSettings>())
    {
      if(node.displayName() == name)
      {
        Device::DeviceInterface& dev = plug.list().device(node.displayName());
        dev.setLearning(fun);
        //cmd->addCommand(new Explorer::Command::Remove{plug, node});
      }
    }
  }
}

void EditJsContext::iterateDevice(const QString& name, const QJSValue& fun)
{
  auto doc = ctx();
  if(!doc)
    return;

  if(!fun.isCallable())
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  auto& list = plug.list();
  for(auto& node : plug.explorer().rootNode().children())
  {
    if(node.is<Device::DeviceSettings>())
    {
      if(node.displayName() == name)
      {
        auto& dev = list.device(name);
        if(auto device = dev.getDevice())
        {
          QJSEngine* engine = qjsEngine(this);
          if(!engine)
            return;

          ossia::net::iterate_all_children(
              &device->get_root_node(), [&fun, engine](ossia::net::parameter_base& p) {
            auto addr = addressFromParameter(p);

            auto val = p.value().apply(ossia::qt::js_value_outbound_visitor{*engine});
            fun.call({addr, val});
          });
        }
      }
    }
  }
}

void EditJsContext::removeDevice(QString name)
{
  auto doc = ctx();
  if(!doc)
    return;

  // Out of contract: a device cannot be removed while the score is executing.
  //
  // Execution ports cache a raw ossia::net::parameter_base* into the device --
  // Gfx::gfx_exec_node::run reads three of them -- and nothing invalidates
  // those pointers when the device is destroyed.
  // Explorer::DeviceList::removeDevice emits deviceRemoved and then
  // `delete ptr` immediately, while the only exec-side subscriber merely
  // enqueues onto execution_state::m_device_change_queue, so the next audio
  // tick dynamic_casts freed memory. Making that survivable would mean a
  // barrier between the signal and the delete, i.e. teaching the device layer
  // about the audio thread -- machinery to support an operation the contract
  // forbids.
  //
  // The editor does not offer this; this scripting API is the one place that
  // could reach past it, and it is also the only layer where both sides are
  // visible (score-plugin-js links score_plugin_engine; score-plugin-
  // deviceexplorer does not know execution exists at all, by design). So the
  // refusal belongs here, and it happens before any command is created --
  // refusing inside the command, or inside NodeUpdateProxy::removeDevice,
  // would desynchronise the undo stack, and refusing in DeviceList after
  // NodeUpdateProxy has already called explorer().removeNode() would leave the
  // tree inconsistent. Same shape as the missing-MIDI-backend refusal: say no
  // clearly rather than proceed into undefined behaviour.
  if(auto* exec = doc->findPlugin<Execution::DocumentPlugin>())
  {
    if(exec->isPlaying())
    {
      qWarning() << "Score.removeDevice(" << name
                 << "): refused -- a device cannot be removed while the score "
                    "is executing. Call Score.stop() first.";
      return;
    }
  }

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();

  auto cmd = new Explorer::Command::RemoveNodes;
  for(auto& node : plug.explorer().rootNode().children())
  {
    if(node.is<Device::DeviceSettings>() && node.displayName() == name)
    {
      cmd->addCommand(new Explorer::Command::Remove{plug, node});
    }
  }

  auto [m, _] = macro(*doc);
  submit(*m, cmd);
}

void EditJsContext::disconnectDevice(QString name)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  if(auto dev = plug.list().findDevice(name))
    dev->disconnect();
}

void EditJsContext::reconnectDevice(QString name)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  auto dev = plug.list().findDevice(name);
  if(!dev)
    return;

  for(auto& node : plug.explorer().rootNode().children())
  {
    if(node.is<Device::DeviceSettings>() && node.displayName() == name)
    {
      // The new ossia device is empty: give it back the explorer's nodes.
      auto con_handle = std::make_shared<QMetaObject::Connection>();
      *con_handle = QObject::connect(
          dev, &Device::DeviceInterface::deviceChanged, dev,
          [dev, con_handle, node](auto, auto newd) {
        if(newd)
        {
          dev->recreate(node);
          dev->restoreListening();
          QObject::disconnect(*con_handle);
        }
      });
      dev->reconnect();
      return;
    }
  }
}

void EditJsContext::createOSCDevice(QString name, QString ip, int i, int o)
{
  auto doc = ctx();
  if(!doc)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  Device::DeviceSettings set;
  set.name = name;
  set.protocol = Protocols::OSCProtocolFactory::static_concreteKey();

  Protocols::OSCSpecificSettings osc;
  ossia::net::udp_configuration udp;
  udp.local
      = ossia::net::inbound_socket_configuration{.bind = "0.0.0.0", .port = (uint16_t)i};
  udp.remote = ossia::net::outbound_socket_configuration{ip.toStdString(), (uint16_t)o};
  osc.configuration.transport = udp;
  set.deviceSpecificSettings = QVariant::fromValue(osc);

  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::LoadDevice{plug, std::move(set)});
}

void EditJsContext::connectOSCQueryDevice(QString name, QString ip)
{
  auto doc = ctx();
  if(!doc)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  Device::DeviceSettings set;
  set.name = name;
  set.protocol = Protocols::OSCQueryProtocolFactory::static_concreteKey();

  Protocols::OSCQuerySpecificSettings osc;
  osc.host = ip;
  set.deviceSpecificSettings = QVariant::fromValue(osc);

  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::LoadDevice{plug, std::move(set)});

  auto* dev = plug.list().findDevice(name);
  QTimer::singleShot(100, this, [doc, dev, name] {
    if(dev->connected())
    {
      auto old_name = name;
      auto new_node = dev->refresh();
      if(new_node.hasChildren())
      {
        auto& doc_plugin = doc->plugin<Explorer::DeviceDocumentPlugin>();
        auto& explorer = doc_plugin.explorer();
        const auto& cld = explorer.rootNode().children();
        for(auto it = cld.begin(); it != cld.end(); ++it)
        {
          auto ds = it->get<Device::DeviceSettings>();
          if(ds.name == old_name)
          {
            explorer.removeNode(it);
            break;
          }
        }

        explorer.addDevice(std::move(new_node));
      }
    }
  });
}

namespace
{
std::vector<Device::SyncEndpointSettings> syncFromVariant(const QVariant& sync)
{
  std::vector<Device::SyncEndpointSettings> res;
  for(const auto& v : sync.toList())
  {
    const auto o = v.toMap();
    Device::SyncEndpointSettings s;
    s.kind = o.value(QStringLiteral("Kind")).toString();
    s.receive = o.value(QStringLiteral("Receive")).toBool();
    s.send = o.value(QStringLiteral("Send")).toBool();
    const auto options = o.value(QStringLiteral("Options")).toMap();
    for(auto it = options.cbegin(); it != options.cend(); ++it)
      s.options[it.key()] = it.value().toString();
    if(!s.kind.isEmpty())
      res.push_back(std::move(s));
  }
  return res;
}
}

void EditJsContext::setDeviceSync(QString name, QVariant sync)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  auto dev = plug.list().findDevice(name);
  if(!dev)
  {
    qWarning() << "Score.setDeviceSync(" << name << "): no such device";
    return;
  }
  const bool inTree = ossia::any_of(plug.rootNode(), [&](const Device::Node& n) {
    return n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == name;
  });
  if(!inTree)
  {
    qWarning() << "Score.setDeviceSync(" << name << "): the device cannot be edited";
    return;
  }
  auto set = dev->settings();
  if(sync.canConvert<QJSValue>())
    sync = sync.value<QJSValue>().toVariant();
  set.sync = syncFromVariant(sync);
  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::UpdateDeviceSettings{plug, name, std::move(set)});
}

void EditJsContext::createDevice(QString name, QString uuid, QJSValue obj)
{
  createDevice(std::move(name), std::move(uuid), obj.toVariant());
}

void EditJsContext::createDevice(QString name, QString uuid, QVariant var)
{
  auto doc = ctx();
  if(!doc)
    return;
  if(uuid.length() != 36)
    return;

  auto& pl = score::AppContext().interfaces<Device::ProtocolFactoryList>();
  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();

  Device::DeviceSettings set;
  set.name = name;
  set.protocol = UuidKey<Device::ProtocolFactory>::fromString(uuid);

  auto* prot_factory = pl.get(set.protocol);
  if(!prot_factory)
  {
    qDebug() << "Cannot create device: missing protocol" << name << uuid;
    return;
  }

  // A device name is the only handle the rest of the document has on a device:
  // "Camera:/" on a port, Score.device("Camera"), the explorer tree. A second
  // device under an existing name does not replace the first one, it shadows
  // it: lookups resolve to whichever comes first and the addresses of the
  // shadowed device stay live and unreachable. Adding a device during
  // execution stays permitted, so the refusal is on the name, not on the
  // transport state.
  if(deviceNameTaken(plug, name))
  {
    qWarning() << "Score.createDevice(" << name
               << "): refused -- a device with this name already exists. "
                  "Remove it first, or pick another name.";
    return;
  }

  set.sync = prot_factory->defaultSettings().sync;
  if(var.canConvert<Device::DeviceSettings>())
  {
    const auto given = var.value<Device::DeviceSettings>();
    set.deviceSpecificSettings = given.deviceSpecificSettings;
    if(!given.sync.empty())
      set.sync = given.sync;
  }
  else if(var.canConvert<QVariantMap>())
  {
    const auto map = var.value<QVariantMap>();
    auto json = QJsonDocument::fromVariant(map).toJson();

    auto json_doc = readJson(json);
    JSONWriter wrt{json_doc};
    try
    {
      set.deviceSpecificSettings
          = prot_factory->makeProtocolSpecificSettings(wrt.toVariant());
    }
    catch(const std::exception& e)
    {
      qWarning() << "Score.createDevice(" << name << "): invalid settings:" << e.what();
      return;
    }
    if(auto sync = map.find(QStringLiteral("Sync")); sync != map.end())
      set.sync = syncFromVariant(*sync);
  }

  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::LoadDevice{plug, std::move(set)});
}

void EditJsContext::createQMLWebSocketDevice(QString name, QString text)
{
#if defined(OSSIA_PROTOCOL_WEBSOCKETS)
  auto doc = ctx();
  if(!doc)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  Device::DeviceSettings set;
  set.name = name;
  set.deviceSpecificSettings
      = QVariant::fromValue(Protocols::WSSpecificSettings{"", text});
  set.protocol = Protocols::WSProtocolFactory::static_concreteKey();

  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::LoadDevice{plug, std::move(set)});
#endif
}

void EditJsContext::createQMLSerialDevice(QString name, QString port, QString text)
{
#if defined(OSSIA_PROTOCOL_SERIAL)
  auto doc = ctx();
  if(!doc)
    return;

  auto port_str = port.toStdString();
  serial::port_info info;
  for(auto& p : serial::available_ports())
  {
    if(p.port_name == port_str)
    {
      info = p;
      break;
    }
  }
  if(info.port_name.empty())
  {
    qDebug() << "Serial port " << port << " was not found";
    return;
  }

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  Device::DeviceSettings set;
  set.name = name;
  set.deviceSpecificSettings
      = QVariant::fromValue(Protocols::SerialSpecificSettings{info, text, 0});
  set.protocol = Protocols::SerialProtocolFactory::static_concreteKey();

  auto [m, _] = macro(*doc);
  submit(*m, new Explorer::Command::LoadDevice{plug, std::move(set)});
#endif
}

QVariant EditJsContext::deviceSettings(QString name)
{
  auto doc = ctx();
  if(!doc)
    return {};

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  for(const auto& node : plug.rootNode().children())
  {
    if(!node.is<Device::DeviceSettings>())
      continue;

    const auto& set = node.get<Device::DeviceSettings>();
    if(set.name != name)
      continue;

    // The protocol factory serialises its own settings; they are an opaque
    // QVariant to JS otherwise.
    return QJsonDocument::fromJson(JSONReader::marshall(set).toByteArray()).toVariant();
  }
  return {};
}

QString EditJsContext::deviceToJson(QString name)
{
  auto doc = ctx();
  if(!doc)
    return {};

  Explorer::DeviceDocumentPlugin& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  if(auto dev = plug.list().findDevice(name))
  {
    if(auto d = dev->getDevice())
    {
      // A device tree can hold parameters this serializer cannot read -- a
      // gfx device's texture parameters are the case that found this -- and it
      // signals that by throwing. Nothing above catches it, so an uncaught
      // throw here takes the whole application down.
      try
      {
        auto p = ossia::presets::make_json_preset(
            d->get_root_node(),
            ossia::presets::preset_save_options{true, true, true});
        return QString::fromStdString(p);
      }
      catch(const std::exception& e)
      {
        qWarning() << "deviceToJson:" << name
                   << "has a parameter the preset serializer cannot read:"
                   << e.what();
        return {};
      }
      catch(...)
      {
        qWarning() << "deviceToJson:" << name
                   << "could not be serialised (unknown exception)";
        return {};
      }
    }
  }
  return {};
}

QString EditJsContext::deviceToOSCQuery(QString name)
{
  auto doc = ctx();
  if(!doc)
    return {};

  Explorer::DeviceDocumentPlugin& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  if(auto dev = plug.list().findDevice(name))
  {
    if(auto d = dev->getDevice())
    {
      auto p = ossia::oscquery::json_writer::query_namespace(d->get_root_node());
      return QString::fromUtf8(p.GetString(), p.GetLength());
    }
  }
  return {};
}

void EditJsContext::createAddress(QString addr, QString type)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto a = State::Address::fromString(addr);
  if(!a)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();



  if(!plug.list().findDevice(a->device))
  {
    qDebug() << "createAddress: no such device:" << a->device;
    return;
  }

  auto [m, _] = macro(*doc);

  Device::FullAddressSettings set;
  set.address = *a;

  const ossia::net::parameter_data* t
      = ossia::default_parameter_for_type(type.toStdString());
  if(t)
  {
    set.unit = t->unit;
    if(t->bounding)
      set.clipMode = *t->bounding;
    if(t->domain)
      set.domain = *t->domain;

    set.ioType = ossia::access_mode::BI;
    set.value = t->value;
    if(set.value.get_type() == ossia::val_type::NONE)
    {
      set.value = ossia::init_value(ossia::underlying_type(t->type));
    }
  }
  submit(*m, new Explorer::Command::AddWholeAddress{plug, std::move(set)});
}

void EditJsContext::setUnit(QString addr, QString unit)
{
  auto doc = ctx();
  if(!doc)
    return;

  auto a = State::Address::fromString(addr);
  if(!a)
    return;

  auto& plug = doc->plugin<Explorer::DeviceDocumentPlugin>();
  auto* node = Device::try_getNodeFromAddress(plug.rootNode(), *a);
  if(!node || !node->is<Device::AddressSettings>())
  {
    qDebug() << "setUnit: no such address:" << addr;
    return;
  }

  // Same spelling the address panel shows, e.g. "color.rgba", "position.cart2D".
  const auto u = ossia::parse_pretty_unit(unit.toStdString());
  if(!unit.isEmpty() && !u)
  {
    qDebug() << "setUnit: unknown unit:" << unit;
    return;
  }

  auto after = node->get<Device::AddressSettings>();
  after.unit = u;

  auto [m, _] = macro(*doc);
  submit(
      *m, new Explorer::Command::UpdateAddressSettings{
              plug, Device::NodePath{*node}, after});
}

JS::DeviceListener* EditJsContext::listenDevice(const QString& name)
{
  auto doc = ctx();
  if(!doc)
    return nullptr;
  auto listener = new DeviceListener{};

  return listener;
}
}
