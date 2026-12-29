// Control utilities (Enumerator, Counter, Value Delay) driven like in score,
// through the ossia binding: from a cable or an address (a value in the
// execution port) and from the inspector (the model inlet, applied from the
// execution queue). The unit tests of Utilities_Test.cpp call the objects
// directly and miss what the binding does around them.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>

#include <QApplication>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>

#include <Avnd/Factories.hpp>
#include <Crousti/Executor.hpp>
#include <Crousti/ProcessModel.hpp>
#include <catch2/catch_test_macros.hpp>
#include <examples/Advanced/Audio/BeatJuggler.hpp>
#include <examples/Advanced/Audio/Retrigger.hpp>
#include <examples/Advanced/Audio/Scratch.hpp>
#include <examples/Advanced/Utilities/Counter.hpp>
#include <examples/Advanced/Utilities/Enumerator.hpp>
#include <examples/Helpers/ValueDelay.hpp>
#include <examples/Advanced/Utilities/Accumulator.hpp>
#include <examples/Advanced/Utilities/ArrayBest.hpp>
#include <examples/Advanced/Utilities/ArrayRecombiner.hpp>
#include <examples/Advanced/Utilities/Spigot.hpp>
#include <examples/Advanced/Utilities/Trigger.hpp>
#include <examples/Advanced/Utilities/VoiceDistribute.hpp>
#include <examples/Advanced/Utilities/VoiceSpread.hpp>
#include <examples/Advanced/Synth/Wavecycle.hpp>
#include <AvndProcesses/Queue.hpp>
#include <AvndProcesses/Table.hpp>
#include <AvndProcesses/Table1D.hpp>
#include <AvndProcesses/Table2D.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <ossia/network/value/format_value.hpp>

#include "AllocCounter.hpp"

template <>
struct Catch::StringMaker<ossia::value>
{
  static std::string convert(const ossia::value& v) { return fmt::format("{}", v); }
};
template <>
struct Catch::StringMaker<std::optional<ossia::value>>
{
  static std::string convert(const std::optional<ossia::value>& v)
  {
    return v ? fmt::format("{}", *v) : "nothing";
  }
};

namespace
{
using score::test::run_exec;

template <typename T>
struct exec
{
  Process::ProcessModel& proc;
  Execution::DocumentPlugin& plug;
  std::shared_ptr<Execution::ProcessComponent> comp;
  oscr::safe_node<T>& node;
  int64_t date{};

  T& object() { return node.impl.effect; }

  Process::ControlInlet& control(int i)
  {
    auto* c = qobject_cast<Process::ControlInlet*>(proc.inlets()[i]);
    REQUIRE(c);
    return *c;
  }

  //! The inspector: the model inlet; applied from the execution queue.
  void gui(int i, const ossia::value& v)
  {
    control(i).setValue(v);
    run_exec(plug);
  }
  //! Picks a choice by name in the inspector's combo box: a Process::Enum
  //! holds the names themselves, a Process::ComboBox the values they stand for.
  void gui_choice(int i, const QString& name)
  {
    auto& ctl = control(i);
    if(auto* e = qobject_cast<Process::Enum*>(&ctl))
    {
      REQUIRE(ossia::contains(e->getValues(), name));
      gui(i, name.toStdString());
    }
    else if(auto* c = qobject_cast<Process::ComboBox*>(&ctl))
    {
      auto it = ossia::find_if(c->getValues(), [&](auto& p) { return p.first == name; });
      REQUIRE(it != c->getValues().end());
      gui(i, it->second);
    }
    else
    {
      FAIL("not a combo box: " << ctl.name().toStdString());
    }
  }
  void gui_bang(int i)
  {
    // ControlWidgets::ImpulseButton emits the signal, it does not setValue()
    control(i).valueChanged(ossia::impulse{});
    run_exec(plug);
  }

  //! A cable, or an address on the port: a value in the execution port.
  void port(int i, const ossia::value& v)
  {
    auto* in = static_cast<ossia::value_inlet*>(node.root_inputs()[i]);
    (*in)->write_value(v, 0);
  }

  //! Runs one tick; returns the last value of outlet `o`, if any (none for -1).
  std::optional<ossia::value> tick(int o = 0, int frames = 64)
  {
    auto all = tick_all(frames);
    if(o < 0)
      return std::nullopt;
    REQUIRE(std::size_t(o) < all.size());
    return all[o];
  }

  //! Heap allocations made by the object and its binding in the last tick.
  int run_allocations{};

  //! Runs one tick; returns the last value of each value outlet, if any.
  std::vector<std::optional<ossia::value>> tick_all(int frames = 64)
  {
    // Dates are in flicks: a tick of 0 samples does not run the object
    const double rate = plug.context().execState->sampleRate;
    const auto to_flicks = [&](int64_t samples) {
      return ossia::time_value{int64_t(samples * ossia::flicks_per_second<double> / rate)};
    };
    ossia::token_request tk;
    tk.prev_date = to_flicks(date);
    tk.date = to_flicks(date + frames);
    tk.start_sample = 0;
    tk.length_sample = frames;
    date += frames;

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    {
      alloc_counter::scope allocs;
      node.run(tk, ossia::exec_state_facade{plug.context().execState.get()});
      run_allocations = allocs.allocations();
    }
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    for(auto* in : node.root_inputs())
      if(auto* vi = in->template target<ossia::value_port>())
        vi->clear();

    std::vector<std::optional<ossia::value>> res;
    for(auto* outlet : node.root_outputs())
    {
      auto& r = res.emplace_back();
      if(auto* vo = outlet->template target<ossia::value_port>())
      {
        if(!vo->get_data().empty())
          r = vo->get_data().back().value;
        vo->clear();
      }
    }
    return res;
  }
};

template <typename T, typename F>
void with(const QString& uuid, F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, uuid, {});
    if(!proc)
      SKIP("not built");

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc->id());
    REQUIRE(it != procs.end());
    REQUIRE(it->second->node);
    auto comp = it->second;
    exec<T> e{*proc, plug, comp, static_cast<oscr::safe_node<T>&>(*comp->node)};
    f(e);
    QApplication::processEvents();
  });
}

const ossia::value bang{ossia::impulse{}};
const QString enumerator_uuid = QStringLiteral("7e998d33-864d-4483-83f4-a9db48e5703f");
const QString counter_uuid = QStringLiteral("acdc0a7e-676f-462c-b46d-c6cd99fa74a2");
const QString value_delay_uuid = QStringLiteral("39a7a489-a86b-4eaa-a617-ec2c9d559744");
const QString spigot_uuid = QStringLiteral("8b75d69b-5ce4-4360-a066-c4a7f37f3353");
const QString array_best_uuid = QStringLiteral("9e793245-72a1-4aa2-a813-5f5836cf1637");
const QString recombiner_uuid = QStringLiteral("8a833254-04ef-42f0-bd39-a8a3b8ce94c3");
const QString accumulator_uuid = QStringLiteral("5c5b37b5-da06-432a-bc51-81657b6d59e1");
const QString wavecycle_uuid = QStringLiteral("494bd8a3-e973-4fb0-b84b-b4ed3c0068a1");
const QString queue_uuid = QStringLiteral("8f68b81e-e5ba-4a10-a888-6581a5d770fe");

