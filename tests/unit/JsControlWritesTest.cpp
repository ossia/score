// The controls a script sets with Self.set reach the interface as their latest
// value, however long it takes to look at them: what waits is bounded, and what
// changes the controls afterwards is accepted again.
#include "AllocCounter.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExecutionContext.hpp>

#include <JS/Executor/ControlWrites.hpp>
#include <JS/Executor/ExecTree.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>

#include <QCoreApplication>
#include <QJSEngine>
#include <QtNumeric>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
using ossia::thread_type;

struct Script
{
  explicit Script(int count, int buttons = 0)
  {
    auto t = std::make_shared<JS::ExecTree>();
    t->execution = execution;
    JS::ExecTreeNode n;
    n.cls = JS::ExecTreeNode::Process;
    n.key = "fx";
    n.name = "fx";
    for(int i = 0; i < count + buttons; i++)
    {
      const auto name = QString::number(i);
      const Id<Process::Port> id{i};
      models.push_back(
          i < count ? std::make_unique<Process::ControlInlet>(name, id, nullptr)
                    : std::unique_ptr<Process::ControlInlet>(
                          std::make_unique<Process::ImpulseButton>(name, id, nullptr)));
      models.back()->setValue(0.f);
      JS::ExecTreePort p;
      p.name = name;
      p.type = "value";
      p.model = models.back().get();
      p.value = std::make_shared<ossia::value>(0.f);
      p.pendingSets = std::make_shared<int>(0);
      p.control = true;
      p.event = i >= count;
      n.inlets.push_back(std::move(p));
      QObject::connect(
          models.back().get(), &Process::ControlInlet::valueChanged, &context,
          [this, i](const ossia::value& v) { received.emplace_back(i, v); });
    }
    t->nodes.push_back(std::move(n));
    t->byKey.emplace("fx", 0);
    writes = std::make_shared<JS::ControlWrites>(models.size());
    t->writes = writes;
    tree = t;
    ossia::set_thread_pinned(thread_type::Audio, 0);
    view.update(t);
    view.beginTick();
    ossia::set_thread_pinned(thread_type::Ui, 0);
  }

  const JS::ExecTreePort& port(int i) const { return tree->nodes[0].inlets[i]; }

  void set(int i, double v)
  {
    ossia::set_thread_pinned(thread_type::Audio, 0);
    view.object("fx")->set(QJSValue(i), QJSValue(v));
    ossia::set_thread_pinned(thread_type::Ui, 0);
  }

  int interfaceTurn()
  {
    Execution::ExecutionCommand cmd;
    int n = 0;
    while(edition->try_dequeue(cmd))
    {
      cmd();
      n++;
    }
    return n;
  }

  int engineTurn()
  {
    ossia::set_thread_pinned(thread_type::Audio, 0);
    Execution::ExecutionCommand cmd;
    int n = 0;
    while(execution->try_dequeue(cmd))
    {
      cmd();
      n++;
    }
    ossia::set_thread_pinned(thread_type::Ui, 0);
    return n;
  }

  QJSEngine engine;
  QObject context;
  std::shared_ptr<Execution::EditionCommandQueue> edition
      = std::make_shared<Execution::EditionCommandQueue>(1024);
  std::shared_ptr<Execution::ExecutionCommandQueue> execution
      = std::make_shared<Execution::ExecutionCommandQueue>(1024);
  JS::ExecTreeView view{engine, "fx", edition, nullptr};
  std::vector<std::unique_ptr<Process::ControlInlet>> models;
  std::vector<std::pair<int, ossia::value>> received;
  std::shared_ptr<JS::ControlWrites> writes;
  std::shared_ptr<const JS::ExecTree> tree;
};

int argc = 1;
char arg0[] = "test";
char* argv[] = {arg0, nullptr};
}

