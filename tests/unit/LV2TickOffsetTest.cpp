// An LV2 plug-in run for a tick that covers only part of the audio buffer (a
// process starting mid-buffer, a loop point splitting the buffer in two): its
// audio and CV inputs are read, and its outputs written, at the frames of the
// tick in the buffer -- the first part of a split buffer is not overwritten by
// the second. Against the hermetic fixture bundle (tests/fixtures/lv2): the
// envelope plug-in outputs, as CV, its CV input plus its Time control.

#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Context.hpp>
#include <LV2/EffectModel.hpp>
#include <LV2/Node.hpp>
#include <Media/AudioPluginCache.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>

#include <QCoreApplication>
#include <QLibrary>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>

#include <algorithm>
#include <limits>

namespace
{
constexpr auto envelope_uri = "urn:score:test:envelope";

QString bundlePath()
{
  return QString::fromUtf8(SCORE_TEST_LV2_BUNDLE);
}

struct noop_hook
{
  void operator()() const noexcept { }
};
using test_node = LV2::lv2_node<noop_hook, noop_hook>;

struct fixture_plugin
{
  LV2::EffectContext effect;
  explicit fixture_plugin(LV2::ApplicationPlugin& plug, const char* uri = envelope_uri)
  {
    LV2::PluginInfo info;
    info.bundle = bundlePath();
    info.uri = uri;
    info.name = uri;
    info.class_label = "Utility";
    info.valid = true;
    plug.setCachedDescriptors({info});
    auto res = LV2::find_lv2_plugin(plug.lilv, uri);
    REQUIRE(res);
    effect.plugin = *res;
    auto* inst = lilv_plugin_instantiate(
        effect.plugin.me, 48000, plug.lv2_context->features());
    REQUIRE(inst);
    effect.instance_holder = std::make_shared<LV2::InstanceHandle>(inst);
    effect.instance = inst;
  }
};

//! A tick over frames [start; start + length[ of the buffer. Time goes on in one
//! of no frame too: it was too short for one.
void run_span(test_node& node, ossia::execution_state& st, int start, int length)
{
  ossia::exec_state_facade fac{&st};
  ossia::token_request tk{
      ossia::time_value{start},   ossia::time_value{start + std::max(length, 1)},
      ossia::time_value{1000000}, ossia::time_value{0},
      1.,                         ossia::time_signature{4, 4},
      120.};
  tk.start_sample = start;
  tk.length_sample = length;
  static_cast<ossia::graph_node&>(node).run(tk, fac);
}
}

