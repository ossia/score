// States added to an event, removed from it, or taken to another event, while
// the score plays. The audio thread goes through the processes of the events:
// they change in the execution commands only, each state with its own.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Automation/AutomationModel.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <Scenario/Commands/Event/SplitEvent.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Commands/Scenario/Merge/MergeEvents.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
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
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Stepper.hpp>

#include <bit>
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
    "While playing, the room of an event is made before what is added to it",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Playing p{*doc};
    CommandDispatcher<> disp{doc->context().commandStack};

    // The room made is a power of two; what the list takes by itself, on the
    // audio thread, is not
    const auto check = [&](std::size_t size) {
      run_exec(p.plug);
      const auto& in_event = p.event()->get_time_processes();
      CHECK(in_event.size() == size);
      CHECK(in_event.capacity() == std::bit_ceil(size));
    };
    Id<Scenario::StateModel> last;
    for(std::size_t size = 2; size <= 9; size++)
    {
      last = p.addState(0.1 * size);
      check(size);
    }
    for(std::size_t size = 10; size <= 18; size++)
    {
      disp.submit(new Scenario::Command::AddStateProcessToState{
          p.scenar.states.at(last),
          Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), QString{}});
      check(size);
    }

    // For what the event has, not for each change
    for(int i = 0; i < 40; i++)
    {
      doc->commandStack().undo();
      doc->commandStack().redo();
    }
    check(18);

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

namespace
{
struct Branch
{
  Id<Scenario::IntervalModel> interval;
  Id<Scenario::StateModel> state;
  Id<Scenario::EventModel> event;
};

Branch
addBranch(score::Document& doc, const Id<Scenario::StateModel>& from, double s, double y)
{
  auto cmd = new Scenario::Command::CreateInterval_State_Event_TimeSync{
      score::test::base_scenario(doc), from, TimeVal::fromMsecs(1000. * s), y, false};
  Branch b{cmd->createdInterval(), cmd->createdState(), cmd->createdEvent()};
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  return b;
}

Id<Scenario::StateModel>
addState(score::Document& doc, const Id<Scenario::EventModel>& ev, double y)
{
  auto cmd = new Scenario::Command::CreateState{score::test::base_scenario(doc), ev, y};
  const auto id = cmd->createdState();
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  return id;
}

/** From the start: `to` until 2 s, and `other` until 3 s. In the event at 2 s,
 * the state `second` starts `next`, which ends at 4 s; `third` starts nothing.
 * `after` goes from the end of `other` to 5 s. */
struct Branches
{
  score::Document& doc;
  Scenario::ProcessModel& scenar = score::test::base_scenario(doc);
  Id<Scenario::StateModel> start = *scenar.startEvent().states().begin();
  Branch to = addBranch(doc, start, 2., 0.2);
  Id<Scenario::StateModel> second = addState(doc, to.event, 0.4);
  Id<Scenario::StateModel> third = addState(doc, to.event, 0.6);
  Branch next = addBranch(doc, second, 4., 0.4);
  Branch other
      = addBranch(doc, addState(doc, scenar.startEvent().id(), 0.8), 3., 0.8);
  Branch after = addBranch(doc, other.state, 5., 0.8);
};

//! The scenario's ticks also run where the test says so
struct Ticking : Playing
{
  Branches b;
  Execution::ScenarioComponentBase& comp;
  std::shared_ptr<ossia::scenario> ossia_scenar;
  double at{};

  explicit Ticking(Branches br)
      : Playing{br.doc}
      , b{br}
      , comp{*score::findComponent<Execution::ScenarioComponentBase>(
            scenar.components())}
      , ossia_scenar{std::dynamic_pointer_cast<ossia::scenario>(comp.OSSIAProcessPtr())}
  {
    REQUIRE(ossia_scenar);
    audio([&] { ossia_scenar->start(); });
  }

  ~Ticking()
  {
    audio([&] { ossia_scenar->stop(); });
    plug.clear();
    settle();
  }

  template <typename F>
  static void audio(F f)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    f();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  ossia::time_value date(double s) const
  {
    return plug.context().time(TimeVal::fromMsecs(1000. * s));
  }

  void playTo(double s)
  {
    run_exec(plug);
    audio([&] {
      for(; at < s; at += 0.125)
        ossia_scenar->state(ossia::simple_token_request{date(at), date(at + 0.125)});
    });
  }

  void submit(score::Command* cmd)
  {
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  }

  std::shared_ptr<ossia::time_event> event(const Id<Scenario::EventModel>& id) const
  {
    return comp.events().at(id)->OSSIAEvent();
  }
  std::shared_ptr<ossia::time_event> eventOf(const Id<Scenario::StateModel>& id) const
  {
    return event(scenar.states.at(id).eventId());
  }
  ossia::time_interval& interval(const Id<Scenario::IntervalModel>& id) const
  {
    return *comp.intervals().at(id)->OSSIAInterval();
  }

