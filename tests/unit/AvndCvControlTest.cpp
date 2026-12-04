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

// Inlets: 0 Input, 1 Smoothing, 2 Rise time, 3 Fall time, 4 Auto time, 5 Cutoff,
// 6 Beta, 7 Scale, 8 Offset, 9 Channels, 10 Trigger length
TEST_CASE("Control to CV: a float is held, and steps on its sample", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 11);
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
    e.gui(7, 2.f);
    e.gui(8, -1.f);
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
    e.gui(9, 2);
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
    e.gui(3, ms);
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
    e.gui(10, float(10. * 1000. / e.rate()));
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
    e.gui(10, 0.f);
    e.value(0, ossia::impulse{}, 3);
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 3, 0.));
    CHECK(s[3] == Approx(1.));
    CHECK(all(s, 4, 64, 0.));
  });
}

// Inlets: 0 Input, 1 Mode, 2 Interval, 3 Smoothing, 4 Attack, 5 Hold, 6 Release,
// 7 Decibels, 8 Scale, 9 Offset, 10 Channels, 11 Only changes, 12 Threshold,
// 13 Relative threshold
TEST_CASE("CV to control: one value per buffer, shaped by the channels", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    REQUIRE(e.proc.inlets().size() == 14);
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
    e.gui(10, 1);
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
    e.gui(8, 2.f);
    e.gui(9, 1.f);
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
    e.gui(11, true);
    const auto send = [&](double x) {
      e.audio(0, {std::vector<double>(64, x)});
      e.tick();
      return e.values().size();
    };
    CHECK(send(0.5) == 1);
    CHECK(send(0.5) == 0);
    CHECK(send(0.6) == 1);

    e.gui(12, 0.2f);
    CHECK(send(0.7) == 0);
    CHECK(send(0.75) == 0);
    CHECK(send(0.9) == 1);
    // From the last value sent, not the last one measured
    CHECK(send(1.05) == 0);
    CHECK(send(1.2) == 1);
  });
}

TEST_CASE("Control to CV: rise and fall times differ", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    e.gui_choice(1, "Linear");
    e.gui(2, float(32. * 1000. / e.rate()));
    e.gui(3, float(8. * 1000. / e.rate()));
    e.value(0, 1.f, 0);
    e.tick();
    auto s = e.signal()[0];
    CHECK(s[15] == Approx(0.5));
    CHECK(s[31] == Approx(1.));

    e.value(0, 0.f, 0);
    e.tick();
    s = e.signal()[0];
    CHECK(s[3] == Approx(0.5));
    CHECK(all(s, 7, 64, 0.));

    // A time of 0 one way is a step that way
    e.gui(3, 0.f);
    e.value(0, 1.f, 0);
    e.tick();
    e.value(0, 0.f, 10);
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 10, 1.));
    CHECK(all(s, 10, 64, 0.));
  });
}

TEST_CASE("Control to CV: auto time joins the values up", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    e.gui_choice(1, "Linear");
    e.gui(2, 0.f);
    e.gui(3, 0.f);
    e.gui(4, true);

    // Before two values came there is no interval: a step
    e.value(0, 0.25f, 0);
    e.tick();
    CHECK(all(e.signal()[0], 0, 64, 0.25));

    // 112 samples after the first: a ramp of 112 samples, over the next buffers
    e.value(0, 1.f, 48);
    e.tick();
    auto s = e.signal()[0];
    CHECK(all(s, 0, 48, 0.25));
    CHECK(s[48] == Approx(0.25 + 0.75 / 112.));
    CHECK(s[63] == Approx(0.25 + 0.75 * 16. / 112.));
    e.tick();
    s = e.signal()[0];
    CHECK(s[63] == Approx(0.25 + 0.75 * 80. / 112.));
    e.tick();
    s = e.signal()[0];
    CHECK(s[30] < 1.);
    CHECK(s[31] == Approx(1.));
    CHECK(all(s, 31, 64, 1.));

    // The source slows down: 224 samples later, a ramp of 224
    e.tick();
    e.value(0, 0.f, 16);
    e.tick();
    s = e.signal()[0];
    CHECK(all(s, 0, 16, 1.));
    CHECK(s[63] == Approx(1. - 48. / 224.));
    e.tick();
    e.tick();
    e.tick();
    s = e.signal()[0];
    CHECK(s[46] > 0.);
    CHECK(all(s, 47, 64, 0.));
  });
}

