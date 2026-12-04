// Control to CV and CV to control, driven like in score, through the ossia
// binding: values with their timestamps in the execution port, audio in the
// audio ports, controls from the inspector.

#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExecutionSetup.hpp>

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
#include <ossia/network/value/format_value.hpp>

#include <QApplication>

#include <Avnd/Factories.hpp>
#include <Crousti/Executor.hpp>
#include <Crousti/ProcessModel.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <examples/Advanced/Utilities/CVToControl.hpp>
#include <examples/Advanced/Utilities/ControlToCV.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

template <>
struct Catch::StringMaker<ossia::value>
{
  static std::string convert(const ossia::value& v) { return fmt::format("{}", v); }
};

namespace
{
using Catch::Approx;
using score::test::run_exec;

template <typename T>
struct exec
{
  Process::ProcessModel& proc;
  Execution::DocumentPlugin& plug;
  std::shared_ptr<Execution::ProcessComponent> comp;
  oscr::safe_node<T>& node;
  int64_t date{};

  double rate() const { return plug.context().execState->sampleRate; }

  //! The inspector: the model inlet; applied from the execution queue.
  void gui(int i, const ossia::value& v)
  {
    auto* c = qobject_cast<Process::ControlInlet*>(proc.inlets()[i]);
    REQUIRE(c);
    c->setValue(v);
    run_exec(plug);
  }
  void gui_choice(int i, const QString& name)
  {
    auto* c = qobject_cast<Process::ControlInlet*>(proc.inlets()[i]);
    REQUIRE(c);
    if(auto* e = qobject_cast<Process::Enum*>(c))
      gui(i, name.toStdString());
    else if(auto* cb = qobject_cast<Process::ComboBox*>(c))
    {
      auto it = ossia::find_if(cb->getValues(), [&](auto& p) { return p.first == name; });
      REQUIRE(it != cb->getValues().end());
      gui(i, it->second);
    }
    else
      FAIL("not a choice: " << c->name().toStdString());
  }

  //! A cable: a value in the execution port, on a sample of the next buffer
  void value(int i, const ossia::value& v, int64_t sample = 0)
  {
    auto* in = node.root_inputs()[i]->template target<ossia::value_port>();
    REQUIRE(in);
    in->write_value(v, sample);
  }

  //! Audio for the next buffer: one constant or ramp per channel
  void audio(int i, const std::vector<std::vector<double>>& channels)
  {
    auto* in = node.root_inputs()[i]->template target<ossia::audio_port>();
    REQUIRE(in);
    in->set_channels(channels.size());
    for(std::size_t c = 0; c < channels.size(); c++)
      in->channel(c).assign(channels[c].begin(), channels[c].end());
  }

  void tick(int frames = 64)
  {
    const auto to_flicks = [&](int64_t samples) {
      return ossia::time_value{
          int64_t(samples * ossia::flicks_per_second<double> / rate())};
    };
    for(auto* outlet : node.root_outputs())
      if(auto* vo = outlet->template target<ossia::value_port>())
        vo->clear();

    ossia::token_request tk;
    tk.prev_date = to_flicks(date);
    tk.date = to_flicks(date + frames);
    tk.start_sample = 0;
    tk.length_sample = frames;
    date += frames;

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    node.run(tk, ossia::exec_state_facade{plug.context().execState.get()});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    for(auto* in : node.root_inputs())
      if(auto* vi = in->template target<ossia::value_port>())
        vi->clear();
  }

  //! The audio of the last buffer
  std::vector<std::vector<double>> signal(int o = 0)
  {
    auto* out = node.root_outputs()[o]->template target<ossia::audio_port>();
    REQUIRE(out);
    std::vector<std::vector<double>> res;
    for(std::size_t c = 0; c < out->channels(); c++)
      res.emplace_back(out->channel(c).begin(), out->channel(c).end());
    return res;
  }

  //! The values of the last buffer, with their samples
  std::vector<std::pair<int64_t, ossia::value>> values(int o = 0)
  {
    auto* out = node.root_outputs()[o]->template target<ossia::value_port>();
    REQUIRE(out);
    std::vector<std::pair<int64_t, ossia::value>> res;
    for(const auto& tv : out->get_data())
      res.emplace_back(tv.timestamp, tv.value);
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

const QString to_cv = QStringLiteral("22076692-8ac2-43e4-bfca-0bf7945a748b");
const QString to_control = QStringLiteral("6a0c1c9e-0b7d-4a51-9d6f-3e5d2f0a8c41");

bool all(const std::vector<double>& v, int from, int to, double x)
{
  for(int i = from; i < to; i++)
    if(v[i] != Approx(x).margin(1e-9))
      return false;
  return true;
}
}

// Inlets: Input, Smoothing, Smoothing time, Scale, Offset, Channels, Trigger length
TEST_CASE("Control to CV: a float is held, and steps on its sample", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 7);
    REQUIRE(e.proc.inlets()[0]->name() == "Input");

    // Nothing received: one channel of silence, as the object always gave
    e.tick();
    auto s = e.signal();
    REQUIRE(s.size() == 1);
    REQUIRE(s[0].size() >= 64);
    CHECK(all(s[0], 0, 64, 0.));

