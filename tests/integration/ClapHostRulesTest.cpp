// What score's CLAP host gives a plug-in, seen from the plug-in: a mono effect
// (clap-mono-gain) that counts what a host does wrong. Its gain is its third
// parameter, after a read-only and a hidden one, and score runs it as one
// instance per channel.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Effect/EffectLayer.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentBackups.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/dataflow/data_copy.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include <Clap/EffectModel.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <dlfcn.h>

#include <optional>
#include <string_view>

namespace
{
const QString clap_uuid = QStringLiteral("10e8d26d-1d82-4bfc-a9fb-d85ffdf04e5f");

struct errors
{
  int wrong_thread;
  int gestures;
  int foreign_cookies;
  int bad_events;
  int bad_state;
  int late_calls;
  int double_init;
  int most_params;
  int activations;
  int instances;
  int active;
  int initialised;
  double last_rate;
  int wrong_instance;
  int callbacks_done;
};

template <typename F>
F* plugin_function(const char* name)
{
  // Kept open once: the library stays loaded for the whole test
  static void* const lib = dlopen(CLAP_MONO_GAIN_PATH, RTLD_LAZY);
  REQUIRE(lib);
  auto f = reinterpret_cast<F*>(dlsym(lib, name));
  REQUIRE(f);
  return f;
}

//! What the plug-in counted since the last call
errors report()
{
  return plugin_function<errors()>("clap_mono_gain_report")();
}

//! The editor of the process's instance, the first of a mono node, sets the
//! gain
void set_from_ui(Clap::Model& proc, double v)
{
  plugin_function<void(const clap_plugin_t*, double)>("clap_mono_gain_set_from_ui")(
      proc.handle()->plugin, v);
}

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

Clap::Model* add_gain(score::Document& doc, const QString& id)
{
  auto* proc = score::test::add_process(
      doc, clap_uuid, QStringLiteral(CLAP_MONO_GAIN_PATH ":::") + id);
  REQUIRE(proc);
  auto* clap = static_cast<Clap::Model*>(proc);
  REQUIRE(clap->handle());
  REQUIRE(clap->handle()->plugin);
  return clap;
}

Clap::Model* add_mono_gain(score::Document& doc)
{
  return add_gain(doc, QStringLiteral("io.ossia.test.mono-gain"));
}

Process::ControlInlet& gain_control(Clap::Model& proc)
{
  for(auto* inlet : proc.inlets())
    if(auto* ctl = qobject_cast<Process::ControlInlet*>(inlet))
      return *ctl;
  FAIL("no control");
  throw;
}

double plugin_gain(Clap::Model& proc)
{
  auto& h = *proc.handle();
  double v{};
  REQUIRE(h.ext_params->get_value(h.plugin, 3, &v));
  return v;
}

//! A document playing one mono gain, driven block by block
struct playing
{
  score::Document& doc;
  Clap::Model& proc;
  Execution::DocumentPlugin& plug;
  std::shared_ptr<ossia::graph_node> node;
  int64_t frame{};

  playing(score::Document& d, Clap::Model& p)
      : doc{d}
      , proc{p}
      , plug{d.context().plugin<Execution::DocumentPlugin>()}
  {
    plug.reload(true, score::test::base_interval(doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc.id());
    REQUIRE(it != procs.end());
    REQUIRE(it->second->node);
    node = it->second->node;
  }

  //! One block of an input at 1 on each channel through the node, as the
  //! graph runs it, with the main thread's turn after it: the output, per
  //! channel
  std::vector<double> block(int channels)
  {
    auto& st = *plug.contextData()->execState;
    const int bs = st.bufferSize;
    for(auto* o : node->root_outputs())
      o->visit(ossia::clear_data{});
    auto& in = *node->root_inputs()[0]->target<ossia::audio_port>();
    in.set_channels(channels);
    for(auto& c : in)
      c.assign(bs, 1.);

    ossia::token_request tk;
    tk.prev_date = ossia::time_value{frame * 1000};
    tk.date = ossia::time_value{(frame + bs) * 1000};
    tk.start_sample = 0;
    tk.length_sample = bs;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    plug.runAllCommands();
    node->run(tk, ossia::exec_state_facade{&st});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    frame += bs;

    std::vector<double> res;
    auto& out = *node->root_outputs()[0]->target<ossia::audio_port>();
    for(auto& c : out)
      res.push_back(c.empty() ? 0. : c[bs - 1]);
    for(auto* i : node->root_inputs())
      i->visit(ossia::clear_data{});
    QCoreApplication::processEvents();
    return res;
  }

  //! A tick that covers no sample, as one of an interval held at the start of
  //! its timeline while it plays backwards: the graph runs the node, then
  //! clears its inputs
  void empty_block(int channels)
  {
    auto& st = *plug.contextData()->execState;
    auto& in = *node->root_inputs()[0]->target<ossia::audio_port>();
    in.set_channels(channels);
    for(auto& c : in)
      c.assign(st.bufferSize, 1.);

    ossia::token_request tk;
    tk.prev_date = ossia::time_value{frame * 1000};
    tk.date = tk.prev_date;
    tk.start_sample = 0;
    tk.length_sample = 0;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    plug.runAllCommands();
    node->run(tk, ossia::exec_state_facade{&st});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    for(auto* i : node->root_inputs())
      i->visit(ossia::clear_data{});
    QCoreApplication::processEvents();
  }

  //! What the clock's stop does: the interval stops on the execution thread,
  //! and the main thread may get its turn first
  void stop()
  {
    node.reset();
    plug.baseScenario()->baseInterval().stop();
    QCoreApplication::processEvents();
    score::test::run_exec(plug);
    plug.clear();
    spin(50);
  }

  Execution::ProcessComponent& component()
  {
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc.id());
    REQUIRE(it != procs.end());
    return *it->second;
  }

