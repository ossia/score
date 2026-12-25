// Failed comparisons of the (value, frame) lists show them
#define CATCH_CONFIG_ENABLE_PAIR_STRINGMAKER
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/connection.hpp>
#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/network/local/local.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <core/presenter/DocumentManager.hpp>

#include <QCoreApplication>

#include <limits>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>

#include <Process/Commands/Properties.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Executor.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

using namespace Dataset;

namespace
{
constexpr int64_t flicksPerSample = 705'600'000 / 48000;

//! a (float), b (vec3), c (float); rows 5 ms apart.
TablePtr makeTable(float base)
{
  TableBuilder b{3};
  b.setName(0, "a");
  b.setName(1, "b");
  b.setName(2, "c");
  for(int r = 0; r < 8; r++)
  {
    b.time(r * 5'000'000);
    b.number(0, base + r, false);
    const float v[3]{float(r), 0.f, 1.f};
    b.list(1, v);
    b.number(2, base + 100.f + r, false);
    b.endRow();
  }
  return b.finalize();
}

template <typename F>
bool waitFor(F&& pred, int ms = 5000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}

struct Played
{
  score::Document* doc{};
  ProcessModel* proc{};
  Execution::DocumentPlugin* plug{};

  explicit Played(const score::GUIApplicationContext& ctx, TablePtr table = makeTable(0.f))
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTiming(Timing::Internal);
    proc->setTable(std::move(table));

    plug = &doc->context().plugin<Execution::DocumentPlugin>();
    plug->reload(true, score::test::base_interval(*doc));
    score::test::run_exec(*plug);
    REQUIRE(plug->baseScenario());
    plug->contextData()->execState->bufferSize = 512;
    plug->contextData()->execState->sampleRate = 48000;
    plug->contextData()->execState->modelToSamplesRatio = 48000. / 705'600'000.;
  }

  ~Played()
  {
    if(plug)
      plug->clear();
  }

  std::shared_ptr<Execution::ProcessComponent> component() const
  {
    auto& procs = plug->baseScenario()->baseInterval().processes();
    auto it = procs.find(proc->id());
    REQUIRE(it != procs.end());
    return it->second;
  }

  std::shared_ptr<dataset_node> node() const
  {
    auto n = std::dynamic_pointer_cast<dataset_node>(component()->node);
    REQUIRE(n);
    return n;
  }

  //! The ossia port each outlet of the process is registered with.
  void checkRegistration(const dataset_node& n) const
  {
    auto& setup = plug->context().setup;
    REQUIRE(n.root_outputs().size() == proc->outlets().size());
    for(std::size_t i = 0; i < proc->outlets().size(); i++)
    {
      auto it = setup.outlets.find(proc->outlets()[i]);
      REQUIRE(it != setup.outlets.end());
      CHECK(it->second.first.get() == &n);
      CHECK(it->second.second == n.root_outputs()[i]);
    }
    REQUIRE(n.root_inputs().size() == proc->inlets().size());
    for(std::size_t i = 0; i < proc->inlets().size(); i++)
    {
      auto it = setup.inlets.find(proc->inlets()[i]);
      REQUIRE(it != setup.inlets.end());
      CHECK(it->second.second == n.root_inputs()[i]);
    }
    for(auto& [port, reg] : setup.outlets)
      if(reg.first.get() != &n)
        CHECK(!dynamic_cast<dataset_node*>(reg.first.get()));
  }

  void tick(dataset_node& n, int64_t from, int64_t to) const
  {
    for(auto* o : n.root_outputs())
      o->target<ossia::value_port>()->clear();
    ossia::token_request t{
        ossia::time_value{from * flicksPerSample},
        ossia::time_value{to * flicksPerSample},
        ossia::time_value{100 * 705'600'000LL},
        ossia::time_value{0},
        1.,
        ossia::time_signature{4, 4},
        120.};
    static_cast<ossia::graph_node&>(n).run(
        t, ossia::exec_state_facade{plug->contextData()->execState.get()});
  }

  static const auto& out(dataset_node& n, int i)
  {
    return n.root_outputs()[i]->target<ossia::value_port>()->get_data();
  }
};
}

TEST_CASE(
    "Dataset executor: the node follows the process's outlets", "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Played p{ctx};
    auto first = p.node();
    REQUIRE(p.proc->outlets().size() == 3);
    p.checkRegistration(*first);
    CHECK(p.component()->OSSIAProcess().node == first);

    p.tick(*first, 0, 512);
    REQUIRE(Played::out(*first, 1).size() == 3);
    CHECK(Played::out(*first, 1)[1].value == ossia::value{ossia::vec3f{1.f, 0.f, 1.f}});
    CHECK(Played::out(*first, 1)[1].timestamp == 240);

    // Two columns in another order, and the whole row: a new node whose
    // outlets are those of the process, index for index
    p.proc->setSelectedColumns({2, 0});
    p.proc->setRowOutput(RowOutput::Map);
    score::test::run_exec(*p.plug);
    auto second = p.node();
    CHECK(second != first);
    CHECK(p.component()->OSSIAProcess().node == second);
    REQUIRE(p.proc->outlets().size() == 3);
    CHECK(p.proc->outlets()[2]->id().val() == ProcessModel::rowOutletId);
    p.checkRegistration(*second);

    p.tick(*second, 0, 512);
    REQUIRE(!Played::out(*second, 0).empty());
    CHECK(Played::out(*second, 0)[0].value == ossia::value{100.f});
    CHECK(Played::out(*second, 1)[0].value == ossia::value{0.f});
    REQUIRE(!Played::out(*second, 2).empty());
    CHECK(Played::out(*second, 2)[0].value.get_type() == ossia::val_type::MAP);

    // A parameter goes to the node as it is
    p.proc->setInterpolation(Interpolation::Linear);
    score::test::run_exec(*p.plug);
    CHECK(p.node() == second);
    // [1024, 1030): no row, from 21.33 ms between rows 4 (20 ms) and 5 (25 ms)
    p.tick(*second, 512, 1024);
    p.tick(*second, 1024, 1030);
    REQUIRE(Played::out(*second, 1).size() == 1);
    CHECK(Played::out(*second, 1)[0].timestamp == 0);
    CHECK(
        ossia::convert<float>(Played::out(*second, 1)[0].value)
        == Catch::Approx(4.f + (1024. / 48000. - 0.02) / 0.005));

    // A new table with the same columns: the node is built again, with it
    auto next = makeTable(50.f);
    p.proc->setTable(next);
    score::test::run_exec(*p.plug);
    auto third = p.node();
    CHECK(third != second);
    CHECK(third->table() == next);
    p.checkRegistration(*third);
    p.tick(*third, 0, 512);
    CHECK(Played::out(*third, 0)[0].value == ossia::value{150.f});

    // The table it replaces goes with the commands that replaced its node.
    // (Not the first node's: the interval keeps that node in a connection.)
    std::weak_ptr<const Table> old = next;
    next.reset();
    p.proc->setTable(makeTable(70.f));
    score::test::run_exec(*p.plug);
    CHECK(p.node() != third);
    third.reset();
    second.reset();
    // Freed where the UI thread retires the commands that ran on audio
    p.plug->contextData()->processEditCommands();
    CHECK(old.expired());
  });
}

