#include <JS/JSProcessModel.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <RemoteControl/RemoteControlProvider.hpp>

#include <score/selection/SelectionStack.hpp>

#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <catch2/catch_test_macros.hpp>

#if defined(SCORE_TEST_MCU) && defined(LIBREMIDI_ALSA)
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Protocols/MCU/MCUProtocolFactory.hpp>
#include <Protocols/MCU/MCUSpecificSettings.hpp>
#include <QFileInfo>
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

#if defined(SCORE_TEST_MCU) && defined(LIBREMIDI_ALSA)
TEST_CASE("MCU encoder pushes trigger only mapped impulses", "[remotecontrol][midi][alsa]")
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
    std::atomic_bool restored{};
    libremidi::input_configuration config;
    config.ignore_sysex = false;
    config.on_message = [&](const libremidi::message& msg) {
      const std::string_view bytes{reinterpret_cast<const char*>(msg.bytes.data()), msg.size()};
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
    surface->disconnect();
    doc->context().selectionStack.pushNewSelection({});
  });
}
#endif