//! "A | B | C": the names of the inlets, to check the indices used.
template <typename E>
std::string inlet_names(E& e)
{
  std::string names;
  for(auto* i : e.proc.inlets())
    names += (names.empty() ? "" : " | ") + i->name().toStdString();
  return names;
}
}

// Enumerator inlets: Trigger, List, Mode, Bounds, Interval
TEST_CASE("Enumerator through the binding: a list, then bangs", "[avnd][enumerator][execution]")
{
  with<ao::Enumerator>(enumerator_uuid, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 5);
    REQUIRE(e.proc.inlets()[0]->name() == "Trigger");
    REQUIRE(e.proc.inlets()[1]->name() == "List");
    const auto list = ossia::value{std::vector<ossia::value>{1, 3, 4, 5, 12, 14}};

    // The list arrives once (Object Filter sends it when it changes)
    e.port(1, list);
    CHECK_FALSE(e.tick());

    e.port(0, bang);
    auto v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{1});

    // The list is not re-sent: the next bang still walks it
    e.port(0, bang);
    v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{3});

    e.port(0, ossia::value{4});
    v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{12});
  });
}

TEST_CASE("Enumerator through the binding: automatic modes from the inspector", "[avnd][enumerator][execution]")
{
  with<ao::Enumerator>(enumerator_uuid, [](auto& e) {
    e.port(1, ossia::value{std::vector<ossia::value>{1, 3, 4}});
    e.tick();
    e.gui_choice(2, "EveryTick"); // Mode
    CHECK(e.object().inputs.mode.value == ao::Enumerator::EveryTick);
    auto v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{1});
    v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{3});
  });
}

// Counter inlets: Mode, Max, Output, Reset, Send; messages: Increase
TEST_CASE("Counter through the binding: Output in Manually mode", "[avnd][counter][execution]")
{
  with<examples::Counter>(counter_uuid, [](auto& e) {
    REQUIRE(e.proc.inlets()[3]->name() == "Output");
    REQUIRE(e.proc.inlets()[4]->name() == "Reset");
    e.gui_choice(5, "Manually");
    REQUIRE(e.object().inputs.when.value == examples::Counter::Manually);
    e.tick();
    e.object().count = 5;
    // Nothing goes out by itself
    CHECK_FALSE(e.tick());

    SECTION("inspector button")
    {
      e.gui_bang(3);
      auto v = e.tick();
      REQUIRE(v);
      CHECK(*v == ossia::value{5});
      CHECK_FALSE(e.tick());
    }
    SECTION("cable / address")
    {
      e.port(3, bang);
      auto v = e.tick();
      REQUIRE(v);
      CHECK(*v == ossia::value{5});
      CHECK_FALSE(e.tick());
    }
    SECTION("Reset then Output")
    {
      e.gui_bang(4);
      CHECK_FALSE(e.tick()); // Manually: reset does not send
      e.gui_bang(3);
      auto v = e.tick();
      REQUIRE(v);
      CHECK(*v == ossia::value{0});
    }
  });
}

// Value Delay inlets: In, Length, Count, Mode, Time
TEST_CASE("Value Delay through the binding: the Time control", "[avnd][value_delay][execution]")
{
  with<examples::helpers::ValueDelay>(value_delay_uuid, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 10);
    CHECK(e.proc.inlets()[4]->name() == "Time");
    // The inspector's time chooser: {time, mode}, mode 0 is seconds
    e.gui(4, ossia::value{ossia::vec2f{0.25f, 0.f}});
    CHECK(e.object().inputs.time.value == 0.25f);
    // A cable or an OSC message: a plain number is seconds too
    e.port(4, ossia::value{0.5f});
    e.tick();
    CHECK(e.object().inputs.time.value == 0.5f);
    e.port(4, ossia::value{2});
    e.tick();
    CHECK(e.object().inputs.time.value == 2.f);
  });
}

// Value Delay inlets: In, Length, Count, Mode, Time, Feedback, Mix, Freeze,
// Clear, Smooth. Outlets: Out, Mix.
TEST_CASE("Value Delay through the binding: any value, and the Mix outlet", "[avnd][value_delay][execution]")
{
  with<examples::helpers::ValueDelay>(value_delay_uuid, [](auto& e) {
    REQUIRE(inlet_names(e) == "In | Length | Count | Mode | Time | Feedback | Mix | Freeze | Clear | Smooth");
    e.gui(1, 1); // Length
    e.gui(2, 1); // Count
    e.gui(3, 1); // Messages
    e.gui(6, 0.f); // Mix: In only

    e.port(0, ossia::value{std::string{"a"}});
    e.tick();
    e.port(0, ossia::value{ossia::vec3f{1.f, 2.f, 3.f}});
    auto out = e.tick(0);
    REQUIRE(out);
    CHECK(*out == ossia::value{std::vector<ossia::value>{std::string{"a"}}});

    // A tick without message: the vec3 is what In is, on the Mix outlet
    auto mix = e.tick(1);
    REQUIRE(mix);
    CHECK(*mix == ossia::value{ossia::vec3f{1.f, 2.f, 3.f}});

    // Clear from the inspector: the tap reads In
    e.gui_bang(8);
    out = e.tick(0);
    REQUIRE(out);
    CHECK(*out == ossia::value{std::vector<ossia::value>{ossia::vec3f{1.f, 2.f, 3.f}}});
  });
}

TEST_CASE("Spigot through the binding: Enabled from the inspector and from a cable", "[avnd][spigot][execution]")
{
  with<ao::Spigot>(spigot_uuid, [](auto& e) {
    REQUIRE(inlet_names(e) == "Input | Enabled");
    e.port(0, ossia::value{1.5f});
    CHECK_FALSE(e.tick()); // disabled by default

    e.gui(1, ossia::value{true});
    e.port(0, ossia::value{2.5f});
    auto v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{2.5f});
    CHECK_FALSE(e.tick()); // only what arrives

    // A cable or an OSC message with a number: 0 disables, 1 enables
    e.port(1, ossia::value{0});
    e.port(0, ossia::value{3.f});
    CHECK_FALSE(e.tick());
    e.port(1, ossia::value{1});
    e.port(0, ossia::value{4.f});
    CHECK(e.tick() == ossia::value{4.f});
    e.port(1, ossia::value{0.f});
    e.port(0, ossia::value{5.f});
    CHECK_FALSE(e.tick());
  });
}

TEST_CASE("Spigot through the binding: a bang on Enabled opens it for that tick", "[avnd][spigot][execution]")
{
  with<ao::Spigot>(spigot_uuid, [](auto& e) {
    // A Bang: one impulse
    e.port(1, bang);
    e.port(0, ossia::value{1.f});
    CHECK(e.tick() == ossia::value{1.f});
    e.port(0, ossia::value{2.f});
    CHECK_FALSE(e.tick());

    // A held Button: an impulse at every tick
    for(float v : {3.f, 4.f, 5.f})
    {
      e.port(1, bang);
      e.port(0, ossia::value{v});
      CHECK(e.tick() == ossia::value{v});
    }
    e.port(0, ossia::value{6.f});
    CHECK_FALSE(e.tick());

    // Already enabled: a bang leaves it enabled
    e.gui(1, ossia::value{true});
    e.port(1, bang);
    e.port(0, ossia::value{7.f});
    CHECK(e.tick() == ossia::value{7.f});
    e.port(0, ossia::value{8.f});
    CHECK(e.tick() == ossia::value{8.f});
  });
}