// One gesture on the outlets, one node: built once for the outlets and their
// cables, not once more when their saved ports are loaded. Undone too.
TEST_CASE(
    "Dataset executor: a command on the outlets replaces the node once",
    "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Played p{ctx};
    auto component = p.component();
    int replaced = 0;
    QObject::connect(
        component.get(), &Execution::ProcessComponent::nodeChanged, component.get(),
        [&] { replaced++; });
    auto& dc = p.doc->context();
    CommandDispatcher<> disp{dc.commandStack};
    const auto once = [&](auto&& what) {
      replaced = 0;
      what();
      score::test::run_exec(*p.plug);
      CHECK(replaced == 1);
      p.checkRegistration(*p.node());
    };
    once([&] { disp.submit(new SetRowOutput{*p.proc, RowOutput::Map, dc}); });
    once([&] { p.doc->commandStack().undo(); });
    once([&] { p.doc->commandStack().redo(); });
    once([&] {
      disp.submit(new SetSelectedColumns{*p.proc, std::vector<int>{2}, dc});
    });
    CHECK(p.proc->outlets().size() == 2);
  });
}

TEST_CASE("Dataset executor: controls and feedback", "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Played p{ctx};
    auto n = p.node();

    // Speed 2 from the control: row 2 (10 ms) at 240 samples
    p.proc->speed().setValue(2.f);
    score::test::run_exec(*p.plug);
    p.tick(*n, 0, 512);
    const auto& a = Played::out(*n, 0);
    REQUIRE(a.size() == 5);
    CHECK(a[2].timestamp == 240);

    // The row playing comes back to the process on the execution timer
    auto& timer = p.doc->context().execTimer;
    timer.start(5);
    REQUIRE(waitFor([&] { return p.proc->playheadRow() == 4; }));
    CHECK(p.proc->playheadTime() > 0.02);
    CHECK(p.proc->playheadTime() < 0.025);
    timer.stop();

    p.component()->stop();
    CHECK(p.proc->playheadRow() == -1);
  });
}

TEST_CASE("Dataset executor: the Max gap control", "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // a: 0 at 0 ms, three missing rows, 40 at 20 ms
    TableBuilder b{1};
    b.setName(0, "a");
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const float values[]{0, nan, nan, nan, 40, 50, 60, 70};
    for(int r = 0; r < 8; r++)
    {
      b.time(r * 5'000'000);
      b.number(0, values[r], false);
      b.endRow();
    }
    Played p{ctx, b.finalize()};
    p.proc->setMissing(MissingPolicy::Interpolate);
    score::test::run_exec(*p.plug);

    QStringList inlets;
    for(auto* i : p.proc->inlets())
      inlets.push_back(i->name());
    CHECK(inlets == QStringList{"Speed", "Loop", "Position", "Max gap"});
    auto n = p.node();
    p.checkRegistration(*n);

    // Row 2, at 480 samples
    const auto row2 = [&] {
      static_cast<ossia::graph_node&>(*n).begin_execution();
      p.tick(*n, 0, 512);
      const auto& a = Played::out(*n, 0);
      REQUIRE(a.size() == 3);
      REQUIRE(a[2].timestamp == 480);
      return ossia::convert<float>(a[2].value);
    };
    CHECK(row2() == 20.f);

    // From the control: three missing rows are more than 2, the value holds
    p.proc->maxGap().setValue(2);
    score::test::run_exec(*p.plug);
    CHECK(row2() == 0.f);

    // From a cable or an address: 3 crosses them again
    n->max_gap_in->write_value(3, 0);
    CHECK(row2() == 20.f);
    n->max_gap_in->clear();

    // Mid-buffer, from its sample on: row 1 (240) still crosses the three
    // missing rows, row 2 (480) holds
    n->max_gap_in->write_value(2, 300);
    static_cast<ossia::graph_node&>(*n).begin_execution();
    p.tick(*n, 0, 512);
    n->max_gap_in->clear();
    const auto& a = Played::out(*n, 0);
    REQUIRE(a.size() == 3);
    CHECK(a[1].timestamp == 240);
    CHECK(ossia::convert<float>(a[1].value) == 10.f);
    CHECK(a[2].timestamp == 480);
    CHECK(ossia::convert<float>(a[2].value) == 0.f);

    // Linear, between rows: a buffer of no row in the last missing one
    // (15 to 20 ms) sends the value there, held across more than Max gap
    p.proc->setInterpolation(Interpolation::Linear);
    score::test::run_exec(*p.plug);
    const auto between = [&](int gap) {
      n->max_gap_in->write_value(gap, 0);
      static_cast<ossia::graph_node&>(*n).begin_execution();
      p.tick(*n, 0, 768);
      n->max_gap_in->clear();
      static_cast<ossia::graph_node&>(*n).begin_execution();
      p.tick(*n, 768, 896);
      const auto& b = Played::out(*n, 0);
      REQUIRE(b.size() == 1);
      CHECK(b[0].timestamp == 0);
      return ossia::convert<float>(b[0].value);
    };
    // 16 ms
    CHECK(between(3) == Catch::Approx(32.f));
    CHECK(between(2) == 0.f);
  });
}

namespace
{
//! Keeps what its inlet received, in the unit it declares.
struct Sink final : ossia::nonowning_graph_node
{
  ossia::value_inlet in;
  std::vector<ossia::timed_value> received;

  explicit Sink(const ossia::unit_t& u)
  {
    in->type = u;
    m_inlets.push_back(&in);
  }
  std::string label() const noexcept override { return "sink"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    for(const auto& v : in->get_data())
      received.push_back(v);
  }
};
}

