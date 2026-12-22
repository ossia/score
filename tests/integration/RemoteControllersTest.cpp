#include <Process/Dataflow/WidgetInlets.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <RemoteControl/RemoteControlProvider.hpp>
#include <Transport/TransportInterface.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <array>
#include <limits>
#include <thread>
#include <utility>

#if defined(SCORE_TEST_MCU)
#include <Protocols/MCU/MCUFader.hpp>
#include <Protocols/MCU/MCUMailbox.hpp>
#endif

#if defined(SCORE_TEST_MCU) && defined(LIBREMIDI_ALSA)
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/MCU/MCUProtocolFactory.hpp>
#include <Protocols/MCU/MCUSpecificSettings.hpp>
#include <Protocols/Settings/Model.hpp>

#include <QComboBox>
#include <QFileInfo>
#include <QPushButton>
#include <QScopeGuard>
#include <QThread>
#include <QTreeWidget>

#include <libremidi/libremidi.hpp>

#include <array>
#include <atomic>
#endif

namespace
{
using Interface = Process::RemoteControlInterface;
using Handle = Interface::ControllerHandle;

JS::ProcessModel& selectControls(score::Document& doc)
{
  auto* process = qobject_cast<JS::ProcessModel*>(score::test::add_process(
      doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), {}));
  REQUIRE(process);
  (void)process->setProgram(JS::QmlSource{R"_(import Score
Script {
  IntSlider { objectName: "Count"; min: 0; max: 1000; init: 500 }
  Impulse { objectName: "Fire" }
  ComboBox { objectName: "Wave"; choices: ["Sine", "Pulse", "Saw"] }
  Enum { objectName: "Mode"; choices: ["A", "B", "C"]; index: 1 }
  FloatSlider { objectName: "Level"; min: -10; max: 10; init: 0 }
  Toggle { objectName: "Enabled"; checked: false }
  IntSlider { objectName: "Voices"; min: 1; max: 8; init: 1 }
  IntSlider { objectName: "Eighth"; min: 0; max: 100; init: 42 }
  tick: function(token, state) { }
})_", {}});
  auto* wave = qobject_cast<Process::ComboBox*>(&score::test::control_named(*process, "Wave"));
  REQUIRE(wave);
  wave->setAlternatives({{"Sine", 9}, {"Pulse", 1}, {"Saw", 25}});
  wave->setValue(9);
  doc.context().selectionStack.pushNewSelection({process});
  score::test::settle();
  return *process;
}
}

TEST_CASE(
    "Controller banks span explicit groups and discard stale feedback",
    "[remotecontrol]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& context = doc->context();
    auto& proc = selectControls(*doc);
    auto& count = score::test::control_named(proc, "Count");
    auto& bang = score::test::control_named(proc, "Fire");
    auto& wave = score::test::control_named(proc, "Wave");
    auto& mode = score::test::control_named(proc, "Mode");
    auto& level = score::test::control_named(proc, "Level");
    auto& enabled = score::test::control_named(proc, "Enabled");
    auto& voices = score::test::control_named(proc, "Voices");
    auto& providers = ctx.interfaces<Process::RemoteControlProviderList>();
    REQUIRE(!providers.empty());
    auto& provider = *providers.begin();
    auto chain = provider.make(context);
    auto single = provider.make(context);
    REQUIRE(chain);
    REQUIRE(single);
    const auto knobs = Interface::ControllerHint(Interface::Knob | Interface::MapControls);
    auto a = chain->registerControllerGroup(knobs, 2);
    REQUIRE(a.size() == 2);
    chain->registerControllerGroup(Interface::Button_Function, 8);
    std::vector<ossia::value> feedback, mirrored;
    QObject observer;
    auto b = chain->registerControllerGroup(knobs, 1);
    REQUIRE(b.size() == 1);
    QObject::connect(
        chain.get(), &Interface::controlValueChanged, &observer,
        [&](Handle h, const ossia::value& v) {
      if(h == b[0])
        feedback.push_back(v);
    });
    QObject::connect(
        single.get(), &Interface::controlValueChanged, &observer,
        [&](Handle, const ossia::value& v) { mirrored.push_back(v); });
    auto c = single->registerControllerGroup(knobs, 1);
    REQUIRE(c.size() == 1);
    REQUIRE(!mirrored.empty());
    CHECK(mirrored.back() == ossia::value{500});
    mirrored.clear();
    for(double invalid : {std::numeric_limits<double>::quiet_NaN(),
                          std::numeric_limits<double>::infinity(),
                          -std::numeric_limits<double>::infinity()})
    {
      chain->offsetControl(a[0], invalid);
      CHECK(count.value() == ossia::value{500});
    }
    chain->offsetControl(a[0], 1);
    CHECK(count.value() == ossia::value{501});
    chain->setControl(a[0], ossia::impulse{});
    CHECK(count.value() == ossia::value{501});
    chain->offsetControl(b[0], 1);
    CHECK(wave.value() == ossia::value{1});
    // A user rotation publishes its own display feedback in the same GUI turn.
    CHECK(feedback.size() == 1);
    score::test::settle();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback.front() == ossia::value{1});
    REQUIRE(mirrored.size() == 1);
    CHECK(mirrored.front() == ossia::value{501});

    int hits{};
    QObject::connect(&bang, &Process::ControlInlet::valueChanged, &observer,
                     [&](const ossia::value&) { ++hits; });
    chain->offsetControl(a[1], 1);
    chain->setControl(a[1], true);
    chain->setControl(a[1], false);
    chain->setControl(a[1], ossia::impulse{});
    CHECK(hits == 2);
    CHECK(bang.value().get_type() == ossia::val_type::IMPULSE);

    chain->nextBank(Interface::Press);
    chain->offsetControl(a[0], -1);
    CHECK(mode.value() == ossia::value{std::string{"A"}});
    chain->offsetControl(a[1], 1);
    CHECK(level.value() == ossia::value{.2f});
    chain->offsetControl(b[0], 1);
    CHECK(enabled.value() == ossia::value{true});
    chain->nextBank(Interface::Press);
    chain->offsetControl(a[0], 1);
    CHECK(voices.value() == ossia::value{2});
    chain->offsetControl(b[0], -1);
    CHECK(enabled.value() == ossia::value{true});
    count.setValue(3);
    feedback.clear();
    score::test::settle();
    CHECK(feedback.empty());
    CHECK(mirrored.back() == ossia::value{3});
    single->nextBank(Interface::Press);
    single->nextChannel(Interface::Press);
    single->offsetControl(c[0], 1);
    CHECK(wave.value() == ossia::value{25});

    chain->prevChannel(Interface::Press);
    chain->offsetControl(a[1], -1);
    chain->offsetControl(a[1], -1);
    CHECK(voices.value() == ossia::value{1});
    chain->prevBank(Interface::Press);
    chain->offsetControl(a[0], 1);
    CHECK(mode.value() == ossia::value{std::string{"B"}});
    chain->prevBank(Interface::Press);
    provider.release(context, chain);
    // Neither banking nor releasing the chain moved the independent device.
    single->offsetControl(c[0], -1);
    CHECK(wave.value() == ossia::value{1});
    CHECK(count.value() == ossia::value{3});
    context.selectionStack.pushNewSelection({});
    single->offsetControl(c[0], 1);
    CHECK(wave.value() == ossia::value{1});
    provider.release(context, single);
  });
}