TEST_CASE("LV2 CV and audio follow the tick's frames in the buffer", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};
    REQUIRE(data.cv_ports.size() == 1);
    REQUIRE(data.cv_out_ports.size() == 1);

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::single, 1}, {}, {}};
      // gate (CV), time, level
      auto& gate = node.root_inputs()[0]->cast<ossia::audio_port>();
      gate.set_channels(1);
      gate.channel(0).resize(64);
      for(int i = 0; i < 64; i++)
        gate.channel(0)[i] = i;
      node.root_inputs()[1]->cast<ossia::value_port>().write_value(0.5f, 0);
      auto& out = node.root_outputs()[0]->cast<ossia::audio_port>();

      SECTION("a tick starting mid-buffer")
      {
        run_span(node, st, 16, 32);
        REQUIRE(out.channels() == 1);
        REQUIRE(out.channel(0).size() == 64);
        CHECK(out.channel(0)[15] == 0.);
        CHECK(out.channel(0)[16] == Catch::Approx(16.5));
        CHECK(out.channel(0)[47] == Catch::Approx(47.5));
        CHECK(out.channel(0)[48] == 0.);
      }

      SECTION("a buffer split in two ticks keeps both halves")
      {
        run_span(node, st, 0, 20);
        run_span(node, st, 20, 44);
        REQUIRE(out.channel(0).size() == 64);
        for(int i = 0; i < 64; i++)
        {
          INFO("frame " << i);
          CHECK(out.channel(0)[i] == Catch::Approx(i + 0.5));
        }
      }
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("An LV2 instance that is being restored is silent, the others go on", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::per_channel, 2}, {}, {}};
      auto& in = node.root_inputs()[0]->cast<ossia::audio_port>();
      in.set_channels(2);
      for(int c = 0; c < 2; c++)
        in.channel(c).assign(64, 0.5);
      auto& out = node.root_outputs()[0]->cast<ossia::audio_port>();
      const auto is = [&](int channel, int from, int to, double v) {
        auto& c = out.channel(channel);
        return std::ssize(c) == 64
               && std::all_of(
                   c.begin() + from, c.begin() + to, [v](double s) { return s == v; });
      };
      auto& handle = *node.voices[0]->instance_holder;

      // Taken in the middle of a buffer
      run_span(node, st, 0, 32);
      handle.gate.lock();
      run_span(node, st, 32, 32);
      REQUIRE(out.channels() == 2);
      CHECK(is(0, 0, 32, 0.5));
      CHECK(is(0, 32, 64, 0.));
      CHECK(is(1, 0, 64, 0.5));

      // Given back with another state: once its controls are there
      handle.restores++;
      handle.gate.unlock();
      run_span(node, st, 0, 64);
      CHECK(is(0, 0, 64, 0.));
      CHECK(is(1, 0, 64, 0.5));
      node.state_restored(handle.restores);
      run_span(node, st, 0, 64);
      CHECK(is(0, 0, 64, 0.5));

      // The run of a stop has the controls that came with it
      node.root_inputs()[3]->cast<ossia::value_port>().write_value(-12.f, 0);
      node.mustStop = true;
      run_span(node, st, 0, 0);
      CHECK(node.voices[0]->fInControls[1] == -12.f);
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("LV2 patch:Set messages are at the sample of their value", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};
    REQUIRE(data.patch_parameters.size() == 6);

    QLibrary lib{bundlePath() + "/score_test_gain"};
    auto frame = reinterpret_cast<int (*)(int)>(lib.resolve("score_test_patch_frame"));
    auto unordered
        = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_unordered"));
    auto sets = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_sets"));
    REQUIRE(frame);
    REQUIRE(unordered);
    auto fired = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_fired"));
    REQUIRE(sets);
    REQUIRE(fired);
    constexpr int amount = 2, count = 3;

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::single, 1}, {}, {}};
      // By URI: amount, count, file...
      const auto first = node.root_inputs().size() - data.patch_parameters.size();
      auto& in_amount = node.root_inputs()[first]->cast<ossia::value_port>();
      auto& in_count = node.root_inputs()[first + 1]->cast<ossia::value_port>();

      node.begin_execution();
      // In a tick over the frames [16; 48[ of the buffer
      in_amount.write_value(0.25f, 40);
      in_count.write_value(3, 20);
      run_span(node, st, 16, 32);
      CHECK(sets() == 2);
      CHECK(frame(amount) == 24);
      CHECK(frame(count) == 4);
      CHECK(unordered() == 0);

      // No number: nothing to send
      node.begin_execution();
      in_amount.clear();
      in_count.clear();
      in_count.write_value(std::numeric_limits<float>::quiet_NaN(), 0);
      run_span(node, st, 0, 64);
      CHECK(sets() == 2);

      // A trigger in the last tick before a stop, whose run is one more
      node.begin_execution();
      in_count.clear();
      node.root_inputs()[2]->cast<ossia::value_port>().write_value(ossia::impulse{}, 0);
      run_span(node, st, 0, 64);
      CHECK(fired() == 1);
      node.mustStop = true;
      run_span(node, st, 0, 64);
      CHECK(fired() == 1);
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("What an LV2 plug-in only tells is at the sample it says it", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};
    // By URI, without the one that is writable too
    REQUIRE(data.patch_reports.size() == 3);
    CHECK(data.patch_reports[0].name == "Load");
    CHECK(data.patch_reports[1].name == "Runs");
    CHECK(data.patch_reports[2].name == "Status");

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::per_channel, 2}, {}, {}};
      const auto out = [&](std::size_t i) -> auto& {
        const auto first = node.root_outputs().size() - data.patch_reports.size();
        return node.root_outputs()[first + i]->cast<ossia::value_port>().get_data();
      };
      const auto clear = [&] {
        for(auto* o : node.root_outputs())
          if(auto* v = o->target<ossia::value_port>())
            v->clear();
      };
      auto& in_text = node.root_inputs().back()->cast<ossia::value_port>();
      node.root_outputs().back()->address = ossia::traversal::path{};

      // Asked for in the first run, a text in a run of its own
      node.begin_execution();
      run_span(node, st, 0, 64);
      CHECK(out(2).empty());
      node.begin_execution();
      run_span(node, st, 0, 64);
      REQUIRE(out(0).size() == 1);
      CHECK(out(0)[0].value == ossia::value{0.f});
      REQUIRE(out(1).size() == 1);
      CHECK(out(1)[0].value == ossia::value{1});
      REQUIRE(out(2).size() == 1);
      CHECK(out(2)[0].value == ossia::value{std::string("ready")});

      // Once
      clear();
      for(int run = 0; run < 100; run++)
      {
        node.begin_execution();
        run_span(node, st, 0, 64);
      }
      for(int i = 0; i < 3; i++)
        CHECK(out(i).empty());

      // At sample 7 of a tick that starts at 16
      in_text.write_value(std::string("report"), 16);
      node.begin_execution();
      run_span(node, st, 16, 32);
      REQUIRE(out(0).size() == 1);
      CHECK(out(0)[0].value == ossia::value{25.f});
      CHECK(out(0)[0].timestamp == 23);
      CHECK(out(1).empty());
      REQUIRE(out(2).size() == 1);
      CHECK(out(2)[0].value == ossia::value{std::string("first line\nsecond line")});
      CHECK(out(2)[0].timestamp == 23);

      // The same again: a number is said again, a text is not
      clear();
      in_text.clear();
      in_text.write_value(std::string("other"), 0);
      node.begin_execution();
      run_span(node, st, 0, 64);
      in_text.clear();
      in_text.write_value(std::string("report"), 0);
      node.begin_execution();
      run_span(node, st, 0, 64);
      CHECK(out(0).size() == 1);
      CHECK(out(2).empty());
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("An LV2 plug-in is asked again for what it did not tell", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};
    REQUIRE(data.patch_reports.size() == 3);

    QLibrary lib{bundlePath() + "/score_test_gain"};
    auto gets = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_gets"));
    auto deaf = reinterpret_cast<void (*)(int)>(lib.resolve("score_test_patch_deaf"));
    REQUIRE(gets);
    REQUIRE(deaf);

    ossia::execution_state st;
    st.bufferSize = 64;
    const auto run = [&](test_node& node, int runs) {
      for(int i = 0; i < runs; i++)
      {
        node.begin_execution();
        run_span(node, st, 0, 64);
      }
    };
    const auto told = [](const test_node& node) {
      return std::ranges::count_if(
          node.m_reports, [](const auto& r) { return r.message.version() > 0; });
    };
    const LV2::voice_strategy single{LV2::voice_routing::single, 1};
    const int before = gets();

    SECTION("one that answers later")
    {
      deaf(4);
      test_node node{data, 48000, single, {}, {}};
      run(node, 10);
      CHECK(told(node) == 0);
      run(node, 200);
      CHECK(told(node) == 3);
      CHECK(gets() - before == 3 + 3 + 1);
    }

    SECTION("not for ever")
    {
      deaf(1000);
      test_node node{data, 48000, single, {}, {}};
      run(node, 1000);
      CHECK(told(node) == 0);
      CHECK(gets() - before == 3 * test_node::report_rounds);
      deaf(0);
    }

    SECTION("its answers have room, up to the longest text")
    {
      test_node node{data, 48000, single, {}, {}};
      node.root_inputs().back()->cast<ossia::value_port>().write_value(
          std::string("largest"), 0);
      auto& out = *node.root_outputs().back();
      const bool connected = GENERATE(true, false);
      if(connected)
        out.address = ossia::traversal::path{};
      run(node, 10);
      CHECK(told(node) == 3);
      const auto& text = node.m_reports.back().message;
      const auto capacity = data.atomBufferSize(data.midi_out_ports.empty()
                                                    ? data.atom_out_ports.at(0)
                                                    : data.midi_out_ports.at(0));
      // With its final zero, behind a sequence body, an event and a patch:Set
      CHECK(text.value_size() == capacity - 8 - 16 - 48);
      // A text is only made for a port something reads
      auto& values = out.cast<ossia::value_port>().get_data();
      REQUIRE(values.size() == (connected ? 1 : 0));
      if(connected)
        CHECK(values[0].value == ossia::value{std::string(text.value_size() - 1, 'x')});
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("Each instance of a mono LV2 plug-in is sent the values it lacks", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};

    QLibrary lib{bundlePath() + "/score_test_gain"};
    auto frame = reinterpret_cast<int (*)(int)>(lib.resolve("score_test_patch_frame"));
    auto sets = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_sets"));
    auto with_value = reinterpret_cast<int (*)(int, double)>(
        lib.resolve("score_test_patch_with_value"));
    REQUIRE(frame);
    REQUIRE(sets);
    REQUIRE(with_value);
    constexpr int amount = 2;

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::per_channel, 2}, {}, {}};
      // By URI: amount, count, file, on, secret, text
      const auto first = node.root_inputs().size() - data.patch_parameters.size();
      auto& in_amount = node.root_inputs()[first]->cast<ossia::value_port>();
      auto& in_text = node.root_inputs()[first + 5]->cast<ossia::value_port>();
      const auto run = [&](int channels = 2) {
        auto& in = node.root_inputs()[0]->cast<ossia::audio_port>();
        in.set_channels(channels);
        for(int c = 0; c < channels; c++)
          in.channel(c).resize(64);
        node.begin_execution();
        run_span(node, st, 0, 64);
        in_amount.clear();
        in_text.clear();
      };
      const auto say = [&](const char* text) {
        in_text.write_value(std::string(text), 0);
        run();
      };

      in_amount.write_value(0.25f, 0);
      SECTION("one that changed it in the run it was given it")
      {
        say("others");
        REQUIRE(with_value(amount, 0.75) == 1);
        in_amount.write_value(0.25f, 5);
        run();
        CHECK(with_value(amount, 0.25) == 2);
        CHECK(frame(amount) == 5);
      }

      SECTION("one that was without a channel has it from the start")
      {
        run();
        in_amount.write_value(0.75f, 0);
        run(1);
        REQUIRE(with_value(amount, 0.75) == 1);
        in_amount.write_value(0.75f, 40);
        run();
        CHECK(with_value(amount, 0.75) == 2);
        CHECK(frame(amount) == 0);
      }

      SECTION("not those that said they have it, one after the other")
      {
        const bool others_first = GENERATE(true, false);
        run();
        say(others_first ? "others" : "first");
        REQUIRE(with_value(amount, 0.75) == 1);
        say(others_first ? "first" : "others");
        REQUIRE(with_value(amount, 0.75) == 2);
        const int before = sets();
        in_amount.write_value(0.75f, 0);
        run();
        CHECK(sets() == before);
        // Given another value since, what they said is no more
        in_amount.write_value(0.25f, 0);
        run();
        CHECK(with_value(amount, 0.25) == 2);
      }
    }
    QCoreApplication::processEvents();
  });
}