TEST_CASE(
    "Dataset executor: a column's unit converts to the unit it is sent to",
    "[dataset][execution][units]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto ms = ossia::parse_pretty_unit("time.ms");
    const auto seconds = ossia::parse_pretty_unit("time.second");
    REQUIRE(ms);
    REQUIRE(seconds);

    // "delay" in milliseconds, 250 ms more every row; "count" without unit
    TableBuilder b{2};
    b.setName(0, "delay");
    b.setUnit(0, "ms");
    b.setName(1, "count");
    for(int r = 0; r < 8; r++)
    {
      b.time(r * 5'000'000);
      b.number(0, 250. * (r + 1), false);
      b.number(1, r, true);
      b.endRow();
    }
    Played p{ctx, b.finalize()};
    REQUIRE(p.proc->outlets().size() == 2);
    CHECK(p.proc->outlets()[0]->unit().get() == ms);
    CHECK(!p.proc->outlets()[1]->unit().get());

    // A parameter in seconds, the outlet sent to it
    ossia::net::generic_device dev{
        std::make_unique<ossia::net::multiplex_protocol>(), "q1"};
    auto* param
        = ossia::net::create_node(dev, "seconds").create_parameter(ossia::val_type::FLOAT);
    param->set_unit(seconds);
    auto& state = *p.plug->contextData()->execState;
    state.register_device(&dev);
    p.proc->outlets()[0]->setAddress(
        State::AddressAccessor{State::Address{"q1", {"seconds"}}});
    // As the audio thread does at each tick
    const auto onAudio = [](auto&& f) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      f();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };
    onAudio([&] { state.apply_device_changes(); });
    score::test::run_exec(*p.plug);

    auto n = p.node();
    auto* out = n->root_outputs()[0]->target<ossia::value_port>();
    REQUIRE(out);
    // What the execution setup declared on the node's port
    REQUIRE(out->type.target<ossia::unit_t>());
    CHECK(*out->type.target<ossia::unit_t>() == ms);
    CHECK(!n->root_outputs()[1]->target<ossia::value_port>()->type.target<ossia::unit_t>());

    auto& graph = *p.plug->contextData()->execGraph;
    const auto tick = [&](int64_t from, int64_t to, auto&&... others) {
      ossia::token_request t{
          ossia::time_value{from * flicksPerSample},
          ossia::time_value{to * flicksPerSample},
          ossia::time_value{100 * 705'600'000LL},
          ossia::time_value{0},
          1.,
          ossia::time_signature{4, 4},
          120.};
      onAudio([&] {
        n->request(t);
        (others->request(t), ...);
        state.begin_tick();
        graph.state(state);
        state.commit();
      });
    };

    // Rows 0, 1, 2 at 0, 240 and 480: the parameter has the last of them,
    // in seconds
    tick(0, 512);
    CHECK(ossia::convert<float>(param->value()) == Catch::Approx(0.75f));

    // A cable to an inlet in seconds: rows 3 and 4 at 720 and 960
    auto sink = std::make_shared<Sink>(seconds);
    graph.add_node(sink);
    auto edge = graph.allocate_edge(
        ossia::immediate_glutton_connection{}, n->root_outputs()[0], sink->root_inputs()[0],
        n, sink);
    onAudio([&] { graph.connect(edge); });
    tick(512, 1024, sink);

    REQUIRE(sink->received.size() == 2);
    CHECK(sink->received[0].timestamp == 720 - 512);
    CHECK(ossia::convert<float>(sink->received[0].value) == Catch::Approx(1.f));
    CHECK(sink->received[1].timestamp == 960 - 512);
    CHECK(ossia::convert<float>(sink->received[1].value) == Catch::Approx(1.25f));

    onAudio([&] {
      graph.disconnect(edge);
      graph.remove_node(sink);
    });
    p.proc->outlets()[0]->setAddress({});
    score::test::run_exec(*p.plug);
    state.unregister_device(&dev);
    onAudio([&] { state.apply_device_changes(); });
  });
}

TEST_CASE("Dataset executor: the Time and Index outlets", "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Played p{ctx};
    p.proc->setTimeOutput(TimeOutput::Milliseconds);
    p.proc->setRowIndexOutput(true);
    score::test::run_exec(*p.plug);
    auto n = p.node();
    REQUIRE(p.proc->outlets().size() == 5);
    CHECK(p.proc->outlets()[3]->id().val() == ProcessModel::timeOutletId);
    CHECK(p.proc->outlets()[4]->id().val() == ProcessModel::rowIndexOutletId);
    p.checkRegistration(*n);

    // Declared in milliseconds to what it is sent to
    auto* time = n->root_outputs()[3]->target<ossia::value_port>();
    REQUIRE(time->type.target<ossia::unit_t>());
    CHECK(*time->type.target<ossia::unit_t>() == ossia::parse_pretty_unit("time.ms"));

    // Rows 5 ms apart: 0, 240, 480
    p.tick(*n, 0, 512);
    const auto& t = Played::out(*n, 3);
    const auto& i = Played::out(*n, 4);
    REQUIRE(t.size() == 3);
    REQUIRE(i.size() == 3);
    for(int r = 0; r < 3; r++)
    {
      CHECK(t[r].timestamp == 240 * r);
      CHECK(ossia::convert<float>(t[r].value) == Catch::Approx(5.f * r));
      CHECK(i[r].timestamp == 240 * r);
      CHECK(i[r].value == ossia::value{r});
    }

    // In seconds: a new node, whose port says so
    p.proc->setTimeOutput(TimeOutput::Seconds);
    score::test::run_exec(*p.plug);
    auto n2 = p.node();
    CHECK(n2 != n);
    auto* time2 = n2->root_outputs()[3]->target<ossia::value_port>();
    REQUIRE(time2->type.target<ossia::unit_t>());
    CHECK(*time2->type.target<ossia::unit_t>() == ossia::parse_pretty_unit("time.second"));
    p.tick(*n2, 0, 512);
    REQUIRE(Played::out(*n2, 3).size() == 3);
    CHECK(ossia::convert<float>(Played::out(*n2, 3)[2].value) == Catch::Approx(0.01f));

    // As in the file: the numbers of its unit, no unit declared
    Recipe r = p.proc->recipe();
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    p.proc->setRecipe(r);
    p.proc->setTimeOutput(TimeOutput::Raw);
    score::test::run_exec(*p.plug);
    auto n3 = p.node();
    REQUIRE(p.proc->outlets()[3]->id().val() == ProcessModel::timeOutletId);
    CHECK(p.proc->outlets()[3]->unit().get() == ossia::unit_t{});
    CHECK(!n3->root_outputs()[3]->target<ossia::value_port>()->type.target<ossia::unit_t>());
    p.tick(*n3, 0, 512);
    {
      const auto& raw = Played::out(*n3, 3);
      REQUIRE(raw.size() == 3);
      // Whole milliseconds that fit an int: ints
      for(int k = 0; k < 3; k++)
        CHECK(raw[k].value == ossia::value{5 * k});
    }
    // Another unit: what it says of the same times, now in microseconds
    r.timeUnit = TimeUnit::Microseconds;
    p.proc->setRecipe(r);
    score::test::run_exec(*p.plug);
    p.tick(*n3, 512, 1024);
    {
      const auto& raw = Played::out(*n3, 3);
      REQUIRE(raw.size() == 2);
      CHECK(raw[0].value == ossia::value{15000});
    }
  });
}