TEST_CASE("Controller command releases do not edit the document", "[remotecontrol]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    auto& providers = ctx.interfaces<Process::RemoteControlProviderList>();
    REQUIRE(!providers.empty());
    auto& provider = *providers.begin();
    auto rc = provider.make(doc->context());
    REQUIRE(rc);
    auto& stack = doc->commandStack();
    for(int i = 0; i < 2; ++i)
      REQUIRE(score::test::add_process(
          *doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), {}));
    const int before = stack.currentIndex();
    REQUIRE(stack.canUndo());
    rc->undo(Interface::Press);
    rc->undo(Interface::Release);
    REQUIRE(stack.currentIndex() == before - 1);
    rc->undo(Interface::Click);
    REQUIRE(stack.currentIndex() == before - 2);
    rc->redo(Interface::Press);
    rc->redo(Interface::Release);
    CHECK(stack.currentIndex() == before - 1);
    auto& transport = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().transport();
    int plays{}, pauses{}, stops{};
    QObject observer;
    QObject::connect(&transport, &Transport::TransportInterface::play, &observer,
                     [&] { ++plays; });
    QObject::connect(&transport, &Transport::TransportInterface::pause, &observer,
                     [&] { ++pauses; });
    QObject::connect(&transport, &Transport::TransportInterface::stop, &observer,
                     [&] { ++stops; });
    rc->play(Interface::Press);
    rc->play(Interface::Release);
    CHECK(plays == 1);
    rc->pause(Interface::Press);
    rc->pause(Interface::Release);
    CHECK(pauses == 1);
    rc->resume(Interface::Press);
    rc->resume(Interface::Release);
    CHECK(plays == 2);
    rc->stop(Interface::Press);
    rc->stop(Interface::Release);
    CHECK(stops == 1);
    score::test::settle();
    provider.release(doc->context(), rc);
  });
}

#if defined(SCORE_TEST_MCU)
TEST_CASE("MCU motor defers the latest target until release without echoing moves", "[remotecontrol][midi]")
{
  Protocols::MCUFader fader;
  CHECK(fader.feedback(0.f) == 0);
  CHECK_FALSE(fader.feedback(0.f));
  CHECK(fader.feedback(0.5f) == 8192);
  CHECK(fader.feedback(1.f) == 16383);
  CHECK_FALSE(fader.feedback(2.f));
  CHECK_FALSE(fader.feedback(std::numeric_limits<float>::quiet_NaN()));
  CHECK_FALSE(fader.feedback(std::numeric_limits<float>::infinity()));
  CHECK(fader.moved(16383) == 1.f);
  CHECK_FALSE(fader.touch(true));
  CHECK(fader.moved(0) == 0.f);
  CHECK_FALSE(fader.feedback(.25f));
  CHECK_FALSE(fader.feedback(.75f));
  CHECK(fader.touch(false) == 12287);
  CHECK_FALSE(fader.touch(false));
  CHECK_FALSE(fader.feedback(.75f));
  CHECK_FALSE(fader.touch(true));
  CHECK_FALSE(fader.feedback(fader.moved(1234)));
  CHECK_FALSE(fader.touch(false));
  CHECK_FALSE(fader.feedback(fader.moved(8191)));
  CHECK_FALSE(fader.touch(true));
  fader.moved(14);
  CHECK_FALSE(fader.touch(false)); // don't jump back to a pre-touch target
}