  //! What an interval of the scenario does when it ends, on the audio thread
  //! and then on the main one: its process stops and its node stays
  void stop_interval()
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    component().OSSIAProcess().stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    proc.setExecuting(false);
    proc.stopExecution();
  }

  //! The same interval played again
  void start_interval()
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    component().OSSIAProcess().start();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    proc.setExecuting(true);
    proc.startExecution();
  }
};

void all_ask(bool callback, bool restart, bool pool)
{
  plugin_function<void(bool, bool, bool)>("clap_mono_gain_all_ask")(
      callback, restart, pool);
}

void all_at(const std::vector<double>& out, std::size_t channels, double v)
{
  REQUIRE(out.size() == channels);
  for(std::size_t i = 0; i < out.size(); i++)
  {
    INFO("channel " << i);
    CHECK(out[i] == Catch::Approx(v));
  }
}

const char* const both_gains[] = {"io.ossia.test.stereo-gain", "io.ossia.test.mono-gain"};
}

TEST_CASE(
    "CLAP: a control after a read-only and a hidden parameter sets its own parameter",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    REQUIRE(proc.parameterInputs().size() == 1);
    REQUIRE(proc.parameterOutputs().size() == 1);

    gain_control(proc).setValue(0.25);
    CHECK(plugin_gain(proc) == Catch::Approx(0.25));
  });
}

TEST_CASE(
    "CLAP: a control set on score's interface reaches the plug-in as a value only",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    report();

    auto& ctl = gain_control(proc);
    ctl.setValue(0.25);
    ctl.setValue(0.3);
    // Whatever the host sends some time after a change is sent by then
    spin(400);

    CHECK(plugin_gain(proc) == Catch::Approx(0.3));
    // clap/ext/params.h: gestures are the plug-in telling the host its own
    // editor is being used
    CHECK(report().gestures == 0);
  });
}

TEST_CASE(
    "CLAP: a rescan of the parameters' information keeps a plug-in with hidden ones",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);

    // A plug-in whose parameters changed is told so in a warning
    static std::atomic<int> layout_changes{};
    static QtMessageHandler previous{};
    layout_changes = 0;
    previous = qInstallMessageHandler(
        [](QtMsgType t, const QMessageLogContext& c, const QString& msg) {
      if(msg.contains(QStringLiteral("parameter layout changed")))
        layout_changes++;
      if(previous)
        previous(t, c, msg);
    });

    plugin_function<void(const clap_plugin_t*, uint32_t)>("clap_mono_gain_rescan")(
        proc.handle()->plugin, CLAP_PARAM_RESCAN_INFO);
    spin(50);
    qInstallMessageHandler(previous);
    CHECK(layout_changes == 0);
  });
}

TEST_CASE(
    "CLAP: the instances of a mono plug-in call no main-thread function from the "
    "audio thread",
    "[integration][clap][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    playing p{*doc, proc};
    report();

    for(int i = 0; i < 4; i++)
      p.block(4);
    gain_control(proc).setValue(0.4);
    set_from_ui(proc, 0.6);
    for(int i = 0; i < 4; i++)
      p.block(4);

    CHECK(report().wrong_thread == 0);
    p.stop();
  });
}

TEST_CASE(
    "CLAP: each instance of a mono plug-in gets the events of its block, well formed",
    "[integration][clap][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    playing p{*doc, proc};
    // The first block has the value the control starts with as well
    p.block(4);
    CHECK(report().bad_events == 0);

    // One change of the one control in each block: one value in each call
    for(int i = 0; i < 6; i++)
    {
      gain_control(proc).setValue(0.1 * (i + 1));
      p.block(4);
    }
    const auto e = report();
    CHECK(e.bad_events == 0);
    CHECK(e.most_params == 1);
    p.stop();
  });
}