// What the Time outlet sends as in the file, unit by unit: the number of the
// file's unit, an int when every time is a whole one that fits.
TEST_CASE("Dataset Time outlet as in the file: the numbers of the time unit", "[dataset][execution]")
{
  constexpr int64_t s = 1'000'000'000;
  const auto fmt = [](TimeUnit u, std::vector<int64_t> times, double rate = 1.) {
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = u;
    r.rate = rate;
    return rawTimeFormat(r, times);
  };
  auto f = fmt(TimeUnit::Milliseconds, {0, 250'000'000, 1'000'000'000});
  CHECK(f.nsPerUnit == 1e6);
  CHECK(f.isInt);
  f = fmt(TimeUnit::Seconds, {0, s / 2});
  CHECK(f.nsPerUnit == 1e9);
  CHECK(!f.isInt);
  // Unix seconds fit an int until 2038
  f = fmt(TimeUnit::EpochSeconds, {1'700'000'000 * s, 1'700'000'001 * s});
  CHECK(f.isInt);
  // Unix milliseconds do not
  f = fmt(TimeUnit::EpochMilliseconds, {1'700'000'000'000 * 1'000'000});
  CHECK(f.nsPerUnit == 1e6);
  CHECK(!f.isInt);
  // Sample indices at their rate
  f = fmt(TimeUnit::SampleIndex, {0, s, 2 * s}, 48000.);
  CHECK(f.nsPerUnit == Catch::Approx(1e9 / 48000.));
  CHECK(f.isInt);
  // Dates written as text or digits: seconds since 1970
  f = fmt(TimeUnit::Iso8601, {86400 * s});
  CHECK(f.nsPerUnit == 1e9);
  CHECK(f.isInt);
  f = fmt(TimeUnit::CompactDate, {86400 * s + 1});
  CHECK(!f.isInt);
  // At the rate: seconds, floats
  Recipe rated;
  rated.timeColumn = 0;
  rated.order = RowOrder::RowNumber;
  const int64_t t0[]{0};
  f = rawTimeFormat(rated, t0);
  CHECK(f.nsPerUnit == 1e9);
  CHECK(!f.isInt);
}

// Integers float32 does not hold play exactly: an int column as ints, one
// past what an int holds as the nearest float.
TEST_CASE("Dataset executor: integers float32 does not hold play exactly", "[dataset][execution][exact]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    TableBuilder b{2};
    b.setName(0, "id");
    b.setName(1, "big");
    const int64_t ids[]{1539435366, 1539435367, 1539435368};
    for(int r = 0; r < 3; r++)
    {
      b.time(r * 5'000'000);
      b.number(0, double(ids[r]), true);
      b.number(1, 4e9 + r, true);
      b.endRow();
    }
    Played p{ctx, b.finalize()};
    auto n = p.node();
    p.tick(*n, 0, 512);
    const auto& id = Played::out(*n, 0);
    const auto& big = Played::out(*n, 1);
    REQUIRE(id.size() == 3);
    REQUIRE(big.size() == 3);
    for(int r = 0; r < 3; r++)
    {
      // float32 would make all three 1539435392
      CHECK(id[r].value == ossia::value{int(ids[r])});
      CHECK(big[r].value == ossia::value{float(4e9 + r)});
    }
  });
}

// A missing cell of such a column, held: the integer before it, exactly, from
// the rows played and from where a jump lands.
TEST_CASE("Dataset executor: an exact integer held over a missing cell", "[dataset][execution][exact]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto read = [](std::string_view text) {
      Recipe r;
      r.format = QStringLiteral("csv");
      r.timeColumn = 0;
      r.timeUnit = TimeUnit::Milliseconds;
      Progress pr;
      QString err;
      auto t = CSVReader::readData(text, r, pr, err);
      INFO(err.toStdString());
      REQUIRE(t);
      REQUIRE(t->columns[0].exact >= 0);
      return t;
    };
    // float32 makes all three 1539435392
    const ossia::value id0{1539435366}, id2{1539435367};

    SECTION("rows played: Hold, and Interpolate across a gap longer than Max gap")
    {
      for(auto policy : {MissingPolicy::Hold, MissingPolicy::Interpolate})
      {
        INFO("policy " << int(policy));
        Played p{ctx, read("t,id\n0,1539435366\n5,\n10,1539435367\n15,1539435368\n")};
        p.proc->setMissing(policy);
        p.proc->maxGap().setValue(0);
        score::test::run_exec(*p.plug);
        auto n = p.node();
        static_cast<ossia::graph_node&>(*n).begin_execution();
        p.tick(*n, 0, 512);
        const auto& a = Played::out(*n, 0);
        REQUIRE(a.size() == 3);
        CHECK(a[0].value == id0);
        CHECK(a[1].timestamp == 240);
        CHECK(a[1].value == id0);
        CHECK(a[2].value == id2);
      }
    }

    SECTION("Step, a jump into the missing row: the row held")
    {
      Played p{ctx, read("t,id\n0,1539435366\n1000,\n2000,1539435367\n")};
      p.proc->setMissing(MissingPolicy::Hold);
      p.proc->setInterpolation(Interpolation::Step);
      score::test::run_exec(*p.plug);
      auto n = p.node();
      auto& node = static_cast<ossia::graph_node&>(*n);
      node.begin_execution();
      p.tick(*n, 0, 512);
      REQUIRE(Played::out(*n, 0).size() == 1);
      // 1.2 s: in the missing row, no row due before the next tick
      n->position_in->write_value(0.6f, 0);
      node.begin_execution();
      p.tick(*n, 512, 1024);
      n->position_in->clear();
      const auto& a = Played::out(*n, 0);
      REQUIRE(a.size() == 1);
      CHECK(a[0].value == id0);
    }
  });
}

