// Many processes added to a box at once, as the takes of a recording: what the
// box shows and what its start state plays end up as when they are added one
// at a time.
//
// What has to hold, with the box shown:
//  - its slots, headers, footers and layers are where they are when the same
//    processes are added one command at a time; undo and redo too;
//  - while playing, its start state sends what the state holds, as converted
//    afresh: what the processes start from and the messages added in the
//    same step, and no longer what an undo removed.

#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/State/MessageNode.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/editor/state/state.hpp>
#include <ossia/network/base/osc_address.hpp>

#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>

#include "../unit/AllocCounter.hpp"

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
using score::test::settle;

const Scenario::TemporalIntervalPresenter*
presenterOf(score::Document& doc, const Scenario::IntervalModel& box)
{
  auto* presenter
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  if(!presenter)
    return nullptr;
  for(auto* item : presenter->view().scene().items())
    if(auto* v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
       v && &v->presenter().model() == &box)
      return &v->presenter();
  return nullptr;
}

//! Where each part of the box's rack is, in the box
struct Layout
{
  double height{};
  std::vector<int> slotIndices;
  std::vector<QPointF> headers, footers;
  std::vector<std::vector<int>> layers; // the index of each layer's process
  std::vector<QRectF> layerRects;
  std::vector<double> layerZ;
};

void checkSame(const Layout& got, const Layout& expected)
{
  CHECK(got.height == expected.height);
  CHECK(got.slotIndices == expected.slotIndices);
  REQUIRE(got.headers.size() == expected.headers.size());
  for(std::size_t i = 0; i < got.headers.size(); i++)
  {
    INFO("slot " << i);
    CHECK(got.headers[i] == expected.headers[i]);
    CHECK(got.footers[i] == expected.footers[i]);
    CHECK(got.layers[i] == expected.layers[i]);
  }
  REQUIRE(got.layerRects.size() == expected.layerRects.size());
  for(std::size_t i = 0; i < got.layerRects.size(); i++)
  {
    INFO("layer " << i);
    CHECK(got.layerRects[i] == expected.layerRects[i]);
    CHECK(got.layerZ[i] == expected.layerZ[i]);
  }
}

Layout layoutOf(
    const Scenario::TemporalIntervalPresenter& p, const Scenario::IntervalModel& box,
    const std::vector<const Process::ProcessModel*>& order)
{
  Layout l;
  l.height = p.view()->height();
  for(const auto& slot : p.getSlots())
  {
    auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot);
    REQUIRE(s);
    l.slotIndices.push_back(s->header->slotIndex());
    l.headers.push_back(s->header->pos());
    l.footers.push_back(s->footer->pos());
    auto& indices = l.layers.emplace_back();
    for(const auto& ld : s->layers)
    {
      const auto it = std::find(order.begin(), order.end(), &ld.model());
      REQUIRE(it != order.end());
      indices.push_back(int(it - order.begin()));
      auto* v = ld.mainView();
      REQUIRE(v);
      l.layerRects.push_back(v->mapRectToItem(p.view(), v->boundingRect()));
      l.layerZ.push_back(v->zValue());
    }
  }
  return l;
}

//! Every other process in a slot of its own, the others in the first one
void addProcess(
    Scenario::Command::Macro& m, const Scenario::IntervalModel& box, int i,
    std::vector<const Process::ProcessModel*>& order)
{
  const auto key = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
  Process::ProcessModel* p{};
  if(i % 2)
  {
    p = m.createProcess(box, key, {}, QPointF{});
    REQUIRE(p);
    m.addLayerInNewSlot(box, *p);
  }
  else
  {
    p = m.createProcessInNewSlot(box, key, {});
    REQUIRE(p);
  }
  order.push_back(p);
}

quint16 freeUdpPort()
{
  QUdpSocket s;
  s.bind(QHostAddress::LocalHost, 0);
  return s.localPort();
}