TEST_CASE(
    "CLAP: an instance of a mono plug-in is given no cookie of another one",
    "[integration][clap][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.25);
    report();
    playing p{*doc, proc};

    // When each starts, when a control changes, when the editor changes
    p.block(4);
    gain_control(proc).setValue(0.5);
    p.block(4);
    set_from_ui(proc, 0.75);
    for(int i = 0; i < 3; i++)
      p.block(4);

    CHECK(report().foreign_cookies == 0);
    p.stop();
  });
}

TEST_CASE(
    "CLAP: every instance of a mono plug-in follows score's controls and the first "
    "one's editor",
    "[integration][clap][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.25);
    playing p{*doc, proc};

    auto all_at = [](const std::vector<double>& out, double v) {
      REQUIRE(out.size() == 4);
      for(double o : out)
        CHECK(o == Catch::Approx(v));
    };

    // The value the control had when the play started
    all_at(p.block(4), 0.25);

    // A control changed in score during the play
    gain_control(proc).setValue(0.5);
    all_at(p.block(4), 0.5);

    // The editor of the first instance
    set_from_ui(proc, 0.75);
    std::vector<double> out;
    for(int i = 0; i < 3; i++)
      out = p.block(4);
    all_at(out, 0.75);

    const auto e = report();
    CHECK(e.wrong_thread == 0);
    CHECK(e.foreign_cookies == 0);
    CHECK(e.bad_events == 0);
    p.stop();
  });
}

TEST_CASE(
    "CLAP: every instance of a mono plug-in starts with the state of the first one",
    "[integration][clap][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.25);
    // What only the plug-in's state keeps, as a loaded model
    plugin_function<void(const clap_plugin_t*, double)>("clap_mono_gain_set_trim")(
        proc.handle()->plugin, 2.);
    playing p{*doc, proc};

    const auto out = p.block(4);
    REQUIRE(out.size() == 4);
    for(double o : out)
      CHECK(o == Catch::Approx(0.5));
    p.stop();
  });
}

TEST_CASE(
    "CLAP: the library of two processes of one plug-in is initialised once",
    "[integration][clap][library]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const int before = report().initialised;
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    add_mono_gain(*doc);
    add_mono_gain(*doc);

    auto e = report();
    CHECK(e.initialised == before + 1);
    CHECK(e.double_init == 0);

    ctx.docManager.forceCloseDocument(ctx, *doc);
    spin(50);
    e = report();
    CHECK(e.initialised == before);
    CHECK(e.bad_state == 0);
    CHECK(e.late_calls == 0);
  });
}

TEST_CASE(
    "CLAP: a restart a plug-in asks for while stopped waits for the next play",
    "[integration][clap][restart]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    report();

    // It is activated when score plays, with the engine's rate and block size
    plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
        proc.handle()->plugin);
    spin(50);
    CHECK(report().activations == 0);

    // An inactive plug-in is flushed from the main thread
    gain_control(proc).setValue(0.3);
    CHECK(plugin_gain(proc) == Catch::Approx(0.3));
    CHECK(report().bad_state == 0);
  });
}

TEST_CASE(
    "CLAP: a stop deactivates a plug-in once it stopped processing",
    "[integration][clap][stop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    const int before = report().active;
    {
      playing p{*doc, proc};
      for(int i = 0; i < 2; i++)
        p.block(2);
      p.stop();
    }
    spin(100);
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.active == before);
  });
}

TEST_CASE(
    "CLAP: a plug-in without note ports is sent no note when the notes are stopped",
    "[integration][clap][notes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    playing p{*doc, proc};
    p.block(2);
    report();

    p.node->all_notes_off();
    p.block(2);
    CHECK(report().bad_events == 0);
    p.stop();
  });
}

TEST_CASE(
    "CLAP: a mono plug-in removed while it plays is stopped, then destroyed with its "
    "instances",
    "[integration][clap][library][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto before = report();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    {
      playing p{*doc, proc};
      p.block(4);
      p.node.reset();
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{
              score::test::base_interval(*doc), proc.id()});
      for(int i = 0; i < 3; i++)
      {
        score::test::run_exec(p.plug);
        spin(20);
      }
      p.plug.baseScenario()->baseInterval().stop();
      score::test::run_exec(p.plug);
      p.plug.clear();
      spin(50);
    }

    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.late_calls == 0);
    CHECK(e.wrong_thread == 0);
    CHECK(e.instances == before.instances);
    CHECK(e.active == before.active);
  });
}

namespace
{
//! A play of the whole life of a plug-in: its start, a control changed in
//! score, its editor, a restart it asks for and its own thread pool while it
//! plays, and its stop
void play_all_of_it(score::Document& doc, Clap::Model& proc, int channels)
{
  playing p{doc, proc};
  p.block(channels);
  gain_control(proc).setValue(0.4);
  p.block(channels);
  set_from_ui(proc, 0.6);
  p.block(channels);
  plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
      proc.handle()->plugin);
  spin(20);
  p.block(channels);
  p.stop();
}
}