TEST_CASE("Control to CV: slew is a constant slope", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    // 32 samples to rise by 1, 16 to fall by 1
    e.gui_choice(1, "Slew");
    e.gui(2, float(32. * 1000. / e.rate()));
    e.gui(3, float(16. * 1000. / e.rate()));
    e.value(0, 0.5f, 0);
    e.tick();
    auto s = e.signal()[0];
    for(int i = 0; i < 16; i++)
      CHECK(s[i] == Approx((i + 1) / 32.));
    CHECK(all(s, 15, 64, 0.5));

    // Twice as far takes twice as long
    e.value(0, 1.5f, 0);
    e.tick();
    s = e.signal()[0];
    CHECK(s[15] == Approx(1.));
    CHECK(s[31] == Approx(1.5));
    CHECK(all(s, 31, 64, 1.5));

    e.value(0, 0.5f, 0);
    e.tick();
    s = e.signal()[0];
    CHECK(s[7] == Approx(1.));
    CHECK(all(s, 15, 64, 0.5));
  });
}

TEST_CASE("Control to CV: smooth starts and ends without a corner", "[avnd][cv]")
{
  with<ao::ControlToCV>(to_cv, [](auto& e) {
    const float ms = float(48. * 1000. / e.rate());
    e.gui_choice(1, "Smooth");
    e.gui(2, ms);
    e.gui(3, ms);
    e.value(0, 1.f, 0);
    e.tick();
    auto s = e.signal()[0];
    // It speeds up, then slows down
    CHECK(s[1] - s[0] > s[0]);
    CHECK(s[2] - s[1] > s[1] - s[0]);
    CHECK(s[47] - s[46] < s[10] - s[9]);
    for(int i = 1; i < 64; i++)
      CHECK(s[i] > s[i - 1]);
    // 99% of the way in the time, and no further than the value
    CHECK(s[47] == Approx(0.99).margin(0.003));
    CHECK(s[63] < 1.);

    // The exponential slew starts at its fastest
    e.gui_choice(1, "Exponential");
    e.value(0, 0.f, 0);
    e.tick();
    auto x = e.signal()[0];
    CHECK(x[0] - x[1] > x[1] - x[2]);
  });
}

TEST_CASE("Control to CV: 1 euro smooths what is slow, follows what is fast", "[avnd][cv]")
{
  const auto run = [](float beta) {
    double jitter = 0., moved = 0.;
    with<ao::ControlToCV>(to_cv, [&](auto& e) {
      // A value that trembles by 0.01 around 0.5, one for each buffer
      e.value(0, 0.5f, 0);
      e.tick();
      e.gui_choice(1, "OneEuro");
      e.gui(5, 1.f);
      e.gui(6, beta);
      e.tick();
      double lo = 1e9, hi = -1e9;
      for(int k = 0; k < 40; k++)
      {
        e.value(0, k % 2 ? 0.505f : 0.495f, 0);
        e.tick();
        if(k < 20)
          continue;
        const auto s = e.signal()[0];
        for(int i = 0; i < 64; i++)
        {
          lo = std::min(lo, s[i]);
          hi = std::max(hi, s[i]);
        }
      }
      jitter = hi - lo;

      // Then a jump: how far the signal got one buffer later
      const double from = e.signal()[0][63];
      e.value(0, 1.f, 0);
      e.tick();
      moved = (e.signal()[0][63] - from) / (1. - from);
    });
    return std::pair{jitter, moved};
  };

  // Without Beta it is a 1 Hz low-pass: it removes the jitter and lags
  const auto [slow_jitter, slow_moved] = run(0.f);
  CHECK(slow_jitter < 0.001);
  CHECK(slow_moved < 0.05);

  // With it the jitter is still smoothed and the jump is followed
  const auto [jitter, moved] = run(20.f);
  CHECK(jitter < 0.005);
  CHECK(moved > 0.5);
}

