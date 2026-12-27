// Copy and paste in the device explorer: addresses as text, values onto
// parameters, in the tree and in the address panel under it.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>

#include <State/MessageListSerialization.hpp>
#include <State/ValueClipboard.hpp>

#include <Device/Node/NodeListMimeSerialization.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/AddressItemModel.hpp>
#include <Explorer/Explorer/Column.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/domain/domain.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QMainWindow>
#include <QMimeData>

#include <catch2/catch_test_macros.hpp>

#include <memory>

Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(
    QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
    const QString& text = QString(), bool autorep = false, ushort count = 1);

namespace
{
Device::ProtocolFactory* oscFactory(const score::GUIApplicationContext& ctx)
{
  for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
    if(f.prettyName() == "OSC")
      return &f;
  return nullptr;
}

Device::AddressSettings parameter(
    const QString& name, ossia::value v, ossia::domain dom = {},
    ossia::bounding_mode mode = ossia::bounding_mode::FREE)
{
  Device::AddressSettings as;
  as.name = name;
  as.value = std::move(v);
  as.domain = std::move(dom);
  as.clipMode = mode;
  as.ioType = ossia::access_mode::BI;
  return as;
}

Device::FullAddressSettings full(const Device::Node& node)
{
  Device::FullAddressSettings as;
  static_cast<Device::AddressSettingsCommon&>(as) = node.get<Device::AddressSettings>();
  as.address = Device::address(node).address;
  return as;
}

const ossia::value& valueOf(const Device::Node& n)
{
  return n.get<Device::AddressSettings>().value;
}

std::unique_ptr<QMimeData> textMime(const QString& text)
{
  auto m = std::make_unique<QMimeData>();
  m->setText(text);
  return m;
}

struct Fixture
{
  score::Document* doc{};
  Explorer::DeviceExplorerModel* explorer{};
  Device::Node* level{};
  Device::Node* gain{};
  Device::Node* pos{};
  Device::Node* folder{};

  explicit Fixture(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* fact = oscFactory(ctx);
    REQUIRE(fact);

    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    explorer = &devplug.explorer();

    auto settings = fact->defaultSettings();
    settings.name = "clip";
    Device::Node dev{settings, nullptr};
    dev.push_back(Device::Node{
        parameter(
            "level", 0.5f, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::CLIP),
        &dev});
    dev.push_back(Device::Node{parameter("gain", 3.f), &dev});
    dev.push_back(Device::Node{parameter("pos", ossia::vec3f{1.f, 2.f, 3.f}), &dev});
    Device::AddressSettings dir;
    dir.name = "dir";
    auto& d = dev.emplace_back(dir, &dev);
    d.push_back(Device::Node{parameter("x", 1), &d});

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{devplug, std::move(dev)});

    auto& devNode = explorer->rootNode().childAt(explorer->rootNode().childCount() - 1);
    REQUIRE(devNode.childCount() == 4);
    level = &devNode.childAt(0);
    gain = &devNode.childAt(1);
    pos = &devNode.childAt(2);
    folder = &devNode.childAt(3);
  }

  QModelIndex index(Device::Node& n) const { return explorer->modelIndexFromNode(n, 0); }
};
}

TEST_CASE("copying a parameter gives its address as text and its value as data",
          "[integration][explorer][clipboard]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    std::unique_ptr<QMimeData> mime{f.explorer->copyMimeData({f.index(*f.level)})};
    REQUIRE(mime);
    CHECK(mime->text() == "clip:/level");
    CHECK(mime->hasFormat(score::mime::nodelist()));
    auto v = State::valueFromMimeData(mime.get());
    REQUIRE(v);
    CHECK(*v == ossia::value{0.5f});

    std::unique_ptr<QMimeData> two{
        f.explorer->copyMimeData({f.index(*f.level), f.index(*f.pos)})};
    REQUIRE(two);
    CHECK(two->text() == "clip:/level\nclip:/pos");
    CHECK_FALSE(State::valueFromMimeData(two.get()));

    std::unique_ptr<QMimeData> dir{f.explorer->copyMimeData({f.index(*f.folder)})};
    REQUIRE(dir);
    CHECK(dir->text() == "clip:/dir");
    CHECK_FALSE(f.explorer->canPasteValue({f.index(*f.gain)}, dir.get()));
  });
}

