// A Javascript process whose script gets its first texture port while the
// document plays, or loses its last one: the two kinds of script run in
// different nodes.

#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/ProcessComponent.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>
#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

namespace
{
const QString js_uuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");

const QString values = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: in1 }
  ValueOutlet { id: out1 }
  tick: function(token, state) { out1.value = 1; }
}
)_");

const QString more_values = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: in1 }
  ValueInlet { id: in2 }
  ValueOutlet { id: out1 }
  tick: function(token, state) { out1.value = 2; }
}
)_");

const QString texture = QStringLiteral(R"_(import QtQuick
import Score
Script {
  FloatSlider { id: size; objectName: "Size" }
  TextureOutlet {
    objectName: "Output"
    item: Rectangle { anchors.fill: parent; color: "#00ff00" }
  }
}
)_");

const QString more_texture = QStringLiteral(R"_(import QtQuick
import Score
Script {
  FloatSlider { id: size; objectName: "Size" }
  FloatSlider { id: hue; objectName: "Hue" }
  TextureOutlet {
    objectName: "Output"
    item: Rectangle { anchors.fill: parent; color: "#ff0000" }
  }
}
)_");

void settle(Execution::DocumentPlugin& plug)
{
  for(int i = 0; i < 4; i++)
  {
    score::test::run_exec(plug);
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }
  score::test::run_exec(plug);
}

ossia::node_ptr running_node(const JS::ProcessModel& js)
{
  auto comp = score::findComponent<Execution::ProcessComponent>(js.components());
  REQUIRE(comp);
  REQUIRE(comp->node);
  CHECK(comp->OSSIAProcess().node == comp->node);
  return comp->node;
}

void check_script_change(
    const QString& first, const QString& same_kind, const QString& other_kind)
{
#if !defined(SCORE_HAS_GPU_JS)
  SKIP("Javascript GPU execution is required");
#endif
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    const auto processes_before = box.processes.size();
    auto* proc = score::test::add_process(*doc, js_uuid, {});
    REQUIRE(proc);
    auto& js = static_cast<JS::ProcessModel&>(*proc);
    REQUIRE(js.setProgram({first, {}}).valid);
    js.programChanged();
    const bool gpu = js.isGpu();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, box);
    settle(plug);

    CommandDispatcher<> disp{doc->context().commandStack};
    auto edit = [&](const QString& script) {
      disp.submit(new JS::EditScript{js, JS::QmlSource{script, {}}, doc->context()});
      REQUIRE(js.executionScript() == script);
      settle(plug);
    };
    auto check_runs_current_script = [&] {
      auto node = running_node(js);
      CHECK(node->root_inputs().size() == js.inlets().size());
      CHECK(node->root_outputs().size() == js.outlets().size());
    };

    const auto node = running_node(js);
    check_runs_current_script();

    edit(same_kind);
    CHECK(js.isGpu() == gpu);
    CHECK(running_node(js) == node);
    check_runs_current_script();

    edit(other_kind);
    REQUIRE(js.isGpu() != gpu);
    CHECK(running_node(js)->root_inputs().empty());
    CHECK(running_node(js)->root_outputs().empty());

    doc->commandStack().undo();
    settle(plug);
    REQUIRE(js.isGpu() == gpu);
    check_runs_current_script();

    // Played again, the other kind of script runs
    doc->commandStack().redo();
    settle(plug);
    plug.clear();
    plug.reload(true, box);
    settle(plug);
    REQUIRE(js.isGpu() != gpu);
    check_runs_current_script();

    // The process goes away while its node still has the other kind of script
    doc->commandStack().undo();
    settle(plug);
    REQUIRE(js.isGpu() == gpu);
    doc->commandStack().undo();
    doc->commandStack().undo();
    settle(plug);
    CHECK(box.processes.size() == processes_before);
    plug.clear();
  });
}
}

TEST_CASE(
    "A script gets its first texture port while playing", "[js][execution][ports]")
{
  check_script_change(values, more_values, texture);
}

TEST_CASE(
    "A script loses its last texture port while playing", "[js][execution][ports]")
{
  check_script_change(texture, more_texture, values);
}