  //! Whether the state was sent since the last call
  bool sent(const Id<Scenario::StateModel>& id) const
  {
    auto& n = *component(id).node();
    const bool r = n.enabled();
    n.disable();
    return r;
  }

  //! Everything is where the document says, and nowhere else
  void check()
  {
    run_exec(plug);
    for(auto& st : scenar.states)
      for(auto& ev : scenar.events)
      {
        auto oev = event(ev.id());
        INFO("state " << st.id().val() << ", event " << ev.id().val());
        CHECK(
            ossia::count_if(
                oev->get_time_processes(),
                [&](auto& p) { return p->node == component(st.id()).node(); })
            == (st.eventId() == ev.id() ? 1 : 0));
      }
    for(auto& itv : scenar.intervals)
    {
      INFO("interval " << itv.id().val());
      auto& oitv = interval(itv.id());
      CHECK(&oitv.get_start_event() == eventOf(itv.startState()).get());
      CHECK(&oitv.get_end_event() == eventOf(itv.endState()).get());
      const auto is = [&](auto& p) { return p.get() == &oitv; };
      for(auto& ev : scenar.events)
      {
        auto oev = event(ev.id());
        const bool starts = oev == eventOf(itv.startState());
        const bool ends = oev == eventOf(itv.endState());
        CHECK(ossia::count_if(oev->next_time_intervals(), is) == (starts ? 1 : 0));
        CHECK(ossia::count_if(oev->previous_time_intervals(), is) == (ends ? 1 : 0));
      }
    }
  }
};

enum class Change
{
  Split,
  SplitWhole,
};

score::Command* split(const Branches& b, Change c)
{
  if(c == Change::SplitWhole)
    return new Scenario::Command::SplitWholeEvent{b.scenar.events.at(b.to.event)};
  return new Scenario::Command::SplitEvent{b.scenar, b.to.event, {b.second}};
}
}

TEST_CASE(
    "While playing, what an event has follows its split, undone and redone",
    "[scenario][execution][state]")
{
  const auto change = GENERATE(Change::Split, Change::SplitWhole);
  const int steps = GENERATE(1, 2, 3);
  const bool late = GENERATE(false, true);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    INFO("change " << int(change) << ", steps " << steps << ", late " << late);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Ticking t{Branches{*doc}};
    t.check();
    t.playTo(late ? 2.5 : 1.);
    CHECK(t.sent(t.b.second) == late);
    CHECK(t.sent(t.b.third) == late);
    CHECK(t.interval(t.b.next.interval).running() == late);

    auto& stack = doc->commandStack();
    t.submit(split(t.b, change));
    const auto part = t.scenar.states.at(t.b.second).eventId();
    REQUIRE(part != t.b.to.event);
    std::weak_ptr<ossia::time_event> removed = t.event(part);
    t.check();
    if(steps > 1)
    {
      stack.undo();
      REQUIRE(t.scenar.states.at(t.b.second).eventId() == t.b.to.event);
      t.check();
      // The event that was removed is freed, and not on the audio thread
      CHECK(!removed.expired());
      CHECK(score::test::spin_until([&] { return removed.expired(); }));
    }
    if(steps > 2)
    {
      stack.redo();
      t.check();
    }

    // Sent once, and what follows goes on
    t.playTo(3.5);
    CHECK(t.sent(t.b.second) == !late);
    CHECK(t.sent(t.b.third) == !late);
    CHECK(t.interval(t.b.next.interval).running());
    CHECK(t.interval(t.b.next.interval).get_date() == t.date(1.5));
    CHECK(!t.sent(t.b.next.state));
    t.playTo(4.5);
    CHECK(!t.interval(t.b.next.interval).running());
    CHECK(t.sent(t.b.next.state));
    CHECK(!t.sent(t.b.second));
  });
}

TEST_CASE(
    "While playing, what an event has comes back when a split made before is undone",
    "[scenario][execution][state]")
{
  const auto change = GENERATE(Change::Split, Change::SplitWhole);
  const bool late = GENERATE(false, true);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    INFO("change " << int(change) << ", late " << late);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const Branches b{*doc};
    CommandDispatcher<>{doc->context().commandStack}.submit(split(b, change));
    Ticking t{b};
    t.check();
    t.playTo(late ? 2.5 : 1.);
    CHECK(t.sent(b.second) == late);
    CHECK(t.sent(b.third) == late);

    std::weak_ptr<ossia::time_event> removed = t.eventOf(b.second);
    doc->commandStack().undo();
    t.check();
    CHECK(score::test::spin_until([&] { return removed.expired(); }));

    t.playTo(3.5);
    CHECK(t.sent(b.second) == !late);
    CHECK(t.sent(b.third) == !late);
    CHECK(t.interval(b.next.interval).running());
    CHECK(t.interval(b.next.interval).get_date() == t.date(1.5));
    t.playTo(4.5);
    CHECK(!t.interval(b.next.interval).running());
    CHECK(t.sent(b.next.state));
  });
}