TEST_CASE("The interface gets the latest value of a control, once", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{3};
  for(int i = 1; i <= 20000; i++)
  {
    s.set(0, i);
    s.set(2, -i);
    REQUIRE(*s.port(0).value == ossia::value{double(i)});
  }
  CHECK(*s.port(0).pendingSets != 0);

  CHECK(s.interfaceTurn() == 1);
  REQUIRE(s.received.size() == 2);
  CHECK(s.received[0].second == ossia::value{20000.});
  CHECK(s.received[1].second == ossia::value{-20000.});

  CHECK(s.engineTurn() == 1);
  CHECK(*s.port(0).pendingSets == 0);
  CHECK(*s.port(2).pendingSets == 0);

  s.set(0, 5.);
  CHECK(s.interfaceTurn() == 1);
  CHECK(s.models[0]->value() == ossia::value{5.});
  s.engineTurn();
  CHECK(*s.port(0).pendingSets == 0);
}

TEST_CASE("A burst before a bang delivers one change per interface turn", "[js][self]")
{
  QCoreApplication app{argc, argv};
  // As in the Self.set integration test, but control how often the interface
  // catches up: once per tick, or ten times while the script runs.
  for(const int batch : {1000, 100})
  {
    CAPTURE(batch);
    Script s{1, 1};
    for(int i = 1; i <= 50000; ++i)
    {
      const double v = i / 131072.;
      s.set(0, v);
      const bool bang = i % 1000 == 0;
      if(bang)
        s.set(1, i / 1000);
      if(i % batch != 0)
        continue;

      CHECK(s.interfaceTurn() == 1);
      REQUIRE(s.received.size() == (bang ? 2 : 1));
      CHECK(s.received[0].first == 0);
      CHECK(s.received[0].second == ossia::value{v});
      if(bang)
        CHECK(s.received[1].first == 1);
      s.received.clear();
      CHECK(s.engineTurn() == 1);
    }
    s.set(0, 0.75);
    CHECK(s.interfaceTurn() == 1);
    REQUIRE(s.received.size() == 1);
    CHECK(s.received[0].second == ossia::value{0.75});
    CHECK(s.engineTurn() == 1);
    CHECK(*s.port(0).pendingSets == 0);
    CHECK(*s.port(1).pendingSets == 0);
  }
}

TEST_CASE("Setting a number does not allocate on the audio thread", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{4, 1};
  for(int i = 0; i < 5; i++)
    s.set(i, 1.);
  s.interfaceTurn();
  s.engineTurn();

  ossia::set_thread_pinned(thread_type::Audio, 0);
  const ossia::value v{0.5f}, impulse{ossia::impulse{}};
  int allocations{}, frees{};
  {
    alloc_counter::scope scope;
    for(int i = 0; i < 10000; i++)
    {
      s.writes->write(s.port(i % 4), v);
      s.writes->write(s.port(4), impulse);
      s.writes->announce(s.edition, s.execution);
    }
    allocations = scope.allocations();
    frees = scope.frees();
  }
  ossia::set_thread_pinned(thread_type::Ui, 0);
  CHECK(allocations == 0);
  CHECK(frees == 0);
}