TEST_CASE(
    "CLAP: the audio thread calls a plug-in only for what it may, from its start to "
    "its stop",
    "[integration][clap][threads]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.stereo-gain"));
    plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_use_thread_pool")(
        proc.handle()->plugin);
    plugin_function<int()>("clap_mono_gain_pool_tasks")();
    report();

    play_all_of_it(*doc, proc, 2);

    const auto e = report();
    CHECK(e.wrong_thread == 0);
    CHECK(e.bad_state == 0);
    // Its thread pool ran its tasks
    CHECK(plugin_function<int()>("clap_mono_gain_pool_tasks")() > 0);
  });
}

TEST_CASE(
    "CLAP: the audio thread calls the instances of a mono plug-in only for what it "
    "may, from their start to their stop",
    "[integration][clap][threads][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    report();

    play_all_of_it(*doc, proc, 4);

    const auto e = report();
    CHECK(e.wrong_thread == 0);
    CHECK(e.bad_state == 0);
  });
}

// The clock's stop may find the audio thread in a tick that takes longer than
// it waits (a plug-in loading its samples in its process call): that tick runs
// the interval's stop, then the graph once more, while the main thread
// deactivates what stopped processing. A stopped plug-in does not start again
// there.
TEST_CASE(
    "CLAP: a plug-in its process stopped does not start processing again",
    "[integration][clap][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : {"io.ossia.test.stereo-gain", "io.ossia.test.mono-gain"})
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        playing p{*doc, proc};
        p.block(2);

        auto& procs = p.plug.baseScenario()->baseInterval().processes();
        auto it = procs.find(proc.id());
        REQUIRE(it != procs.end());
        ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
        it->second->OSSIAProcess().stop();
        ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

        // What reset() does to the processes of the stopped interval
        proc.setExecuting(false);
        proc.resetExecution();
        spin(30);

        p.block(2);
        p.stop();
      }
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// An entry that gives its plug-in factory for any id, preset discovery's
// included (SpectMorph): read as a preset discovery factory, its plug-in
// descriptors were taken for providers and the indexer for a host.
TEST_CASE(
    "CLAP: a plug-in factory given for preset discovery is not used as one",
    "[integration][clap][presets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(
        *doc, clap_uuid,
        QStringLiteral(CLAP_MONO_GAIN_ANY_FACTORY_PATH ":::io.ossia.test.stereo-gain"));
    REQUIRE(proc);
    REQUIRE(static_cast<Clap::Model*>(proc)->handle());
    CHECK(proc->builtinPresets().empty());
  });
}

// A restart the plug-in asks for while a process of a stopped interval, or one
// the main thread did not see start yet, is processing: the stop that ends its
// processing deactivates it, not the request.
TEST_CASE(
    "CLAP: a restart asked for while processing does not deactivate the plug-in",
    "[integration][clap][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.stereo-gain"));
    report();
    {
      playing p{*doc, proc};
      p.block(2);
      proc.setExecuting(false);
      plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
          proc.handle()->plugin);
      spin(30);
      p.block(2);
      p.stop();
    }
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
  });
}

// A control moved while the node of its process runs, its process not marked
// executing (as after a reset): an active plug-in is not flushed from the main
// thread.
TEST_CASE(
    "CLAP: a control moved while the plug-in is active is not flushed from the main "
    "thread",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.stereo-gain"));
    report();
    {
      playing p{*doc, proc};
      p.block(2);
      proc.setExecuting(false);
      gain_control(proc).setValue(0.3);
      spin(20);
      p.block(2);
      p.stop();
    }
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
  });
}

// A flush the plug-in asks for, loading a preset, while its node already runs
// and its process is not marked executing yet (a process dropped while the
// document plays): an active plug-in is not flushed from the main thread.
TEST_CASE(
    "CLAP: a flush asked for while the plug-in is active is not done from the main "
    "thread",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.stereo-gain"));
    report();
    {
      playing p{*doc, proc};
      p.block(2);
      proc.setExecuting(false);
      plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_flush")(
          proc.handle()->plugin);
      spin(20);
      p.block(2);
      p.stop();
    }
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
  });
}

// An interval of a scenario ends while the document plays, the plug-in asks
// for a restart, and the interval plays again: clap/host.h has the host
// "deactivate and then reactivate the plugin", which processes again only
// once active.
TEST_CASE(
    "CLAP: a restart asked for between two plays of its interval is done before the "
    "second",
    "[integration][clap][restart][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      const bool mono = std::string_view{id}.find("mono") != std::string_view::npos;
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        playing p{*doc, proc};
        p.block(2);
        p.stop_interval();
        plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
            proc.handle()->plugin);
        spin(30);
        p.start_interval();
        all_at(p.block(2), 2, 0.5);
        p.stop();
      }
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      // Each instance made active for the play, and the first one again
      CHECK(e.activations == (mono ? 8 : 1) + 1);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// clap/plugin.h: reset() "The parameter's value remain unchanged."; the