TEST_CASE("Array recombiner through the binding: lists and vectors", "[avnd][recombiner][execution]")
{
  with<ao::ArrayRecombiner>(recombiner_uuid, [](auto& e) {
    INFO(inlet_names(e));
    REQUIRE(e.proc.inlets().size() == 3);
    e.gui(1, ossia::value{2});
    e.port(0, ossia::value{std::vector<ossia::value>{1, 2, 3, 4, 5, 6}});
    auto v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{std::vector<ossia::value>{
               std::vector<ossia::value>{1, 2}, std::vector<ossia::value>{3, 4},
               std::vector<ossia::value>{5, 6}}});
    // Nothing new: nothing out
    CHECK_FALSE(e.tick());
    e.port(0, ossia::value{ossia::vec4f{1.f, 2.f, 3.f, 4.f}});
    v = e.tick();
    REQUIRE(v);
    CHECK(*v == ossia::value{std::vector<ossia::value>{
               std::vector<ossia::value>{1.f, 2.f}, std::vector<ossia::value>{3.f, 4.f}}});
  });
}

TEST_CASE("Accumulator through the binding: Output in Manually mode", "[avnd][accumulator][execution]")
{
  with<ao::Accumulator>(accumulator_uuid, [](auto& e) {
    REQUIRE(inlet_names(e) == "In | Reset | Output | Send");
    e.gui_choice(3, "Manually");
    REQUIRE(e.object().inputs.when.value == ao::Accumulator::Manually);
    for(float f : {1.f, 2.f, 3.f})
    {
      e.port(0, ossia::value{f});
      CHECK_FALSE(e.tick(0)); // Sum: nothing until the bang
    }
    SECTION("inspector")
    {
      e.gui_bang(2);
      CHECK(e.tick(0) == ossia::value{6.f});
    }
    SECTION("cable / OSC")
    {
      e.port(2, bang);
      CHECK(e.tick(0) == ossia::value{6.f});
    }
    CHECK_FALSE(e.tick(0));
  });
}

TEST_CASE("Buffer queue through the binding: Bang and Clear", "[avnd][queue][execution]")
{
  with<avnd_tools::Queue>(queue_uuid, [](auto& e) {
    REQUIRE(inlet_names(e) == "Input | Max length | Clear | Lock | Mode | Data | Bang | Pop");
    for(int i : {1, 2, 3})
    {
      e.port(0, ossia::value{i});
      e.tick();
    }
    SECTION("Bang from the inspector and from a cable")
    {
      e.gui_bang(6);
      CHECK(e.tick());
      e.port(6, bang);
      CHECK(e.tick());
    }
    SECTION("Clear: an impulse clears once")
    {
      e.port(2, bang);
      e.tick();
      CHECK_FALSE(e.object().inputs.clear.value); // released after the tick
      e.port(0, ossia::value{7});
      e.tick();
      e.gui_bang(6);
      auto v = e.tick();
      REQUIRE(v);
      INFO(fmt::format("{}", *v));
      // Only what came after the clear
      CHECK(ossia::convert<std::string>(*v).find('1') == std::string::npos);
    }
  });
}

TEST_CASE("Buffer queue through the binding: modes by label and by position", "[avnd][queue][execution]")
{
  with<avnd_tools::Queue>(queue_uuid, [](auto& e) {
    REQUIRE(inlet_names(e) == "Input | Max length | Clear | Lock | Mode | Data | Bang | Pop");
    e.gui(1, 2); // Max length
    // Every tick, the default: every tick, input or not
    e.port(0, ossia::value{1});
    CHECK(e.tick() == ossia::value{1});
    CHECK(e.tick() == ossia::value{1});

    e.gui_choice(4, "When full");
    CHECK_FALSE(e.tick());
    e.port(0, ossia::value{2});
    CHECK(e.tick() == ossia::value{1});
    CHECK(e.tick() == ossia::value{1});

    // A message picks a mode by position: 6 is "On bang"
    e.port(4, ossia::value{6});
    CHECK_FALSE(e.tick());
    e.gui_bang(6);
    CHECK(e.tick() == ossia::value{1});

    // or by label
    e.port(4, ossia::value{std::string{"On input"}});
    CHECK_FALSE(e.tick());
    e.gui_choice(5, "Newest");
    e.port(0, ossia::value{3});
    CHECK(e.tick() == ossia::value{3});
    CHECK_FALSE(e.tick());

    // 7 is "On bang, pop oldest": each Bang takes the oldest out
    e.port(4, ossia::value{7});
    e.gui_choice(5, "Oldest");
    e.tick();
    e.gui_bang(6);
    CHECK(e.tick() == ossia::value{2});
    e.gui_bang(6);
    CHECK(e.tick() == ossia::value{3});
    CHECK(e.object().buffer.empty());
  });
}

TEST_CASE("Array best through the binding: sends when an array arrives", "[avnd][array-best][execution]")
{
  with<ao::ArrayBest>(array_best_uuid, [](auto& e) {
    INFO(inlet_names(e));
    e.port(0, ossia::value{std::vector<ossia::value>{0.1f, 0.7f, 0.2f}});
    CHECK(e.tick(0) == ossia::value{1}); // Index
    // Nothing new: nothing out, instead of the same index at every tick
    CHECK_FALSE(e.tick(0));
    // A control change recomputes with the last array
    e.gui_choice(1, "Lowest");
    CHECK(e.tick(0) == ossia::value{0});
  });
}

TEST_CASE("Impulse buttons are not pressed by starting the execution", "[avnd][impulse][execution]")
{
  with<ao::Accumulator>(accumulator_uuid, [](auto& e) {
    CHECK_FALSE(e.object().bang);
  });
  with<avnd_tools::Queue>(queue_uuid, [](auto& e) {
    CHECK_FALSE(e.object().banged);
  });
}

// Wavecycle inlets: Curve, Frequency
TEST_CASE("Wavecycle through the binding: a list or vec on the frequency is a chord", "[avnd][wavecycle][execution]")
{
  with<ao::Wavecycle>(wavecycle_uuid, [](auto& e) {
    INFO(inlet_names(e));
    auto& freq = e.object().inputs.frequency;
    e.port(1, ossia::vec3f{220.f, 330.f, 440.f});
    e.tick(-1);
    CHECK(freq.list == std::vector<float>{220.f, 330.f, 440.f});
    CHECK(freq.value == 220.f);

    e.port(1, ossia::value{std::vector<ossia::value>{100, 200.f}});
    e.tick(-1);
    CHECK(freq.list == std::vector<float>{100.f, 200.f});

    // The spinbox: back to one voice
    e.gui(1, 500.f);
    e.tick(-1);
    CHECK(freq.list == std::vector<float>{500.f});
    CHECK(freq.value == 500.f);
  });
}