TEST_CASE("a copied value pastes onto other parameters, fitted to each",
          "[integration][explorer][clipboard]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const auto commands = f.doc->commandStack().size();

    std::unique_ptr<QMimeData> fromGain{f.explorer->copyMimeData({f.index(*f.gain)})};
    REQUIRE(f.explorer->canPasteValue({f.index(*f.level)}, fromGain.get()));
    REQUIRE(f.explorer->pasteValue({f.index(*f.level)}, fromGain.get()));
    CHECK(valueOf(*f.level) == ossia::value{1.f});

    auto text = textMime("0.25");
    REQUIRE(f.explorer->pasteValue({f.index(*f.level), f.index(*f.gain)}, text.get()));
    CHECK(valueOf(*f.level) == ossia::value{0.25f});
    CHECK(valueOf(*f.gain) == ossia::value{0.25f});

    auto vec = textMime("[4, 5, 6]");
    REQUIRE(f.explorer->pasteValue({f.index(*f.pos)}, vec.get()));
    CHECK(valueOf(*f.pos) == ossia::value{ossia::vec3f{4.f, 5.f, 6.f}});

    auto words = textMime("hello");
    CHECK_FALSE(f.explorer->canPasteValue({f.index(*f.level)}, words.get()));
    CHECK_FALSE(f.explorer->pasteValue({f.index(*f.level)}, words.get()));
    CHECK(valueOf(*f.level) == ossia::value{0.25f});

    // Values are pushed to the device, as when typed in: not an undo step.
    CHECK(f.doc->commandStack().size() == commands);
  });
}

TEST_CASE("the address panel copies and pastes its rows",
          "[integration][explorer][clipboard][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    using Rows = Explorer::AddressItemModel::Rows;
    Explorer::AddressItemModel m{nullptr};
    m.setState(f.explorer, Device::NodePath{*f.level}, full(*f.level));
    auto row = [&](int r) { return m.index(r, 1, {}); };

    std::unique_ptr<QMimeData> addr{m.copyMimeData(row(Rows::Address))};
    REQUIRE(addr);
    CHECK(addr->text() == "clip:/level");
    CHECK_FALSE(addr->hasFormat(score::mime::value()));

    std::unique_ptr<QMimeData> val{m.copyMimeData(row(Rows::Value))};
    REQUIRE(val);
    CHECK(*State::valueFromMimeData(val.get()) == ossia::value{0.5f});
    std::unique_ptr<QMimeData> max{m.copyMimeData(m.index(Rows::Max, 0, {}))};
    REQUIRE(max);
    CHECK(*State::valueFromMimeData(max.get()) == ossia::value{1.f});

    const auto commands = f.doc->commandStack().size();
    auto quarter = textMime("0.25");
    REQUIRE(m.paste(row(Rows::Value), quarter.get()));
    CHECK(m.settings().value == ossia::value{0.25f});
    QApplication::processEvents();
    CHECK(valueOf(*f.level) == ossia::value{0.25f});
    CHECK(f.doc->commandStack().size() == commands);

    auto name = textMime("renamed");
    REQUIRE(m.canPaste(row(Rows::Name), name.get()));
    REQUIRE(m.paste(row(Rows::Name), name.get()));
    CHECK(f.level->get<Device::AddressSettings>().name == "renamed");
    CHECK(f.doc->commandStack().size() == commands + 1);
    f.doc->commandStack().undo();
    CHECK(f.level->get<Device::AddressSettings>().name == "level");

    CHECK_FALSE(m.canPaste(row(Rows::Type), name.get()));
    CHECK_FALSE(m.paste(row(Rows::Address), name.get()));
  });
}

TEST_CASE("Ctrl+C and Ctrl+V act on the explorer tree",
          "[integration][explorer][clipboard][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    auto* view = widget->view();
    REQUIRE(view);

    QAction* copy{};
    QAction* paste{};
    for(auto* act : view->actions())
    {
      if(act->shortcut() == QKeySequence{QKeySequence::Copy})
        copy = act;
      if(act->shortcut() == QKeySequence{QKeySequence::Paste})
        paste = act;
    }
    REQUIRE(copy);
    REQUIRE(paste);
    CHECK(copy->shortcutContext() == Qt::WidgetShortcut);
    CHECK(paste->shortcutContext() == Qt::WidgetShortcut);

    auto select = [&](Device::Node& n) {
      view->setSelectedIndex(f.index(n));
      for(int i = 0; i < 4; i++)
        QApplication::processEvents();
    };

    select(*f.gain);
    REQUIRE(copy->isEnabled());
    copy->trigger();
    CHECK(QApplication::clipboard()->text() == "clip:/gain");

    select(*f.level);
    REQUIRE(paste->isEnabled());
    paste->trigger();
    CHECK(valueOf(*f.level) == ossia::value{1.f});

    QApplication::clipboard()->setText("not a value");
    QApplication::processEvents();
    CHECK_FALSE(paste->isEnabled());
  });
}

