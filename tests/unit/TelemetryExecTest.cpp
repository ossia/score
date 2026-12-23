// Execution::Telemetry: the meters views ask for reach the running graph, come
// back at the document's coarse rate, and stop with the execution-update
// setting.
//
// The graph is built with DocumentPlugin::reload and driven by calling the
// execution tick by hand, the main thread posing as the audio thread.

#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/TapLink.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionTick.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <Execution/Telemetry.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/common/path.hpp>

#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <array>

namespace
{
constexpr int frames = 64;

struct AsAudioThread
{
  AsAudioThread() { ossia::set_thread_pinned(ossia::thread_type::Audio, 0); }
  ~AsAudioThread() { ossia::set_thread_pinned(ossia::thread_type::Ui, 0); }
};

void run_exec(Execution::DocumentPlugin& plug)
{
  AsAudioThread audio;
  plug.runAllCommands();
}

// Waits for the telemetry to hand over a frame, up to a timeout.
bool wait_update(Execution::Telemetry& t, int ms = 3000)
{
  bool updated = false;
  auto con = QObject::connect(&t, &Execution::Telemetry::updated, [&] { updated = true; });
  QElapsedTimer timer;
  timer.start();
  while(!updated && timer.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  QObject::disconnect(con);
  return updated;
}

struct Card
{
  std::array<std::array<float, frames>, 2> buffers{};
  std::array<float*, 2> outputs{buffers[0].data(), buffers[1].data()};

  ossia::audio_tick_state state()
  {
    return {.inputs = nullptr, .outputs = outputs.data(), .n_in = 0, .n_out = 2,
            .frames = frames};
  }
};

// The running audio engine must not tick the actions while the test does.
void park_audio_engine(const score::GUIApplicationContext& ctx)
{
  auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
  if(audio.audio)
    audio.audio->set_tick([](const ossia::audio_tick_state&) {});
}

struct ExecutionUpdatesOff
{
  explicit ExecutionUpdatesOff(const score::GUIApplicationContext& ctx)
      : settings{ctx.settings<Scenario::Settings::Model>()}
      , saved{settings.getExecutionUpdate()}
  {
    settings.setExecutionUpdate(false);
  }
  ~ExecutionUpdatesOff() { settings.setExecutionUpdate(saved); }

  Scenario::Settings::Model& settings;
  const bool saved;
};

// Enough callbacks to cover any publication interval.
void play(Execution::tick_fun& tick, Card& card, int callbacks = 400)
{
  AsAudioThread audio;
  for(int i = 0; i < callbacks; i++)
    tick(card.state());
}
}

TEST_CASE("Requested meters come back from the execution", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& telemetry = plug.telemetry();
    auto& root = score::test::base_interval(*doc);

    auto hw = telemetry.meterHardwareOutputs();
    auto out = telemetry.meterOutlet(*root.outlet);
    REQUIRE(hw);
    REQUIRE(out);

    // Nothing runs yet.
    CHECK(!telemetry.levels(hw));

    plug.reload(true, root);
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());

    Card card;
    play(tick, card);
    REQUIRE(wait_update(telemetry));

    const auto* levels = telemetry.levels(hw);
    REQUIRE(levels);
    CHECK(levels->channels == 2);
    CHECK(levels->ticks > 0);
    CHECK(levels->peak[0] == 0.f);
    CHECK(telemetry.sampleRate() > 0);

    // The root interval runs; an empty score carries no channel.
    const auto* root_levels = telemetry.levels(out);
    REQUIRE(root_levels);
    CHECK(root_levels->ticks > 0);

    SECTION("a released meter reads as nothing")
    {
      telemetry.release(out);
      CHECK(!telemetry.levels(out));
    }