TEST_CASE("Wavecycle through the binding: a new one plays its default frequency", "[avnd][wavecycle][execution]")
{
  with<ao::Wavecycle>(wavecycle_uuid, [](auto& e) {
    auto& freq = e.object().inputs.frequency;
    auto& ctl = e.control(1);
    INFO("model value " << ossia::value_to_pretty_string(ctl.value()) << " init "
                        << ossia::value_to_pretty_string(ctl.init()));
    CHECK(ctl.value() == ossia::value{220.f});
    e.tick(-1);
    INFO("value " << freq.value << " list size " << freq.list.size()
                  << (freq.list.empty() ? "" : " list[0] " + std::to_string(freq.list[0])));
    CHECK(freq.value == 220.f);
    CHECK((freq.list.empty() || freq.list == std::vector<float>{220.f}));

    // And it is heard: a curve to play, and samples that are not all zero.
    INFO("curve segments " << e.object().inputs.curve.value.size());
    CHECK(!e.object().inputs.curve.value.empty());
    double energy = 0.;
    for(int k = 0; k < 20; k++)
    {
      e.tick(-1, 64);
      auto* out = e.node.root_outputs()[0]->template target<ossia::audio_port>();
      REQUIRE(out);
      for(const auto& channel : out->get())
        for(double sample : channel)
          energy += std::abs(sample);
    }
    INFO("output energy " << energy);
    CHECK(energy > 0.);
  });
}

TEST_CASE("Wavecycle through the binding: one created while playing plays its default frequency", "[avnd][wavecycle][execution]")
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    run_exec(plug);
    REQUIRE(plug.baseScenario());

    auto* proc = score::test::add_process(*doc, wavecycle_uuid, {});
    if(!proc)
      SKIP("not built");
    run_exec(plug);
    QApplication::processEvents();
    run_exec(plug);

    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc->id());
    REQUIRE(it != procs.end());
    REQUIRE(it->second->node);
    auto comp = it->second;
    exec<ao::Wavecycle> e{
        *proc, plug, comp, static_cast<oscr::safe_node<ao::Wavecycle>&>(*comp->node)};
    auto& freq = e.object().inputs.frequency;
    e.tick(-1);
    INFO("value " << freq.value << " list size " << freq.list.size()
                  << (freq.list.empty() ? "" : " list[0] " + std::to_string(freq.list[0])));
    CHECK(freq.value == 220.f);
    CHECK((freq.list.empty() || freq.list == std::vector<float>{220.f}));
    QApplication::processEvents();
  });
}

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>

TEST_CASE("A port renamed just before its process is removed leaves the old node alone", "[execution][ports]")
{
  // The rename rebinds the port's address through a queued connection: it runs
  // after the process, its node and the node's inlets are gone.
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, spigot_uuid, {});
    if(!proc)
      SKIP("not built");
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& itv = score::test::base_interval(*doc);
    plug.reload(true, itv);
    run_exec(plug);
    // Published: the port's address is its score:/controls parameter
    auto* port = proc->inlets()[1];
    port->setScriptable(true);
    for(int i = 0; i < 3; i++)
    {
      QApplication::processEvents();
      run_exec(plug);
    }

    const auto id = proc->id();
    port->setExposed(QStringLiteral("renamed"));
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{itv, id});
    for(int i = 0; i < 3; i++)
    {
      run_exec(plug);
      QApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    run_exec(plug);
    CHECK(itv.processes.find(id) == itv.processes.end());
  });
}

// Trigger inlets: Input, Ceil, Mode; outlets: Enter, Leave, State
TEST_CASE("Trigger through the binding: the state follows the zone", "[avnd][trigger][execution]")
{
  with<examples::Trigger>(QStringLiteral("37998523-7a8a-4d12-8bd9-37e49adea083"), [](auto& e) {
    REQUIRE(e.proc.outlets().size() == 3);
    REQUIRE(e.proc.outlets()[2]->name() == "State");
    e.gui(1, ossia::vec2f{0.3f, 0.6f});

    // Sent on every tick, before anything came in too
    CHECK(e.tick(2) == ossia::value{false});

    // Above / below: on above the range, off below it, unchanged in between
    e.port(0, 0.8f);
    CHECK(e.tick(2) == ossia::value{true});
    CHECK(e.tick(2) == ossia::value{true});
    e.port(0, 0.5f);
    CHECK(e.tick(2) == ossia::value{true});
    e.port(0, 0.1f);
    CHECK(e.tick(2) == ossia::value{false});
    e.port(0, 0.5f);
    CHECK(e.tick(2) == ossia::value{false});

    // The impulses still mark the changes
    e.port(0, 0.9f);
    CHECK(e.tick(0).has_value());
    e.port(0, 0.95f);
    CHECK(!e.tick(0).has_value());

    // Outside / inside: on in the range
    e.gui_choice(2, "Outside/Inside");
    e.port(0, 0.5f);
    e.tick(2);
    e.port(0, 0.45f);
    CHECK(e.tick(2) == ossia::value{true});
    e.port(0, 0.7f);
    CHECK(e.tick(2) == ossia::value{false});
    e.port(0, 0.2f);
    CHECK(e.tick(2) == ossia::value{false});
    e.port(0, 0.3f);
    CHECK(e.tick(2) == ossia::value{true});
  });
}

namespace
{
const QString table1d_uuid = QStringLiteral("a7b3c1d2-4e5f-6789-abcd-ef0123456781");
const QString table2d_uuid = QStringLiteral("b8c4d2e3-5f60-7890-bcde-f01234567892");
const QString table_nd_uuid = QStringLiteral("98418d3a-58c3-4d1f-b716-83c0988174c3");

ossia::value list_of(std::initializer_list<ossia::value> v)
{
  return ossia::value{std::vector<ossia::value>(v)};
}

bool nothing_sent(const std::vector<std::optional<ossia::value>>& outs)
{
  return std::ranges::none_of(outs, [](const auto& o) { return o.has_value(); });
}

//! The process stops and starts again, as in a loop.
template <typename E>
void restart(E& e)
{
  e.comp->OSSIAProcess().stop();
  e.comp->OSSIAProcess().start();
}

enum Table1DOutlet
{
  Output,
  Front,
  Back,
  Size,
  All
};
}

TEST_CASE("Table (1D) through the binding: sends its content when it changes", "[avnd][table][execution]")
{
  with<avnd_tools::Table1D>(table1d_uuid, [](auto& e) {
    REQUIRE(
        inlet_names(e)
        == "Read | Set | Prepend | Append | Insert | Erase | Pop front | Pop back | "
           "Resize | Fill | Clear | Lock | Dump");

    // The first tick sends the state the table starts with
    auto outs = e.tick_all();
    CHECK(outs[Size] == ossia::value{0});
    CHECK(outs[All] == list_of({}));

    // Then nothing, and without allocating, as long as nothing changes
    e.port(3, ossia::value{std::string(100, 'x')});
    e.tick_all();
    for(int i = 0; i < 3; i++)
    {
      INFO("tick " << i);
      CHECK(nothing_sent(e.tick_all()));
      CHECK(e.run_allocations == 0);
    }

    e.port(3, ossia::value{2});
    outs = e.tick_all();
    CHECK(outs[Output] == std::nullopt);
    CHECK(outs[Size] == ossia::value{2});
    CHECK(outs[Front] == ossia::value{std::string(100, 'x')});
    CHECK(outs[Back] == ossia::value{2});
    CHECK(outs[All] == list_of({std::string(100, 'x'), 2}));
    CHECK(nothing_sent(e.tick_all()));

    // A read sends the cell, and only it
    e.port(0, ossia::value{1});
    outs = e.tick_all();
    CHECK(outs[Output] == ossia::value{2});
    CHECK(outs[All] == std::nullopt);
    CHECK(nothing_sent(e.tick_all()));
    // Outside of the table: nothing
    e.port(0, ossia::value{7});
    CHECK(nothing_sent(e.tick_all()));

    // An edit that changes nothing sends nothing
    e.port(8, ossia::value{2}); // Resize to the same size
    CHECK(nothing_sent(e.tick_all()));

    // Dump sends the table again
    e.gui_bang(12);
    outs = e.tick_all();
    CHECK(outs[Output] == list_of({std::string(100, 'x'), 2}));
    CHECK(outs[All] == list_of({std::string(100, 'x'), 2}));
    CHECK(outs[Size] == ossia::value{2});

    e.port(1, list_of({0, 5})); // Set
    outs = e.tick_all();
    CHECK(outs[All] == list_of({5, 2}));
  });
}