TEST_CASE("Dataset executor: grouped columns, one vector outlet", "[dataset][execution][groups]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    TableBuilder b{4};
    b.setName(0, "pos_x");
    b.setName(1, "label");
    b.setName(2, "pos_y");
    b.setName(3, "pos_z");
    for(int c : {0, 2, 3})
      b.setUnit(c, "m");
    for(int r = 0; r < 8; r++)
    {
      b.time(r * 5'000'000);
      b.number(0, r, false);
      b.text(1, "a");
      b.number(2, 10 + r, false);
      b.number(3, 20 + r, false);
      b.endRow();
    }
    Played p{ctx, b.finalize()};
    auto first = p.node();
    REQUIRE(p.proc->outlets().size() == 4);

    p.proc->setGroups(suggestGroups(p.proc->table()->columns));
    REQUIRE(p.proc->groups().size() == 1);
    score::test::run_exec(*p.plug);
    auto n = p.node();
    CHECK(n != first);
    // The group where its first column was; its other columns have no outlet
    REQUIRE(p.proc->outlets().size() == 2);
    CHECK(p.proc->outlets()[0]->id().val() == ProcessModel::groupOutletId(0));
    CHECK(p.proc->outlets()[0]->name() == "pos");
    CHECK(p.proc->outlets()[1]->name() == "label");
    const auto cart3D = ossia::unit_t{ossia::cartesian_3d_u{}};
    CHECK(p.proc->outlets()[0]->unit().get() == cart3D);
    p.checkRegistration(*n);

    auto* port = n->root_outputs()[0]->target<ossia::value_port>();
    REQUIRE(port->type.target<ossia::unit_t>());
    CHECK(*port->type.target<ossia::unit_t>() == cart3D);

    // Rows 5 ms apart: 0, 240, 480
    p.tick(*n, 0, 512);
    const auto& d = Played::out(*n, 0);
    REQUIRE(d.size() == 3);
    for(int r = 0; r < 3; r++)
    {
      CHECK(d[r].timestamp == 240 * r);
      CHECK(d[r].value == ossia::value{ossia::vec3f{float(r), 10.f + r, 20.f + r}});
    }

    // A column of the group no longer played: the group waits, its columns
    // have their outlets
    p.proc->setSelectedColumns({0, 1, 2});
    score::test::run_exec(*p.plug);
    QStringList names;
    for(auto* o : p.proc->outlets())
      names.push_back(o->name());
    CHECK(names == QStringList{"pos_x", "label", "pos_y"});
    CHECK(p.proc->outlets()[0]->unit().get() == ossia::parse_pretty_unit("distance.m"));
    p.checkRegistration(*p.node());
  });
}

namespace
{
//! Writes the values it is given, at their sample, once.
struct Source final : ossia::nonowning_graph_node
{
  ossia::value_outlet out;
  std::vector<ossia::timed_value> values;

  Source() { m_outlets.push_back(&out); }
  std::string label() const noexcept override { return "source"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    for(const auto& v : values)
      out->write_value(v.value, v.timestamp);
    values.clear();
  }
};

//! What it received in each buffer, as (value, frame).
struct Collect final : ossia::nonowning_graph_node
{
  ossia::value_inlet in;
  std::vector<std::pair<float, int64_t>> received;
  bool fresh{};

  Collect() { m_inlets.push_back(&in); }
  std::string label() const noexcept override { return "collect"; }
  void begin_execution() noexcept override { fresh = true; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    // The inlet holds the buffer's values for each of its requests
    if(!std::exchange(fresh, false))
      return;
    for(const auto& v : in->get_data())
      received.emplace_back(ossia::convert<float>(v.value), v.timestamp);
  }
};
}

TEST_CASE(
    "Dataset executor: a position sent by a cable jumps on its sample",
    "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // Rows 5 ms apart, 35 ms of data: a = row
    Played p{ctx};
    auto n = p.node();
    auto& state = *p.plug->contextData()->execState;
    auto& graph = *p.plug->contextData()->execGraph;
    const auto onAudio = [](auto&& f) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      f();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };

    // source -> Position; a -> collect
    auto source = std::make_shared<Source>();
    auto collect = std::make_shared<Collect>();
    graph.add_node(source);
    graph.add_node(collect);
    auto toPosition = graph.allocate_edge(
        ossia::immediate_glutton_connection{}, source->root_outputs()[0],
        n->root_inputs()[2], source, n);
    auto fromA = graph.allocate_edge(
        ossia::immediate_glutton_connection{}, n->root_outputs()[0],
        collect->root_inputs()[0], n, collect);
    onAudio([&] {
      graph.connect(toPosition);
      graph.connect(fromA);
    });
    REQUIRE(p.proc->inlets()[2]->name() == QStringLiteral("Position"));

    //! One buffer: each node gets the requests [from, to) of `cuts` (frames
    //! of the buffer starting at `start`).
    const auto tick = [&](int64_t start, std::vector<std::pair<int64_t, int64_t>> cuts) {
      onAudio([&] {
        for(auto [a, b] : cuts)
        {
          ossia::token_request t{
              ossia::time_value{(start + a) * flicksPerSample},
              ossia::time_value{(start + b) * flicksPerSample},
              ossia::time_value{100 * 705'600'000LL},
              ossia::time_value{0},
              1.,
              ossia::time_signature{4, 4},
              120.};
          t.start_sample = int32_t(a);
          t.length_sample = int32_t(b - a);
          n->request(t);
          source->request(t);
          collect->request(t);
        }
        state.begin_tick();
        graph.state(state);
        state.commit();
      });
    };
    using Got = std::vector<std::pair<float, int64_t>>;

    // 17.5 ms at 488: rows 0, 1, 2 at 0, 240, 480, then row 3 at once
    source->values.emplace_back(0.5f, 488);
    tick(0, {{0, 512}});
    CHECK(collect->received == Got{{0.f, 0}, {1.f, 240}, {2.f, 480}, {3.f, 488}});
    // Row 4, 2.5 ms after the jump
    collect->received.clear();
    tick(512, {{0, 512}});
    REQUIRE(!collect->received.empty());
    CHECK(collect->received.front() == std::pair{4.f, int64_t(608 - 512)});

    // A buffer the scenario cuts in two: the jump at 300 in the second part,
    // once. Row 6 at 64 (12.5 ms after the first jump), then back to 0 ms:
    // row 0 at 300, row 1 5 ms later
    collect->received.clear();
    source->values.emplace_back(0.f, 300);
    tick(1024, {{0, 200}, {200, 512}});
    CHECK(collect->received == Got{{6.f, 1088 - 1024}, {0.f, 300}});
    collect->received.clear();
    tick(1536, {{0, 512}});
    REQUIRE(!collect->received.empty());
    CHECK(collect->received.front() == std::pair{1.f, int64_t(300 + 240 - 512)});

    onAudio([&] {
      graph.disconnect(toPosition);
      graph.disconnect(fromA);
      graph.remove_node(source);
      graph.remove_node(collect);
    });
  });
}