    // A value on sample 20: the buffer steps there
    e.value(0, 0.5f, 20);
    e.tick();
    s = e.signal();
    REQUIRE(s.size() == 1);
    CHECK(all(s[0], 0, 20, 0.));
    CHECK(all(s[0], 20, 64, 0.5));

    // Held while nothing comes
    e.tick();
    CHECK(all(e.signal()[0], 0, 64, 0.5));

    // Two values in one buffer; an int and a bool are numbers too
    e.value(0, 2, 8);
    e.value(0, true, 40);
    e.tick();
    s = e.signal();
    CHECK(all(s[0], 0, 8, 0.5));
    CHECK(all(s[0], 8, 40, 2.));
    CHECK(all(s[0], 40, 64, 1.));

    // A string has no number: the signal stays
    e.value(0, std::string{"nope"}, 0);
    e.tick();
    CHECK(all(e.signal()[0], 0, 64, 1.));
  });
}

TEST_CASE("Control to CV: scale and offset", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    e.gui(3, 2.f);
    e.gui(4, -1.f);
    e.value(0, 0.75f, 0);
    e.tick();
    CHECK(all(e.signal()[0], 0, 64, 0.5));
  });
}

TEST_CASE("Control to CV: vectors and lists give one channel per number", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    // The bus follows from the buffer after the one where the count changes
    e.value(0, ossia::vec3f{0.1f, 0.2f, 0.3f}, 0);
    e.tick();
    e.tick();
    auto s = e.signal();
    REQUIRE(s.size() == 3);
    CHECK(all(s[0], 0, 64, 0.1f));
    CHECK(all(s[1], 0, 64, 0.2f));
    CHECK(all(s[2], 0, 64, 0.3f));

    // Same count: sample accurate on every channel
    e.value(0, ossia::vec3f{1.f, 2.f, 3.f}, 32);
    e.tick();
    s = e.signal();
    REQUIRE(s.size() == 3);
    CHECK(all(s[2], 0, 32, 0.3f));
    CHECK(all(s[2], 32, 64, 3.));

    // A list, nested lists flattened, what is not a number skipped
    e.value(
        0,
        std::vector<ossia::value>{
            1.f, std::vector<ossia::value>{2.f, 3.f}, std::string{"x"}, 4.f, 5.f},
        0);
    e.tick();
    e.tick();
    s = e.signal();
    REQUIRE(s.size() == 5);
    for(int c = 0; c < 5; c++)
      CHECK(all(s[c], 0, 64, c + 1.));

    // Back to one number
    e.value(0, 9.f, 0);
    e.tick();
    e.tick();
    s = e.signal();
    REQUIRE(s.size() == 1);
    CHECK(all(s[0], 0, 64, 9.));
  });
}

TEST_CASE("Control to CV: a fixed count of channels", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    e.gui(5, 2);
    e.tick();
    e.tick();
    REQUIRE(e.signal().size() == 2);

    // More numbers than channels: the first ones; fewer: the others stay
    e.value(0, ossia::vec3f{1.f, 2.f, 3.f}, 0);
    e.tick();
    auto s = e.signal();
    REQUIRE(s.size() == 2);
    CHECK(all(s[0], 0, 64, 1.));
    CHECK(all(s[1], 0, 64, 2.));
    e.value(0, 7.f, 0);
    e.tick();
    s = e.signal();
    REQUIRE(s.size() == 2);
    CHECK(all(s[0], 0, 64, 7.));
    CHECK(all(s[1], 0, 64, 2.));
  });
}

TEST_CASE("Control to CV: linear and exponential smoothing", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    // 32 samples of ramp
    const float ms = float(32. * 1000. / e.rate());
    e.gui_choice(1, "Linear");
    e.gui(2, ms);
    e.value(0, 1.f, 16);
    e.tick();
    auto s = e.signal()[0];
    CHECK(all(s, 0, 16, 0.));
    CHECK(s[16] == Approx(1. / 32.));
    CHECK(s[31] == Approx(16. / 32.));
    CHECK(s[47] == Approx(1.));
    CHECK(all(s, 47, 64, 1.));
    for(int i = 17; i < 48; i++)
      CHECK(s[i] > s[i - 1]);

    // A new value in the middle of a ramp starts from where the signal is
    e.value(0, 0.f, 0);
    e.value(0, 1.f, 16);
    e.tick();
    s = e.signal()[0];
    CHECK(s[15] == Approx(0.5));
    CHECK(s[16] > 0.5);
    CHECK(s[47] == Approx(1.));

    e.gui_choice(1, "Exponential");
    e.value(0, 0.f, 0);
    e.tick();
    s = e.signal()[0];
    CHECK(s[0] < 1.);
    for(int i = 1; i < 64; i++)
      CHECK(s[i] < s[i - 1]);
    // 99% of the way in the smoothing time
    CHECK(s[31] == Approx(0.01).margin(0.002));
  });
}

