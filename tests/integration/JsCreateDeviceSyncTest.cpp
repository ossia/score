// A device a script creates carries sync endpoints: its protocol's default
// ones, or those given under "Sync" in the form a saved device uses; and a
// script can replace an existing device's.

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/DeviceList.hpp>
#include <ossia/detail/algorithms.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <JS/Qml/EditContext.hpp>
#include <Sync/DocumentPlugin.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QQmlEngine>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

using namespace std::literals;

namespace
{
constexpr auto linkUuid = "8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d";

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
}

struct Console
{
  QQmlEngine engine;
  JS::EditJsContext* api{new JS::EditJsContext};
  Console() { engine.globalObject().setProperty("Score", engine.newQObject(api)); }
  void eval(const QString& js)
  {
    auto res = engine.evaluate(js);
    if(res.isError())
      FAIL(res.toString().toStdString());
  }
};
}

TEST_CASE("Score.createDevice gives a device its sync endpoints", "[js][sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    if(!protocols.get(UuidKey<Device::ProtocolFactory>::fromString(std::string{linkUuid})))
      SKIP("built without Ableton Link");

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    Console js;

    js.eval(QStringLiteral("Score.createDevice('dflt', '%1', { Quantum: 4 })").arg(linkUuid));
    js.eval(
        QStringLiteral("Score.createDevice('both', '%1', { Quantum: 8, Sync: [ "
                       "{ Kind: 'link', Receive: true, Send: true } ] })")
            .arg(linkUuid));
    js.eval(QStringLiteral("Score.createDevice('none', '%1', { Sync: [] })").arg(linkUuid));
    spin(200);

    auto dflt = devplug.list().findDevice("dflt");
    REQUIRE(dflt);
    REQUIRE(dflt->settings().sync.size() == 1);
    CHECK(dflt->settings().sync[0].kind == "link");
    CHECK(dflt->settings().sync[0].receive);
    CHECK_FALSE(dflt->settings().sync[0].send);
    CHECK(sync.endpoint("dflt", "link"));

    auto both = devplug.list().findDevice("both");
    REQUIRE(both);
    REQUIRE(both->settings().sync.size() == 1);
    CHECK(both->settings().sync[0].receive);
    CHECK(both->settings().sync[0].send);
    REQUIRE(sync.endpoint("both", "link"));
    CHECK(sync.endpoint("both", "link")->settings.send);

    auto none = devplug.list().findDevice("none");
    REQUIRE(none);
    CHECK(none->settings().sync.empty());
    CHECK_FALSE(sync.endpoint("none", "link"));

    // An existing device takes its endpoints, undoably
    js.eval(QStringLiteral(
        "Score.setDeviceSync('none', [ { Kind: 'link', Receive: true, Send: true } ])"));
    spin(200);
    REQUIRE(none->settings().sync.size() == 1);
    CHECK(none->settings().sync[0].send);
    CHECK(sync.endpoint("none", "link"));
    js.eval(QStringLiteral("Score.undo()"));
    spin(200);
    CHECK(none->settings().sync.empty());
    CHECK_FALSE(sync.endpoint("none", "link"));

    // A device the explorer does not list is refused, not a crash
    js.eval(QStringLiteral("Score.setDeviceSync('nosuch', [])"));
    if(auto audio = devplug.list().audioDevice();
       audio
       && !ossia::any_of(devplug.rootNode(), [&](const Device::Node& n) {
            return n.is<Device::DeviceSettings>()
                   && n.get<Device::DeviceSettings>().name == audio->name();
          }))
    {
      js.eval(QStringLiteral("Score.setDeviceSync('%1', [ { Kind: 'ltc', Receive: true } ])")
                  .arg(audio->name()));
      CHECK(audio->settings().sync.empty());
    }
  });
}
