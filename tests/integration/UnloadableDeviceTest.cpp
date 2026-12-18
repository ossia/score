// A document with a device that cannot be created (here its protocol is not in
// this build, as the sysinfo device of the slack example without its add-on):
// loading it keeps the device in the explorer with what the document saved of
// it, but there is no device interface. Showing that node, and restoring the
// listening after a stop, looked the interface up and threw ("Assertion
// failure: it != m_devices.cend()"): the document was left half set up, a
// scripted run never reached its script, and the exception at exit aborted.
// Saving such a document asserted where an exception ends the program, and
// the settings of the device were gone by then anyway; dragging, copying,
// removing it threw too.

#include "UnloadableDevice.hpp"

#include <State/MessageListSerialization.hpp>

#include <Device/Node/DeviceNode.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/Column.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>
#include <Explorer/Listening/ListeningHandler.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <Device/Protocol/ProtocolList.hpp>

#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QAction>
#include <QApplication>
#include <QItemSelectionModel>
#include <QMimeData>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <memory>

using namespace unloadable;

namespace
{
void settle(int n = 4)
{
  for(int i = 0; i < n; i++)
    QApplication::processEvents();
}

QAction* action(Explorer::DeviceExplorerWidget& w, const QString& text)
{
  for(auto* act : w.findChildren<QAction*>())
    if(act->text() == text)
      return act;
  FAIL("no action " << text.toStdString());
  return nullptr;
}

void select(Explorer::DeviceExplorerWidget& w, std::initializer_list<Device::Node*> nodes)
{
  auto& model = *w.model();
  auto sel = w.view()->selectionModel();
  sel->clearSelection();
  bool first = true;
  for(auto n : nodes)
  {
    const auto idx = w.proxyIndex(model.modelIndexFromNode(*n, 0));
    // The cells of the names: one index per node
    if(first)
      sel->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect);
    else
      sel->select(idx, QItemSelectionModel::Select);
    first = false;
  }
  settle();
}

State::MessageList messagesOf(const QMimeData& mime)
{
  return Mime<State::MessageList>::Deserializer{mime}.deserialize();
}

bool hasMessage(const State::MessageList& ml, const QString& address, ossia::value v)
{
  for(auto& m : ml)
    if(m.address.address.toString() == address && m.value == v)
      return true;
  return false;
}
}

TEST_CASE("A device that could not be created is listed", "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    // What loading a document does with each of its devices
    Device::DeviceSettings set;
    set.name = "missing";
    set.protocol = UuidKey<Device::ProtocolFactory>{missingProtocol};
    REQUIRE_NOTHROW(plug.updateProxy.loadDevice(Device::Node{set, nullptr}));
    QApplication::processEvents();

    CHECK(plug.list().findDevice(QStringLiteral("missing")) == nullptr);

    // Still in the tree, as saved
    auto& model = plug.explorer();
    int row = -1;
    for(int i = 0; i < model.rootNode().childCount(); i++)
      if(model.rootNode().childAt(i).is<Device::DeviceSettings>()
         && model.rootNode().childAt(i).get<Device::DeviceSettings>().name == "missing")
        row = i;
    REQUIRE(row >= 0);

    const auto idx = model.index(row, (int)Explorer::Column::Name, QModelIndex{});
    QVariant name;
    REQUIRE_NOTHROW(name = model.data(idx, Qt::DisplayRole));
    CHECK(name.toString() == "missing (disconnected)");

    // What a stop does once the execution is over
    REQUIRE_NOTHROW(plug.listening().restore());
    QApplication::processEvents();
  });
}

TEST_CASE(
    "A device that could not be created is saved as it was loaded",
    "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    const auto saved = savedWithMissingDevice(ctx, "missing");
    auto doc = load(ctx, saved.json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(treeNode(plug, "missing"));
    CHECK(plug.list().findDevice(QStringLiteral("missing")) == nullptr);

    // An unrelated edit, then Save: a .score file
    checkSavedAsLoaded(*doc, "missing", saved.device);

    // Opened again, then through the binary format of crash recovery and
    // .scorebin, then saved again
    auto again = load(ctx, score::test::save_as_json(*doc), "again");
    REQUIRE(again);
    checkSavedAsLoaded(*again, "missing", saved.device);
    auto bin = score::test::reload_via_bytes(ctx, *again);
    REQUIRE(bin);
    checkSavedAsLoaded(*bin, "missing", saved.device);
  });
}

TEST_CASE(
    "A device of a protocol that is there keeps its settings in the binary format",
    "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Device::ProtocolFactory* osc{};
    for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
      if(f.prettyName() == "OSC")
        osc = &f;
    REQUIRE(osc);

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = osc->defaultSettings();
    settings.name = "osc";
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, Device::Node{settings, nullptr}});
    settle();

    auto before = readJson(score::test::save_as_json(*doc));
    auto bin = score::test::reload_via_bytes(ctx, *doc);
    REQUIRE(bin);
    auto& bplug = bin->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto n = treeNode(bplug, "osc");
    REQUIRE(n);
    CHECK(bplug.list().findDevice(n->get<Device::DeviceSettings>()));

    auto after = readJson(score::test::save_as_json(*bin));
    auto b = deviceNode(before, "osc");
    auto a = deviceNode(after, "osc");
    REQUIRE(a);
    REQUIRE(b);
    INFO(jsonToByteArray((*b)["Device"]).toStdString());
    INFO(jsonToByteArray((*a)["Device"]).toStdString());
    CHECK(sameObject((*a)["Device"], (*b)["Device"]));
    // More than a name and a protocol
    CHECK((*b)["Device"].MemberCount() > 2);
  });
}