//! An OSC device with the addresses /a/0 ... /a/<count-1> and /b/0 ...
void makeDevice(score::Document& doc, int count)
{
  const auto& ctx = score::GUIAppContext();
  auto& devices = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  Device::ProtocolFactory* fact{};
  for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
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
  for(const QString group : {"a", "b"})
  {
    Device::AddressSettings as;
    as.name = group;
    devices.updateProxy.addAddress(Device::NodePath{*dev}, as, dev->childCount());
    Device::Node* g{};
    for(auto& n : *dev)
      if(n.displayName() == group)
        g = &n;
    REQUIRE(g);
    for(int i = 0; i < count; i++)
    {
      Device::AddressSettings leaf;
      leaf.name = QString::number(i);
      leaf.value = 0.f;
      leaf.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(Device::NodePath{*g}, leaf, i);
    }
  }
}

State::Address addr(const QString& group, int i)
{
  return State::Address{"OSC", {group, QString::number(i)}};
}

//! The addresses a state sends, as /a/0
std::vector<std::string> sent(const ossia::state& s)
{
  std::vector<std::string> r;
  for(const auto& e : s)
    if(auto m = ossia::get_if<ossia::message>(&e))
      r.push_back(ossia::net::osc_parameter_string(m->dest.address()));
  std::sort(r.begin(), r.end());
  return r;
}
}

TEST_CASE(
    "A box shows the layers a macro adds as when they are added one at a time",
    "[scenario][layout]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* single{};
    Scenario::IntervalModel* batch{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      single = &m.createBox(scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(6000), 0.1);
      batch = &m.createBox(scenar, TimeVal::fromMsecs(7000), TimeVal::fromMsecs(12000), 0.5);
      m.commit();
    }
    settle();
    auto* singleView = presenterOf(*doc, *single);
    auto* batchView = presenterOf(*doc, *batch);
    REQUIRE(singleView);
    REQUIRE(batchView);

    // More than a command lays out at once
    constexpr int count = 60;
    std::vector<const Process::ProcessModel*> singleOrder, batchOrder;
    for(int i = 0; i < count; i++)
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      addProcess(m, *single, i, singleOrder);
      if(i == 0)
        m.showRack(*single);
      m.commit();
      settle(1);
    }
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      for(int i = 0; i < count; i++)
      {
        addProcess(m, *batch, i, batchOrder);
        if(i == 0)
          m.showRack(*batch);
      }
      m.commit();
    }
    settle();

    const auto reference = layoutOf(*singleView, *single, singleOrder);
    REQUIRE(reference.headers.size() == count / 2 + 1);
    // Laid out: one slot under the other
    for(std::size_t i = 1; i < reference.headers.size(); i++)
      CHECK(reference.headers[i].y() > reference.footers[i - 1].y());
    checkSame(layoutOf(*batchView, *batch, batchOrder), reference);

    // Undone and redone at once
    std::vector<Id<Process::ProcessModel>> batchIds;
    for(auto* p : batchOrder)
      batchIds.push_back(p->id());
    doc->commandStack().undo();
    settle();
    CHECK(batchView->getSlots().empty());
    doc->commandStack().redo();
    settle();
    // The processes are made again, with the same ids
    for(auto& p : batchOrder)
      p = &batch->processes.at(batchIds[&p - batchOrder.data()]);
    checkSame(layoutOf(*batchView, *batch, batchOrder), reference);
  });
}