TEST_CASE("a drag gives each selected address once, in the order of the selection",
          "[integration][explorer][clipboard]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& x = f.folder->childAt(0);

    using Addresses = std::vector<std::string>;
    const auto drag = [&](std::initializer_list<Device::Node*> selected) {
      QModelIndexList indexes;
      for(auto* n : selected)
        indexes.push_back(f.index(*n));
      std::unique_ptr<QMimeData> mime{f.explorer->mimeData(indexes)};
      REQUIRE(mime);

      std::pair<Addresses, Addresses> res;
      if(mime->hasFormat(score::mime::messagelist()))
        for(const auto& m : Mime<State::MessageList>::Deserializer{*mime}.deserialize())
          res.first.push_back(m.address.address.toString().toStdString());
      for(const auto& n : Mime<Device::FreeNodeList>::Deserializer{*mime}.deserialize())
        res.second.push_back(n.first.toString().toStdString());
      return res;
    };
    const auto set = [](Device::Node& n) {
      n.get<Device::AddressSettings>().ioType = ossia::access_mode::SET;
    };
    const auto expect = [&](std::initializer_list<Device::Node*> selected,
                            const Addresses& messages, const Addresses& nodes) {
      const auto [m, n] = drag(selected);
      CHECK(m == messages);
      CHECK(n == nodes);
    };

    // Write-only and both ways
    set(*f.level);
    expect({f.level, f.gain}, {"clip:/level", "clip:/gain"}, {"clip:/level", "clip:/gain"});
    expect({f.gain, f.level}, {"clip:/gain", "clip:/level"}, {"clip:/gain", "clip:/level"});
    expect(
        {f.pos, f.level, f.gain}, {"clip:/pos", "clip:/level", "clip:/gain"},
        {"clip:/pos", "clip:/level", "clip:/gain"});

    // One selected twice, as with several columns
    expect(
        {f.level, f.level, f.gain, f.gain}, {"clip:/level", "clip:/gain"},
        {"clip:/level", "clip:/gain"});
    expect({f.level, f.level}, {"clip:/level"}, {"clip:/level"});

    // A folder and what is in it
    expect(
        {f.folder, &x, f.gain}, {"clip:/dir/x", "clip:/gain"}, {"clip:/dir", "clip:/gain"});
    expect(
        {f.gain, &x, f.folder}, {"clip:/gain", "clip:/dir/x"}, {"clip:/gain", "clip:/dir"});
    set(x);
    expect(
        {f.folder, &x, f.gain}, {"clip:/dir/x", "clip:/gain"}, {"clip:/dir", "clip:/gain"});
    expect(
        {&x, f.gain, f.folder}, {"clip:/dir/x", "clip:/gain"}, {"clip:/gain", "clip:/dir"});

    // What is only write in a folder is a message when it is selected itself
    expect({f.folder, f.gain}, {"clip:/gain"}, {"clip:/dir", "clip:/gain"});

    // One alone, whatever its access
    f.pos->get<Device::AddressSettings>().ioType = ossia::access_mode::GET;
    expect({f.pos}, {"clip:/pos"}, {"clip:/pos"});
    expect({f.folder}, {}, {"clip:/dir"});
  });
}

TEST_CASE("Delete removes the address that is selected", "[integration][explorer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto view = ctx.mainWindow->findChild<Explorer::DeviceExplorerView*>();
    REQUIRE(view);
    // Its panel may be closed
    for(auto w = view->parentWidget(); w; w = w->parentWidget())
      w->show();
    view->show();
    score::test::settle();
    view->window()->activateWindow();
    view->setFocus();
    REQUIRE(score::test::wait_until([&] { return view->hasFocus(); }));

    auto& root = f.explorer->rootNode();
    const auto children = [&] { return root.childAt(root.childCount() - 1).childCount(); };
    REQUIRE(children() == 4);
    view->setSelectedIndex(f.index(*f.gain));
    score::test::settle();
    REQUIRE(view->selectedIndexes().size() == 1);

    auto& stack = f.doc->commandStack();
    const int steps = stack.currentIndex();
    if(!qt_sendShortcutOverrideEvent(view, 0, Qt::Key_Delete, Qt::NoModifier))
      score::test::keyClick(*view, Qt::Key_Delete);
    score::test::settle();
    CHECK(children() == 3);
    CHECK(stack.currentIndex() == steps + 1);
    stack.undo();
    CHECK(children() == 4);
  });
}