TEST_CASE("LV2 parameters and triggers when a buffer is split or full", "[lv2]")
{
  qputenv("SCORE_DISABLE_AUDIOPLUGINS", "1");
  qputenv("LV2_PATH", bundlePath().toUtf8());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    plug.lv2_context->loadPlugins();
    fixture_plugin p{plug, "urn:score:test:patch"};
    LV2::LV2Data data{plug.lv2_host_context, p.effect};

    QLibrary lib{bundlePath() + "/score_test_gain"};
    auto fired = reinterpret_cast<int (*)()>(lib.resolve("score_test_patch_fired"));
    auto frame = reinterpret_cast<int (*)(int)>(lib.resolve("score_test_patch_frame"));
    auto with_text = reinterpret_cast<int (*)(int, const char*)>(
        lib.resolve("score_test_patch_with_text"));
    auto with_value = reinterpret_cast<int (*)(int, double)>(
        lib.resolve("score_test_patch_with_value"));
    REQUIRE(fired);
    REQUIRE(frame);
    REQUIRE(with_text);
    REQUIRE(with_value);
    constexpr int text = 1, amount = 2;

    ossia::execution_state st;
    st.bufferSize = 64;
    {
      test_node node{data, 48000, {LV2::voice_routing::single, 1}, {}, {}};
      // By URI: amount, count, file, on, secret, text
      const auto first = node.root_inputs().size() - data.patch_parameters.size();
      const auto in = [&](std::size_t i) -> ossia::value_port& {
        return node.root_inputs()[i]->cast<ossia::value_port>();
      };
      auto& in_amount = in(first);
      auto& in_file = in(first + 2);
      auto& in_text = in(first + 5);
      auto& in_fire = in(2);

      SECTION("a split buffer gives its values once")
      {
        // The inlets keep their values for both ticks
        node.begin_execution();
        in_fire.write_value(ossia::impulse{}, 0);
        in_amount.write_value(0.25f, 0);
        in_text.write_value(std::string("auto"), 0);
        run_span(node, st, 0, 32);
        CHECK(fired() == 1);
        // The plug-in set it itself in the first one
        CHECK(with_value(amount, 0.75) == 1);
        run_span(node, st, 32, 32);
        CHECK(fired() == 1);
        CHECK(with_value(amount, 0.75) == 1);

        node.begin_execution();
        run_span(node, st, 0, 64);
        CHECK(fired() == 2);
      }

      SECTION("a split buffer gives each value in the tick it is in")
      {
        node.begin_execution();
        in_amount.write_value(0.25f, 8);
        in_amount.write_value(0.6f, 40);
        in_fire.write_value(ossia::impulse{}, 40);
        run_span(node, st, 0, 32);
        CHECK(with_value(amount, 0.25) == 1);
        CHECK(frame(amount) == 8);
        CHECK(fired() == 0);
        run_span(node, st, 32, 32);
        CHECK(with_value(amount, 0.6) == 1);
        CHECK(frame(amount) == 8);
        CHECK(fired() == 1);
      }

      SECTION("a tick of no frame loses nothing")
      {
        node.begin_execution();
        in_amount.write_value(0.25f, 0);
        run_span(node, st, 0, 0);
        in_amount.clear();
        node.begin_execution();
        run_span(node, st, 0, 64);
        CHECK(with_value(amount, 0.25) == 1);
      }

      SECTION("a value that waits for room is not replaced by the one before it")
      {
        node.begin_execution();
        in_text.write_value(std::string("count"), 0);
        run_span(node, st, 0, 64);
        in_text.clear();

        // Too long to be in the port together. The plug-in tells its text of
        // before at each run.
        const std::string wanted(1100, 'x');
        node.begin_execution();
        in_file.write_value(std::string(1100, 'f'), 0);
        in_text.write_value(wanted, 0);
        run_span(node, st, 0, 64);
        in_file.clear();
        in_text.clear();
        const auto kept = wanted.substr(0, 255);
        REQUIRE(with_text(text, kept.c_str()) == 0);

        node.begin_execution();
        run_span(node, st, 0, 64);
        CHECK(with_text(text, kept.c_str()) == 1);
      }
    }
    QCoreApplication::processEvents();
  });
}