TEST_CASE("Table (1D) through the binding: Lock ignores the edits", "[avnd][table][execution]")
{
  with<avnd_tools::Table1D>(table1d_uuid, [](auto& e) {
    e.port(3, ossia::value{1});
    e.tick_all();

    e.gui(11, true); // Lock
    e.port(1, list_of({0, 5}));         // Set
    e.port(2, ossia::value{0});         // Prepend
    e.port(3, ossia::value{2});         // Append
    e.port(4, list_of({0, 3}));         // Insert
    e.port(5, ossia::value{0});         // Erase
    e.port(6, ossia::value{true});      // Pop front
    e.port(7, ossia::value{true});      // Pop back
    e.port(8, ossia::value{10});        // Resize
    e.port(9, ossia::value{4});         // Fill
    CHECK(nothing_sent(e.tick_all()));
    e.gui(10, true); // Clear, held
    CHECK(nothing_sent(e.tick_all()));
    e.gui(10, false);
    CHECK(e.object().buffer == std::vector<ossia::value>{1});

    // Reads still work
    e.port(0, ossia::value{0});
    CHECK(e.tick_all()[Output] == ossia::value{1});

    e.gui(11, false);
    e.port(3, ossia::value{2});
    CHECK(e.tick_all()[All] == list_of({1, 2}));
  });
}

TEST_CASE("Table (1D) through the binding: a restart keeps the content and sends it", "[avnd][table][execution]")
{
  with<avnd_tools::Table1D>(table1d_uuid, [](auto& e) {
    e.port(3, ossia::value{1});
    e.tick_all();
    CHECK(nothing_sent(e.tick_all()));

    restart(e);
    auto outs = e.tick_all();
    CHECK(outs[Size] == ossia::value{1});
    CHECK(outs[All] == list_of({1}));
  });
}

TEST_CASE("Table (2D) through the binding: sends its shape when it changes, Lock, restart", "[avnd][table][execution]")
{
  with<avnd_tools::Table2D>(table2d_uuid, [](auto& e) {
    REQUIRE(
        inlet_names(e)
        == "Read | Read row | Read column | Set cell | Set row | Set column | Clear cell | "
           "Clear row | Clear column | Insert row | Insert column | Erase row | Erase column | "
           "Append row | Append column | Resize | Fill | Transpose | Clear | Lock | Dump");
    enum
    {
      Output,
      Row,
      Column,
      Rows,
      Columns,
      Size
    };
    auto outs = e.tick_all();
    CHECK(outs[Rows] == ossia::value{0});
    CHECK(outs[Size] == ossia::value{0});

    e.port(3, list_of({1, 2, std::string(100, 'x')}));
    outs = e.tick_all();
    CHECK(outs[Rows] == ossia::value{2});
    CHECK(outs[Columns] == ossia::value{3});
    CHECK(outs[Size] == ossia::value{6});

    for(int i = 0; i < 3; i++)
    {
      INFO("tick " << i);
      CHECK(nothing_sent(e.tick_all()));
      CHECK(e.run_allocations == 0);
    }

    // A read sends once
    e.port(1, ossia::value{1});
    outs = e.tick_all();
    REQUIRE(outs[Row]);
    const auto row = ossia::convert<std::vector<ossia::value>>(*outs[Row]);
    REQUIRE(row.size() == 3);
    CHECK(!row[0].valid());
    CHECK(row[2] == ossia::value{std::string(100, 'x')});
    CHECK(nothing_sent(e.tick_all()));

    // Locked: no edit
    e.gui(19, true);
    e.port(13, ossia::value{1});      // Append row
    e.port(17, ossia::value{true});   // Transpose
    e.port(15, list_of({5, 5}));      // Resize
    e.gui(18, true);                  // Clear
    CHECK(nothing_sent(e.tick_all()));
    e.gui(18, false);
    e.gui(19, false);
    CHECK(e.object().num_rows() == 2);
    CHECK(e.object().num_cols() == 3);

    // A restart keeps the content and sends it again
    restart(e);
    CHECK(e.tick_all()[Size] == ossia::value{6});
  });
}

TEST_CASE("Table (N-D) through the binding: sends its shape when it changes, Lock, restart", "[avnd][table][execution]")
{
  with<avnd_tools::Table>(table_nd_uuid, [](auto& e) {
    REQUIRE(
        inlet_names(e)
        == "Read | Set cell | Clear cell | Resize | Fill | Dimensions | Clear | Lock | Dump");
    enum
    {
      Output,
      Shape,
      Size
    };
    e.gui(5, 2); // Dimensions
    auto outs = e.tick_all();
    CHECK(outs[Size] == ossia::value{0});

    e.port(1, list_of({1, 2, 7}));
    outs = e.tick_all();
    CHECK(outs[Shape] == list_of({2, 3}));
    CHECK(outs[Size] == ossia::value{6});
    for(int i = 0; i < 3; i++)
    {
      INFO("tick " << i);
      CHECK(nothing_sent(e.tick_all()));
      CHECK(e.run_allocations == 0);
    }

    e.port(0, list_of({1, 2}));
    CHECK(e.tick_all()[Output] == ossia::value{7});

    // Locked: no edit, and Dimensions waits for the release
    e.gui(7, true);
    e.port(1, list_of({4, 4, 1}));
    e.gui(5, 3);
    e.gui(6, true); // Clear
    CHECK(nothing_sent(e.tick_all()));
    e.gui(6, false);
    CHECK(e.object().outputs.shape.value == std::nullopt);
    e.gui(7, false);
    outs = e.tick_all();
    CHECK(outs[Shape] == list_of({0, 0, 0}));

    e.port(1, list_of({0, 0, 0, 1}));
    e.tick_all();
    // A restart keeps the content and sends it again
    restart(e);
    CHECK(e.tick_all()[Size] == ossia::value{1});
  });
}