// The start offset of the process, from its inspector: the process reads its
// content from there when the interval plays it, as the layer draws it.
TEST_CASE(
    "Dataset executor: the process plays from its start offset", "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(const auto timing : {Timing::Internal, Timing::FollowsParent})
    for(const int offsetMs : {0, 10})
    {
      CAPTURE(int(timing), offsetMs);
      // Rows 5 ms apart, 35 ms of data: a = row
      Played p{ctx};
      p.proc->setTiming(timing);
      auto& dc = p.doc->context();
      if(offsetMs != 0)
        CommandDispatcher<>{dc.commandStack}.submit<Process::SetStartOffset>(
            *p.proc, TimeVal::fromMsecs(offsetMs));
      score::test::run_exec(*p.plug);
      auto n = p.node();

      auto& state = *p.plug->contextData()->execState;
      state.samplesToModelRatio = 705'600'000. / 48000.;
      auto& graph = *p.plug->contextData()->execGraph;
      auto collect = std::make_shared<Collect>();
      auto edge = graph.allocate_edge(
          ossia::immediate_glutton_connection{}, n->root_outputs()[0],
          collect->root_inputs()[0], n, collect);

      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      graph.add_node(collect);
      graph.connect(edge);
      // The data over the whole interval for FollowsParent: 35 ms, the rows at
      // their own times either way
      auto& base = *p.plug->baseScenario();
      auto& itv = *base.baseInterval().OSSIAInterval();
      const ossia::time_value end{35 * 705'600};
      itv.set_min_duration(end);
      itv.set_nominal_duration(end);
      itv.set_max_duration(end);
      itv.start_and_tick();
      ossia::buffer_tick tick{state, graph, base.baseScenario(), {}};
      // Not in the interval: run by hand, after the node
      collect->request(ossia::token_request{
          ossia::time_value{0}, ossia::time_value{512 * flicksPerSample},
          ossia::time_value{0}, ossia::time_value{0}, 1., ossia::time_signature{4, 4},
          120.});
      tick(512, 0.);

      // From the offset on the first sample: rows 5 ms (240 samples) apart
      using Got = std::vector<std::pair<float, int64_t>>;
      const float first = offsetMs / 5.f;
      CHECK(
          collect->received == Got{{first, 0}, {first + 1.f, 240}, {first + 2.f, 480}});

      // Changed while it plays: from the next buffer, 10 ms further. [512,
      // 1024) reads [20.67, 31.33) ms: row 4, in force there, on the first
      // sample, then rows 5 and 6 at 208 and 448
      if(offsetMs == 0)
      {
        ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
        CommandDispatcher<>{dc.commandStack}.submit<Process::SetStartOffset>(
            *p.proc, TimeVal::fromMsecs(10.));
        score::test::run_exec(*p.plug);
        ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
        collect->received.clear();
        collect->request(ossia::token_request{
            ossia::time_value{512 * flicksPerSample},
            ossia::time_value{1024 * flicksPerSample}, ossia::time_value{0},
            ossia::time_value{0}, 1., ossia::time_signature{4, 4}, 120.});
        tick(512, 512. / 48000.);
        CHECK(collect->received == Got{{4.f, 0}, {5.f, 208}, {6.f, 448}});
      }

      graph.disconnect(edge);
      graph.remove_node(collect);
      itv.stop();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
  });
}

// A start offset months into the data, as for an hourly table of a year
// whose first months have no value: the dates past 85 days go through the
// clock's double path. The row there plays on the first sample, or the row
// due within the first buffer on its own sample, then the next hour's row.
TEST_CASE(
    "Dataset executor: a start offset months into an hourly table",
    "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // a = row, one row per hour over 366 days (8783 rows, as the NOAA tides)
    constexpr int64_t hourNs = 3'600'000'000'000;
    constexpr int rows = 8783;
    const auto table = [] {
      TableBuilder b{1};
      b.setName(0, "a");
      for(int r = 0; r < rows; r++)
      {
        b.time(r * hourNs);
        b.number(0, r, false);
        b.endRow();
      }
      return b.finalize();
    };
    constexpr int64_t hourFlicks = 3600 * int64_t(705'600'000);
    // The box lasts as long as the data, as after a drop
    const ossia::time_value span{(rows - 1) * hourFlicks};
    using Got = std::vector<std::pair<float, int64_t>>;
    struct Case
    {
      //! About 208.5 days in
      ossia::time_value offset;
      Got first;
    };
    const Case cases[]{
        // Between two rows: the row there, on the first sample
        {ossia::time_value{5004 * hourFlicks + hourFlicks / 2}, Got{{5004.f, 0}}},
        // 10 ms before a row: the row before, on the first sample, then that
        // row, 480 samples in
        {ossia::time_value{5005 * hourFlicks - 7'056'000},
         Got{{5004.f, 0}, {5005.f, 480}}}};

    for(const auto& c : cases)
    for(const auto timing : {Timing::Internal, Timing::FollowsParent})
    {
      CAPTURE(c.offset.impl, int(timing));
      Played p{ctx, table()};
      p.proc->setTiming(timing);
      auto& dc = p.doc->context();
      CommandDispatcher<>{dc.commandStack}.submit<Process::SetStartOffset>(
          *p.proc, TimeVal{c.offset});
      score::test::run_exec(*p.plug);
      auto n = p.node();

      auto& state = *p.plug->contextData()->execState;
      state.samplesToModelRatio = 705'600'000. / 48000.;
      auto& graph = *p.plug->contextData()->execGraph;
      auto collect = std::make_shared<Collect>();
      auto edge = graph.allocate_edge(
          ossia::immediate_glutton_connection{}, n->root_outputs()[0],
          collect->root_inputs()[0], n, collect);

      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      graph.add_node(collect);
      graph.connect(edge);
      auto& base = *p.plug->baseScenario();
      auto& itv = *base.baseInterval().OSSIAInterval();
      itv.set_min_duration(span);
      itv.set_nominal_duration(span);
      itv.set_max_duration(span);
      itv.start_and_tick();
      ossia::buffer_tick tick{state, graph, base.baseScenario(), {}};

      const auto play = [&](int64_t buffer) {
        collect->received.clear();
        collect->request(ossia::token_request{
            ossia::time_value{buffer * 512 * flicksPerSample},
            ossia::time_value{(buffer + 1) * 512 * flicksPerSample},
            ossia::time_value{0}, ossia::time_value{0}, 1.,
            ossia::time_signature{4, 4}, 120.});
        tick(512, buffer * 512. / 48000.);
      };
      play(0);
      CHECK(collect->received == c.first);
      // Then nothing until the next hour
      play(1);
      CHECK(collect->received.empty());

      graph.disconnect(edge);
      graph.remove_node(collect);
      itv.stop();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
  });
}

