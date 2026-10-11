// App test: with WASAPI on "Default device", the audio device of a document
// and its "Add address" dialog have the channels of the system's default
// output, not the count saved in the settings.
//
// The settings are those left by "No device" for the output (0 channels
// saved) then "Default device": the engine opens the default output with its
// own channels, which the dialog did not offer (it read the 0 saved).
//
// Hardware: needs an active WASAPI playback endpoint, skipped without one.
// Shared mode, and the engine runs its pause tick: the device plays silence.

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/RoutingMatrix.hpp>
#include <Audio/Settings/Model.hpp>
#include <Audio/WASAPIMiniAudioInterface.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <QApplication>
#include <QComboBox>
#include <QTableView>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <algorithm>
#include <memory>
#endif

TEST_CASE(
    "A document's audio device has the channels of the default WASAPI output",
    "[wasapi][hardware][app][audio][device][dialog]")
{
#if !defined(_WIN32) || !OSSIA_ENABLE_MINIAUDIO
  SKIP("WASAPI (miniaudio) is Windows only");
#else
  // The engine is score's own, started for the document as in a session:
  // WASAPI instead of the dummy backend of the tests, unless only the dummy
  // one is asked for.
  if(qEnvironmentVariableIntValue("SCORE_ONLY_DUMMY_AUDIO") > 0)
    SKIP("SCORE_ONLY_DUMMY_AUDIO: no audio hardware");
  qputenv("SCORE_AUDIO_BACKEND", "wasapi_miniaudio");

  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Audio::WASAPIMiniAudioFactory wasapi;
    const int system_outputs = wasapi.systemDefaultChannels(ma_device_type_playback);
    if(system_outputs <= 0)
      SKIP("no default WASAPI playback endpoint");

    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setCardIn("No device");
    set.setDefaultIn(0);
    set.setCardOut("Default");
    set.setDefaultOut(0);
    set.setBufferSize(512);

    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(audio.audio);
    CHECK(audio.audio->effective_outputs == system_outputs);
    CHECK(audio.channels() == std::pair{0, system_outputs});

    // The tree of the audio device: /out/1 ... /out/N
    auto* dev = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto& root = dev->getDevice()->get_root_node();
    CHECK(ossia::net::find_node(root, "/out/" + std::to_string(system_outputs)));
    CHECK(!ossia::net::find_node(root, "/out/" + std::to_string(system_outputs + 1)));

    // ... which the dialog maps
    auto* proto = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Dataflow::AudioProtocolFactory::static_concreteKey());
    REQUIRE(proto);
    std::unique_ptr<Device::AddressDialog> dialog{
        proto->makeAddAddressDialog(*dev, doc->context(), nullptr)};
    REQUIRE(dialog);
    auto* matrix = static_cast<Audio::RoutingMatrix*>(dialog->findChild<QTableView*>());
    auto* type = dialog->findChild<QComboBox*>();
    REQUIRE(matrix);
    REQUIRE(type);
    CHECK(matrix->cardChannels() == 0); // In: "No device"
    type->setCurrentIndex(1);            // Out
    CHECK(matrix->cardChannels() == system_outputs);

    // The count saved for the other backends is left alone
    CHECK(set.getDefaultOut() == 0);
    dialog.reset();
  });
#endif
}