// values a plug-in starts processing with are the ones it last had.
TEST_CASE(
    "CLAP: a plug-in that starts processing again keeps the values of its parameters",
    "[integration][clap][params][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      gain_control(proc).setValue(0.25);
      {
        playing p{*doc, proc};
        all_at(p.block(2), 2, 0.25);
        p.block(2);

        // Its interval played again
        p.stop_interval();
        p.start_interval();
        all_at(p.block(2), 2, 0.25);

        // A control moved in score while it is stopped
        p.stop_interval();
        gain_control(proc).setValue(0.4);
        spin(20);
        p.start_interval();
        all_at(p.block(2), 2, 0.4);

        // The plug-in's editor moved it
        set_from_ui(proc, 0.75);
        for(int i = 0; i < 3; i++)
          p.block(2);
        p.stop_interval();
        p.start_interval();
        const auto out = p.block(2);
        REQUIRE(out.size() == 2);
        // The first instance's editor, which the other ones follow
        CHECK(out[0] == Catch::Approx(0.75));
        CHECK(out[1] == Catch::Approx(0.75));
        p.stop();
      }
      CHECK(report().bad_state == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

TEST_CASE(
    "CLAP: the instances a mono plug-in grows start with the values of the parameters",
    "[integration][clap][params][mono]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.25);
    {
      playing p{*doc, proc};
      // More channels than the instances it starts with
      std::vector<double> out;
      for(int i = 0; i < 20 && out.size() < 10; i++)
      {
        out = p.block(10);
        spin(60);
      }
      out = p.block(10);
      all_at(out, 10, 0.25);
      p.stop();
    }
    CHECK(report().bad_state == 0);
  });
}

// clap/ext/thread-pool.h: request_exec "Schedule num_tasks jobs in the host
// thread pool", for the plug-in calling it; clap/host.h: request_callback has
// the host call "plugin->on_main_thread(plugin)", and request_restart
// "deactivate and then reactivate the plugin": the one that asked.
TEST_CASE(
    "CLAP: what an instance of a mono plug-in asks its host is done for that instance",
    "[integration][clap][mono][threads]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    report();
    plugin_function<int()>("clap_mono_gain_pool_tasks")();
    {
      playing p{*doc, proc};
      all_ask(true, false, true);
      for(int i = 0; i < 3; i++)
        p.block(4);
      spin(50);
      all_ask(false, false, false);
      p.stop();
    }
    auto e = report();
    CHECK(e.wrong_instance == 0);
    CHECK(e.callbacks_done == 4);
    CHECK(plugin_function<int()>("clap_mono_gain_pool_tasks")() == 4 * 3 * 2);

    {
      playing p{*doc, proc};
      report();
      all_ask(false, true, false);
      p.block(4);
      all_ask(false, false, false);
      spin(50);
      for(int i = 0; i < 3; i++)
      {
        p.block(4);
        spin(20);
      }
      p.stop();
    }
    e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
    // Each of the four that asked, again
    CHECK(e.activations == 4);
  });
}

// A play started again before the stop of the last one reached the audio
// thread (a document reloaded, or closed, with the execution queue not yet
// drained): the nodes of the last play are let go of with their processing
// not stopped.
TEST_CASE(
    "CLAP: a play started before the last one's stop reached the audio thread",
    "[integration][clap][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        std::optional<playing> first{std::in_place, *doc, proc};
        first->block(2);
        first->node.reset();
        first.reset();
        playing second{*doc, proc};
        all_at(second.block(2), 2, 0.5);
        second.block(2);
        second.stop();
      }
      spin(50);
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
      spin(50);
      CHECK(report().bad_state == 0);
    }
  });
}

TEST_CASE(
    "CLAP: a document closed before its stop reached the audio thread",
    "[integration][clap][state]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      const auto before = report();
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        playing p{*doc, proc};
        p.block(2);
        p.node.reset();
      }
      ctx.docManager.forceCloseDocument(ctx, *doc);
      spin(50);
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      CHECK(e.late_calls == 0);
      CHECK(e.active == before.active);
      CHECK(e.instances == before.instances);
    }
  });
}

