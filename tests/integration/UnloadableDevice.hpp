#pragma once
// A document saved with a device that cannot be created when it is opened
// again: its protocol is not in this build, as the sysinfo device of the slack
// example without its add-on. The document keeps it, with its settings and
// its addresses, but there is no device interface.

#include "../unit/FakeDeviceProtocol.hpp"

#include <Device/Node/DeviceNode.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <Device/Protocol/ProtocolList.hpp>

#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Document.hpp>

#include <memory>

namespace unloadable
{
inline constexpr char missingProtocol[] = "1d5b2c4e-0f4a-4c47-9a63-55d1c5f6c0de";

//! Answers the warning about the device, if it is a modal box.
struct box_closer
{
  QTimer timer;
  QPointer<QMessageBox> seen;
  box_closer()
  {
    // At the second tick a box is there: the one of a device that connects
    // starts it with a timer of 1 ms, which nobody is quick enough to precede.
    QObject::connect(&timer, &QTimer::timeout, [this] {
      for(auto w : QApplication::topLevelWidgets())
        if(auto box = qobject_cast<QMessageBox*>(w); box && box->isVisible())
        {
          if(box == seen)
            box->done(QMessageBox::Ok);
          else
            seen = box;
          return;
        }
    });
    timer.start(10);
  }
};

//! A protocol is not in the build for as long as this lives.
struct hidden_protocol
{
  Device::ProtocolFactoryList& list;
  score::uuid_t key;
  std::unique_ptr<score::InterfaceBase> factory;

  hidden_protocol(
      const score::GUIApplicationContext& ctx,
      const UuidKey<Device::ProtocolFactory>& protocol)
      : list{const_cast<Device::ProtocolFactoryList&>(
            ctx.interfaces<Device::ProtocolFactoryList>())}
      , key{protocol.impl()}
  {
    auto it = list.map.find(key);
    REQUIRE(it != list.map.end());
    factory = std::move(it->second);
    list.map.erase(it);
    REQUIRE(!list.get(protocol));
  }
  ~hidden_protocol() { list.map.emplace(key, std::move(factory)); }
};

inline bool isDeviceNamed(const rapidjson::Value& node, const QString& name)
{
  if(!node.IsObject() || !node.HasMember("Device"))
    return false;
  const auto& dev = node["Device"];
  return dev.IsObject() && dev.HasMember("Name") && dev["Name"].IsString()
         && QString::fromUtf8(dev["Name"].GetString()) == name;
}

//! The node of device `name` in a saved document.
inline rapidjson::Value* deviceNode(rapidjson::Value& v, const QString& name)
{
  if(isDeviceNamed(v, name))
    return &v;
  if(v.IsObject())
  {
    for(auto& m : v.GetObject())
      if(auto found = deviceNode(m.value, name))
        return found;
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      if(auto found = deviceNode(e, name))
        return found;
  }
  return nullptr;
}

//! Removes the devices named `name` from a saved document.
inline void removeDevices(rapidjson::Value& v, const QString& name)
{
  if(v.IsObject())
  {
    for(auto& m : v.GetObject())
      removeDevices(m.value, name);
  }
  else if(v.IsArray())
  {
    for(auto it = v.Begin(); it != v.End();)
    {
      if(isDeviceNamed(*it, name))
        it = v.Erase(it);
      else
        removeDevices(*it++, name);
    }
  }
}

//! The same members with the same values, whatever their order.
inline bool sameObject(const rapidjson::Value& a, const rapidjson::Value& b)
{
  if(!a.IsObject() || !b.IsObject() || a.MemberCount() != b.MemberCount())
    return false;
  for(const auto& m : a.GetObject())
  {
    auto it = b.FindMember(m.name);
    if(it == b.MemberEnd() || !(it->value == m.value))
      return false;
  }
  return true;
}

struct SavedDocument
{
  QByteArray json;
  //! The settings of the device, as saved
  QByteArray device;
};

//! A document saved with a device named `name`, whose protocol is now missing:
//! the settings it had for it (an address, a port, a nested object), and an
//! address `y` with the value 7.
inline SavedDocument
savedWithMissingDevice(const score::GUIApplicationContext& ctx, const QString& name)
{
  score::test::fake::registerFakeProtocol(ctx);
  auto doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

  const QString tmp = QStringLiteral("unloadable-device-tmp");
  Device::Node dev{score::test::fake::fakeSettings(tmp, {}), nullptr};
  Device::AddressSettings y;
  y.name = QStringLiteral("y");
  y.value = 7;
  y.ioType = ossia::access_mode::BI;
  dev.emplace_back(y, &dev);
  CommandDispatcher<>{doc->context().commandStack}.submit(
      new Explorer::Command::LoadDevice{plug, std::move(dev)});

  auto json = readJson(score::test::save_as_json(*doc));
  ctx.docManager.forceCloseDocument(ctx, *doc);
  QApplication::processEvents();

  auto& alloc = json.GetAllocator();
  // A device of that name the new document had (the audio device) is not in
  // this one
  removeDevices(json, name);
  auto node = deviceNode(json, tmp);
  REQUIRE(node);
  auto& settings = (*node)["Device"];
  const auto n = name.toUtf8();
  settings["Name"].SetString(n.constData(), n.size(), alloc);
  settings["Protocol"].SetString(missingProtocol, alloc);
  settings.AddMember("Host", rapidjson::Value{"10.0.0.7", alloc}, alloc);
  settings.AddMember("Port", rapidjson::Value{9007}, alloc);
  rapidjson::Value nested{rapidjson::kObjectType};
  nested.AddMember("Mode", rapidjson::Value{"tcp", alloc}, alloc);
  rapidjson::Value ids{rapidjson::kArrayType};
  for(int i : {1, 2, 3})
    ids.PushBack(i, alloc);
  nested.AddMember("Ids", ids, alloc);
  settings.AddMember("Nested", nested, alloc);

  return {jsonToByteArray(json), jsonToByteArray(settings)};
}

inline score::Document* load(
    const score::GUIApplicationContext& ctx, const QByteArray& json,
    const QString& title = QStringLiteral("unloadable"))
{
  auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
  auto doc = ctx.docManager.loadDocument(
      ctx, title, json, JSONObject::type(), *delegates.begin());
  for(int i = 0; i < 4; i++)
    QApplication::processEvents();
  return doc;
}

inline Device::Node* treeNode(Explorer::DeviceDocumentPlugin& plug, const QString& name)
{
  for(auto& n : plug.explorer().rootNode())
    if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == name)
      return &n;
  return nullptr;
}

inline int treeNodeCount(Explorer::DeviceDocumentPlugin& plug, const QString& name)
{
  int k = 0;
  for(auto& n : plug.explorer().rootNode())
    if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == name)
      k++;
  return k;
}

//! The device as `doc` saves it: its settings are the ones it was loaded
//! with, and it still has `y` = 7.
inline void checkSavedAsLoaded(
    score::Document& doc, const QString& name, const QByteArray& expected)
{
  auto saved = readJson(score::test::save_as_json(doc));
  auto node = deviceNode(saved, name);
  REQUIRE(node);
  const auto exp = readJson(expected);
  INFO("saved: " << jsonToByteArray((*node)["Device"]).toStdString());
  INFO("expected: " << expected.toStdString());
  CHECK(sameObject((*node)["Device"], exp));

  auto& plug = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  auto dev = treeNode(plug, name);
  REQUIRE(dev);
  REQUIRE(dev->childCount() == 1);
  CHECK(dev->childAt(0).displayName() == "y");
  CHECK(dev->childAt(0).get<Device::AddressSettings>().value == ossia::value{7});
}
}
