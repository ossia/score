// States added to an event, and removed from it, while the score plays. The
// audio thread goes through the processes of the events: they change in the
// execution commands only, each state with its own.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Automation/AutomationModel.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Stepper.hpp>

#include <vector>

namespace
{
using score::test::run_exec;
using score::test::settle;

quint16 freeUdpPort()
{
  QUdpSocket s;
  s.bind(QHostAddress::LocalHost, 0);
  return s.localPort();
}

//! An OSC device with the addresses /first and /second, which are 0
void makeDevice(score::Document& doc)
{
  auto& devices = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  Device::ProtocolFactory* fact{};
  for(auto& f : score::GUIAppContext().interfaces<Device::ProtocolFactoryList>())
    if(f.prettyName() == "OSC")
      fact = &f;
  REQUIRE(fact);
  auto settings = fact->defaultSettings();
  settings.name = "OSC";
  Protocols::OSCSpecificSettings specif;
  const quint16 port = freeUdpPort();
  ossia::net::udp_configuration udp;
  udp.local = ossia::net::inbound_socket_configuration{"127.0.0.1", port};
  udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", quint16(port + 1)};
  specif.configuration.transport = udp;
  settings.deviceSpecificSettings = QVariant::fromValue(specif);
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Explorer::Command::LoadDevice{devices, Device::Node{settings, nullptr}});
  settle();

  Device::Node* dev{};
  for(auto& n : devices.rootNode())
    if(n.displayName() == "OSC")
      dev = &n;
  REQUIRE(dev);
  for(const QString name : {"first", "second"})
  {
    Device::AddressSettings leaf;
    leaf.name = name;
    leaf.value = 0.f;
    leaf.ioType = ossia::access_mode::BI;
    devices.updateProxy.addAddress(Device::NodePath{*dev}, leaf, dev->childCount());
  }
}

struct Playing
{
  score::Document& doc;
  Scenario::ProcessModel& scenar = score::test::base_scenario(doc);
  Execution::DocumentPlugin& plug = doc.context().plugin<Execution::DocumentPlugin>();

  //! The commands run where the test says so: there is no audio thread
  explicit Playing(score::Document& d)
      : doc{d}
  {
    plug.reload(true, score::test::base_interval(doc));
    at_start = nodes();
    run_exec(plug);
  }

  //! Before any command
  std::vector<ossia::graph_node*> at_start;

  std::shared_ptr<ossia::time_event> event() const
  {
    auto* comp
        = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
    REQUIRE(comp);
    auto ev = comp->events().at(scenar.startEvent().id())->OSSIAEvent();
    REQUIRE(ev);
    return ev;
  }

  //! The nodes of what the event runs
  std::vector<ossia::graph_node*> nodes() const
  {
    std::vector<ossia::graph_node*> r;
    for(auto& p : event()->get_time_processes())
      r.push_back(p->node.get());
    return r;
  }

  const Execution::StateComponent& component(const Id<Scenario::StateModel>& id) const
  {
    auto* c = score::findComponent<Execution::StateComponent>(
        scenar.states.at(id).components());
    REQUIRE(c);
    return *c;
  }

  Id<Scenario::StateModel> addState(double y)
  {
    auto cmd = new Scenario::Command::CreateState{scenar, scenar.startEvent().id(), y};
    const auto id = cmd->createdState();
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
    return id;
  }
};

using Nodes = std::vector<ossia::graph_node*>;
}

TEST_CASE(
    "While playing, a state is added to its event by an execution command",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Playing p{*doc};
    const auto before = p.nodes();
    REQUIRE(before.size() == 1);

    const auto id = p.addState(0.8);
    auto* added = p.component(id).node().get();
    REQUIRE(added);
    // The audio thread may be going through them
    CHECK(p.nodes() == before);
    run_exec(p.plug);
    CHECK(p.nodes() == Nodes{before[0], added});

    p.plug.clear();
    settle();
  });
}

TEST_CASE(
    "The states there before playing are in their event before the first tick",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto create = new Scenario::Command::CreateState{scenar, scenar.startEvent().id(), 0.8};
    const auto second = create->createdState();
    disp.submit(create);
    disp.submit(new Scenario::Command::AddStateProcessToState{
        scenar.states.at(second),
        Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), QString{}});
    REQUIRE(scenar.states.at(second).stateProcesses.size() == 1);

    // Two states, and the process in one of them: nothing is left to add, and
    // to allocate, in the first tick
    Playing p{*doc};
    CHECK(p.at_start.size() == 3);
    CHECK(ossia::contains(p.at_start, p.component(second).node().get()));
    CHECK(p.nodes() == p.at_start);

    p.plug.clear();
    settle();
  });
}

TEST_CASE(
    "While playing, removing a state leaves the others of its event",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Playing p{*doc};
    const auto before = p.nodes();
    REQUIRE(before.size() == 1);
    auto& stack = doc->commandStack();

    const auto id = p.addState(0.8);
    run_exec(p.plug);
    const auto both = p.nodes();
    REQUIRE(both.size() == 2);
    stack.undo();
    // The audio thread may be going through them
    CHECK(p.nodes() == both);
    run_exec(p.plug);
    CHECK(p.nodes() == before);

    // There and gone before the audio thread runs
    stack.redo();
    stack.undo();
    run_exec(p.plug);
    CHECK(p.nodes() == before);

    // Gone and there again
    stack.redo();
    run_exec(p.plug);
    stack.undo();
    stack.redo();
    run_exec(p.plug);
    CHECK(p.nodes() == Nodes{before[0], p.component(id).node().get()});

    p.plug.clear();
    settle();
  });
}

TEST_CASE(
    "A state whose command never ran goes with the execution",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    std::weak_ptr<ossia::graph_node> added;
    {
      Playing p{*doc};
      added = p.component(p.addState(0.8)).node();
      REQUIRE(!added.expired());
      p.plug.clear();
    }
    settle();
    CHECK(added.expired());
  });
}

TEST_CASE(
    "The states there before playing are sent when their event happens",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    makeDevice(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto create = new Scenario::Command::CreateState{scenar, scenar.startEvent().id(), 0.8};
    const auto second = create->createdState();
    disp.submit(create);
    const auto first = *scenar.startEvent().states().begin();
    REQUIRE(first != second);
    const auto message = [&](const Id<Scenario::StateModel>& id, const QString& name) {
      disp.submit(new Scenario::Command::AddMessagesToState{
          scenar.states.at(id),
          State::MessageList{
              {State::AddressAccessor{State::Address{"OSC", {name}}}, 0.5f}}});
    };
    message(first, "first");
    message(second, "second");
    settle();

    auto* dev = doc->context()
                    .plugin<Explorer::DeviceDocumentPlugin>()
                    .list()
                    .findDevice("OSC");
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    const auto value = [&](const char* name) {
      auto* n = ossia::net::find_node(dev->getDevice()->get_root_node(), name);
      REQUIRE(n);
      REQUIRE(n->get_parameter());
      return n->get_parameter()->value();
    };
    REQUIRE(value("/first") == ossia::value{0.f});
    REQUIRE(value("/second") == ossia::value{0.f});

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    CHECK(score::test::spin_until([&] {
      return value("/first") == ossia::value{0.5f}
             && value("/second") == ossia::value{0.5f};
    }));
    exec.request_stop();
    settle();
  });
}