// clap/host.h: request_restart, "The operation may be delayed by the host":
// while it plays, its node stops it, the main thread deactivates and
// activates it again, and it goes on processing.
TEST_CASE(
    "CLAP: a restart asked for while the plug-in plays is done while it plays",
    "[integration][clap][restart]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      gain_control(proc).setValue(0.25);
      {
        playing p{*doc, proc};
        p.block(2);
        report();
        plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
            proc.handle()->plugin);
        spin(30);
        p.block(2);
        spin(50);
        all_at(p.block(2), 2, 0.25);
        const auto e = report();
        CHECK(e.activations == 1);
        CHECK(e.bad_state == 0);
        CHECK(e.wrong_thread == 0);
        p.stop();
      }
      CHECK(report().bad_state == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// DPF's CLAP wrapper answers reset() with request_restart when its plug-in
// has no reset parameter: a plug-in starts processing again after a restart
// without the reset that would ask for another one.
TEST_CASE(
    "CLAP: a plug-in that asks for a restart when it is reset processes",
    "[integration][clap][restart]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      plugin_function<void(bool)>("clap_mono_gain_restart_on_reset")(true);
      report();
      {
        playing p{*doc, proc};
        std::vector<double> out;
        for(int i = 0; i < 6; i++)
        {
          out = p.block(2);
          spin(50);
        }
        all_at(out, 2, 0.5);

        // Its interval played again: reset, then restarted once
        p.stop_interval();
        p.start_interval();
        for(int i = 0; i < 6; i++)
        {
          out = p.block(2);
          spin(50);
        }
        all_at(out, 2, 0.5);
        p.stop();
      }
      plugin_function<void(bool)>("clap_mono_gain_restart_on_reset")(false);
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// The graph clears the inputs of a node once it ran, whether or not its
// plug-in was given the block: a tick that covers no sample, or that reaches
// only some of the instances of a mono plug-in, leaves a control moved in
// score with the instances it did not reach. clap/ext/params.h: a knob turned
// on the host's interface is sent "via a process() or flush()".
TEST_CASE(
    "CLAP: a control moved in a block that reaches no instance gets to the plug-in",
    "[integration][clap][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      const bool mono = std::string_view{id}.find("mono") != std::string_view::npos;
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        playing p{*doc, proc};
        all_at(p.block(2), 2, 0.5);

        gain_control(proc).setValue(0.25);
        p.empty_block(2);
        all_at(p.block(2), 2, 0.25);

        if(mono)
        {
          all_at(p.block(4), 4, 0.25);

          // Two of the four instances that process are not given a block
          gain_control(proc).setValue(0.4);
          all_at(p.block(2), 2, 0.4);
          all_at(p.block(4), 4, 0.4);

          // None is: there is no input
          gain_control(proc).setValue(0.6);
          p.block(0);
          all_at(p.block(4), 4, 0.6);
        }
        p.stop();
      }
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      CHECK(e.foreign_cookies == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// The instances of a mono plug-in other than the first follow its editor
// through the values it sends out in a block: one that goes on processing
// but is not given that block gets them as well.
TEST_CASE(
    "CLAP: an instance of a mono plug-in a block does not reach follows the first "
    "one's editor",
    "[integration][clap][mono][params]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.25);
    report();
    {
      playing p{*doc, proc};
      all_at(p.block(4), 4, 0.25);

      // Two of the four instances that process are not given the block in
      // which the editor of the first one moves the gain
      set_from_ui(proc, 0.75);
      all_at(p.block(2), 2, 0.75);
      all_at(p.block(4), 4, 0.75);

      // Nor the next blocks
      set_from_ui(proc, 0.5);
      all_at(p.block(1), 1, 0.5);
      all_at(p.block(2), 2, 0.5);
      all_at(p.block(4), 4, 0.5);
      p.stop();
    }
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
    CHECK(e.foreign_cookies == 0);
    CHECK(e.bad_events == 0);
    ctx.docManager.forceCloseDocument(ctx, *doc);
  });
}

namespace
{
void set_trim(Clap::Model& proc, double v)
{
  plugin_function<void(const clap_plugin_t*, double)>("clap_mono_gain_set_trim")(
      proc.handle()->plugin, v);
}

double control_value(Clap::Model& proc)
{
  return ossia::convert<double>(gain_control(proc).value());
}

//! Through the process, as the preset command does
Process::Preset save_preset(Process::ProcessModel& proc)
{
  return proc.savePreset();
}
void load_preset(Process::ProcessModel& proc, const Process::Preset& p)
{
  proc.loadPreset(p);
}
}

// A preset is loaded in the process's plug-in instance, the first of a mono
// node: the others, which play the other channels, get its state as well.
TEST_CASE(
    "CLAP: a preset loaded while a mono plug-in plays reaches each of its instances",
    "[integration][clap][mono][preset]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_mono_gain(*doc);
    gain_control(proc).setValue(0.3);
    // What only the plug-in's state keeps, as a loaded model
    set_trim(proc, 2.);
    const auto preset = save_preset(proc);
    gain_control(proc).setValue(0.5);
    set_trim(proc, 1.);
    report();
    {
      playing p{*doc, proc};
      all_at(p.block(4), 4, 0.5);

      load_preset(proc, preset);
      CHECK(control_value(proc) == Catch::Approx(0.3));
      all_at(p.block(4), 4, 0.6);
      p.stop();
    }
    const auto e = report();
    CHECK(e.bad_state == 0);
    CHECK(e.wrong_thread == 0);
    ctx.docManager.forceCloseDocument(ctx, *doc);
  });
}