TEST_CASE(
    "While playing, a box's start state sends what it holds after a macro adds to it",
    "[scenario][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    constexpr int count = 40;
    makeDevice(*doc, count);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(6000), 0.3);
      m.commit();
    }
    auto& state = Scenario::startState(*box, scenar);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddMessagesToState{
            state, State::MessageList{{State::AddressAccessor{addr("a", 0)}, 0.5f}}});
    settle();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    auto* comp = score::findComponent<Execution::StateComponent>(state.components());
    REQUIRE(comp);
    REQUIRE(comp->node());
    const auto fresh = [&] {
      return Engine::score_to_ossia::state(
          state, *plug.context().execState, Engine::score_to_ossia::StatePlay::Execution);
    };
    const auto played = [&] {
      settle();
      score::test::run_exec(plug);
      return comp->node()->data;
    };
    CHECK(sent(played()) == std::vector<std::string>{"/a/0"});

    // In one step: an automation of each /a and a message to each /b
    std::vector<const Process::ProcessModel*> autos;
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      for(int i = 0; i < count; i++)
      {
        auto* p = m.createProcessInNewSlot(
            *box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
        REQUIRE(p);
        m.submit(new Automation::InitAutomation{
            *static_cast<Automation::ProcessModel*>(p),
            State::AddressAccessor{addr("a", i)}, 0., 1., {}});
        m.addMessages(state, {{State::AddressAccessor{addr("b", i)}, float(i)}});
        autos.push_back(p);
      }
      m.commit();
    }
    std::vector<std::string> bs;
    for(int i = 0; i < count; i++)
    {
      bs.push_back("/a/" + std::to_string(i));
      bs.push_back("/b/" + std::to_string(i));
    }
    std::sort(bs.begin(), bs.end());
    {
      const auto now = played();
      CHECK(now == fresh());
      CHECK(sent(now) == bs);
    }

    // The state holds what each automation starts with, from it
    {
      const auto& root = state.messages().rootNode();
      for(int i = 0; i < count; i++)
      {
        INFO("/a/" << i);
        auto* n = Process::try_getNodeFromAddress(
            const_cast<Process::MessageNode&>(root), State::AddressAccessor{addr("a", i)});
        REQUIRE(n);
        const auto& following = n->values.followingProcessValues;
        REQUIRE(following.size() == 1);
        CHECK(following.front().process == autos[i]->id());
        CHECK(n->values.userValue.has_value() == (i == 0));
      }
    }

    doc->commandStack().undo();
    {
      const auto now = played();
      CHECK(now == fresh());
      CHECK(sent(now) == std::vector<std::string>{"/a/0"});
    }
    doc->commandStack().redo();
    {
      const auto now = played();
      CHECK(now == fresh());
      CHECK(sent(now) == bs);
    }
    plug.clear();
    settle();
  });
}

namespace
{
//! The pending execution commands run as the audio tick runs them: each one
//! is kept afterwards, as the tick hands it to the GC queue. Returns the
//! frees the commands made while they ran.
int runExecCountingFrees(Execution::DocumentPlugin& plug)
{
  std::vector<Execution::ExecutionCommand> retired;
  int frees = 0;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  Execution::ExecutionCommand c;
  while(plug.context().executionQueue.try_dequeue(c))
  {
    {
      alloc_counter::scope count;
      c();
      frees += count.frees();
    }
    retired.push_back(std::move(c));
  }
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  return frees;
}
}

TEST_CASE(
    "While playing, a macro's changes of a state reach its node together, at once",
    "[scenario][execution][rt]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    constexpr int count = 40;
    makeDevice(*doc, count);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(6000), 0.3);
      m.commit();
    }
    auto& state = Scenario::startState(*box, scenar);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddMessagesToState{
            state, State::MessageList{{State::AddressAccessor{addr("a", 0)}, 0.5f}}});
    settle();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    settle();
    score::test::run_exec(plug);
    auto* comp = score::findComponent<Execution::StateComponent>(state.components());
    REQUIRE(comp);
    REQUIRE(comp->node());
    CHECK(sent(comp->node()->data) == std::vector<std::string>{"/a/0"});

    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      for(int i = 0; i < count; i++)
        m.addMessages(state, {{State::AddressAccessor{addr("b", i)}, float(i)}});
      m.commit();
    }
    std::vector<std::string> all{"/a/0"};
    for(int i = 0; i < count; i++)
      all.push_back("/b/" + std::to_string(i));
    std::sort(all.begin(), all.end());

    // The next tick, before the event loop runs again: the whole macro, and
    // the state it replaces is freed with the command, not by it
    CHECK(runExecCountingFrees(plug) == 0);
    CHECK(sent(comp->node()->data) == all);

    // An undo too
    doc->commandStack().undo();
    CHECK(runExecCountingFrees(plug) == 0);
    CHECK(sent(comp->node()->data) == std::vector<std::string>{"/a/0"});

    plug.clear();
    settle();
  });
}