// tests/testdata/tables-with-preserve.score: the three tables of a document
// saved by score 3.7 with the Preserve control they had then (on for the 2D
// table), with cables into and out of them.
TEST_CASE("A document saved with the tables' Preserve control loads without it", "[avnd][table][upgrade]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QFile f{QStringLiteral(SCORE_TEST_DATA_DIR "/tables-with-preserve.score")};
    REQUIRE(f.open(QIODevice::ReadOnly));
    auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
    auto* doc = ctx.docManager.loadDocument(
        ctx, QStringLiteral("tables-with-preserve"), f.readAll(), JSONObject::type(),
        *delegates.begin());
    QApplication::processEvents();
    REQUIRE(doc);

    auto& itv = score::test::base_interval(*doc);
    const auto find = [&](const QString& uuid) -> Process::ProcessModel& {
      const auto key = UuidKey<Process::ProcessModel>::fromString(uuid);
      auto it = ossia::find_if(itv.processes, [&](auto& p) { return p.concreteKey() == key; });
      REQUIRE(it != itv.processes.end());
      return *it;
    };
    const auto names = [](const Process::ProcessModel& p) {
      std::string n;
      for(auto* i : p.inlets())
        n += (n.empty() ? "" : " | ") + i->name().toStdString();
      return n;
    };
    auto& t1 = find(table1d_uuid);
    auto& t2 = find(table2d_uuid);
    auto& tn = find(table_nd_uuid);
    CHECK(
        names(t1)
        == "Read | Set | Prepend | Append | Insert | Erase | Pop front | Pop back | "
           "Resize | Fill | Clear | Lock | Dump");
    CHECK(
        names(t2)
        == "Read | Read row | Read column | Set cell | Set row | Set column | Clear cell | "
           "Clear row | Clear column | Insert row | Insert column | Erase row | Erase column | "
           "Append row | Append column | Resize | Fill | Transpose | Clear | Lock | Dump");
    CHECK(
        names(tn)
        == "Read | Set cell | Clear cell | Resize | Fill | Dimensions | Clear | Lock | Dump");

    // The saved values of the other controls stay
    auto* dims = qobject_cast<Process::ControlInlet*>(tn.inlets()[5]);
    REQUIRE(dims);
    CHECK(dims->value() == ossia::value{4});

    // Every cable keeps its two ends
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    REQUIRE(model.cables.size() == 4);
    std::vector<std::string> ends;
    for(auto& c : model.cables)
    {
      auto& src = c.source().find(doc->context());
      auto& snk = c.sink().find(doc->context());
      auto* sp = static_cast<Process::ProcessModel*>(src.parent());
      auto* kp = static_cast<Process::ProcessModel*>(snk.parent());
      ends.push_back(QString{
          sp->metadata().getName() + "." + src.name() + " -> " + kp->metadata().getName()
          + "." + snk.name()}
                         .toStdString());
    }
    std::ranges::sort(ends);
    CHECK(
        ends
        == std::vector<std::string>{
            "Array Flattener.Value Out -> Table.Set cell",
            "Combine inlets.18.Output -> Table (1D).Set",
            "Combine inlets.19.Output -> Table (2D).Set cell",
            "Table (2D).Output -> Array Flattener.32.Value In"});

    // Saved again, without it
    CHECK(!score::test::save_as_json(*doc).contains("\"Preserve\""));
  });
}

TEST_CASE("Retrigger: the inspector restarts capture unless frozen", "[avnd][rhythm][execution]")
{
  with<ao::Retrigger>(QStringLiteral("cf54464a-6c2c-4255-8a72-f2691463119a"), [](auto& e) {
    auto& button = e.control(7);
    REQUIRE(button.name() == "Trigger");
    QWidget inspector;
    auto* trigger = WidgetFactory::ImpulseButton::make_widget(
        button, score::IDocument::documentContext(e.proc), &inspector, &inspector);
    auto click = [&] {
      trigger->click();
      run_exec(e.plug);
    };
    auto& in = e.node.root_inputs()[0]->template cast<ossia::audio_port>();
    auto& out = e.node.root_outputs()[0]->template cast<ossia::audio_port>();
    // Feed each level for longer than a complete repeat, including at 192 kHz.
    e.gui(2, ossia::vec2f{0.001f, 0.f});
    e.gui(3, ossia::vec2f{0.001f, 0.f});
    auto play = [&](double level) {
      for(int block = 0; block < 4; ++block)
      {
        in.set_channels(2);
        for(int c = 0; c < 2; ++c)
          in.channel(c).assign(64, level);
        e.tick(-1);
      }
      REQUIRE(out.channels() == 2);
      REQUIRE(out.channel(0).size() >= 64);
      return out.channel(0)[63];
    };
    REQUIRE(play(0.125) == 0.125);
    CHECK(play(0.25) == 0.125);
    click();
    CHECK(play(0.5) == 0.5);
    CHECK(play(0.75) == 0.5);
    e.gui(11, true); // Freeze holds the captured sound, not the playback position.
    CHECK(play(0.25) == 0.5);
    click();
    CHECK(play(0.75) == 0.5);
    e.gui(1, false); // Bypass still plays the live input.
    CHECK(play(0.25) == 0.25);
    e.gui(1, true);
    CHECK(play(0.25) == 0.5);
    e.gui(11, false);
    click();
    CHECK(play(0.75) == 0.75);
  });
}

TEST_CASE("Retrigger: Active masks voices without editing the toggle", "[avnd][rhythm][execution]")
{
  with<ao::Retrigger>(QStringLiteral("cf54464a-6c2c-4255-8a72-f2691463119a"), [](auto& e) {
    auto& in = e.node.root_inputs()[0]->template cast<ossia::audio_port>();
    auto& out = e.node.root_outputs()[0]->template cast<ossia::audio_port>();
    auto& active = e.node.root_inputs()[1]->template cast<ossia::value_port>();
    REQUIRE(e.control(1).name() == "Active");
    REQUIRE(e.control(9).name() == "Fade");
    e.gui(9, ossia::vec2f{0.f, 0.f});
    e.gui_choice(17, QStringLiteral("Wet"));
    // During the initial recording Wet is silent, bypass is the dry signal.
    auto tick = [&] {
      in.set_channels(2);
      in.channel(0).assign(64, .25);
      in.channel(1).assign(64, .75);
      e.tick(-1);
      REQUIRE(out.channels() == 2);
    };
    auto check = [&](int frame, double left, double right) {
      CAPTURE(frame);
      CHECK(out.channel(0)[frame] == left);
      CHECK(out.channel(1)[frame] == right);
    };
    active.write_value(ossia::vec2f{1.f, 0.f}, 15);
    active.write_value(std::vector<ossia::value>{false, true}, 48);
    tick();
    check(14, 0., 0.);
    check(15, 0., .75);
    check(47, 0., .75);
    check(48, .25, 0.);
    tick();
    check(0, .25, 0.);
    CHECK(e.control(1).value() == ossia::value{true});
    e.gui(1, false);
    tick();
    check(0, .25, .75);
    e.gui(1, true);
    tick();
    check(0, 0., 0.);
  });
}