TEST_CASE(
    "MCU input burst, overflow recovery and wake-up ownership", "[remotecontrol][midi]")
{
  Protocols::MCUInput input;
  int wakes{}, received{}, resets{};
  for(int i = 0; i < 8192; ++i)
  {
    libremidi::message msg{0x90, 0x46, 127};
    msg.timestamp = i;
    wakes += input.push(msg);
  }
  CHECK(wakes == 1);
  bool ordered = true;
  auto take
      = [&](const libremidi::message& msg) { ordered &= msg.timestamp == received++; };
  auto reset = [&] { ++resets; };
  int turns{};
  while(input.drain(take, reset))
    REQUIRE(++turns <= 128);
  CHECK(ordered);
  CHECK(received >= Protocols::MCUInput::capacity);
  CHECK(received < 8192);
  CHECK(resets == 1);
  REQUIRE(input.push({0x90, 0x46, 0}));
  bool released{};
  CHECK_FALSE(input.drain([&](auto& msg) { released = msg[2] == 0; }, reset));
  CHECK(released);
}

TEST_CASE(
    "MCU producer races a drain without losing its wake-up", "[remotecontrol][midi]")
{
  Protocols::MCUInput input;
  Protocols::MCUFeedback output;
  std::atomic_bool wake{}, redraw{}, done{};
  constexpr int count = 2000;
  std::thread producer{[&] {
    for(int i = 1; i <= count; ++i)
    {
      libremidi::message msg{0xb0, 0x30, uint8_t(i % 12)};
      msg.timestamp = i;
      if(input.push(msg))
        wake = true;
      if(output.push(std::move(msg)))
        redraw = true;
    }
    done = true;
  }};
  int received{}, last{}, resets{};
  bool ordered = true;
  auto reset = [&] { ++resets; };
  // Use only the wake-ups requested by each mailbox, not a final blind drain.
  while(!done || wake || redraw)
  {
    if(wake.exchange(false)
       && input.drain([&](auto& m) { ordered &= m.timestamp == ++received; }, reset))
      wake = true;
    if(redraw.exchange(false) && output.drain([&](auto& m) {
      ordered &= m.timestamp > last;
      last = m.timestamp;
    }, reset))
      redraw = true;
    std::this_thread::yield();
  }
  producer.join();
  CHECK(ordered);
  CHECK(received == count);
  CHECK(last == count);
  CHECK(resets == 0);
}

TEST_CASE("MCU feedback coalesces display fields, not commands", "[remotecontrol][midi]")
{
  Protocols::MCUFeedback output;
  int wakes{};
  for(int i = 0; i < 99; ++i)
  {
    const auto value = static_cast<unsigned char>(i);
    wakes += output.push({0xb0, 0x30, value});
    wakes += output.push({0xb0, 0x47, value});
    wakes += output.push(
        {0xf0, 0, 0, 0x66, 0x14, 0x12, 56, value, 0, 0, 0, 0, 0, 0, 0xf7});
    wakes += output.push({0xe0, value, 0});
  }
  CHECK(wakes == 1);
  int commands{}, fields{};
  auto send = [&](const libremidi::message& m) {
    if(m[0] == 0xe0)
      CHECK(m[1] == commands++);
    else
    {
      CHECK((m[0] == 0xf0 ? m[7] : m[2]) == 98);
      ++fields;
    }
  };
  CHECK_FALSE(output.drain(send, [] { FAIL("unexpected overflow"); }));
  CHECK(commands == 99);
  CHECK(fields == 3);
}

TEST_CASE("MCU keeps a cell that changes while a refresh is sent", "[remotecontrol][midi]")
{
  Protocols::MCUFeedback output;
  auto cell = [&](int index, char text) {
    libremidi::message msg{0xf0, 0, 0, 0x66, 0x14, 0x12, uint8_t(7 * index)};
    for(int i = 0; i < 7; ++i)
      msg.bytes.push_back(text);
    msg.bytes.push_back(0xf7);
    output.push(std::move(msg));
  };
  auto refresh = [&] {
    for(int i = 0; i < 16; ++i)
      cell(i, 'O');
  };
  std::array<char, 16> screen{};
  bool edited{};
  refresh();
  auto send = [&](const libremidi::message& m) {
    screen[m[6] / 7] = m[7];
    if(!std::exchange(edited, true))
    {
      refresh();
      cell(0, 'N');
      cell(9, 'N');
    }
  };
  auto lost = [] { FAIL("unexpected overflow"); };
  output.drain(send, lost);
  output.drain(send, lost);
  for(int i = 0; i < 16; ++i)
    CHECK(screen[i] == (i == 0 || i == 9 ? 'N' : 'O'));
}

TEST_CASE(
    "MCU output overflow reports loss and resumes in order", "[remotecontrol][midi]")
{
  Protocols::MCUFeedback output;
  for(int i = 0; i < 2048; ++i)
  {
    libremidi::message msg{0xe0, 0, 0};
    msg.timestamp = i;
    output.push(std::move(msg));
  }
  int count{}, lost{};
  auto take = [&](auto& msg) { REQUIRE(msg.timestamp == count++); };
  auto recover = [&] { ++lost; };
  while(output.drain(take, recover))
    REQUIRE(count < 2048);
  CHECK(count >= 128);
  CHECK(count < 2048);
  CHECK(lost == 1);
  REQUIRE(output.push({0xf0, 0, 0, 0x66, 0x14, 0, 0xf7}));
  bool sent{};
  CHECK_FALSE(output.drain([&](auto& m) { sent = m[0] == 0xf0; }, recover));
  CHECK(sent);
  CHECK(lost == 1);
}

#endif