    SECTION("updates stop with the execution-update setting")
    {
      const ExecutionUpdatesOff off{ctx};
      run_exec(plug);
      CHECK(!telemetry.levels(hw));

      play(tick, card);
      CHECK(!wait_update(telemetry, 400));

      off.settings.setExecutionUpdate(true);
      run_exec(plug);
      play(tick, card);
      REQUIRE(wait_update(telemetry));
      CHECK(telemetry.levels(hw));
    }

    SECTION("stopping clears the meters, and they come back on the next run")
    {
      plug.clear();
      CHECK(!telemetry.levels(hw));

      plug.reload(true, root);
      run_exec(plug);
      auto tick2 = Execution::makeExecutionTick({}, plug, plug.baseScenario());
      play(tick2, card);
      REQUIRE(wait_update(telemetry));
      CHECK(telemetry.levels(hw));
      CHECK(telemetry.levels(out));
    }
  });
}

TEST_CASE("A play position does not come back after the end", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& root = score::test::base_interval(*doc);

    plug.reload(true, root);
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
    Card card;
    play(tick, card);
    Execution::ExecutionCommand cmd;
    while(plug.contextData()->m_editionQueue.try_dequeue(cmd))
      cmd();
    REQUIRE(root.executing());
    QElapsedTimer timer;
    timer.start();
    while(root.duration.playPercentage() <= 0. && timer.elapsed() < 3000)
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(root.duration.playPercentage() > 0.);

    // Published before the end, read after it.
    play(tick, card);
    root.reset();
    REQUIRE(!root.executing());
    timer.restart();
    while(timer.elapsed() < 200)
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(root.duration.playPercentage() == 0.);

    plug.clear();
  });
}

namespace
{
struct ConstantNode final : ossia::graph_node
{
  explicit ConstantNode(ossia::net::parameter_base& to)
  {
    m_outlets.push_back(new ossia::audio_outlet);
    m_outlets.back()->address = &to;
  }
  std::string label() const noexcept override { return "constant"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    auto& port = *m_outlets.back()->target<ossia::audio_port>();
    port.set_channels(2);
    port.channel(0).assign(frames, 0.5);
    port.channel(1).assign(frames, 0.25);
  }
};
}

TEST_CASE("A virtual port is metered, until it is removed", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& telemetry = plug.telemetry();
    auto& root = score::test::base_interval(*doc);

    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    Device::FullAddressSettings bus;
    bus.address = State::Address{"audio", {"bus"}};
    bus.extendedAttributes["audio-kind"] = std::string{"virtual"};
    bus.extendedAttributes["audio-channels"] = 2;
    dev->addAddress(bus);
    auto* node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/bus");
    REQUIRE(node);
    auto* param = dynamic_cast<ossia::virtual_audio_parameter*>(node->get_parameter());
    REQUIRE(param);

    auto meter = telemetry.meterVirtualPort(*param);
    REQUIRE(meter);

    plug.reload(true, root);
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());

    // A process writing to audio:/bus.
    auto writer = std::make_shared<ConstantNode>(*param);
    Card card;
    {
      AsAudioThread audio;
      plug.context().execGraph->add_node(writer);
      for(int i = 0; i < 400; i++)
      {
        writer->request(ossia::token_request{});
        tick(card.state());
      }
    }
    REQUIRE(wait_update(telemetry));
    const auto* levels = telemetry.levels(meter);
    REQUIRE(levels);
    CHECK(levels->channels == 2);
    CHECK(levels->peak[0] == 0.5f);
    CHECK(levels->peak[1] == 0.25f);

    // The port goes away while metered: the tap is let go first.
    dev->removeNode(bus.address);
    CHECK(!ossia::net::find_node(dev->getDevice()->get_root_node(), "/bus"));
    run_exec(plug);
    play(tick, card);
    REQUIRE(wait_update(telemetry));
    CHECK(!telemetry.levels(meter));
    telemetry.release(meter);
  });
}