TEST_CASE("Retrigger: independent clocks and choices, shared inspector", "[avnd][rhythm][execution]")
{
  with<ao::Retrigger>(QStringLiteral("cf54464a-6c2c-4255-8a72-f2691463119a"), [](auto& e) {
    using list = std::vector<ossia::value>;
    auto& in = e.node.root_inputs()[0]->template cast<ossia::audio_port>();
    auto& out = e.node.root_outputs()[0]->template cast<ossia::audio_port>();
    auto tick = [&] {
      in.set_channels(2);
      in.channel(0).assign(64, .25);
      in.channel(1).assign(64, .75);
      e.tick(-1);
      REQUIRE(out.channels() == 2);
    };
    const auto initial = e.control(2).value();
    const auto grid = e.control(8).value();
    const auto routing = e.control(17).value();
    e.gui(9, ossia::vec2f{0.f, 0.f});
    e.port(2, list{list{.125f, 0}, list{.25f, 3}});
    e.port(8, list{ossia::vec2f{2, 2}, list{.25f, 1, .125f}});
    e.port(17, list{"Wet", "0"});
    tick();
    auto& l = e.node.impl.full_state(0).inputs;
    auto& r = e.node.impl.full_state(1).inputs;
    CHECK(out.channel(0)[0] == 0.);
    CHECK(out.channel(1)[0] == .75);
    CHECK_FALSE(l.initial.sync);
    CHECK(l.initial.value == .125f);
    CHECK(r.initial.sync);
    CHECK_FALSE(r.initial.bar_sync);
    CHECK(r.initial.value == oscr::to_seconds(.25f, e.node.tempo));
    CHECK(l.quantize.value == halp::grid_value::bars(2));
    CHECK(r.quantize.value.unit == halp::grid_unit::note);
    CHECK(r.quantize.value.offset == .125);
    CHECK(e.control(2).value() == initial);
    CHECK(e.control(8).value() == grid);
    CHECK(e.control(17).value() == routing);

    // Until the execution command runs, neither the mode nor the stored
    // ratio may have been modified by the GUI thread.
    e.control(2).setValue(ossia::vec2f{.0625f, 2});
    CHECK_FALSE(l.initial.sync);
    CHECK_FALSE(r.initial.bar_sync);
    run_exec(e.plug);
    e.gui(8, ossia::vec2f{.5f, 1});
    e.gui_choice(17, QStringLiteral("Wet"));
    tick();
    for(auto state : e.node.impl.full_state())
    {
      CHECK(state.inputs.initial.sync);
      CHECK(state.inputs.initial.bar_sync);
      CHECK(state.inputs.initial.value == oscr::to_seconds(.0625f, e.node.tempo));
      CHECK(state.inputs.quantize.value == halp::grid_value::note(.5));
      CHECK(state.inputs.routing.value == state.inputs.routing.Wet);
    }
    CHECK(out.channel(1)[0] == 0.);
    e.gui(2, ossia::vec2f{.375f, 0});
    tick();
    for(auto state : e.node.impl.full_state())
    {
      CHECK_FALSE(state.inputs.initial.sync);
      CHECK(state.inputs.initial.value == .375f);
    }
  });
}

TEST_CASE("Voice Spread: edits and repeated cable values drive the same list", "[avnd][voices][execution]")
{
  with<ao::VoiceSpread>("0d65c299-08a6-42f3-956e-9963d0cafa1f", [](auto& e) {
    using list = ao::voice::List;
    CHECK(e.proc.category() == "Control/Polyphony");
    REQUIRE(e.proc.inlets().size() == 18);
    CHECK(e.tick() == ossia::value{list{.5f, 1.f}});
    CHECK_FALSE(e.tick());
    e.gui(1, 3);
    CHECK(e.tick() == ossia::value{list{.5f, .75f, 1.f}});
    e.gui_choice(2, "Below");
    CHECK(e.tick() == ossia::value{list{.5f, .25f, 0.f}});
    e.gui_choice(2, "Centered");
    e.port(0, .25f);
    CHECK(e.tick() == ossia::value{list{0.f, .25f, .5f}});
    e.port(0, .25f);
    CHECK(e.tick() == ossia::value{list{0.f, .25f, .5f}});
    CHECK_FALSE(e.tick());
    CHECK(e.control(0).value() == ossia::value{.5f});
    e.gui_choice(3, "Absolute");
    e.gui(0, 60.f);
    e.gui(4, 12.f);
    CHECK(e.tick() == ossia::value{list{48.f, 60.f, 72.f}});
    e.gui_choice(2, "Manual");
    CHECK(e.tick() == ossia::value{list{60.f, 60.f, 60.f}});
    e.gui(16, list{0.f, .5f, 1.f});
    CHECK(e.tick() == ossia::value{list{48.f, 60.f, 72.f}});
    e.gui_choice(2, "Curve");
    e.gui(17, list{list{ossia::vec2f{0.f, 1.f}, ossia::vec2f{1.f, 0.f}, 1.f}});
    CHECK(e.tick() == ossia::value{list{72.f, 60.f, 48.f}});
    e.gui_choice(2, "Random");
    const auto a = e.tick();
    REQUIRE(a);
    e.gui_bang(15);
    const auto b = e.tick();
    REQUIRE(b);
    CHECK(a != b);
    CHECK_FALSE(e.tick());
  });
}

TEST_CASE("Voice Distribute with Hold off: no phantom event, preserve payload, reset and resize", "[avnd][voices][execution]")
{
  with<ao::VoiceDistribute>("5ad78581-6694-40d6-ad41-2b9c9b8cb566", [](auto& e) {
    using list = ao::voice::List;
    REQUIRE(e.proc.inlets().size() == 10);
    CHECK(e.control(9).name() == "Hold");
    e.gui(9, false);
    CHECK_FALSE(e.tick());
    e.port(0, 0);
    auto out = e.tick_all();
    REQUIRE(out.size() == 2);
    CHECK(out[0] == ossia::value{list{0, list{}}});
    CHECK(out[1] == ossia::value{list{1, 0}});
    e.port(0, "hello");
    CHECK(e.tick() == ossia::value{list{list{}, "hello"}});
    e.port(0, bang);
    CHECK(e.tick() == ossia::value{list{bang, list{}}});
    e.gui_bang(8);
    CHECK_FALSE(e.tick());
    e.port(0, bang);
    CHECK(e.tick() == ossia::value{list{bang, list{}}});
    e.gui(1, 3);
    e.gui_choice(2, "Manual");
    e.gui(3, 3);
    e.port(0, list{.5f, 1});
    CHECK(e.tick() == ossia::value{list{list{}, list{}, list{.5f, 1}}});
    e.gui(1, 1);
    e.port(0, bang);
    CHECK(e.tick() == ossia::value{list{bang}});
  });
}

TEST_CASE("Voice Distribute holds the last value of each destination by default", "[avnd][voices][execution]")
{
  with<ao::VoiceDistribute>("5ad78581-6694-40d6-ad41-2b9c9b8cb566", [](auto& e) {
    using list = ao::voice::List;
    e.gui(1, 4);
    e.gui_choice(2, "Random");
    e.gui(7, 69);
    const ossia::value zeros{list{0.f, 0.f, 0.f, 0.f}};
    const auto initial = e.tick_all();
    REQUIRE(initial.size() == 2);
    CHECK(initial[0] == zeros);
    CHECK_FALSE(initial[1]);
    CHECK_FALSE(e.tick());
    auto dispatch = [&](float value, list expected, list mask) {
      e.port(0, value);
      const auto out = e.tick_all();
      CHECK(out[0] == ossia::value{expected});
      CHECK(out[1] == ossia::value{mask});
    };
    dispatch(.36f, {0.f, .36f, 0.f, 0.f}, {0, 1, 0, 0});
    dispatch(.5f, {.5f, .36f, 0.f, 0.f}, {1, 0, 0, 0});
    dispatch(.1f, {.5f, .1f, 0.f, 0.f}, {0, 1, 0, 0});
    dispatch(.8f, {.5f, .1f, 0.f, .8f}, {0, 0, 0, 1});
    e.gui_bang(8);
    CHECK(e.tick() == zeros);
    dispatch(.36f, {0.f, .36f, 0.f, 0.f}, {0, 1, 0, 0});
  });
}

