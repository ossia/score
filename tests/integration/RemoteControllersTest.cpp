#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <JS/JSProcessModel.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <RemoteControl/RemoteControlProvider.hpp>
#include <Transport/TransportInterface.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>

#if defined(SCORE_TEST_MCU)
#include <Protocols/MCU/MCUFader.hpp>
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
#include <QScopeGuard>
#include <QThread>
#include <array>
#include <libremidi/libremidi.hpp>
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

TEST_CASE("Controller banks span surfaces and discard stale feedback", "[remotecontrol]")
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
    // The middle surface has no mapped controls. Handle numbers are local.
    auto left = provider.make(context);
    auto empty = provider.make(context);
    auto right = provider.make(context);
    REQUIRE(left);
    REQUIRE(empty);
    REQUIRE(right);
    empty->registerControllerGroup(Interface::Button_Function, 8);
    const auto knobs = Interface::ControllerHint(Interface::Knob | Interface::MapControls);
    auto a = left->registerControllerGroup(knobs, 2);
    REQUIRE(a.size() == 2);
    std::vector<ossia::value> feedback;
    QObject observer;
    QObject::connect(right.get(), &Interface::controlValueChanged, &observer,
                     [&](Handle, const ossia::value& v) { feedback.push_back(v); });
    auto b = right->registerControllerGroup(knobs, 1);
    REQUIRE(b.size() == 1);
    REQUIRE(!feedback.empty());
    CHECK(feedback.back() == ossia::value{9});
    feedback.clear();
    for(double invalid : {std::numeric_limits<double>::quiet_NaN(),
                          std::numeric_limits<double>::infinity(),
                          -std::numeric_limits<double>::infinity()})
    {
      left->offsetControl(a[0], invalid);
      CHECK(count.value() == ossia::value{500});
    }
    left->offsetControl(a[0], 1);
    CHECK(count.value() == ossia::value{501});
    left->setControl(a[0], ossia::impulse{});
    CHECK(count.value() == ossia::value{501});
    right->offsetControl(b[0], 1);
    CHECK(wave.value() == ossia::value{1});
    score::test::settle();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback.front() == ossia::value{1});

    int hits{};
    QObject::connect(&bang, &Process::ControlInlet::valueChanged, &observer,
                     [&](const ossia::value&) { ++hits; });
    left->offsetControl(a[1], 1);
    left->setControl(a[1], true);
    left->setControl(a[1], false);
    left->setControl(a[1], ossia::impulse{});
    CHECK(hits == 2);
    CHECK(bang.value().get_type() == ossia::val_type::IMPULSE);

    left->nextBank(Interface::Press);
    left->offsetControl(a[0], -1);
    CHECK(mode.value() == ossia::value{std::string{"A"}});
    left->offsetControl(a[1], 1);
    CHECK(level.value() == ossia::value{.2f});
    right->offsetControl(b[0], 1);
    CHECK(enabled.value() == ossia::value{true});
    right->nextBank(Interface::Press);
    left->offsetControl(a[0], 1);
    CHECK(voices.value() == ossia::value{2});
    right->offsetControl(b[0], -1);
    CHECK(enabled.value() == ossia::value{true});
    count.setValue(3);
    feedback.clear();
    score::test::settle();
    CHECK(feedback.empty());

    right->prevChannel(Interface::Press);
    left->offsetControl(a[1], -1);
    left->offsetControl(a[1], -1);
    CHECK(voices.value() == ossia::value{1});
    right->prevBank(Interface::Press);
    left->offsetControl(a[0], 1);
    CHECK(mode.value() == ossia::value{std::string{"B"}});
    left->prevBank(Interface::Press);
    provider.release(context, left);
    right->offsetControl(b[0], -1);
    CHECK(count.value() == ossia::value{2});
    context.selectionStack.pushNewSelection({});
    right->offsetControl(b[0], 1);
    CHECK(count.value() == ossia::value{2});
    provider.release(context, right);
    provider.release(context, empty);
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
    std::atomic_bool restored{}, invalidLcd{}, lastSlot{}, changed{}, sawLcd{};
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
      if(msg[4] != 0x14 || bytes.find('\n') != std::string_view::npos)
        invalidLcd = true;
      if(msg[6] == 105 && bytes.find("42") != std::string_view::npos)
        lastSlot = true;
      if(msg[6] == 56 && bytes.find("501") != std::string_view::npos)
        changed = true;
      if(bytes.find("Bang") != std::string_view::npos)
        displayed = true;
      if(bytes.size() >= 112 && bytes.find("Fire") != std::string_view::npos
         && bytes.find("Bang") != std::string_view::npos)
        restored = true;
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
    restored = false;
    // A late handshake must not wipe a bank already published by score.
    const unsigned char confirmation[]{0xf0, 0, 0, 0x66, 0x14, 0x03, 0xf7};
    knobs.send_message(confirmation, sizeof(confirmation));
    REQUIRE(score::test::wait_until([&] { return restored.load(); }, 1500));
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
    surface->disconnect();
    surface.reset();

    // A real BCF2000 in Logic Control mode answers 0x10, despite having no LCD.
    // Exercise both the pre-handshake input and the reply/confirmation path.
    settings.input_handle.front().display_name = "BCF2000 MIDI 1";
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
  });
}
#endif