// A control moved while the plug-in waits to process again, here for the
// restart it asked for: the graph clears the node's inputs, and the main
// thread, which reads the values of the plug-in for its controls, reads the
// one it had before. The plug-in starts with the value moved in score.
TEST_CASE(
    "CLAP: a control moved while the plug-in waits to process again is the value it "
    "starts with",
    "[integration][clap][params][restart]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(auto id : both_gains)
    {
      INFO(id);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& proc = *add_gain(*doc, QString::fromUtf8(id));
      report();
      {
        playing p{*doc, proc};
        all_at(p.block(2), 2, 0.5);

        plugin_function<void(const clap_plugin_t*)>("clap_mono_gain_request_restart")(
            proc.handle()->plugin);
        gain_control(proc).setValue(0.4);
        // It stops processing for the restart, which the main thread then does
        p.block(2);
        spin(200);
        all_at(p.block(2), 2, 0.4);
        // Read from the plug-in again
        spin(200);
        CHECK(control_value(proc) == Catch::Approx(0.4));
        p.stop();
      }
      const auto e = report();
      CHECK(e.bad_state == 0);
      CHECK(e.wrong_thread == 0);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

// Without the state extension a plug-in only knows its defaults: what was saved is in
// the controls. With one, they show what its state says.
TEST_CASE(
    "CLAP: the values of the controls come back with the process",
    "[integration][clap][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    for(const bool stateless : {true, false})
    {
      INFO("stateless: " << stateless);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& itv = score::test::base_interval(*doc);
      auto& stack = doc->commandStack();
      const CommandDispatcher<> disp{doc->context().commandStack};
      auto& proc = *add_gain(
          *doc, stateless ? QStringLiteral("io.ossia.test.stateless-gain")
                          : QStringLiteral("io.ossia.test.stereo-gain"));
      const auto proc_id = proc.id();
      const auto in = [](Scenario::IntervalModel& i, const auto& p) -> Clap::Model& {
        return static_cast<Clap::Model&>(i.processes.at(p));
      };
      const auto check = [](Clap::Model& p, double v) {
        REQUIRE(p.handle()->plugin);
        CHECK(control_value(p) == v);
        CHECK(plugin_gain(p) == v);
        // The controls follow the plug-in
        spin(150);
        CHECK(control_value(p) == v);
      };
      // The plug-in at 0.75 and its control at 0.25: which of them comes back?
      const double back = stateless ? 0.25 : 0.75;
      const auto part = [](Clap::Model& p) {
        gain_control(p).setValue(0.75);
        p.currentlyReadingValues = true;
        gain_control(p).setValue(0.25);
        p.currentlyReadingValues = false;
        REQUIRE(plugin_gain(p) == 0.75);
        REQUIRE(control_value(p) == 0.25);
      };
      REQUIRE(control_value(proc) == 0.5);

      // A preset, its undo and its redo
      part(proc);
      const auto preset = Process::Preset::fromJson(
          ctx.interfaces<Process::ProcessFactoryList>(), save_preset(proc).toJson());
      REQUIRE(preset);
      gain_control(proc).setValue(0.375);
      REQUIRE(Process::loadPreset(proc, *preset, doc->context()));
      check(proc, back);
      stack.undo();
      check(proc, 0.375);
      stack.redo();
      check(proc, back);

      // A copy, and what is pasted
      {
        part(proc);
        auto* dup = new Scenario::Command::DuplicateOnlyProcessToInterval{itv, proc};
        disp.submit(dup);
        check(in(itv, dup->processId()), back);
        stack.undo();

        part(proc);
        JSONReader r;
        r.stream.StartObject();
        Process::copyProcesses(r, {&proc}, doc->context());
        r.stream.EndObject();
        auto copy = readJson(r.toByteArray());
        disp.submit(new Scenario::Command::PasteProcessesInInterval{
            copy, itv, ExpandMode::GrowShrink, QPointF{}});
        int pasted = 0;
        for(auto& p : itv.processes)
          if(p.concreteKey() == proc.concreteKey() && &p != &proc)
          {
            check(static_cast<Clap::Model&>(p), back);
            pasted++;
          }
        CHECK(pasted == 1);
        stack.undo();
      }

      // Removed, and back
      part(proc);
      disp.submit(new Scenario::Command::RemoveProcessFromInterval{itv, proc_id});
      stack.undo();
      check(in(itv, proc_id), back);

      // Opened again, and played
      const QString file = dir.filePath("gain.score");
      part(in(itv, proc_id));
      REQUIRE(ctx.docManager.saveDocumentAs(*doc, file));
      ctx.docManager.forceCloseDocument(ctx, *doc);
      auto* again = ctx.docManager.loadFile(ctx, file);
      REQUIRE(again);
      REQUIRE(QFile::remove(file));
      auto& loaded = in(score::test::base_interval(*again), proc_id);
      check(loaded, back);
      {
        playing p{*again, loaded};
        for(int i = 0; i < 3; i++)
          p.block(2);
        all_at(p.block(2), 2, back);
        p.stop();
      }

      // After a crash: the document, then its commands
      part(loaded);
      const auto data = again->saveAsByteArray();
      REQUIRE(again->commandStack().size() == 0);
      auto other = *preset;
      {
        gain_control(loaded).setValue(0.625);
        other = save_preset(loaded);
        gain_control(loaded).setValue(0.125);
      }
      score::RestorableDocument backup;
      backup.doc = data;
      backup.commands = score::marshall<DataStream>(again->commandStack());
      const auto restore = [&](double v) {
        auto* restored = ctx.docManager.restoreDocument(
            ctx, backup, *ctx.interfaces<score::DocumentDelegateList>().begin());
        REQUIRE(restored);
        spin(50);
        check(in(score::test::base_interval(*restored), proc_id), v);
        ctx.docManager.forceCloseDocument(ctx, *restored);
      };
      restore(back);
      REQUIRE(Process::loadPreset(loaded, other, again->context()));
      REQUIRE(again->commandStack().size() == 1);
      backup.commands = score::marshall<DataStream>(again->commandStack());
      restore(0.625);
      ctx.docManager.forceCloseDocument(ctx, *again);
    }
  });
}