TEST_CASE("Voice Distribute resizes held values and switches back to sparse events", "[avnd][voices][execution]")
{
  with<ao::VoiceDistribute>("5ad78581-6694-40d6-ad41-2b9c9b8cb566", [](auto& e) {
    using list = ao::voice::List;
    CHECK(e.control(9).value() == ossia::value{true});
    CHECK(e.tick() == ossia::value{list{0.f, 0.f}});
    e.port(0, .4f);
    CHECK(e.tick() == ossia::value{list{.4f, 0.f}});
    e.port(0, .9f);
    CHECK(e.tick() == ossia::value{list{.4f, .9f}});
    e.gui(1, 1);
    CHECK(e.tick() == ossia::value{list{.4f}});
    e.gui(1, 3);
    CHECK(e.tick() == ossia::value{list{.4f, 0.f, 0.f}});
    e.gui_choice(2, "Manual");
    e.gui(3, 2);
    e.port(0, .7f);
    CHECK(e.tick() == ossia::value{list{.4f, .7f, 0.f}});
    e.port(0, 0.f);
    CHECK(e.tick() == ossia::value{list{.4f, 0.f, 0.f}});
    e.gui(9, false);
    e.port(0, .3f);
    CHECK(e.tick() == ossia::value{list{list{}, .3f, list{}}});
    e.gui(9, true);
    CHECK(e.tick() == ossia::value{list{0.f, 0.f, 0.f}});
    e.gui_choice(2, "All");
    e.port(0, .6f);
    CHECK(e.tick() == ossia::value{list{.6f, .6f, .6f}});
    e.gui_choice(2, "Euclidean");
    e.gui(4, 0);
    e.port(0, 1.f);
    const auto rest = e.tick_all();
    CHECK_FALSE(rest[0]);
    CHECK(rest[1] == ossia::value{list{0, 0, 0}});
    e.gui_choice(2, "Manual");
    e.port(0, "hello");
    CHECK(e.tick() == ossia::value{list{.6f, "hello", .6f}});
  });
}

TEST_CASE("Scratch: grabbing the waveform resumes the interrupted glide", "[avnd][rhythm][scratch]")
{
  with<ao::Scratch>(QStringLiteral("29fef554-cd27-4513-947b-0147f6ed1773"), [](auto& e) {
    auto& doc = score::IDocument::documentContext(e.proc);
    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc, dfm, fd};
    QGraphicsScene scene;
    auto* parent = scene.addRect(QRectF{0., 0., 1200., 900.});
    e.proc.setFoldMode(Process::FoldMode::Unfolded);
    new Process::NodeItem{e.proc, pctx, TimeVal::fromMsecs(1000.), parent};
    QApplication::processEvents();
    QGraphicsItem* pad{};
    for(auto* item : scene.items())
    {
      auto rect = item->boundingRect();
      if(rect.height() == ao::rhythm::ScrubEdit::height() && rect.width() >= 320.
         && item->acceptedMouseButtons().testFlag(Qt::LeftButton))
        pad = item;
    }
    REQUIRE(pad);
    REQUIRE(e.control(3).value() == ossia::value{.5f});
    const auto mouse = [&](double x, bool down) {
      QGraphicsSceneMouseEvent ev{
          down ? QEvent::GraphicsSceneMousePress : QEvent::GraphicsSceneMouseRelease};
      ev.setButton(Qt::LeftButton);
      ev.setButtons(down ? Qt::LeftButton : Qt::NoButton);
      ev.setPos({x, 60.});
      ev.setScenePos(pad->mapToScene(ev.pos()));
      scene.sendEvent(pad, &ev);
      run_exec(e.plug);
    };
    auto& in = e.node.root_inputs()[0]->template cast<ossia::audio_port>();
    auto& out = e.node.root_outputs()[0]->template cast<ossia::audio_port>();
    const float rate = e.plug.context().execState->sampleRate;
    e.gui(2, ossia::vec2f{.002f, 0.f});
    e.gui(4, ossia::vec2f{16.f / rate, 0.f});
    e.gui(8, ossia::vec2f{0.f, 0.f});
    auto play = [&](int frames) {
      in.set_channels(1);
      in.channel(0).assign(frames, .375);
      e.tick(-1, frames);
      return out.channel(0)[0];
    };
    for(int i = 0; i < 8; ++i)
      REQUIRE(play(64) == .375);
    auto& fx = e.node.impl.effect.front();
    const auto right = pad->boundingRect().width() - 1.;
    mouse(right, true);
    play(8);
    CHECK(fx.grabbed);
    CHECK(fx.outputs.position.value == .75f);
    mouse(right, false);
    CHECK(play(1) == .375);
    CHECK_FALSE(fx.grabbed);
    mouse(1., true);
    play(1);
    CHECK(fx.outputs.position.value == .703125f);
    CHECK(fx.outputs.speed.value < 0.f);
    mouse(1., false);
    CHECK(play(1) == .375);
  });
}

TEST_CASE("Beat Juggler: pad velocity follows local press height", "[avnd][rhythm][pad-y]")
{
  with<ao::BeatJuggler>(QStringLiteral("0c078a3c-5a02-4085-8343-3b28c1e9c557"), [](auto& e) {
    auto& doc = score::IDocument::documentContext(e.proc);
    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc, dfm, fd};
    QGraphicsScene scene;
    auto* parent = scene.addRect(QRectF{0., 0., 1200., 900.});
    e.proc.setFoldMode(Process::FoldMode::Unfolded);
    new Process::NodeItem{e.proc, pctx, TimeVal::fromMsecs(1000.), parent};
    QApplication::processEvents();
    QGraphicsItem* pads{};
    for(auto* item : scene.items())
    {
      const auto rect = item->boundingRect();
      if(rect.height() == 68. && rect.width() >= 320.
         && item->acceptedMouseButtons().testFlag(Qt::LeftButton))
        pads = item;
    }
    REQUIRE(pads);
    auto& in = e.node.root_inputs()[0]->template cast<ossia::audio_port>();
    auto& out = e.node.root_outputs()[0]->template cast<ossia::audio_port>();
    e.gui(2, ossia::vec2f{.002f, 0.f});
    e.gui(6, ossia::vec2f{0.f, 0.f});
    e.gui(7, ossia::vec2f{0.f, 0.f});
    auto play = [&] {
      in.set_channels(1);
      in.channel(0).assign(64, .5);
      e.tick(-1, 64);
      return out.channel(0)[0];
    };
    for(int i = 0; i < 64; ++i)
      play();
    auto press = [&](double y) {
      for(bool down : {true, false})
      {
        QGraphicsSceneMouseEvent ev{
            down ? QEvent::GraphicsSceneMousePress : QEvent::GraphicsSceneMouseRelease};
        ev.setButton(Qt::LeftButton);
        ev.setButtons(down ? Qt::LeftButton : Qt::NoButton);
        ev.setPos({20., y});
        ev.setScenePos(pads->mapToScene(ev.pos()));
        scene.sendEvent(pads, &ev);
      }
      run_exec(e.plug);
      return play();
    };
    CHECK(std::abs(press(1.) - .5 / 127.) < 1e-6);
    CHECK(std::abs(press(17.) - 32. / 127.) < 1e-6);
    CHECK(press(33.) == .5);
    CHECK(std::abs(press(51.) - 32. / 127.) < 1e-6);
    CHECK(e.node.impl.effect.front().outputs.index.value == 9);
  });
}