namespace
{
struct RecorderNode final : ossia::graph_node
{
  RecorderNode() { m_inlets.push_back(new ossia::audio_inlet); }
  std::string label() const noexcept override { return "recorder"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override { }
};

ossia::outlet* execOutlet(Execution::DocumentPlugin& plug, Process::Outlet& outlet)
{
  auto& outlets = plug.contextData()->setupContext.outlets;
  auto it = outlets.find(&outlet);
  return it != outlets.end() ? it->second.second : nullptr;
}

ossia::net::parameter_base* destination(const ossia::outlet& out)
{
  auto p = out.address.target<ossia::net::parameter_base*>();
  return p ? *p : nullptr;
}
}

TEST_CASE(
    "Removing ports while playing lets go of them once, without stopping the audio",
    "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& telemetry = plug.telemetry();
    auto& root = score::test::base_interval(*doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);

    // Many ports under one node, a nested one metered, one written to.
    auto add_ports = [&] {
      for(int i = 0; i < 200; i++)
      {
        Device::FullAddressSettings s;
        s.address = State::Address{"audio", {"grp", QString("v%1").arg(i)}};
        s.extendedAttributes["audio-kind"] = std::string{"virtual"};
        s.extendedAttributes["audio-channels"] = 2;
        dev->addAddress(s);
      }
    };
    auto find_param = [&](const std::string& path) {
      auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), path);
      return node ? dynamic_cast<ossia::virtual_audio_parameter*>(node->get_parameter())
                  : nullptr;
    };
    root.outlet->setAddress(State::AddressAccessor{State::Address{"audio", {"grp", "v0"}}});

    auto remove_while_playing = [&] {
      auto* written = find_param("/grp/v0");
      auto* metered = find_param("/grp/v7");
      REQUIRE(written);
      REQUIRE(metered);
      auto meter = telemetry.meterVirtualPort(*metered);

      plug.reload(true, root);
      run_exec(plug);
      auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
      Card card;
      play(tick, card, 50);
      auto* out = execOutlet(plug, *root.outlet);
      REQUIRE(out);
      CHECK(destination(*out) == written);

      // The callback still gives the port its buffers when the graph lets go
      // of it: in between, a tick would write through old ones.
      auto& proto = *dev->getProtocol();
      auto listed = [&] {
        return ossia::contains(proto.current_ports().virtaudio, written);
      };
      bool released = false;
      QObject life;
      QObject::connect(
          dev, &Device::DeviceInterface::nodeAboutToBeRemoved, &life, [&](auto*) {
        released = destination(*out) == nullptr && listed();
      });

      // One wait of about a buffer for the whole node, not one per port.
      QElapsedTimer t;
      t.start();
      dev->removeNode(State::Address{"audio", {"grp"}});
      CHECK(t.elapsed() < 1000);
      CHECK(released);
      CHECK(!listed());
      CHECK(!find_param("/grp/v0"));

      CHECK(destination(*out) == nullptr);
      play(tick, card, 50);
      CHECK(!telemetry.levels(meter));
      telemetry.release(meter);
      plug.clear();
    };

    add_ports();
    remove_while_playing();

    SECTION("after the audio device was rebuilt")
    {
      // As when its settings change: a new tree, with new parameters, which
      // may well be where the previous ones were.
      int rebuilt = 0;
      auto c = QObject::connect(
          dev, &Device::DeviceInterface::deviceChanged,
          [&](auto*, ossia::net::device_base* n) { rebuilt += bool(n); });
      dev->updateSettings(dev->settings());
      QObject::disconnect(c);
      REQUIRE(dev->getDevice());
      CHECK(rebuilt == 1);
      add_ports();
      remove_while_playing();
    }
  });
}

