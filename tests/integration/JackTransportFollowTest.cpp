// With the JACK driver and the JACK transport in client mode, the root interval
// follows the transport another JACK client moves: where it is, to the sample,
// and where it jumps to.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/Widgets/DeviceEditDialog.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/Settings/Model.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Sync/DocumentPlugin.hpp>

#include <ossia/detail/config.hpp>

#if __has_include(<Audio/JackInterface.hpp>)
#include <Audio/JackInterface.hpp>
#endif
#if defined(OSSIA_AUDIO_JACK)
#include <ossia/audio/jack_protocol.hpp>
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QSettings>
#include <QTabWidget>

#include <catch2/catch_all.hpp>

#include <cmath>

#if defined(OSSIA_AUDIO_JACK)
namespace
{
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 5);
}

struct transport_client
{
  std::shared_ptr<ossia::jack_client> c
      = std::make_shared<ossia::jack_client>("score-test-transport-master");
  transport_client()
  {
    if(c->client)
    {
      jack_set_process_callback(c->client, [](jack_nframes_t, void*) { return 0; }, nullptr);
      jack_activate(c->client);
    }
  }
  ~transport_client()
  {
    if(c->client)
    {
      jack_transport_stop(c->client);
      jack_deactivate(c->client);
    }
  }
  void locate(double seconds)
  {
    jack_transport_locate(
        c->client, jack_nframes_t(seconds * jack_get_sample_rate(c->client)));
  }
};
}

TEST_CASE("the root interval follows the JACK transport in client mode", "[sync][jack][integration]")
{
  qputenv("SCORE_AUDIO_BACKEND", "jack");
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.settings<Audio::Settings::Model>();
    if(audio.getDriver() != Audio::JackFactory::static_concreteKey())
      SKIP("not built with the JACK driver");
    transport_client other;
    if(!other.c->client)
      SKIP("no JACK server");
    QSettings{}.setValue("Sync/JackTransportMigrated", true);
    audio.setJackTransport(Audio::Settings::ExternalTransport::None);
    spin(300);

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The JACK row of the audio device, receiving: client mode
    auto dev = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    auto s = dev->settings();
    s.sync = {{"jack", true, true, {{"mode", "follow"}}}};
    dev->updateSettings(s);
    spin(500);
    REQUIRE(audio.getJackTransport() == Audio::Settings::ExternalTransport::Client);
    if(const auto dir = qEnvironmentVariable("SCORE_SYNC_SCREENSHOT_DIR"); !dir.isEmpty())
    {
      auto& model = Explorer::deviceExplorerFromContext(doc->context());
      Explorer::DeviceEditDialog d{
          model, ctx.interfaces<Device::ProtocolFactoryList>(),
          Explorer::DeviceEditDialog::Editing, nullptr};
      d.setSettings(dev->settings());
      d.resize(d.sizeHint().expandedTo({900, 560}));
      d.show();
      spin(300);
      if(auto tabs = d.findChild<QTabWidget*>(); tabs && tabs->count() > 1)
      {
        tabs->setCurrentIndex(1);
        spin(300);
      }
      d.grab().save(dir + "/jack-row.png");
    }
    // The engine restarts for the new mode
    {
      auto& plug = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
      QElapsedTimer t;
      t.start();
      while(!(plug.audio && plug.audio->running()) && t.elapsed() < 5000)
        spin(50);
      REQUIRE(plug.audio);
      REQUIRE(plug.audio->running());
      spin(300);
    }
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

    other.locate(42.);
    jack_transport_start(other.c->client);
    spin(200);
    exec.request_play_global(true);
    spin(1000);
    jack_position_t pos{};
    jack_transport_query(other.c->client, &pos);
    const double jack_now = double(pos.frame) / pos.frame_rate;
    const double played = exec.execution_time().msec() / 1000.;
    INFO("played " << played << " jack " << jack_now);
    CHECK(std::abs(played - jack_now) < 0.1);
    CHECK(played > 42.5);

    // It jumps: score with it
    other.locate(100.);
    spin(500);
    jack_transport_query(other.c->client, &pos);
    const double after = exec.execution_time().msec() / 1000.;
    INFO("after " << after);
    CHECK(std::abs(after - double(pos.frame) / pos.frame_rate) < 0.1);

    exec.request_stop();
    spin(300);
    s.sync = {};
    dev->updateSettings(s);
    spin(300);
    CHECK(audio.getJackTransport() == Audio::Settings::ExternalTransport::None);
  });
}

TEST_CASE("the old JACK transport setting becomes the audio device's JACK row, once", "[sync][jack][integration]")
{
  qputenv("SCORE_AUDIO_BACKEND", "jack");
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.settings<Audio::Settings::Model>();
    if(audio.getDriver() != Audio::JackFactory::static_concreteKey())
      SKIP("not built with the JACK driver");
    if(!transport_client{}.c->client)
      SKIP("no JACK server");
    QSettings{}.setValue("Sync/JackTransportMigrated", false);
    audio.setJackTransport(Audio::Settings::ExternalTransport::Master);

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(doc->context().findPlugin<Sync::DocumentPlugin>());
    spin(300);
    auto dev = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    bool row = false;
    for(auto& s : dev->settings().sync)
      if(s.kind == "jack")
        row |= s.options.value("mode") == "lead";
    CHECK(row);
    CHECK(audio.getJackTransport() == Audio::Settings::ExternalTransport::Master);

    // Once: a document after it is as its own rows say
    auto other = score::test::new_document(ctx);
    REQUIRE(other);
    spin(300);
    auto dev2 = other->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev2);
    CHECK(dev2->settings().sync.empty());
    CHECK(audio.getJackTransport() == Audio::Settings::ExternalTransport::None);
  });
}
#else
TEST_CASE("the root interval follows the JACK transport in client mode", "[sync][jack][integration]")
{
  SKIP("built without JACK");
}
#endif