// The same, played by the audio engine as the transport plays a document
TEST_CASE(
    "Dataset executor: the engine plays the process from its start offset",
    "[dataset][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // a = row, rows 100 ms apart, 10 s of data
    TableBuilder b{1};
    b.setName(0, "a");
    for(int r = 0; r < 101; r++)
    {
      b.time(int64_t(r) * 100'000'000);
      b.number(0, r, false);
      b.endRow();
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTiming(Timing::Internal);
    proc->setTable(b.finalize());
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetStartOffset>(
        *proc, TimeVal::fromMsecs(5000.));

    ctx.docManager.setCurrentDocument(ctx, doc);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    REQUIRE(waitFor([&] { return proc->playheadRow() >= 0; }));
    const auto row = proc->playheadRow();
    const auto time = proc->playheadTime();
    exec.request_stop();
    waitFor([] { return false; }, 200);
    CAPTURE(row, time);
    CHECK(row >= 50);
    CHECK(row < 70);
    CHECK(time >= 5.);
  });
}

// The time scale of the process, under its own clock: a row plays at its time
// times the scale, over the speed; a start offset, in score time, skips what
// it lasts in data time.
TEST_CASE(
    "Dataset executor: rows play at the time scale, from a start offset",
    "[dataset][execution][scale]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    struct Case
    {
      TimeScale scale;
      float speed;
      int offsetMs;
      std::vector<std::pair<float, int64_t>> expected;
    };
    // Rows 5 ms apart (a = row). 1 ms of data in 2 ms: 10 ms (480 samples)
    // apart; at speed 2, 5 ms again. 1 s of data in 500 ms: 2.5 ms (120
    // samples) apart: 5 ms of score from the start are 10 ms of data, row 2.
    const Case cases[]{
        {{1, ScaleUnit::Millisecond, 2, ScaleUnit::Millisecond}, 1.f, 0,
         {{0.f, 0}, {1.f, 480}}},
        // 10 ms of score: 5 ms of data, row 1
        {{1, ScaleUnit::Millisecond, 2, ScaleUnit::Millisecond}, 1.f, 10,
         {{1.f, 0}, {2.f, 480}}},
        // At speed 2, 10 ms of score: 10 ms of data, row 2
        {{1, ScaleUnit::Millisecond, 2, ScaleUnit::Millisecond}, 2.f, 10,
         {{2.f, 0}, {3.f, 240}, {4.f, 480}}},
        {{1, ScaleUnit::Second, 500, ScaleUnit::Millisecond}, 1.f, 5,
         {{2.f, 0}, {3.f, 120}, {4.f, 240}, {5.f, 360}, {6.f, 480}}},
    };
    for(const auto& c : cases)
    {
      CAPTURE(c.scale.ratio(), c.speed, c.offsetMs);
      Played p{ctx};
      auto& dc = p.doc->context();
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetTimeScale{*p.proc, c.scale});
      if(c.offsetMs != 0)
        disp.submit<Process::SetStartOffset>(*p.proc, TimeVal::fromMsecs(c.offsetMs));
      p.proc->speed().setValue(c.speed);
      score::test::run_exec(*p.plug);
      auto n = p.node();

      auto& state = *p.plug->contextData()->execState;
      state.samplesToModelRatio = 705'600'000. / 48000.;
      auto& graph = *p.plug->contextData()->execGraph;
      auto collect = std::make_shared<Collect>();
      auto edge = graph.allocate_edge(
          ossia::immediate_glutton_connection{}, n->root_outputs()[0],
          collect->root_inputs()[0], n, collect);

      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      graph.add_node(collect);
      graph.connect(edge);
      auto& base = *p.plug->baseScenario();
      auto& itv = *base.baseInterval().OSSIAInterval();
      const ossia::time_value end{100 * 705'600};
      itv.set_min_duration(end);
      itv.set_nominal_duration(end);
      itv.set_max_duration(end);
      itv.start_and_tick();
      ossia::buffer_tick tick{state, graph, base.baseScenario(), {}};
      collect->request(ossia::token_request{
          ossia::time_value{0}, ossia::time_value{512 * flicksPerSample},
          ossia::time_value{0}, ossia::time_value{0}, 1., ossia::time_signature{4, 4},
          120.});
      tick(512, 0.);
      CHECK(collect->received == c.expected);

      graph.disconnect(edge);
      graph.remove_node(collect);
      itv.stop();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
  });
}

// A scale changed while playing applies from the next buffer, without a new
// node; the scale of an undo too.
TEST_CASE("Dataset executor: the time scale changes the node it has", "[dataset][execution][scale]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Played p{ctx};
    auto before = p.node();
    CommandDispatcher<>{p.doc->context().commandStack}.submit(
        new SetTimeScale{*p.proc, TimeScale{1, ScaleUnit::Millisecond, 2, ScaleUnit::Millisecond}});
    score::test::run_exec(*p.plug);
    auto n = p.node();
    CHECK(n == before);
    CHECK(n->timeScale() == 2.);
    p.doc->commandStack().undo();
    score::test::run_exec(*p.plug);
    CHECK(n->timeScale() == 1.);
  });
}

namespace
{
//! The first of each month of 2024, and of January 2025: a = the month
TablePtr monthlyTable()
{
  using namespace Dataset::calendar;
  TableBuilder b{1};
  b.setName(0, "a");
  for(int k = 0; k < 13; k++)
  {
    b.time(daysFromCivil(2024 + k / 12, unsigned(k % 12 + 1), 1) * 86'400 * int64_t(1'000'000'000));
    b.number(0, k, false);
    b.endRow();
  }
  return b.finalize();
}