TEST_CASE(
    "A state forgets a removed port, and writes to it again once it is back",
    "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& root = score::test::base_interval(*doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);

    auto add_bus = [&](const QString& name) {
      Device::FullAddressSettings s;
      s.address = State::Address{"audio", {name}};
      s.extendedAttributes["audio-kind"] = std::string{"virtual"};
      s.extendedAttributes["audio-channels"] = 2;
      dev->addAddress(s);
    };
    auto gain = [&](const std::string& path) {
      auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), path);
      REQUIRE(node);
      return ossia::convert<float>(node->get_parameter()->value());
    };
    add_bus("gone");
    add_bus("kept");

    // The states of the base scenario are not components: one of a scenario
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    CommandDispatcher<> commands{doc->context().commandStack};
    auto* create = new Scenario::Command::CreateTimeSync_Event_State{
        scenario, TimeVal::fromMsecs(1000), 0.3};
    commands.submit(create);
    auto& state = scenario.states.at(create->createdState());
    commands.submit<Scenario::Command::AddMessagesToState>(
            state, State::MessageList{
                       {State::AddressAccessor{State::Address{"audio", {"gone"}}}, 0.25f},
                       {State::AddressAccessor{State::Address{"audio", {"kept"}}}, 0.5f}});

    plug.reload(true, root);
    run_exec(plug);
    auto* component
        = score::findComponent<Execution::StateComponent>(state.components());
    REQUIRE(component);
    auto& writer = *component->node();
    REQUIRE(writer.data.size() == 2);

    dev->removeNode(State::Address{"audio", {"gone"}});
    CHECK(writer.data.size() == 1);
    writer.data.launch();
    CHECK(gain("/kept") == 0.5f);

    add_bus("gone");
    QApplication::processEvents();
    run_exec(plug);
    REQUIRE(writer.data.size() == 2);
    writer.data.launch();
    CHECK(gain("/gone") == 0.25f);
    plug.clear();
  });
}