TEST_CASE("Impulses keep their number and their order with the values", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{2, 1};
  s.set(0, 1.);
  s.set(0, 2.);
  s.set(2, 1.);
  s.set(0, 3.);
  s.set(1, 9.);
  s.set(0, 4.);
  s.set(2, 1.);
  s.set(2, 1.);
  s.interfaceTurn();

  std::vector<int> ports;
  for(auto& [i, v] : s.received)
    ports.push_back(i);
  // A button that already has the value it is given does not say it again.
  REQUIRE(ports.size() >= 4);
  CHECK(ports[0] == 0);
  CHECK(s.received[0].second == ossia::value{2.});
  CHECK(ports[1] == 2);
  CHECK(ports[2] == 0);
  CHECK(s.received[2].second == ossia::value{4.});
  CHECK(ports[3] == 1);

  s.received.clear();
  ossia::set_thread_pinned(thread_type::Audio, 0);
  for(int i = 0; i < 100; i++)
    s.writes->write(s.port(2), ossia::impulse{});
  s.writes->announce(s.edition, s.execution);
  ossia::set_thread_pinned(thread_type::Ui, 0);
  s.interfaceTurn();
  CHECK(s.received.size() == 100);
  s.engineTurn();
  for(int i = 0; i < 3; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("Too many events keep the last value of every control", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{2, 2};
  for(int i = 1; i <= 5000; i++)
  {
    s.set(0, i);
    s.set(2, i);
    s.set(3, i);
  }
  s.set(1, 7.);
  s.interfaceTurn();
  CHECK(s.received.size() <= 4 + JS::ControlWrites::extraWrites);
  CHECK(s.models[0]->value() == ossia::value{5000.});
  CHECK(s.models[1]->value() == ossia::value{7.});
  CHECK(s.models[2]->value() == ossia::value{5000.});
  CHECK(s.models[3]->value() == ossia::value{5000.});
  s.engineTurn();
  for(int i = 0; i < 4; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("A full queue to the interface loses no value", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{1};
  ossia::set_thread_pinned(thread_type::Audio, 0);
  while(s.edition->try_enqueue([] {}))
    ;
  ossia::set_thread_pinned(thread_type::Ui, 0);
  s.set(0, 1.);
  s.interfaceTurn();
  CHECK(s.received.empty());
  ossia::set_thread_pinned(thread_type::Audio, 0);
  s.view.beginTick();
  ossia::set_thread_pinned(thread_type::Ui, 0);
  s.interfaceTurn();
  CHECK(s.models[0]->value() == ossia::value{1.});
}

TEST_CASE("Making room for more controls keeps the order of what is set", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{2, 1};
  s.set(0, 1.);
  s.set(2, 1.);
  s.set(0, 2.);
  s.writes->grow(100, s.execution);
  CHECK(s.received.size() == 3);
  CHECK(s.models[0]->value() == ossia::value{2.});
  s.set(1, 3.);
  s.set(0, 4.);
  s.interfaceTurn();
  CHECK(s.models[0]->value() == ossia::value{4.});
  CHECK(s.models[1]->value() == ossia::value{3.});
  s.engineTurn();
  for(int i = 0; i < 3; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("Two scripts that set one control share what waits", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{1};
  JS::ExecTreeView other{s.engine, "fx", s.edition, nullptr};
  ossia::set_thread_pinned(thread_type::Audio, 0);
  other.update(s.tree);
  other.beginTick();
  ossia::set_thread_pinned(thread_type::Ui, 0);
  const auto setOther = [&](double v) {
    ossia::set_thread_pinned(thread_type::Audio, 0);
    other.object("fx")->set(QJSValue(0), QJSValue(v));
    ossia::set_thread_pinned(thread_type::Ui, 0);
  };
  s.set(0, 1.);
  setOther(2.);
  s.set(0, 3.);
  CHECK(s.interfaceTurn() == 1);
  CHECK(s.models[0]->value() == ossia::value{3.});
  s.engineTurn();
  CHECK(*s.port(0).value == ossia::value{3.});
  CHECK(*s.port(0).pendingSets == 0);
}

TEST_CASE("Scripts on several threads agree with the interface on the last value", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{2, 1};
  constexpr int threads = 3, count = 20000;
  std::atomic_int running{threads};
  std::vector<std::thread> scripts;
  for(int t = 0; t < threads; t++)
    scripts.emplace_back([&, t] {
      ossia::set_thread_pinned(thread_type::Audio, t);
      for(int i = 1; i <= count; i++)
      {
        s.writes->write(s.port(0), std::to_string(t * count + i));
        s.writes->write(s.port(1), float(t * count + i));
        (void)s.writes->read(s.port(0));
        if(i % 1000 == 0)
          s.writes->write(s.port(2), ossia::impulse{});
        s.writes->announce(s.edition, s.execution);
      }
      running--;
    });
  while(running > 0)
    s.interfaceTurn();
  for(auto& t : scripts)
    t.join();
  s.interfaceTurn();
  s.engineTurn();
  CHECK(s.models[0]->value() == *s.port(0).value);
  CHECK(s.models[1]->value() == *s.port(1).value);
  int impulses = 0;
  for(auto& [i, v] : s.received)
    impulses += i == 2;
  CHECK(impulses == threads * count / 1000);
  for(int i = 0; i < 3; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("Reading an outlet costs the same however many its process has", "[js][self]")
{
  struct Node final : ossia::graph_node
  {
    explicit Node(int outlets)
    {
      for(int i = 0; i < outlets; i++)
        root_outputs().push_back(new ossia::value_outlet);
    }
    std::string label() const noexcept override { return "outlets"; }
  };
  QCoreApplication app{argc, argv};
  ossia::set_thread_pinned(thread_type::Ui, 0);
  const auto cost = [&](int outlets) {
    Script s{1};
    auto node = std::make_shared<Node>(outlets);
    auto t = std::make_shared<JS::ExecTree>(*s.tree);
    JS::ExecTreePort p;
    p.name = "out";
    p.type = "value";
    p.value = std::make_shared<ossia::value>();
    p.outlet = node->root_outputs().back();
    p.outlet->target<ossia::value_port>()->write_value(4.f, 0);
    t->nodes[0].node = node;
    t->nodes[0].outlets.push_back(p);
    ossia::set_thread_pinned(thread_type::Audio, 0);
    s.view.update(t);
    auto self = s.view.object("fx");
    const QJSValue name{"out"};
    CHECK(self->get(name).toNumber() == 4.);
    int allocations{};
    {
      alloc_counter::scope scope;
      for(int i = 0; i < 100; i++)
        self->get(name);
      allocations = scope.allocations();
    }
    ossia::set_thread_pinned(thread_type::Ui, 0);
    return allocations;
  };
  const int one = cost(1);
  INFO(one << " allocations for 100 reads with one outlet");
  CHECK(cost(5) == one);
  CHECK(cost(40) == one);
}

TEST_CASE("A control that disappears or throws releases its mark", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{3};
  QObject::connect(
      s.models[1].get(), &Process::ControlInlet::valueChanged, &s.context,
      [](const ossia::value&) { throw std::runtime_error("refused"); });
  for(int i = 0; i < 3; i++)
    s.set(i, 1.);
  s.models[0].reset();
  s.interfaceTurn();
  CHECK(s.models[2]->value() == ossia::value{1.});
  s.engineTurn();
  for(int i = 0; i < 3; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("Values set while the interface reads them all arrive in the end", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{4, 1};
  constexpr int count = 50000;
  std::atomic_bool done{};
  std::thread audio{[&] {
    ossia::set_thread_pinned(thread_type::Audio, 0);
    Execution::ExecutionCommand cmd;
    for(int i = 1; i <= count; i++)
    {
      for(int p = 0; p < 4; p++)
        s.writes->write(s.port(p), float(i));
      if(i % 1000 == 0)
        s.writes->write(s.port(4), ossia::impulse{});
      s.writes->announce(s.edition, s.execution);
      while(s.execution->try_dequeue(cmd))
        cmd();
    }
    done = true;
  }};
  while(!done)
    s.interfaceTurn();
  audio.join();
  s.interfaceTurn();
  s.engineTurn();

  std::array<float, 4> last{};
  int impulses = 0;
  bool ordered = true;
  for(auto& [i, v] : s.received)
  {
    if(i == 4)
    {
      impulses++;
      continue;
    }
    const float f = ossia::convert<float>(v);
    ordered &= f >= last[i];
    last[i] = f;
  }
  CHECK(ordered);
  CHECK(impulses == count / 1000);
  for(int i = 0; i < 4; i++)
    CHECK(last[i] == float(count));
  for(int i = 0; i < 5; i++)
    CHECK(*s.port(i).pendingSets == 0);
}

TEST_CASE("Numbers that are no index name no port", "[js][self]")
{
  QCoreApplication app{argc, argv};
  Script s{2};
  ossia::set_thread_pinned(thread_type::Audio, 0);
  auto fx = s.view.object("fx");
  CHECK(fx->get(QJSValue(1)).isNumber());
  for(const double port : {qQNaN(), qInf(), 0.5, -0.25, -1., 2., 4294967296., 1e300})
  {
    INFO(port);
    CHECK(fx->get(QJSValue(port)).isUndefined());
  }
  ossia::set_thread_pinned(thread_type::Ui, 0);
}