TEST_CASE("CV to control: the envelope keeps a peak that is over", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    // A burst of 16 samples, then silence
    std::vector<double> burst(64, 0.);
    std::fill(burst.begin(), burst.begin() + 16, -0.8);
    const std::vector<double> silence(64, 0.);
    const auto value = [&](const std::vector<double>& sig) {
      e.audio(0, {sig});
      e.tick();
      auto v = e.values();
      REQUIRE(v.size() == 1);
      return ossia::convert<float>(v[0].second);
    };

    // The peak of a window forgets it in the next one
    e.gui_choice(1, "Peak");
    CHECK(value(burst) == Approx(0.8));
    CHECK(value(silence) == Approx(0.));

    // Immediate attack, a hold of 150 samples, a slow release
    e.gui_choice(1, "Envelope");
    e.gui(4, 0.f);
    e.gui(5, float(150. * 1000. / e.rate()));
    e.gui(6, 5000.f);
    CHECK(value(burst) == Approx(0.8));
    // Held until sample 166: all of the next buffer, part of the one after
    CHECK(value(silence) == Approx(0.8));
    const float falling = value(silence);
    CHECK(falling < 0.8f);
    CHECK(falling > 0.79f);

    // A short release brings it down within a buffer
    e.gui(6, float(16. * 1000. / e.rate()));
    CHECK(value(silence) < 0.01f);

    // A slow attack does not reach a short burst
    e.gui(4, 1000.f);
    CHECK(value(burst) < 0.1f);
  });
}

TEST_CASE("CV to control: smoothing before the value is taken", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    // The fastest signal there is: the last sample says nothing of it
    std::vector<double> sig(64);
    for(int i = 0; i < 64; i++)
      sig[i] = i % 2 ? 1. : -1.;
    const auto value = [&] {
      e.audio(0, {sig});
      e.tick();
      auto v = e.values();
      REQUIRE(v.size() == 1);
      return ossia::convert<float>(v[0].second);
    };
    CHECK(value() == Approx(1.));
    e.gui(3, 10.f);
    for(int k = 0; k < 20; k++)
      value();
    CHECK(std::abs(value()) < 0.05f);

    // What is slow goes through
    e.audio(0, {std::vector<double>(2048, 0.7)});
    e.tick(2048);
    auto v = e.values();
    REQUIRE(v.size() == 1);
    CHECK(ossia::convert<float>(v[0].second) == Approx(0.7).margin(0.01));
  });
}

TEST_CASE("CV to control: a threshold relative to the last value sent", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    e.gui(11, true);
    e.gui(12, 0.1f);
    e.gui(13, true);
    const auto send = [&](double x) {
      e.audio(0, {std::vector<double>(64, x)});
      e.tick();
      return e.values().size();
    };
    // 10% of 10 is 1, of 0.1 is 0.01
    CHECK(send(10.) == 1);
    CHECK(send(10.5) == 0);
    CHECK(send(11.5) == 1);
    CHECK(send(0.1) == 1);
    CHECK(send(0.105) == 0);
    CHECK(send(0.12) == 1);
  });
}

TEST_CASE("CV to control: decibels", "[avnd][cv]")
{
  with<ao::CVToControl>(to_control, [](auto& e) {
    e.gui(7, true);
    const auto value = [&](double x) {
      e.audio(0, {std::vector<double>(64, x)});
      e.tick();
      auto v = e.values();
      REQUIRE(v.size() == 1);
      return ossia::convert<float>(v[0].second);
    };
    CHECK(value(1.) == Approx(0.).margin(1e-4));
    CHECK(value(0.5) == Approx(-6.0206));
    CHECK(value(-0.5) == Approx(-6.0206));
    CHECK(value(0.) == Approx(-120.));
    // Scale and offset apply to the decibels
    e.gui(9, 120.f);
    CHECK(value(0.) == Approx(0.));
  });
}