#if defined(SCORE_TEST_MCU) && defined(LIBREMIDI_ALSA)
TEST_CASE("MCU surface feedback and encoder pushes", "[remotecontrol][midi][alsa]")
{
  if(!QFileInfo::exists(QStringLiteral("/dev/snd/seq")))
    SKIP("No ALSA sequencer on this host");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& proc = selectControls(*doc);
    auto& count = score::test::control_named(proc, "Count");
    auto& bang = score::test::control_named(proc, "Fire");
    const auto name = "score-mcu-" + std::to_string(QCoreApplication::applicationPid());
    constexpr auto api = libremidi::API::ALSA_SEQ;
    std::atomic_bool displayed{};
    std::atomic_int restored{};
    std::array<std::atomic_bool, 16> written{};
    std::atomic_bool invalidLcd{}, lastSlot{}, changed{}, sawLcd{};
    std::atomic_bool logicQuery{}, logicReply{}, timecode{};
    std::atomic_int queries{}, motors{};
    std::array<std::atomic_int, 8> rings{};
    for(auto& ring : rings)
      ring = -1;
    libremidi::input_configuration config;
    config.ignore_sysex = false;
    config.on_message = [&](const libremidi::message& msg) {
      if(msg.size() == 3 && msg[0] == 0xb0 && msg[1] >= 0x30 && msg[1] < 0x38)
        rings[msg[1] - 0x30] = msg[2];
      if(msg.size() == 3 && msg[0] == 0xb0 && msg[1] >= 0x40 && msg[1] <= 0x49)
        timecode = true;
      if(msg.size() == 3 && (msg[0] & 0xf0) == 0xe0)
        ++motors;
      const std::string_view bytes{reinterpret_cast<const char*>(msg.bytes.data()), msg.size()};
      if(msg.size() < 7 || msg[0] != 0xf0)
        return;
      if(msg[4] == 0x10 && msg[5] == 0x00)
        logicQuery = true;
      if(msg[4] == 0x10 && msg[5] == 0x02 && msg.size() == 18)
        logicReply = true;
      if(msg[5] == 0x00)
        ++queries;
      if(msg[5] != 0x12)
        return;
      sawLcd = true;
      // A larger text could overtake or be overtaken by the cell of an edit.
      if(msg[4] != 0x14 || msg.size() != 15 || msg[6] % 7 != 0
         || bytes.find('\n') != std::string_view::npos)
        invalidLcd = true;
      ++restored;
      if(msg.size() == 15 && msg[6] < 112)
        written[msg[6] / 7] = bytes.substr(7, 7) != "       ";
      if(msg[6] == 105 && bytes.find("42") != std::string_view::npos)
        lastSlot = true;
      if(msg[6] == 56 && bytes.find("501") != std::string_view::npos)
        changed = true;
      if(bytes.find("Bang") != std::string_view::npos)
        displayed = true;
    };
    libremidi::midi_in screen{config, api};
    libremidi::midi_out knobs{libremidi::output_configuration{}, api};
    if(screen.open_virtual_port(name) != stdx::error{}
       || knobs.open_virtual_port(name) != stdx::error{})
      SKIP("Cannot open virtual ALSA sequencer ports");

    libremidi::observer_configuration options;
    options.track_virtual = true;
    libremidi::observer observer{options, api};
    Protocols::MCUSpecificSettings settings;
    settings.mode = Protocols::MCUSpecificSettings::MCU;
    settings.api = api;
    for(auto& port : observer.get_input_ports())
      if(port.port_name == name)
        settings.input_handle.push_back(port);
    for(auto& port : observer.get_output_ports())
      if(port.port_name == name)
        settings.output_handle.push_back(port);
    REQUIRE(!settings.input_handle.empty());
    REQUIRE(!settings.output_handle.empty());
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    auto& plugin = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    Device::DeviceSettings device{factory->concreteKey(), "MCU", QVariant::fromValue(settings)};
    std::unique_ptr<Device::DeviceInterface> surface{
        factory->makeDevice(device, plugin, doc->context())};
    REQUIRE(surface->reconnect());
    REQUIRE(score::test::wait_until([&] { return displayed.load(); }, 1500));
    REQUIRE(score::test::wait_until([&] { return lastSlot.load(); }, 1500));
    REQUIRE(score::test::wait_until([&] { return rings[7] == 5; }, 1500));
    CHECK(rings[0] == 6); // midpoint
    CHECK(rings[1] == 0); // impulse: off
    CHECK(rings[2] == 1); // first choice (payload 9, not the minimum)
    CHECK(rings[3] == 6); // middle enum entry
    CHECK(rings[4] == 6); // bipolar float
    CHECK(rings[5] == 1); // false
    CHECK(rings[6] == 1); // integer with a nonzero minimum
    // TouchMCU never responds to discovery. Exercise a live edit during probing.
    score::test::run_events_for(400);
    knobs.send_message(0xb0, 0x10, 1);
    REQUIRE(score::test::wait_until([&] { return changed.load(); }, 1500));
    CHECK_FALSE(invalidLcd.load());
    count.setValue(500);
    score::test::run_events_for(1000);
    CHECK(queries.load() <= 4);
    restored = 0;
    displayed = lastSlot = false;
    // A late handshake must not wipe a bank already published by score.
    const unsigned char confirmation[]{0xf0, 0, 0, 0x66, 0x14, 0x03, 0xf7};
    knobs.send_message(confirmation, sizeof(confirmation));
    REQUIRE(score::test::wait_until([&] { return restored == 16; }, 1500));
    CHECK(displayed.load());
    CHECK(lastSlot.load());
    CHECK_FALSE(invalidLcd.load());
    int hits{};
    QObject::connect(&bang, &Process::ControlInlet::valueChanged, &proc,
                     [&](const ossia::value&) { ++hits; });
    for(int i = 1; i <= 2; ++i)
    {
      knobs.send_message(0x90, 0x21, 127);
      knobs.send_message(0x90, 0x21, 0);
      knobs.send_message(0xb0, 0x11, 1);
      knobs.send_message(0x90, 0x20, 127);
      knobs.send_message(0xb0, 0x10, 1);
      REQUIRE(score::test::wait_until(
          [&] { return count.value() == ossia::value{500 + i}; }, 1500));
      CHECK(hits == i);
    }
    // No GUI dispatch until after the burst. Both edges are needed; a latest
    // value handoff would lose almost all of the impulse presses.
    for(int i = 0; i < 128; ++i)
    {
      knobs.send_message(0x90, 0x21, 127);
      knobs.send_message(0x90, 0x21, 0);
    }
    QThread::msleep(1000);
    REQUIRE(score::test::wait_until([&] { return hits == 130; }, 1500));
    CHECK_FALSE(invalidLcd.load());
    // Fader one is reserved for the mixer, not a second way to edit Count.
    knobs.send_message(0x90, 0x68, 127);
    knobs.send_message(0x80, 0x68, 0); // TouchMCU companion Note Off
    knobs.send_message(0xe0, 0x7f, 0x7f);
    knobs.send_message(0x90, 0x68, 0);
    knobs.send_message(0xb0, 0x12, 1);
    REQUIRE(score::test::wait_until([&] { return rings[2] == 6; }, 1500));
    CHECK(count.value() == ossia::value{502});
    CHECK(motors == 0);
    knobs.send_message(0xb0, 0x15, 1);
    REQUIRE(score::test::wait_until([&] { return rings[5] == 11; }, 1500));
    knobs.send_message(0x90, 0x31, 127); // channel right
    knobs.send_message(0x90, 0x31, 0);
    REQUIRE(score::test::wait_until([&] { return rings[7] == 0; }, 1500));
    CHECK(rings[0] == 0); // impulse
    CHECK(rings[1] == 6); // second choice moves to slot two
    CHECK(rings[4] == 11);
    CHECK(rings[6] == 5);
    doc->context().selectionStack.pushNewSelection({});
    REQUIRE(score::test::wait_until([&] { return rings[6] == 0; }, 1500));
    for(const auto& ring : rings)
      CHECK(ring == 0);
    // The slots that a small process leaves empty must not keep the welcome text.
    auto* small = qobject_cast<JS::ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), {}));
    REQUIRE(small);
    (void)small->setProgram(JS::QmlSource{R"_(import Score
Script {
  IntSlider { objectName: "Only"; min: 0; max: 9; init: 5 }
  tick: function(token, state) { }
})_", {}});
    doc->context().selectionStack.pushNewSelection({});
    score::test::settle();
    knobs.send_message(confirmation, sizeof(confirmation));
    REQUIRE(score::test::wait_until(
        [&] { return written[2].load() && written[3].load(); }, 3000));
    doc->context().selectionStack.pushNewSelection({small});
    REQUIRE(score::test::wait_until([&] { return written[8].load(); }, 1500));
    score::test::run_events_for(200);
    for(int i = 0; i < 16; ++i)
      CHECK(written[i] == (i == 0 || i == 8));
    CHECK_FALSE(invalidLcd.load());
    doc->context().selectionStack.pushNewSelection({});
    score::test::settle();
    surface->disconnect();
    surface.reset();

    // A real BCF2000 in Logic Control mode answers 0x10, despite having no LCD.
    // Exercise both the pre-handshake input and the reply/confirmation path.
    // Discovery now uses the live port, not a saved display-name override.
    const auto bcfName = name + " BCF2000 MIDI 1";
    REQUIRE(knobs.set_port_name(bcfName) == stdx::error{});
    settings.input_handle.front().port_name = bcfName;
    settings.input_handle.front().display_name = bcfName;
    device.deviceSpecificSettings = QVariant::fromValue(settings);
    doc->context().selectionStack.pushNewSelection({&proc});
    sawLcd = false;
    timecode = false;
    logicQuery = false;
    queries = 0;
    surface.reset(factory->makeDevice(device, plugin, doc->context()));
    REQUIRE(surface->reconnect());
    knobs.send_message(0xb0, 0x10, 0x41);
    REQUIRE(score::test::wait_until([&] { return count.value() == ossia::value{501}; }, 1500));
    REQUIRE(score::test::wait_until([&] { return logicQuery.load(); }, 1500));
    const unsigned char query[]{
        0xf0, 0, 0, 0x66, 0x10, 0x01, 'B', 'C', 'F', '0', '0', '0', '1', 1, 2, 3, 4, 0xf7};
    knobs.send_message(query, sizeof(query));
    REQUIRE(score::test::wait_until([&] { return logicReply.load(); }, 1500));
    REQUIRE(score::test::wait_until([&] { return rings[0] == 6; }, 1500));
    rings[0] = -1;
    const unsigned char confirmed[]{
        0xf0, 0, 0, 0x66, 0x10, 0x03, 'B', 'C', 'F', '0', '0', '0', '1', 0xf7};
    knobs.send_message(confirmed, sizeof(confirmed));
    REQUIRE(score::test::wait_until([&] { return rings[0] == 6; }, 1500));
    count.setValue(1000);
    REQUIRE(score::test::wait_until([&] { return rings[0] == 11; }, 1500));
    score::test::run_events_for(350);
    CHECK(motors == 0);
    CHECK(queries == 1);
    CHECK_FALSE(sawLcd.load());
    CHECK_FALSE(timecode.load());
    surface->disconnect();
    doc->context().selectionStack.pushNewSelection({});
  });
}

