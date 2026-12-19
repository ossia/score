// The WASAPI (miniaudio) backend, score's default audio driver on Windows, on
// the machine's default devices: "Default" in the settings, which make_engine
// turns into a NULL miniaudio device id.
//
// A machine without any active capture endpoint (no microphone, or all of them
// disabled) must still play. score asked for two inputs on the absent default
// capture device all the same; miniaudio then opened a duplex device, which
// never opens, and score had no audio at all. That happened at startup, and
// again when "Default device" was selected in the settings.
//
// The capture side is made absent, or present, by the factory below: these
// tests do not depend on the machine having a microphone or not. The playback
// side is the machine's own.
//
// Hardware: needs an active WASAPI playback endpoint, skipped without one.
// Shared mode, and the tick writes nothing: the device plays silence.

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/View.hpp>
#include <Audio/WASAPIMiniAudioInterface.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/SettingsCommandDispatcher.hpp>

#include <ossia/audio/audio_engine.hpp>

#include <QComboBox>
#include <QThread>
#include <QWidget>

#include <score_test/App.hpp>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#endif

#if defined(_WIN32) && OSSIA_ENABLE_MINIAUDIO
namespace
{
//! WASAPI, with a default capture device that has the channels the test says.
struct Wasapi : Audio::WASAPIMiniAudioFactory
{
  std::optional<int> capture;
  int systemDefaultChannels(ma_device_type tp) override
  {
    if(tp == ma_device_type_capture && capture)
      return *capture;
    return WASAPIMiniAudioFactory::systemDefaultChannels(tp);
  }

  bool hasDevice(ma_device_type type) const
  {
    return std::any_of(devices.begin(), devices.end(), [&](auto& d) {
      return (d.type & type) && d.info.nativeDataFormatCount > 0
             && d.info.nativeDataFormats[0].channels > 0;
    });
  }
};

//! Opens the engine, checks that the device calls back, and closes it.
std::shared_ptr<ossia::audio_engine>
startEngine(Wasapi& wasapi, const Audio::Settings::Model& set,
            const score::GUIApplicationContext& ctx)
{
  std::shared_ptr<ossia::audio_engine> engine;
  std::string error;
  try
  {
    engine = wasapi.make_engine(set, ctx);
  }
  catch(const std::exception& e)
  {
    error = e.what();
  }
  INFO(error);
  REQUIRE(engine);
  REQUIRE(engine->running());
  return engine;
}

void checkPlays(ossia::audio_engine& engine)
{
  CHECK(engine.effective_outputs > 0);

  // The device really calls back: frames go through the engine's tick.
  std::atomic<int64_t> frames{0};
  REQUIRE(engine.set_tick([&frames](const ossia::audio_tick_state& st) {
    frames.fetch_add(int64_t(st.frames), std::memory_order_relaxed);
  }));
  QThread::msleep(500);
  CHECK(frames.load() > engine.effective_sample_rate / 4);
  engine.set_tick({});
}

void stopEngine(std::shared_ptr<ossia::audio_engine>& engine)
{
  engine->stop();
  engine.reset();
}

void resetSettings(Audio::Settings::Model& set)
{
  set.setCardIn("");
  set.setCardOut("");
  set.setDefaultIn(2);
  set.setDefaultOut(2);
}
}
#endif

TEST_CASE(
    "WASAPI plays on the default output when there is no capture device",
    "[wasapi][hardware][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    wasapi.capture = 0;
    if(!wasapi.hasDevice(ma_device_type_playback))
      SKIP("no active WASAPI playback endpoint");

    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("Default");
    set.setCardOut("Default");
    set.setBufferSize(512);
    // The count saved for the other backends, e.g. the dummy one
    set.setDefaultIn(2);
    wasapi.initialize(set, ctx);

    // What WASAPI found is not saved over it
    CHECK(set.getDefaultIn() == 2);
    // No default input to follow: no inputs, rather than a duplex device that
    // cannot open.
    CHECK(wasapi.engineChannels(set).first == 0);
    CHECK(wasapi.engineChannels(set).second > 0);

    auto engine = startEngine(wasapi, set, ctx);
    CHECK(engine->effective_inputs == 0);
    checkPlays(*engine);
    stopEngine(engine);
    resetSettings(set);
  });
#endif
}

TEST_CASE(
    "Selecting the default capture device in the settings keeps the output "
    "playing when there is none",
    "[wasapi][hardware][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    wasapi.capture = 0;
    if(!wasapi.hasDevice(ma_device_type_playback))
      SKIP("no active WASAPI playback endpoint");

    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("No device");
    set.setCardOut("Default");
    set.setBufferSize(512);
    wasapi.initialize(set, ctx);
    const int saved_in = set.getDefaultIn();

    // As the settings panel does: select "Default device" for the capture,
    // then accept
    score::SettingsCommandDispatcher disp;
    Audio::Settings::View view;
    std::unique_ptr<QWidget> panel{wasapi.make_settings(set, view, disp, nullptr)};
    REQUIRE(panel);
    auto combos = panel->findChildren<QComboBox*>(Qt::FindDirectChildrenOnly);
    REQUIRE(combos.size() >= 2);
    // Capture is the first row
    QComboBox* capture = combos[0];
    const int default_item
        = capture->findData(Audio::GenericMiniAudioFactory::DefaultDeviceItemData);
    REQUIRE(default_item >= 0);
    capture->setCurrentIndex(default_item);
    disp.commit();

    CHECK(set.getCardIn() == "Default");
    CHECK(set.getDefaultIn() == saved_in);

    // Accepting restarts the engine: make_engine, not initialize
    auto engine = startEngine(wasapi, set, ctx);
    CHECK(engine->effective_inputs == 0);
    checkPlays(*engine);
    stopEngine(engine);
    panel.reset();
    resetSettings(set);
  });
#endif
}

TEST_CASE(
    "The default capture device is looked for again at each engine start",
    "[wasapi][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("Default");
    set.setCardOut("Default");

    wasapi.capture = 0;
    wasapi.initialize(set, ctx);
    CHECK(wasapi.engineChannels(set).first == 0);

    // A microphone is plugged in and becomes the default one: the next start
    // (Restart Audio, a settings change) opens it, without the settings being
    // initialized again
    wasapi.capture = 1;
    CHECK(wasapi.engineChannels(set).first == 1);

    // ... and unplugged
    wasapi.capture = 0;
    CHECK(wasapi.engineChannels(set).first == 0);

    // A capture device chosen by the user, or none, are not the default one
    set.setCardIn("No device");
    set.setDefaultIn(0);
    wasapi.capture = 2;
    CHECK(wasapi.engineChannels(set).first == 0);

    resetSettings(set);
  });
#endif
}

TEST_CASE(
    "A machine's own default microphone is opened with the output",
    "[wasapi][hardware][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    if(!wasapi.hasDevice(ma_device_type_playback))
      SKIP("no active WASAPI playback endpoint");
    if(wasapi.systemDefaultChannels(ma_device_type_capture) == 0)
      SKIP("no default WASAPI capture endpoint");

    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("Default");
    set.setCardOut("Default");
    set.setBufferSize(512);
    wasapi.initialize(set, ctx);
    CHECK(wasapi.engineChannels(set).first > 0);

    auto engine = startEngine(wasapi, set, ctx);
    CHECK(engine->effective_inputs > 0);
    checkPlays(*engine);
    stopEngine(engine);
    resetSettings(set);
  });
#endif
}