TEST_CASE("Control to CV: an impulse is a gate", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    // 10 samples
    e.gui(6, float(10. * 1000. / e.rate()));
    e.value(0, ossia::impulse{}, 5);
    e.tick();
    auto s = e.signal()[0];
    CHECK(all(s, 0, 5, 0.));
    CHECK(all(s, 5, 15, 1.));
    CHECK(all(s, 15, 64, 0.));

    // Across a buffer boundary
    e.value(0, ossia::impulse{}, 60);
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 60, 0.));
    CHECK(all(s, 60, 64, 1.));
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 6, 1.));
    CHECK(all(s, 6, 64, 0.));

    // The shortest gate is one sample
    e.gui(6, 0.f);
    e.value(0, ossia::impulse{}, 3);
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 3, 0.));
    CHECK(s[3] == Approx(1.));
    CHECK(all(s, 4, 64, 0.));
  });
}

// Inlets: Input, Mode, Interval, Scale, Offset, Channels, Only changes, Threshold
TEST_CASE("CV to control: one value per buffer, shaped by the channels", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 8);
    std::vector<double> ramp(64);
    for(int i = 0; i < 64; i++)
      ramp[i] = i / 64.;

    // One channel: a float, the last sample, stamped with it
    e.audio(0, {ramp});
    e.tick();
    auto v = e.values();
    REQUIRE(v.size() == 1);
    CHECK(v[0].first == 63);
    CHECK(v[0].second == ossia::value{float(63. / 64.)});

    // Two to four channels: vectors
    e.audio(0, {std::vector<double>(64, 0.25), std::vector<double>(64, -0.5)});
    e.tick();
    v = e.values();
    REQUIRE(v.size() == 1);
    CHECK(v[0].second == ossia::value{ossia::vec2f{0.25f, -0.5f}});

    // Beyond: a list
    e.audio(0, std::vector<std::vector<double>>(6, std::vector<double>(64, 1.)));
    e.tick();
    v = e.values();
    REQUIRE(v.size() == 1);
    CHECK(
        v[0].second
        == ossia::value{std::vector<ossia::value>{1.f, 1.f, 1.f, 1.f, 1.f, 1.f}});

    // Only the first channels
    e.gui(5, 1);
    e.audio(0, {std::vector<double>(64, 0.5), std::vector<double>(64, 2.)});
    e.tick();
    v = e.values();
    REQUIRE(v.size() == 1);
    CHECK(v[0].second == ossia::value{0.5f});
  });
}

TEST_CASE("CV to control: the measures", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    // -1 for half the buffer, then 0.5
    std::vector<double> sig(64, -1.);
    std::fill(sig.begin() + 32, sig.end(), 0.5);
    const auto measure = [&](const char* mode) {
      e.gui_choice(1, mode);
      e.audio(0, {sig});
      e.tick();
      auto v = e.values();
      REQUIRE(v.size() == 1);
      return ossia::convert<float>(v[0].second);
    };
    CHECK(measure("Last") == Approx(0.5));
    CHECK(measure("Mean") == Approx(-0.25));
    CHECK(measure("RMS") == Approx(std::sqrt((32. + 32. * 0.25) / 64.)));
    CHECK(measure("Peak") == Approx(1.));
    CHECK(measure("Min") == Approx(-1.));
    CHECK(measure("Max") == Approx(0.5));

    // Scale and offset
    e.gui(3, 2.f);
    e.gui(4, 1.f);
    CHECK(measure("Max") == Approx(2.));
  });
}

TEST_CASE("CV to control: an interval gives values on their samples", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    std::vector<double> ramp(64);
    for(int i = 0; i < 64; i++)
      ramp[i] = i;

    // Every 24 samples: windows end on samples 23 and 47, the third one in
    // the next buffer, on sample 7
    e.gui(2, float(24. * 1000. / e.rate()));
    e.audio(0, {ramp});
    e.tick();
    auto v = e.values();
    REQUIRE(v.size() == 2);
    CHECK(v[0].first == 23);
    CHECK(v[0].second == ossia::value{23.f});
    CHECK(v[1].first == 47);
    CHECK(v[1].second == ossia::value{47.f});

    e.gui_choice(1, "Mean");
    e.audio(0, {ramp});
    e.tick();
    v = e.values();
    REQUIRE(v.size() == 3);
    CHECK(v[0].first == 7);
    CHECK(v[1].first == 31);
    // Samples 8 to 31 of the ramp
    CHECK(ossia::convert<float>(v[1].second) == Approx(19.5));
    CHECK(v[2].first == 55);
  });
}

TEST_CASE("CV to control: only changes, beyond a threshold", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    e.gui(6, true);
    const auto send = [&](double x) {
      e.audio(0, {std::vector<double>(64, x)});
      e.tick();
      return e.values().size();
    };
    CHECK(send(0.5) == 1);
    CHECK(send(0.5) == 0);
    CHECK(send(0.6) == 1);

    e.gui(7, 0.2f);
    CHECK(send(0.7) == 0);
    CHECK(send(0.75) == 0);
    CHECK(send(0.9) == 1);
    // From the last value sent, not the last one measured
    CHECK(send(1.05) == 0);
    CHECK(send(1.2) == 1);
  });
}