TEST_CASE(
    "MCU chain resolves live ports, banks together and preserves offline strips",
    "[remotecontrol][midi][alsa]")
{
  if(!QFileInfo::exists(QStringLiteral("/dev/snd/seq")))
    SKIP("No ALSA sequencer on this host");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto* proc = qobject_cast<JS::ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), {}));
    REQUIRE(proc);
    QString source = "import Score\nScript {\n";
    for(int i = 1; i <= 17; ++i)
      source += QStringLiteral(
                    "IntSlider { objectName: \"C%1\"; min: 0; max: 10; init: 0 }\n")
                    .arg(i);
    source += "tick: function(token, state) { }\n}";
    (void)proc->setProgram(JS::QmlSource{source, {}});
    doc->context().selectionStack.pushNewSelection({proc});
    score::test::settle();
    auto& first = score::test::control_named(*proc, "C1");
    auto& ninth = score::test::control_named(*proc, "C9");
    auto& last = score::test::control_named(*proc, "C17");
    constexpr auto api = libremidi::API::ALSA_SEQ;
    const auto prefix
        = "score-chain-" + std::to_string(QCoreApplication::applicationPid());
    std::array<std::atomic_int, 3> rings{};
    std::array<std::unique_ptr<libremidi::midi_in>, 3> screens;
    std::array<std::unique_ptr<libremidi::midi_out>, 3> encoders;
    for(int i = 0; i < 3; ++i)
    {
      const auto name = prefix + std::to_string(i);
      libremidi::input_configuration conf;
      conf.on_message = [&, i](const libremidi::message& msg) {
        if(msg.size() == 3 && msg[0] == 0xb0 && msg[1] == 0x30)
          rings[i] = msg[2];
      };
      screens[i] = std::make_unique<libremidi::midi_in>(conf, api);
      encoders[i] = std::make_unique<libremidi::midi_out>(
          libremidi::output_configuration{}, api);
      REQUIRE(screens[i]->open_virtual_port(name) == stdx::error{});
      REQUIRE(encoders[i]->open_virtual_port(name) == stdx::error{});
    }
    libremidi::observer_configuration conf;
    conf.track_virtual = true;
    libremidi::observer observer{conf, api};
    using Settings = Protocols::MCUSpecificSettings;
    auto settings = [&](std::initializer_list<int> order) {
      Settings s;
      s.mode = Settings::MCU;
      s.api = api;
      for(int i : order)
      {
        const auto name = prefix + std::to_string(i);
        for(auto& p : observer.get_input_ports())
          if(p.port_name == name)
            s.input_handle.push_back(p);
        for(auto& p : observer.get_output_ports())
          if(p.port_name == name)
            s.output_handle.push_back(p);
      }
      REQUIRE(s.input_handle.size() == order.size());
      REQUIRE(s.output_handle.size() == order.size());
      return s;
    };
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    auto& plugin = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto make = [&](const Settings& s, const QString& name) {
      Device::DeviceSettings device{
          factory->concreteKey(), name, QVariant::fromValue(s)};
      return std::unique_ptr<Device::DeviceInterface>{
          factory->makeDevice(device, plugin, doc->context())};
    };
    auto desk = settings({0, 1});
    // The addresses have been recycled: the names must win over the old IDs.
    std::swap(desk.input_handle[0].port, desk.input_handle[1].port);
    std::swap(desk.output_handle[0].port, desk.output_handle[1].port);
    auto chain = make(desk, "Desk");
    auto single = make(settings({2}), "Single");
    REQUIRE(chain->reconnect());
    REQUIRE(single->reconnect());
    encoders[0]->send_message(0xb0, 0x10, 1);
    encoders[1]->send_message(0xb0, 0x10, 1);
    encoders[1]->send_message(0xb0, 0x10, 1);
    REQUIRE(score::test::wait_until([&] {
      return rings[0] == 2 && rings[1] == 3 && rings[2] == 2;
    }, 1500));
    CHECK(first.value() == ossia::value{1});
    CHECK(ninth.value() == ossia::value{2});
    encoders[1]->send_message(0x90, 0x2f, 127);
    encoders[1]->send_message(0x90, 0x2f, 0);
    REQUIRE(
        score::test::wait_until([&] { return rings[0] == 1 && rings[1] == 0; }, 1500));
    encoders[0]->send_message(0xb0, 0x10, 1);
    encoders[2]->send_message(0xb0, 0x10, 1);
    REQUIRE(score::test::wait_until([&] {
      return last.value() == ossia::value{1} && first.value() == ossia::value{2};
    }, 1500));
    chain->disconnect();
    chain = make(settings({1, 0}), "Desk");
    REQUIRE(chain->reconnect());
    encoders[0]->send_message(0xb0, 0x10, 1);
    REQUIRE(
        score::test::wait_until([&] { return ninth.value() == ossia::value{3}; }, 1500));
    // Disconnect a real port pair, then reconnect the same saved chain.
    chain->disconnect();
    encoders[1].reset();
    screens[1].reset();
    REQUIRE(chain->reconnect());
    encoders[0]->send_message(0xb0, 0x10, 1);
    REQUIRE(
        score::test::wait_until([&] { return ninth.value() == ossia::value{4}; }, 1500));
    CHECK(first.value() == ossia::value{2});
    // Retire the input with queued events. Old wake-ups must not edit the new bank.
    for(int cycle = 0; cycle < 3; ++cycle)
    {
      for(int i = 0; i < 32; ++i)
        encoders[0]->send_message(0xb0, 0x10, 1);
      chain->disconnect();
      REQUIRE(chain->reconnect());
      score::test::settle();
      CHECK(ninth.value() == ossia::value{4});
    }
    chain->disconnect();
    encoders[0].reset();
    screens[0].reset();
    CHECK_FALSE(chain->reconnect());
    single->disconnect();

    // The first saved device has gone away. The sole name match belongs
    // to the second device, which has not been instantiated yet.
    const auto owner = settings({2});
    auto missing = owner;
    missing.input_handle[0].port += 1;
    missing.output_handle[0].port += 1;
    // The saved address is stale. Once opened, the *live* endpoint is owned
    // until disconnect, but the document must retain the saved address.
    auto renumbered = make(missing, "Renumbered");
    REQUIRE(renumbered->reconnect());
    auto* active = renumbered.get();
    plugin.list().addDevice(renumbered.release());
    auto contender = make(owner, "Contender");
    CHECK_FALSE(contender->reconnect());
    std::unique_ptr<Device::ProtocolSettingsWidget> conflict{
        factory->makeSettingsWidget()};
    conflict->setDocumentContext(doc->context(), {});
    conflict->setSettings(contender->settings());
    CHECK(conflict->validationError().contains("another controller"));
    conflict.reset();
    CHECK(
        active->settings().deviceSpecificSettings.value<Settings>().input_handle[0].port
        == missing.input_handle[0].port);
    active->disconnect();
    CHECK(contender->reconnect());
    contender->disconnect();
    plugin.list().removeDevice("Renumbered");

    Device::Node devices;
    devices.emplace_back(
        Device::DeviceSettings{
            factory->concreteKey(), "Absent", QVariant::fromValue(missing)},
        &devices);
    devices.emplace_back(
        Device::DeviceSettings{
            factory->concreteKey(), "Present", QVariant::fromValue(owner)},
        &devices);
    plugin.explorer().loadDevices(devices);
    auto* absent = plugin.list().findDevice("Absent");
    auto* present = plugin.list().findDevice("Present");
    REQUIRE(absent);
    REQUIRE(present);
    CHECK_FALSE(absent->connected());
    CHECK(present->connected());
    CHECK_FALSE(absent->reconnect());
    std::unique_ptr<Device::ProtocolSettingsWidget> editor{
        factory->makeSettingsWidget()};
    editor->setDocumentContext(doc->context(), "Absent");
    editor->setSettings(absent->settings());
    auto* input = editor->findChild<QComboBox*>("midiInput");
    REQUIRE(input);
    CHECK(input->currentText().contains("offline"));
    present->disconnect();

    // Device maps use the runtime's permissive lookup instead. Show the live
    // match, but do not replace the saved address until the user chooses it.
    missing.mode = Settings::MidiDeviceMap;
    missing.maps.push_back({"generic:channel", 7});
    editor->setSettings({factory->concreteKey(), "Map", QVariant::fromValue(missing)});
    REQUIRE(score::test::wait_until([&] {
      return input->currentText().contains("automatic match");
    }, 1500));
    const auto read
        = [&] { return editor->getSettings().deviceSpecificSettings.value<Settings>(); };
    REQUIRE(read().input_handle.size() == 1);
    CHECK(read().input_handle.front().port == missing.input_handle.front().port);
    int match = -1;
    for(int i = 1; i < input->count() - 1; ++i)
      if(input->itemText(i).contains(QString::fromStdString(prefix + "2")))
        match = i;
    REQUIRE(match > 0);
    input->setCurrentIndex(match);
    CHECK(read().input_handle.front().port == owner.input_handle.front().port);
    doc->context().selectionStack.pushNewSelection({});
  });
}