TEST_CASE(
    "While playing, what an event has follows its merge, undone and redone",
    "[scenario][execution][state]")
{
  const int steps = GENERATE(1, 2, 3);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    INFO("steps " << steps);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Ticking t{Branches{*doc}};
    t.playTo(1.);

    auto& stack = doc->commandStack();
    t.submit(
        new Scenario::Command::MergeEvents{t.scenar, t.b.other.event, t.b.to.event});
    REQUIRE(t.scenar.states.at(t.b.other.state).eventId() == t.b.to.event);
    t.check();
    if(steps > 1)
    {
      stack.undo();
      REQUIRE(t.scenar.states.at(t.b.other.state).eventId() == t.b.other.event);
      t.check();
    }
    if(steps > 2)
    {
      stack.redo();
      t.check();
    }

    const bool merged = steps != 2;
    t.playTo(2.5);
    CHECK(t.sent(t.b.second));
    CHECK(t.sent(t.b.other.state) == merged);
    CHECK(t.interval(t.b.after.interval).running() == merged);
    t.playTo(3.5);
    CHECK(t.sent(t.b.other.state) == !merged);
    CHECK(t.interval(t.b.after.interval).running());
  });
}

TEST_CASE(
    "While playing, an event merged into one that has happened is not sent late",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Ticking t{Branches{*doc}};
    t.playTo(2.5);
    REQUIRE(t.interval(t.b.other.interval).running());
    CHECK(t.sent(t.b.second));

    t.submit(
        new Scenario::Command::MergeEvents{t.scenar, t.b.other.event, t.b.to.event});
    t.check();
    t.playTo(3.5);
    CHECK(!t.sent(t.b.other.state));
    CHECK(!t.interval(t.b.after.interval).running());
    // It would have ended before now, and does not make the event happen again
    CHECK(!t.interval(t.b.other.interval).running());
    CHECK(!t.sent(t.b.second));
    CHECK(t.interval(t.b.next.interval).running());
    CHECK(t.interval(t.b.next.interval).get_date() == t.date(1.5));
  });
}

TEST_CASE(
    "The message of a state is sent when a split is undone while playing",
    "[scenario][execution][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    makeDevice(*doc);
    const Branches b{*doc};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::AddMessagesToState{
        b.scenar.states.at(b.second),
        State::MessageList{
            {State::AddressAccessor{State::Address{"OSC", {"second"}}}, 0.5f}}});
    settle();
    auto* dev = doc->context()
                    .plugin<Explorer::DeviceDocumentPlugin>()
                    .list()
                    .findDevice("OSC");
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto* node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/second");
    REQUIRE(node);
    REQUIRE(node->get_parameter());
    const auto value = [&] { return node->get_parameter()->value(); };

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    disp.submit(split(b, Change::Split));
    exec.request_play_global(true);
    settle();
    doc->commandStack().undo();
    REQUIRE(value() == ossia::value{0.f});
    CHECK(score::test::spin_until([&] { return value() == ossia::value{0.5f}; }));
    exec.request_stop();
    settle();
  });
}

TEST_CASE(
    "A box that plays is played from a date at the next beat",
    "[integration][execution][quantization]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.4);
    auto& box
        = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.4});
    m.commit();

    score::test::Stepper play{*doc};
    auto comp
        = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
    REQUIRE(comp);
    const double rate = play.plug.context().execState->sampleRate;
    const auto ticks = [&](double seconds) {
      for(int i = 0; i < int(seconds * rate / play.frames); i++)
        play.tick();
    };
    const auto date = [&] {
      const auto it = comp->intervals().find(box.id());
      REQUIRE(it != comp->intervals().end());
      return double(it->second->OSSIAInterval()->get_date().impl)
             / ossia::flicks_per_second<double>;
    };
    ticks(0.1);
    comp->playIntervalFrom(box, TimeVal::fromMsecs(6000), 4.);
    // 120 bpm: half a second
    ticks(0.35);
    CHECK(date() < 0.5);
    ticks(0.1);
    CHECK(date() > 6.);
    CHECK(date() < 6.1);

    // Without a grid, at once
    comp->playIntervalFrom(box, TimeVal::fromMsecs(3000));
    ticks(0.05);
    CHECK(date() >= 3.);
    CHECK(date() < 3.1);
  });
}