// A mode that changes the other parameters: the values are given back once they are
// all known, whatever the plug-in asks for meanwhile.
TEST_CASE(
    "CLAP: a plug-in that rescans on a value gets all its values back",
    "[integration][clap][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.filePath("mode.score");
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.mode-gain"));
    const auto id = proc.id();
    const auto controls = [](Clap::Model& p) {
      std::vector<Process::ControlInlet*> res;
      for(auto* inlet : p.inlets())
        if(auto* ctl = qobject_cast<Process::ControlInlet*>(inlet))
          res.push_back(ctl);
      REQUIRE(res.size() == 2);
      return res;
    };
    controls(proc)[1]->setValue(1);
    // Over what the first mode allows
    controls(proc)[0]->setValue(1.5);
    REQUIRE(plugin_gain(proc) == 1.5);
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, file));
    ctx.docManager.forceCloseDocument(ctx, *doc);
    report();

    auto* again = ctx.docManager.loadFile(ctx, file);
    REQUIRE(again);
    auto& loaded = static_cast<Clap::Model&>(
        score::test::base_interval(*again).processes.at(id));
    for(int i = 0; i < 2; i++)
    {
      const auto c = controls(loaded);
      CHECK(ossia::convert<int>(c[1]->value()) == 1);
      CHECK(ossia::convert<double>(c[0]->value()) == 1.5);
      CHECK(plugin_gain(loaded) == 1.5);
      CHECK(c[0]->domain().get().convert_max<double>() == 2.);
      spin(150);
    }
    // Its preset, from the other mode
    const auto preset = save_preset(loaded);
    controls(loaded)[1]->setValue(0);
    CHECK(plugin_gain(loaded) == 0.5);
    load_preset(loaded, preset);
    CHECK(ossia::convert<int>(controls(loaded)[1]->value()) == 1);
    CHECK(ossia::convert<double>(controls(loaded)[0]->value()) == 1.5);
    CHECK(plugin_gain(loaded) == 1.5);
    {
      playing p{*again, loaded};
      for(int i = 0; i < 3; i++)
        p.block(2);
      all_at(p.block(2), 2, 1.5);
      p.stop();
    }
    CHECK(report().foreign_cookies == 0);
    ctx.docManager.forceCloseDocument(ctx, *again);
  });
}

// The plug-in moved its value and the control does not show it yet: the preset still
// has something to send.
TEST_CASE(
    "CLAP: a preset recalled just after the plug-in moved its value",
    "[integration][clap][preset]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = *add_gain(*doc, QStringLiteral("io.ossia.test.stateless-gain"));
    gain_control(proc).setValue(0.75);
    const auto preset = save_preset(proc);
    {
      playing p{*doc, proc};
      p.block(2);
      all_at(p.block(2), 2, 0.75);
      set_from_ui(proc, 0.2);
      p.block(2);
      REQUIRE(plugin_gain(proc) == 0.2);
      proc.currentlyReadingValues = true;
      gain_control(proc).setValue(0.75);
      proc.currentlyReadingValues = false;

      load_preset(proc, preset);
      p.block(2);
      all_at(p.block(2), 2, 0.75);
      CHECK(control_value(proc) == 0.75);
      p.stop();
    }
    ctx.docManager.forceCloseDocument(ctx, *doc);
  });
}