TEST_CASE(
    "A port that changes address while its former bus goes away", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& root = score::test::base_interval(*doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);

    const State::Address bus{"audio", {"bus"}};
    auto add_bus = [&] {
      Device::FullAddressSettings s;
      s.address = bus;
      s.extendedAttributes["audio-kind"] = std::string{"virtual"};
      s.extendedAttributes["audio-channels"] = 2;
      dev->addAddress(s);
      auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/bus");
      return node ? node->get_parameter() : nullptr;
    };

    SECTION("the execution does not know of the change yet")
    {
      auto* param = add_bus();
      REQUIRE(param);
      root.outlet->setAddress(State::AddressAccessor{bus});
      plug.reload(true, root);
      run_exec(plug);
      auto* out = execOutlet(plug, *root.outlet);
      REQUIRE(out);
      REQUIRE(destination(*out) == param);

      root.outlet->setAddress({});
      dev->removeNode(bus);
      CHECK(destination(*out) == nullptr);
    }

    SECTION("the execution queue holds the bus, the document does not")
    {
      auto* param = add_bus();
      REQUIRE(param);
      plug.reload(true, root);
      run_exec(plug);

      root.outlet->setAddress(State::AddressAccessor{bus});
      root.outlet->setAddress({});
      dev->removeNode(bus);
      ossia::audio_outlet* out
          = static_cast<ossia::audio_outlet*>(execOutlet(plug, *root.outlet));
      REQUIRE(out);
      CHECK(destination(*out) == nullptr);
      Execution::ExecutionCommand left;
      CHECK(!plug.contextData()->m_execQueue.try_dequeue(left));
    }

    SECTION("the bus comes back: the port is bound to it again")
    {
      REQUIRE(add_bus());
      root.outlet->setAddress(State::AddressAccessor{bus});
      plug.reload(true, root);
      run_exec(plug);
      auto* out = execOutlet(plug, *root.outlet);
      REQUIRE(out);

      dev->removeNode(bus);
      run_exec(plug);
      REQUIRE(destination(*out) == nullptr);

      auto* back = add_bus();
      REQUIRE(back);
      for(int i = 0; i < 4; i++)
        QApplication::processEvents();
      run_exec(plug);
      CHECK(destination(*out) == back);
    }

    SECTION("a port with a pattern does not look the buses up meanwhile")
    {
      REQUIRE(add_bus());
      root.outlet->setAddress(
          State::AddressAccessor{State::Address{"audio", {"bu*"}}});
      plug.reload(true, root);
      run_exec(plug);
      auto* out = execOutlet(plug, *root.outlet);
      REQUIRE(out);
      const auto looks_up
          = [&] { return bool(out->address.target<ossia::traversal::path>()); };
      REQUIRE(looks_up());

      Device::FullAddressSettings renamed;
      renamed.address = State::Address{"audio", {"bus2"}};
      renamed.extendedAttributes["audio-kind"] = std::string{"virtual"};
      renamed.extendedAttributes["audio-channels"] = 2;
      dev->updateAddress(bus, renamed);
      CHECK(!looks_up());
      QApplication::processEvents();
      run_exec(plug);
      CHECK(looks_up());

      dev->removeNode(renamed.address);
      CHECK(!looks_up());
      QApplication::processEvents();
      run_exec(plug);
      CHECK(looks_up());
    }

    SECTION("the recording of an inlet follows its address")
    {
      const bool pattern = GENERATE(true, false);
      CAPTURE(pattern);
      REQUIRE(add_bus());
      root.inlet->setAddress(State::AddressAccessor{
          pattern ? State::Address{"audio", {"bu*"}} : bus});
      plug.reload(true, root);
      run_exec(plug);

      auto recorder = std::make_shared<RecorderNode>();
      Execution::TapLink link{*root.inlet, plug.context(), recorder};
      REQUIRE(link.linked());
      run_exec(plug);
      auto& tap = *recorder->root_inputs().front();
      REQUIRE(tap.address);

      dev->removeNode(bus);
      CHECK(!tap.address);
      auto* back = add_bus();
      for(int i = 0; i < 4; i++)
        QApplication::processEvents();
      run_exec(plug);
      if(pattern)
      {
        CHECK(tap.address.target<ossia::traversal::path>());

        auto renamed = Device::FullAddressSettings{};
        renamed.address = State::Address{"audio", {"bus2"}};
        renamed.extendedAttributes["audio-kind"] = std::string{"virtual"};
        renamed.extendedAttributes["audio-channels"] = 2;
        dev->updateAddress(bus, renamed);
        CHECK(!tap.address);
        QApplication::processEvents();
        run_exec(plug);
        CHECK(tap.address.target<ossia::traversal::path>());
      }
      else
      {
        auto* p = tap.address.target<ossia::net::parameter_base*>();
        REQUIRE(p);
        CHECK(*p == back);
      }
    }
    plug.clear();
  });
}

TEST_CASE("The play position does not need the interface updates", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& root = score::test::base_interval(*doc);
    const ExecutionUpdatesOff off{ctx};

    plug.reload(true, root);
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
    Card card;
    play(tick, card);
    Execution::ExecutionCommand cmd;
    while(plug.contextData()->m_editionQueue.try_dequeue(cmd))
      cmd();
    REQUIRE(root.executing());
    QElapsedTimer timer;
    timer.start();
    while(root.duration.playPercentage() <= 0. && timer.elapsed() < 3000)
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(root.duration.playPercentage() > 0.);

    plug.clear();
  });
}

TEST_CASE("The end of the execution is not an update of it", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& telemetry = plug.telemetry();
    plug.reload(true, score::test::base_interval(*doc));
    run_exec(plug);

    // What reads the last tick on an update would show it again.
    int updated = 0, cleared = 0;
    QObject::connect(&telemetry, &Execution::Telemetry::updated, [&] { updated++; });
    QObject::connect(&telemetry, &Execution::Telemetry::cleared, [&] { cleared++; });
    plug.clear();
    CHECK(updated == 0);
    CHECK(cleared == 1);
  });
}