TEST_CASE("MCU undo can remove its own device", "[remotecontrol][midi][alsa]")
{
  if(!QFileInfo::exists(QStringLiteral("/dev/snd/seq")))
    SKIP("No ALSA sequencer on this host");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& proc = selectControls(*doc);
    auto& bang = score::test::control_named(proc, "Fire");
    const auto name
        = "score-mcu-undo-" + std::to_string(QCoreApplication::applicationPid());
    constexpr auto api = libremidi::API::ALSA_SEQ;
    libremidi::midi_in screen{{.on_message = [](const libremidi::message&) {}}, api};
    libremidi::midi_out buttons{libremidi::output_configuration{}, api};
    if(screen.open_virtual_port(name) != stdx::error{}
       || buttons.open_virtual_port(name) != stdx::error{})
      SKIP("Cannot open virtual ALSA sequencer ports");
    libremidi::observer_configuration options;
    options.track_virtual = true;
    libremidi::observer observer{options, api};
    Protocols::MCUSpecificSettings settings;
    settings.mode = Protocols::MCUSpecificSettings::MCU;
    settings.api = api;
    for(auto& port : observer.get_input_ports())
      if(port.port_name == name)
        settings.input_handle.push_back(port);
    for(auto& port : observer.get_output_ports())
      if(port.port_name == name)
        settings.output_handle.push_back(port);
    REQUIRE(settings.input_handle.size() == 1);
    REQUIRE(settings.output_handle.size() == 1);

    auto& plugin = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto& stack = doc->commandStack();
    const int before = stack.currentIndex();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{
        plugin, Device::DeviceSettings{
                    Protocols::MCUProtocolFactory::static_concreteKey(), "Surface",
                    QVariant::fromValue(settings)}});
    QPointer<Device::DeviceInterface> device = plugin.list().findDevice("Surface");
    REQUIRE(device);
    REQUIRE(device->connected());
    REQUIRE(stack.currentIndex() == before + 1);

    int hits{}, handled{-1};
    QObject::connect(
        &bang, &Process::ControlInlet::valueChanged, &proc,
        [&](const ossia::value&) { ++hits; });
    QObject::connect(device, &QObject::destroyed, &proc, [&] { handled = hits; });
    // One batch: the surface still has to handle the push that follows the undo.
    buttons.send_message(0x90, 0x51, 127);
    buttons.send_message(0x90, 0x51, 0);
    buttons.send_message(0x90, 0x21, 127);
    buttons.send_message(0x90, 0x21, 0);
    QThread::msleep(300);
    REQUIRE(score::test::wait_until([&] { return !device; }, 1500));
    CHECK(handled == 1);
    CHECK(stack.currentIndex() == before);
    CHECK_FALSE(plugin.list().findDevice("Surface"));
    score::test::settle();
    stack.redo();
    device = plugin.list().findDevice("Surface");
    REQUIRE(device);
    CHECK(device->connected());
    buttons.send_message(0x90, 0x21, 127);
    REQUIRE(score::test::wait_until([&] { return hits == 2; }, 1500));
    doc->context().selectionStack.pushNewSelection({});
  });
}