Recipe datesRecipe()
{
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::EpochNanoseconds;
  return r;
}
}

// Monthly rows, a month of data in 10 ms of score, under the process's own
// clock: on the calendar each month is 480 samples, so the rows fall on their
// beats; on the average months February comes 31 days / 30.44 days later.
TEST_CASE("Dataset executor: months on the calendar play one per beat", "[dataset][execution][scale]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(bool onCalendar : {true, false})
    {
      INFO("calendar " << onCalendar);
      Played p{ctx, monthlyTable()};
      auto& dc = p.doc->context();
      p.proc->setRecipe(datesRecipe());
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetTimeScale{
          *p.proc, TimeScale{1, ScaleUnit::Month, 10, ScaleUnit::Millisecond, onCalendar}});
      score::test::run_exec(*p.plug);
      auto n = p.node();
      CHECK(n->calendar() == (onCalendar ? Calendar::Months : Calendar::None));

      auto& state = *p.plug->contextData()->execState;
      state.samplesToModelRatio = 705'600'000. / 48000.;
      auto& graph = *p.plug->contextData()->execGraph;
      auto collect = std::make_shared<Collect>();
      auto edge = graph.allocate_edge(
          ossia::immediate_glutton_connection{}, n->root_outputs()[0],
          collect->root_inputs()[0], n, collect);
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      graph.add_node(collect);
      graph.connect(edge);
      auto& base = *p.plug->baseScenario();
      auto& itv = *base.baseInterval().OSSIAInterval();
      const ossia::time_value end{100 * 705'600};
      itv.set_min_duration(end);
      itv.set_nominal_duration(end);
      itv.set_max_duration(end);
      itv.start_and_tick();
      ossia::buffer_tick tick{state, graph, base.baseScenario(), {}};
      std::vector<std::pair<float, int64_t>> all;
      for(int b = 0; b < 3; b++)
      {
        collect->received.clear();
        collect->request(ossia::token_request{
            ossia::time_value{b * 512 * flicksPerSample},
            ossia::time_value{(b + 1) * 512 * flicksPerSample}, ossia::time_value{0},
            ossia::time_value{0}, 1., ossia::time_signature{4, 4}, 120.});
        tick(512, 0.);
        for(auto [v, f] : collect->received)
          all.emplace_back(v, b * 512 + f);
      }
      if(onCalendar)
        CHECK(all == std::vector<std::pair<float, int64_t>>{{0.f, 0}, {1.f, 480}, {2.f, 960}, {3.f, 1440}});
      else
        // 31, 60 and 91 days in, over 30.436875 days a month: in the frames
        // of 488.9, 946.2 and 1435.1 samples
        CHECK(all == std::vector<std::pair<float, int64_t>>{{0.f, 0}, {1.f, 488}, {2.f, 946}, {3.f, 1435}});

      graph.disconnect(edge);
      graph.remove_node(collect);
      itv.stop();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }

    // On the calendar or not: a new node, its rows where they now play; undone too
    Played p{ctx, monthlyTable()};
    p.proc->setRecipe(datesRecipe());
    auto& stack = p.doc->commandStack();
    CommandDispatcher<>{p.doc->context().commandStack}.submit(new SetTimeScale{
        *p.proc, TimeScale{1, ScaleUnit::Month, 10, ScaleUnit::Millisecond, true}});
    score::test::run_exec(*p.plug);
    CHECK(p.node()->calendar() == Calendar::Months);
    CHECK(p.node()->span().dataNs == 12 * Dataset::calendar::monthSeconds * 1'000'000'000);
    // The last row held for a month of the calendar: a year and a month a loop
    CHECK(p.node()->span().loopNs == 13 * Dataset::calendar::monthSeconds * 1'000'000'000);
    stack.undo();
    score::test::run_exec(*p.plug);
    CHECK(p.node()->calendar() == Calendar::None);
    // Times that are not dates are never on the calendar
    stack.redo();
    Recipe seconds = datesRecipe();
    seconds.timeUnit = TimeUnit::Nanoseconds;
    p.proc->setRecipe(seconds);
    score::test::run_exec(*p.plug);
    CHECK(p.proc->calendar() == Calendar::None);
    CHECK(p.node()->calendar() == Calendar::None);
  });
}

// The rows chosen at import, or in the Source tab (the process's range),
// through the execution graph: rows 2 to 3 only, the first of them at the
// start, row 4 not, though it is due within the buffer; undone, all rows.
TEST_CASE("Dataset executor: a row range plays its rows only", "[dataset][execution][range]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto run = [&](Played& p) {
      score::test::run_exec(*p.plug);
      auto n = p.node();
      auto& state = *p.plug->contextData()->execState;
      state.samplesToModelRatio = 705'600'000. / 48000.;
      auto& graph = *p.plug->contextData()->execGraph;
      auto collect = std::make_shared<Collect>();
      auto edge = graph.allocate_edge(
          ossia::immediate_glutton_connection{}, n->root_outputs()[0],
          collect->root_inputs()[0], n, collect);
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      graph.add_node(collect);
      graph.connect(edge);
      auto& base = *p.plug->baseScenario();
      auto& itv = *base.baseInterval().OSSIAInterval();
      const ossia::time_value end{100 * 705'600};
      itv.set_min_duration(end);
      itv.set_nominal_duration(end);
      itv.set_max_duration(end);
      itv.start_and_tick();
      ossia::buffer_tick tick{state, graph, base.baseScenario(), {}};
      collect->request(ossia::token_request{
          ossia::time_value{0}, ossia::time_value{512 * flicksPerSample},
          ossia::time_value{0}, ossia::time_value{0}, 1., ossia::time_signature{4, 4},
          120.});
      tick(512, 0.);
      auto res = collect->received;
      graph.disconnect(edge);
      graph.remove_node(collect);
      itv.stop();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      return res;
    };

    Played p{ctx};
    CommandDispatcher<>{p.doc->context().commandStack}.submit(
        new SetRange{*p.proc, RowRange{2, 3}});
    // Rows 5 ms (240 samples) apart: 2 at the start, 3 after it, 4 left out
    CHECK(run(p) == std::vector<std::pair<float, int64_t>>{{2.f, 0}, {3.f, 240}});
    p.doc->commandStack().undo();
    CHECK(p.proc->range() == RowRange{});
    CHECK(run(p) == std::vector<std::pair<float, int64_t>>{{0.f, 0}, {1.f, 240}, {2.f, 480}});
  });
}