TEST_CASE(
    "A device that could not be created can be dragged, copied and snapshot",
    "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = load(ctx, savedWithMissingDevice(ctx, "missing").json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto& model = plug.explorer();
    auto dev = treeNode(plug, "missing");
    REQUIRE(dev);
    auto& y = dev->childAt(0);

    for(auto node : {dev, &y})
    {
      INFO(node->displayName().toStdString());
      std::unique_ptr<QMimeData> drag;
      REQUIRE_NOTHROW(drag.reset(model.mimeData({model.modelIndexFromNode(*node, 0)})));
      REQUIRE(drag);
      CHECK(hasMessage(messagesOf(*drag), "missing:/y", 7));

      std::unique_ptr<QMimeData> copy;
      REQUIRE_NOTHROW(
          copy.reset(model.copyMimeData({model.modelIndexFromNode(*node, 0)})));
      REQUIRE(copy);
      CHECK(hasMessage(messagesOf(*copy), "missing:/y", 7));
    }

    // A snapshot of the selection into a state
    auto widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    REQUIRE(widget->model() == &model);
    select(*widget, {dev});
    State::MessageList snapshot;
    REQUIRE_NOTHROW(snapshot = Explorer::getSelectionSnapshot(model));
    CHECK(hasMessage(snapshot, "missing:/y", 7));
  });
}

TEST_CASE(
    "A device that could not be created can be removed, and the removal undone",
    "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    const auto saved = savedWithMissingDevice(ctx, "missing");
    auto doc = load(ctx, saved.json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    REQUIRE(widget->model() == &plug.explorer());
    widget->setEditable(true);

    REQUIRE(treeNode(plug, "missing"));
    select(*widget, {treeNode(plug, "missing")});
    auto remove = action(*widget, QObject::tr("Remove"));
    REQUIRE(remove->isEnabled());
    REQUIRE_NOTHROW(remove->trigger());
    settle();
    CHECK(!treeNode(plug, "missing"));

    REQUIRE_NOTHROW(doc->commandStack().undo());
    settle();
    REQUIRE(treeNode(plug, "missing"));
    checkSavedAsLoaded(*doc, "missing", saved.device);

    REQUIRE_NOTHROW(doc->commandStack().redo());
    settle();
    CHECK(!treeNode(plug, "missing"));
  });
}

TEST_CASE(
    "A device whose creation fails can be undone and redone", "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    Device::DeviceSettings set;
    set.name = "gone";
    set.protocol = UuidKey<Device::ProtocolFactory>{missingProtocol};
    REQUIRE_NOTHROW(CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, Device::Node{set, nullptr}}));
    settle();
    CHECK(treeNode(plug, "gone"));
    CHECK(!plug.list().findDevice(QStringLiteral("gone")));

    REQUIRE_NOTHROW(doc->commandStack().undo());
    settle();
    CHECK(!treeNode(plug, "gone"));

    REQUIRE_NOTHROW(doc->commandStack().redo());
    settle();
    CHECK(treeNode(plug, "gone"));
  });
}

TEST_CASE(
    "A device that could not be created does not stop the others of a selection",
    "[integration][device]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    box_closer closer;
    auto doc = load(ctx, savedWithMissingDevice(ctx, "missing").json);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    Device::Node dev{score::test::fake::fakeSettings("live", {"x"}), nullptr};
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, std::move(dev)});
    settle();
    auto liveNode = treeNode(plug, "live");
    REQUIRE(liveNode);
    auto live = plug.list().findDevice(liveNode->get<Device::DeviceSettings>());
    REQUIRE(live);

    auto widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    REQUIRE(widget->model() == &plug.explorer());
    widget->setEditable(true);
    auto missing = treeNode(plug, "missing");
    REQUIRE(missing);

    // The actions are not offered for such a selection: they are run as a
    // shortcut still bound to them would
    SECTION("reconnect")
    {
      live->disconnect();
      REQUIRE(!live->connected());
      select(*widget, {missing, liveNode});
      REQUIRE_NOTHROW(action(*widget, QObject::tr("Reconnect"))->triggered(false));
      settle();
      CHECK(live->connected());
    }

    SECTION("refresh the values")
    {
      REQUIRE(live->connected());
      REQUIRE(liveNode->childCount() == 1);
      auto& x = liveNode->childAt(0);
      REQUIRE(x.displayName() == "x");
      auto param = ossia::net::find_node(live->getDevice()->get_root_node(), "/x");
      REQUIRE(param);
      REQUIRE(param->get_parameter());
      param->get_parameter()->set_value(5.f);
      select(*widget, {&missing->childAt(0), &x});
      REQUIRE_NOTHROW(action(*widget, QObject::tr("Refresh value"))->triggered(false));
      settle();
      CHECK(ossia::convert<float>(x.get<Device::AddressSettings>().value) == 5.f);
    }
  });
}
