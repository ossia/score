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

#include <QApplication>
#include <QJSEngine>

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