TEST_CASE("RawMIDI subdevices have distinct addresses in the controller picker", "[remotecontrol][midi][alsa]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& model = ctx.settings<Protocols::Settings::Model>();
    const auto previous = model.getMidiAPI();
    const auto restore = qScopeGuard([&] { model.setMidiAPI(previous); });
    model.setMidiAPI(QStringLiteral("ALSA (raw)"));
    if(model.getMidiApiAsEnum() != libremidi::API::ALSA_RAW)
      SKIP("No ALSA RawMIDI backend");
    libremidi::observer observer{{}, libremidi::API::ALSA_RAW};
    const auto inputs = observer.get_input_ports();
    const auto outputs = observer.get_output_ports();
    if(inputs.empty() && outputs.empty())
      SKIP("No RawMIDI ports");
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{factory->makeSettingsWidget()};
    REQUIRE(widget);
    Protocols::MCUSpecificSettings settings;
    settings.api = libremidi::API::ALSA_RAW;
    settings.mode = Protocols::MCUSpecificSettings::MCU;
    auto check = [&](const auto& ports, auto member) {
      for(const auto& port : ports)
      {
        settings.*member = {port};
        widget->setSettings({factory->concreteKey(), "Raw", QVariant::fromValue(settings)});
        const auto roundtrip = widget->getSettings().deviceSpecificSettings
                                   .value<Protocols::MCUSpecificSettings>();
        const auto& selected = roundtrip.*member;
        REQUIRE(selected.size() == 1);
        CHECK(selected.front().port == port.port);
        bool labelled = false;
        for(auto* combo : widget->findChildren<QComboBox*>())
          if(combo->currentText().contains(QStringLiteral("hw:")))
            labelled = true;
        CHECK(labelled);
      }
      (settings.*member).clear();
    };
    check(inputs, &Protocols::MCUSpecificSettings::input_handle);
    check(outputs, &Protocols::MCUSpecificSettings::output_handle);

    if(inputs.empty() || outputs.empty())
      return;
    auto* backend = widget->findChild<QComboBox*>("mcuBackend");
    auto* input = widget->findChild<QComboBox*>("midiInput");
    auto* output = widget->findChild<QComboBox*>("midiOutput");
    auto* chain = widget->findChild<QTreeWidget*>("mcuChain");
    REQUIRE(backend);
    REQUIRE(input);
    REQUIRE(output);
    REQUIRE(chain);
    const int seq = backend->findData(int(libremidi::API::ALSA_SEQ));
    if(seq < 0 || !QFileInfo::exists(QStringLiteral("/dev/snd/seq")))
      return;
    settings.input_handle = {inputs.front()};
    settings.output_handle = {outputs.front()};
    settings.mode = Protocols::MCUSpecificSettings::MidiDeviceMap;
    widget->setSettings({factory->concreteKey(), "Desk", QVariant::fromValue(settings)});
    auto* kind = widget->findChild<QComboBox*>("controllerKind");
    REQUIRE(kind);
    kind->setCurrentIndex(kind->findData(int(Protocols::MCUSpecificSettings::MCU)));
    for(auto* button : widget->findChildren<QPushButton*>())
      if(button->text() == QStringLiteral("Add surface"))
        button->click();
    REQUIRE(chain->topLevelItemCount() == 2);
    backend->setCurrentIndex(seq);
    REQUIRE(score::test::wait_until([&] {
      return input->count() > 1 && output->count() > 1;
    }, 1500));
    input->setCurrentIndex(1);
    output->setCurrentIndex(1);
    chain->setCurrentItem(chain->topLevelItem(0));
    auto saved = widget->getSettings()
                     .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(saved.validChain());
    REQUIRE(saved.input_handle.size() == 2);
    CHECK(saved.surfaceApi(0) == libremidi::API::ALSA_RAW);
    CHECK(saved.surfaceApi(1) == libremidi::API::ALSA_SEQ);
    CHECK(saved.input_handle[0].port == inputs.front().port);
    CHECK(saved.output_handle[0].port == outputs.front().port);
    kind->setCurrentIndex(
        kind->findData(int(Protocols::MCUSpecificSettings::MidiDeviceMap)));
    saved = widget->getSettings()
                .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(saved.input_handle.size() == 1);
    REQUIRE(saved.output_handle.size() == 1);
    CHECK(saved.input_handle[0].port == inputs.front().port);
    CHECK(saved.output_handle[0].port == outputs.front().port);
  });
}
#endif
