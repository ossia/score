// A device that could not be created, reached from a script: the methods of
// the Score object that look a device up by its name in the explorer took
// such a device for one that has an interface and threw, ending the script.
// A device of the name of the audio device a document gets when it has none,
// or that a script created again, stood in for it.

#include "UnloadableDevice.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/Column.hpp>
#include <JS/Qml/EditContext.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QEventLoop>
#include <QJSEngine>
#include <QPointer>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

using namespace unloadable;

TEST_CASE(
    "A script reaches a device that could not be created", "[integration][device][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    const auto saved = savedWithMissingDevice(ctx, "missing");
    auto doc = load(ctx, saved.json);
    REQUIRE(doc);
    REQUIRE(ctx.currentDocument() == &doc->context());
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    JS::EditJsContext js;
    QJSEngine engine;
    auto fun = engine.evaluate(QStringLiteral("(function(a, v) { })"));
    REQUIRE(fun.isCallable());

    REQUIRE_NOTHROW(js.iterateDevice("missing", fun));
    REQUIRE_NOTHROW(js.setDeviceLearn("missing", true));
    REQUIRE_NOTHROW(js.setDeviceLearn("missing", false));

    // Its addresses are not edited: there is no device to edit them in
    const auto commands = doc->commandStack().size();
    REQUIRE_NOTHROW(js.setUnit("missing:/y", ""));
    REQUIRE_NOTHROW(js.setUnit("missing:/y", "gain.linear"));
    CHECK(doc->commandStack().size() == commands);

    // Not created a second time under its name
    REQUIRE_NOTHROW(js.createOSCDevice("missing", "127.0.0.1", 0, 9));
    QApplication::processEvents();
    CHECK(treeNodeCount(plug, "missing") == 1);
    CHECK(!plug.list().findDevice(QStringLiteral("missing")));
    checkSavedAsLoaded(*doc, "missing", saved.device);

    // Removed, and the removal undone
    REQUIRE_NOTHROW(js.removeDevice("missing"));
    QApplication::processEvents();
    CHECK(treeNodeCount(plug, "missing") == 0);
    REQUIRE_NOTHROW(doc->commandStack().undo());
    QApplication::processEvents();
    CHECK(treeNodeCount(plug, "missing") == 1);
    checkSavedAsLoaded(*doc, "missing", saved.device);
  });
}

TEST_CASE(
    "A device that could not be created is not the audio device of its name",
    "[integration][device][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    // The document has no audio device: it gets one, named audio
    const auto saved = savedWithMissingDevice(ctx, "audio");
    auto doc = load(ctx, saved.json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(plug.list().audioDevice());
    REQUIRE(plug.list().findDevice(QStringLiteral("audio")) == plug.list().audioDevice());
    REQUIRE(treeNodeCount(plug, "audio") == 1);

    auto node = treeNode(plug, "audio");
    CHECK(!plug.list().findDevice(node->get<Device::DeviceSettings>()));
    auto& model = plug.explorer();
    CHECK(
        model
            .data(
                model.modelIndexFromNode(*node, (int)Explorer::Column::Name),
                Qt::DisplayRole)
            .toString()
        == "audio (disconnected)");

    // Saved with its own settings, not the audio device's
    checkSavedAsLoaded(*doc, "audio", saved.device);
  });
}

TEST_CASE(
    "The audio device does not get the values of a device of its name",
    "[integration][device][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = load(ctx, savedWithMissingDevice(ctx, "audio").json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto audio = plug.list().audioDevice();
    REQUIRE(audio);
    auto node = treeNode(plug, "audio");
    REQUIRE(node);
    REQUIRE(!plug.list().findDevice(node->get<Device::DeviceSettings>()));

    // /out/main is the master volume of the audio device
    {
      Device::AddressSettings as;
      as.name = "out";
      auto& out = node->emplace_back(as, node);
      as.name = "main";
      as.value = 0.f;
      as.ioType = ossia::access_mode::BI;
      out.emplace_back(as, &out);
    }
    auto volume = [&] {
      auto dev = audio->getDevice();
      REQUIRE(dev);
      auto n = ossia::net::find_node(dev->get_root_node(), "/out/main");
      REQUIRE(n);
      REQUIRE(n->get_parameter());
      return ossia::convert<float>(n->get_parameter()->value());
    };
    const auto before = volume();
    REQUIRE(before > 0.f);

    // What bringing the document to the front does
    plug.setConnection(true);
    QApplication::processEvents();
    CHECK(volume() == before);

    JS::EditJsContext js;
    js.reconnectDevice("audio");
    QApplication::processEvents();
    CHECK(volume() == before);
  });
}

TEST_CASE(
    "A device that has the name of the audio device is removed with its interface",
    "[integration][device][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    // Of a protocol that is there, in a document without an audio device
    auto json = savedWithMissingDevice(ctx, "audio").json;
    json.replace(missingProtocol, "0b1f4c6e-2d3a-4e5f-8a9b-7c6d5e4f3a2b");
    auto doc = load(ctx, json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(plug.list().audioDevice());
    REQUIRE(plug.list().devices().size() == 1);
    QPointer dev = plug.list().devices().front();

    auto node = treeNode(plug, "audio");
    REQUIRE(node);
    CHECK(plug.list().findDevice(node->get<Device::DeviceSettings>()) == dev.data());

    JS::EditJsContext js;
    js.removeDevice("audio");
    QApplication::processEvents();
    CHECK(!treeNode(plug, "audio"));
    CHECK(!dev);
    CHECK(plug.list().devices().empty());
    CHECK(plug.list().audioDevice());

    REQUIRE_NOTHROW(doc->commandStack().undo());
    QApplication::processEvents();
    CHECK(treeNodeCount(plug, "audio") == 1);
    CHECK(plug.list().devices().size() == 1);
  });
}

TEST_CASE(
    "An OSCQuery device removed by the script that connects it is not refreshed",
    "[integration][device][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    JS::EditJsContext js;
    js.connectOSCQueryDevice("query", "ws://127.0.0.1:9");
    REQUIRE(treeNode(plug, "query"));
    js.removeDevice("query");
    // The refresh is due after 100 ms. Reading the device then is an error
    // that only a build with a memory checker is certain to show.
    QEventLoop loop;
    QTimer::singleShot(300, &loop, &QEventLoop::quit);
    loop.exec();
    CHECK(!treeNode(plug, "query"));
  });
}