TEST_CASE(
    "The load of processes is measured when the setting is on", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& telemetry = plug.telemetry();
    auto& root = score::test::base_interval(*doc);
    REQUIRE(!root.processes.empty());
    const Process::ProcessModel& proc = *root.processes.begin();
    auto& settings = ctx.settings<Execution::Settings::Model>();
    const bool saved = settings.getBench();

    const auto load = [&](bool bench) {
      settings.setBench(bench);
      plug.reload(true, root);
      run_exec(plug);
      CHECK(telemetry.benchEnabled() == bench);
      auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
      Card card;
      // The first update asks for the measures, the next ones have them.
      double res = -1.;
      for(int i = 0; i < 4 && res < 0.; i++)
      {
        play(tick, card);
        REQUIRE(wait_update(telemetry));
        run_exec(plug);
        res = telemetry.cpuLoad(proc);
      }
      plug.clear();
      return res;
    };
    CHECK(load(false) < 0.);
    CHECK(load(true) >= 0.);
    CHECK(telemetry.cpuLoad(proc) < 0.);
    settings.setBench(saved);
  });
}

TEST_CASE("An outlet's gain, pan and upmix reach the running outlet", "[execution][mixing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& root = score::test::base_interval(*doc);
    root.outlet->setGain(0.5);

    plug.reload(true, root);
    run_exec(plug);
    auto* out = static_cast<ossia::audio_outlet*>(execOutlet(plug, *root.outlet));
    REQUIRE(out);
    CHECK(out->gain == 0.5);

    root.outlet->setGain(0.25);
    root.outlet->setPan({0.2, 0.8});
    root.outlet->setUpmix(1, 4);
    run_exec(plug);
    CHECK(out->gain == 0.25);
    REQUIRE(out->pan().size() == 2);
    CHECK(out->pan()[0] == 0.2);
    CHECK(out->upmix == ossia::audio_outlet::upmix_mode(1));
    CHECK(out->upmix_channels == 4);
    plug.clear();
  });
}

TEST_CASE(
    "A bus is let go of by a port that is not of the document", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const State::Address first{"audio", {"first"}}, second{"audio", {"second"}};
    for(const auto& address : {first, second})
    {
      Device::FullAddressSettings s;
      s.address = address;
      s.extendedAttributes["audio-kind"] = std::string{"virtual"};
      s.extendedAttributes["audio-channels"] = 2;
      dev->addAddress(s);
    }
    auto* node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/second");
    REQUIRE(node);

    plug.reload(true, score::test::base_interval(*doc));
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
    // As the metronome does.
    auto writer = std::make_shared<ConstantNode>(*node->get_parameter());
    Card card;
    {
      AsAudioThread audio;
      plug.context().execGraph->add_node(writer);
      tick(card.state());
    }
    dev->removeNode(first);
    dev->removeNode(second);
    CHECK(!writer->root_outputs().front()->address);
    play(tick, card, 10);
    plug.clear();
  });
}

TEST_CASE("Gains changed in a pause apply at once", "[telemetry][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    park_audio_engine(ctx);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    run_exec(plug);
    auto tick = Execution::makeExecutionTick({}, plug, plug.baseScenario());
    auto& master = *plug.audioProto()->main_audio_out;
    auto writer = std::make_shared<ConstantNode>(master);
    auto& outlet = static_cast<ossia::audio_outlet&>(*writer->root_outputs().front());
    Card card;
    AsAudioThread audio;
    plug.context().execGraph->add_node(writer);
    const auto play_some = [&](int ticks) {
      for(int i = 0; i < ticks; i++)
      {
        writer->request(ossia::token_request{});
        tick(card.state());
      }
    };
    play_some(10);
    REQUIRE(card.buffers[0][0] == 0.5f);

    SECTION("the master") { master.push_value(0.f); }
    SECTION("an outlet") { outlet.gain = 0.; }
    Execution::resetGainRamps(plug);
    play_some(1);
    CHECK(card.buffers[0] == std::array<float, frames>{});
    master.push_value(1.f);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}