namespace
{
// Writes a new value at each tick
const QString counter = QStringLiteral(R"_(import Score
Script {
  property int n: 0
  ValueInlet { id: in1 }
  ValueOutlet { id: out1 }
  tick: function(token, state) { n = n + 1; out1.value = n; }
}
)_");

const QString forward = QStringLiteral(R"_(import Score
Script {
  ValueInlet { id: in1 }
  ValueOutlet { id: out1 }
  tick: function(token, state) {
    for(var i = 0; i < in1.values.length; i++)
      out1.value = in1.values[i].value;
  }
}
)_");

//! An OSC device with the addresses /in, /count and /heard
ossia::net::device_base& make_device(score::Document& doc)
{
  auto& devices = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  Device::ProtocolFactory* fact{};
  for(auto& f : score::GUIAppContext().interfaces<Device::ProtocolFactoryList>())
    if(f.prettyName() == "OSC")
      fact = &f;
  REQUIRE(fact);

  quint16 port{};
  {
    QUdpSocket s;
    REQUIRE(s.bind(QHostAddress::LocalHost, 0));
    port = s.localPort();
  }
  auto settings = fact->defaultSettings();
  settings.name = "OSC";
  Protocols::OSCSpecificSettings specif;
  ossia::net::udp_configuration udp;
  udp.local = ossia::net::inbound_socket_configuration{"127.0.0.1", port};
  udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", quint16(port + 1)};
  specif.configuration.transport = udp;
  settings.deviceSpecificSettings = QVariant::fromValue(specif);
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Explorer::Command::LoadDevice{devices, Device::Node{settings, nullptr}});
  score::test::settle();

  Device::Node* dev{};
  for(auto& n : devices.rootNode())
    if(n.displayName() == "OSC")
      dev = &n;
  REQUIRE(dev);
  for(const QString name : {"in", "count", "heard"})
  {
    Device::AddressSettings leaf;
    leaf.name = name;
    leaf.value = 0.f;
    leaf.ioType = ossia::access_mode::BI;
    devices.updateProxy.addAddress(Device::NodePath{*dev}, leaf, dev->childCount());
  }
  score::test::settle();
  auto* device = devices.list().findDevice("OSC");
  REQUIRE(device);
  REQUIRE(device->getDevice());
  return *device->getDevice();
}

State::AddressAccessor address(const QString& name)
{
  return State::AddressAccessor{State::Address{"OSC", {name}}};
}
}

TEST_CASE(
    "A script replaced by one of the other kind stops writing, and only that",
    "[js][execution][ports]")
{
#if !defined(SCORE_HAS_GPU_JS)
  SKIP("Javascript GPU execution is required");
#endif
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dev = make_device(*doc);
    const auto param = [&](const char* name) -> ossia::net::parameter_base& {
      auto* n = ossia::net::find_node(dev.get_root_node(), name);
      REQUIRE(n);
      REQUIRE(n->get_parameter());
      return *n->get_parameter();
    };
    auto& in = param("/in");
    auto& count = param("/count");
    auto& heard = param("/heard");

    const auto add_script = [&](const QString& script, const QString& out) {
      auto* proc = score::test::add_process(*doc, js_uuid, {});
      REQUIRE(proc);
      auto& js = static_cast<JS::ProcessModel&>(*proc);
      REQUIRE(js.setProgram({script, {}}).valid);
      js.programChanged();
      js.inlets()[0]->setAddress(address("in"));
      js.outlets()[0]->setAddress(address(out));
      return &js;
    };
    auto& js = *add_script(counter, "count");
    // Listens to the same address
    add_script(forward, "heard");
    score::test::settle();

    float sent = 0.f;
    const auto other_listener_hears = [&] {
      sent += 1.f;
      in.push_value(sent);
      return score::test::spin_until(
          [&] { return ossia::convert<float>(heard.value()) == sent; }, 5000);
    };
    const auto writes = [&](int ms) {
      count.push_value(-1.f);
      return score::test::spin_until(
          [&] { return ossia::convert<float>(count.value()) > 0.f; }, ms);
    };

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    CHECK(writes(10000));
    CHECK(other_listener_hears());

    for(int round = 0; round < 2; round++)
    {
      CAPTURE(round);
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new JS::EditScript{js, JS::QmlSource{texture, {}}, doc->context()});
      REQUIRE(js.isGpu());
      // The ticks after this one have run the edit
      CHECK(other_listener_hears());
      CHECK(!writes(300));
      CHECK(other_listener_hears());

      doc->commandStack().undo();
      REQUIRE(!js.isGpu());
      CHECK(writes(5000));
      CHECK(other_listener_hears());
    }

    exec.request_stop();
    score::test::settle();
  });
}
