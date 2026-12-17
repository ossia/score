#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <Dataset/Executor.hpp>
#include <Dataset/Model.hpp>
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

  explicit Played(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTiming(Timing::Internal);
    proc->setTable(makeTable(0.f));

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
