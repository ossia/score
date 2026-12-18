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
#include <ossia/audio/dummy_protocol.hpp>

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

  // The device really calls back: frames go through the engine's tick. The
  // tick owns its counter: a callback may still run it after set_tick({})
  // returned, until the engine is stopped.
  auto frames = std::make_shared<std::atomic<int64_t>>(0);
  REQUIRE(engine.set_tick([frames](const ossia::audio_tick_state& st) {
    frames->fetch_add(int64_t(st.frames), std::memory_order_relaxed);
  }));
  QThread::msleep(500);
  CHECK(frames->load() > engine.effective_sample_rate / 4);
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

TEST_CASE(
    "Without a default capture device and with no playback device, no device is "
    "opened",
    "[wasapi][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    wasapi.capture = 0;
    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("Default");
    set.setCardOut("No device");
    set.setDefaultOut(0);
    set.setBufferSize(512);
    wasapi.initialize(set, ctx);
    CHECK(wasapi.engineChannels(set) == std::pair{0, 0});

    // Not the default playback device, which miniaudio opens when asked for
    // neither direction: the execution runs on no device
    auto engine = startEngine(wasapi, set, ctx);
    CHECK(dynamic_cast<ossia::dummy_engine*>(engine.get()));
    CHECK(engine->effective_inputs == 0);
    CHECK(engine->effective_outputs == 0);
    stopEngine(engine);
    resetSettings(set);
  });
#endif
}

TEST_CASE(
    "Choosing a device then the one of the settings again in the settings panel "
    "keeps the settings",
    "[wasapi][app]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Wasapi wasapi;
    auto& set = ctx.settings<Audio::Settings::Model>();

    // Each row: the setting, then a device chosen in between: "No device",
    // "Default device", or a device of the system if there is one
    auto roundTrip = [&](int row, const QString& start, int saved, int middle_data) {
      set.setCardIn(row == 0 ? start : QStringLiteral("No device"));
      set.setCardOut(row == 1 ? start : QStringLiteral("No device"));
      set.setDefaultIn(row == 0 ? saved : 0);
      set.setDefaultOut(row == 1 ? saved : 0);

      score::SettingsCommandDispatcher disp;
      Audio::Settings::View view;
      std::unique_ptr<QWidget> panel{wasapi.make_settings(set, view, disp, nullptr)};
      REQUIRE(panel);
      auto combos = panel->findChildren<QComboBox*>(Qt::FindDirectChildrenOnly);
      REQUIRE(combos.size() >= 2);
      QComboBox* combo = combos[row];
      const int shown = combo->currentIndex();
      const int middle = combo->findData(middle_data);
      REQUIRE(middle >= 0);
      REQUIRE(middle != shown);
      combo->setCurrentIndex(middle);
      combo->setCurrentIndex(shown);
      disp.commit();

      CHECK(set.getCardIn() == (row == 0 ? start : QStringLiteral("No device")));
      CHECK(set.getCardOut() == (row == 1 ? start : QStringLiteral("No device")));
      CHECK((row == 0 ? set.getDefaultIn() : set.getDefaultOut()) == saved);
    };

    const int none = 0;
    const int default_device = Audio::GenericMiniAudioFactory::DefaultDeviceItemData;
    for(int row : {0, 1})
    {
      INFO((row == 0 ? "capture" : "playback"));
      roundTrip(row, "Default", 2, none);
      roundTrip(row, "No device", 0, default_device);

      // A device of the system, chosen by the user
      wasapi.rescan();
      const auto type = row == 0 ? ma_device_type_capture : ma_device_type_playback;
      for(std::size_t i = 1; i < wasapi.devices.size(); i++)
      {
        auto& d = wasapi.devices[i];
        if(d.type == type && d.info.nativeDataFormatCount > 0
           && d.info.nativeDataFormats[0].channels > 0)
        {
          const auto name = wasapi.deviceIdToString(d.id);
          const int channels = d.info.nativeDataFormats[0].channels;
          roundTrip(row, name, channels, default_device);
          roundTrip(row, "Default", 2, int(i));
          break;
        }
      }
    }
    resetSettings(set);
  });
#endif
}
