// GUI test: the strips of the mixer panel, driven through their widgets. A
// port's name shows the port in the device explorer; the gain readout under a
// fader takes a typed value; the metronome's cue bus says what it is for and
// cannot be removed.

#include <Device/Node/DeviceNode.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Scenario/Commands/Interval/MakeBus.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/AudioRouting.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/widgets/DoubleSlider.hpp>
#include <score/widgets/LevelMeter.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QThread>
#include <QTimer>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <cmath>

#include <functional>
#include <limits>

namespace
{
QWidget* mixerPanel(const score::GUIApplicationContext& ctx)
{
  for(const score::PanelDelegate& panel : ctx.panels())
    if(panel.defaultPanelStatus().prettyName == QObject::tr("Mixer"))
      return const_cast<score::PanelDelegate&>(panel).widget();
  return nullptr;
}

//! The strip of a port of the audio device: the parent of its title.
QWidget* portStrip(QWidget& mixer, const QString& address)
{
  for(auto title : mixer.findChildren<QAbstractButton*>())
    if(title->toolTip() == "audio:" + address)
      return title->parentWidget();
  return nullptr;
}

QAbstractButton* titleOf(QWidget& strip, const QString& address)
{
  for(auto title : strip.findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly))
    if(title->toolTip() == "audio:" + address)
      return title;
  return nullptr;
}

bool shownInExplorer(Explorer::DeviceDocumentPlugin& plug)
{
  for(auto& n : plug.rootNode())
    if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == "audio")
      return true;
  return false;
}

const Device::Node* selectedInExplorer(const score::GUIApplicationContext& ctx)
{
  auto w = Explorer::findDeviceExplorerWidgetInstance(ctx);
  if(!w || !w->model())
    return nullptr;
  const auto rows = w->view()->selectionModel()->selectedRows();
  if(rows.size() != 1)
    return nullptr;
  return &w->model()->nodeFromModelIndex(w->sourceIndex(rows.front()));
}

QDoubleSpinBox* openPopup()
{
  for(auto w : QApplication::topLevelWidgets())
    if(auto spin = qobject_cast<QDoubleSpinBox*>(w); spin && spin->isVisible())
      return spin;
  return nullptr;
}

void settle()
{
  for(int i = 0; i < 4; i++)
    QApplication::processEvents();
}
}

TEST_CASE("A port's name in the mixer shows it in the device explorer", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(plug.list().audioDevice());
    REQUIRE(!shownInExplorer(plug));

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = portStrip(*mixer, "/out/main");
    REQUIRE(strip);
    auto title = titleOf(*strip, "/out/main");
    REQUIRE(title);

    QMouseEvent press{
        QEvent::MouseButtonPress, QPointF{5., 5.}, title->mapToGlobal(QPointF{5., 5.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(title, &press);
    QMouseEvent dbl{
        QEvent::MouseButtonDblClick, QPointF{5., 5.}, title->mapToGlobal(QPointF{5., 5.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(title, &dbl);
    settle();

    // The device was not in the explorer: it is added, as one undoable step.
    CHECK(shownInExplorer(plug));
    auto node = selectedInExplorer(ctx);
    REQUIRE(node);
    CHECK(Device::address(*node).address.toString() == "audio:/out/main");

    doc->commandStack().undo();
    settle();
    CHECK(!shownInExplorer(plug));
  });
}

TEST_CASE("The gain readout under a fader takes a typed value", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto master_node
        = ossia::net::find_node(dev->getDevice()->get_root_node(), "/out/main");
    REQUIRE(master_node);
    auto& master = static_cast<ossia::audio_parameter&>(*master_node->get_parameter());
    REQUIRE(master.gain() == Catch::Approx(1.));

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    const auto readout = [&] {
      auto strip = portStrip(*mixer, "/out/main");
      REQUIRE(strip);
      QLabel* res{};
      for(auto l : strip->findChildren<QLabel*>())
        if(l->text().endsWith(" dB"))
          res = l;
      REQUIRE(res);
      return res;
    };
    CHECK(readout()->text() == "0.0 dB");

    QMouseEvent click{
        QEvent::MouseButtonPress, QPointF{2., 2.}, readout()->mapToGlobal(QPointF{2., 2.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(readout(), &click);
    settle();

    auto spin = openPopup();
    REQUIRE(spin);
    const auto key = [&](Qt::Key k, const QString& text = {}) {
      QKeyEvent e{QEvent::KeyPress, k, Qt::NoModifier, text};
      QApplication::sendEvent(openPopup(), &e);
    };
    const int before = doc->commandStack().currentIndex();
    key(Qt::Key_Minus, "-");
    key(Qt::Key_6, "6");
    CHECK(master.gain() == Catch::Approx(1.));
    key(Qt::Key_0, "0");
    CHECK(master.gain() == Catch::Approx(1.));
    key(Qt::Key_Return);
    CHECK(master.gain() == Catch::Approx(0.001).margin(1e-5));
    CHECK(readout()->text() == "-60.0 dB");
    CHECK(doc->commandStack().currentIndex() == before + 1);

    // Undone before the strip looks at the gain again.
    for(auto w = mixer; w; w = w->parentWidget())
      w->show();
    doc->commandStack().undo();
    CHECK(master.gain() == Catch::Approx(1.));
    for(int i = 0; i < 100 && readout()->text() != "0.0 dB"; i++)
    {
      QThread::msleep(10);
      settle();
    }
    CHECK(readout()->text() == "0.0 dB");

    // Escape changes nothing.
    REQUIRE(!openPopup());
    QApplication::sendEvent(readout(), &click);
    settle();
    REQUIRE(openPopup());
    key(Qt::Key_Minus, "-");
    key(Qt::Key_6, "6");
    key(Qt::Key_Escape);
    settle();
    CHECK(!openPopup());
    CHECK(master.gain() == Catch::Approx(1.));
  });
}

namespace
{
void mouse(QWidget& w, QEvent::Type type, QPointF pos)
{
  const bool release = type == QEvent::MouseButtonRelease;
  QMouseEvent e{
      type,
      pos,
      w.mapToGlobal(pos),
      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
      release ? Qt::NoButton : Qt::LeftButton,
      Qt::NoModifier};
  QApplication::sendEvent(&w, &e);
}

score::DoubleSlider* slider(QWidget& strip, bool vertical)
{
  for(auto w : strip.findChildren<QWidget*>())
    if(auto s = qobject_cast<score::DoubleSlider*>(w);
       s && (s->min == -96.) == vertical)
      return s;
  return nullptr;
}

QWidget* groupStrip(QWidget& mixer, const QString& name)
{
  for(auto title : mixer.findChildren<QAbstractButton*>())
    if(title->toolTip() == name)
      return title->parentWidget();
  return nullptr;
}
}

TEST_CASE("A fader moves with the mouse, from where it is", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& root = score::test::base_interval(*doc);
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::SetBus>(
            doc->context().model<Scenario::ScenarioDocumentModel>(), root, true);
    settle();
    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = groupStrip(*mixer, root.metadata().getName());
    REQUIRE(strip);
    auto& outlet = *root.outlet;
    auto& stack = doc->commandStack();

    SECTION("the gain")
    {
      auto fader = slider(*strip, true);
      REQUIRE(fader);
      fader->resize(20, 208);
      CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(
          outlet, 0.125);
      REQUIRE(fader->value() == Catch::Approx(0.5));
      const int start = stack.currentIndex();

      // A click changes nothing.
      mouse(*fader, QEvent::MouseButtonPress, {5., 10.});
      mouse(*fader, QEvent::MouseButtonRelease, {5., 10.});
      CHECK(outlet.gain() == Catch::Approx(0.125));
      CHECK(stack.currentIndex() == start);

      // The cap follows the mouse pixel for pixel.
      const double travel = fader->height() - score::scaledPixels(8);
      mouse(*fader, QEvent::MouseButtonPress, {5., 100.});
      mouse(*fader, QEvent::MouseMove, {5., 90.});
      mouse(*fader, QEvent::MouseMove, {5., 80.});
      mouse(*fader, QEvent::MouseButtonRelease, {5., 80.});
      CHECK(fader->value() == Catch::Approx(0.5 + 20. / travel));
      CHECK(stack.currentIndex() == start + 1);
      const double dragged = outlet.gain();

      // A double click goes to the default, in one step.
      mouse(*fader, QEvent::MouseButtonPress, {5., 10.});
      mouse(*fader, QEvent::MouseButtonRelease, {5., 10.});
      mouse(*fader, QEvent::MouseButtonDblClick, {5., 10.});
      mouse(*fader, QEvent::MouseButtonRelease, {5., 10.});
      CHECK(outlet.gain() == Catch::Approx(1.));
      CHECK(stack.currentIndex() == start + 2);
      stack.undo();
      CHECK(outlet.gain() == Catch::Approx(dragged));
    }

    SECTION("the balance keeps the level of the channel gains")
    {
      auto pan = slider(*strip, false);
      REQUIRE(pan);
      pan->resize(100, 14);
      CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetPan>(
          outlet, ossia::pan_weight{0.5, 0.5, 0.7});
      mouse(*pan, QEvent::MouseButtonPress, {50., 5.});
      mouse(*pan, QEvent::MouseMove, {75., 5.});
      mouse(*pan, QEvent::MouseButtonRelease, {75., 5.});
      const auto w = outlet.pan();
      REQUIRE(w.size() == 3);
      CHECK(w[0] == Catch::Approx(0.25));
      CHECK(w[1] == Catch::Approx(0.5));
      CHECK(w[2] == Catch::Approx(0.7));

      // Silent, it stays so.
      const ossia::pan_weight silent{0., 0., 0.7};
      CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetPan>(
          outlet, silent);
      const int start = stack.currentIndex();
      mouse(*pan, QEvent::MouseButtonPress, {50., 5.});
      mouse(*pan, QEvent::MouseMove, {75., 5.});
      mouse(*pan, QEvent::MouseButtonRelease, {75., 5.});
      CHECK(outlet.pan() == silent);
      CHECK(stack.currentIndex() == start);
    }
  });
}

TEST_CASE("The name of a port is dragged to an inlet or an outlet", "[mixer][gui]")
{
  static int slow_drags;
  slow_drags = 0;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& root = score::test::base_interval(*doc);
    CommandDispatcher<>{doc->context().commandStack}.submit<Scenario::Command::SetBus>(
        doc->context().model<Scenario::ScenarioDocumentModel>(), root, true);
    settle();
    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto group = groupStrip(*mixer, root.metadata().getName());
    REQUIRE(group);
    auto combo = group->findChild<QComboBox*>();
    REQUIRE(combo);
    auto strip = portStrip(*mixer, "/out/cue");
    REQUIRE(strip);
    auto title = titleOf(*strip, "/out/cue");
    REQUIRE(title);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto& ports = ctx.interfaces<Process::PortFactoryList>();
    QGraphicsScene scene;
    auto item = ports.get(root.inlet->concreteKey())
                    ->makePortItem(*root.inlet, presenter->context(), nullptr, &scene);
    scene.addItem(item);

    auto& stack = doc->commandStack();
    const int start = stack.currentIndex();
    int drags = 0;
    const auto dragBy = [&](QPointF distance, auto drop) {
      static std::function<void(const QMimeData&)> dropped;
      dropped = [&](const QMimeData& mime) {
        drags++;
        drop(mime);
      };
      Dataflow::setPortDragLoop([](QDrag& drag) { dropped(*drag.mimeData()); });
      const auto end = qScopeGuard([] {
        Dataflow::setPortDragLoop(nullptr);
        dropped = {};
      });
      mouse(*title, QEvent::MouseButtonPress, {5., 5.});
      mouse(*title, QEvent::MouseMove, QPointF{5., 5.} + distance);
      mouse(*title, QEvent::MouseButtonRelease, QPointF{5., 5.} + distance);
      settle();
    };
    const QPointF beyond{2. * QApplication::startDragDistance(), 0.};

    dragBy({1., 0.}, [](const QMimeData&) { });
    CHECK(drags == 0);

    // Slowly out of the name, whose edge is closer than the distance of a drag
    {
      Dataflow::setPortDragLoop([](QDrag&) { slow_drags++; });
      const auto end = qScopeGuard([] { Dataflow::setPortDragLoop(nullptr); });
      const QPointF from{5., 1.};
      mouse(*title, QEvent::MouseButtonPress, from);
      for(int y = 1; y <= 2 * QApplication::startDragDistance(); y++)
        mouse(*title, QEvent::MouseMove, from - QPointF{0., double(y)});
      mouse(
          *title, QEvent::MouseButtonRelease,
          from - QPointF{0., 2. * QApplication::startDragDistance()});
      settle();
      CHECK(slow_drags == 1);
      mouse(*title, QEvent::MouseMove, from + beyond);
      CHECK(slow_drags == 1);
    }

    dragBy(beyond, [&](const QMimeData& mime) {
      QDragEnterEvent enter{
          QPoint{5, 5}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(combo, &enter);
      CHECK(enter.isAccepted());
      QDropEvent drop{{5., 5.}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(combo, &drop);
    });
    CHECK(drags == 1);
    CHECK(root.outlet->address().toString() == "audio:/out/cue");
    CHECK(stack.currentIndex() == start + 1);

    dragBy(beyond, [&](const QMimeData& mime) {
      QGraphicsSceneDragDropEvent drop{QEvent::GraphicsSceneDrop};
      drop.setMimeData(&mime);
      drop.setPossibleActions(Qt::CopyAction);
      drop.setDropAction(Qt::CopyAction);
      scene.sendEvent(item, &drop);
    });
    CHECK(drags == 2);
    CHECK(root.inlet->address().toString() == "audio:/out/cue");
    CHECK(stack.currentIndex() == start + 2);

    // The channels of the card go one way.
    const auto drag_from = [&](const QString& address) {
      auto from = portStrip(*mixer, address);
      REQUIRE(from);
      title = titleOf(*from, address);
      REQUIRE(title);
    };
    drag_from("/in/main");
    dragBy(beyond, [&](const QMimeData& mime) {
      QDropEvent drop{{5., 5.}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(combo, &drop);
    });
    drag_from("/out/main");
    dragBy(beyond, [&](const QMimeData& mime) {
      QGraphicsSceneDragDropEvent drop{QEvent::GraphicsSceneDrop};
      drop.setMimeData(&mime);
      drop.setPossibleActions(Qt::CopyAction);
      drop.setDropAction(Qt::CopyAction);
      scene.sendEvent(item, &drop);
    });
    CHECK(drags == 4);
    CHECK(root.outlet->address().toString() == "audio:/out/cue");
    CHECK(root.inlet->address().toString() == "audio:/out/cue");
    CHECK(stack.currentIndex() == start + 2);

    // Nor when they are typed.
    for(const auto& [typed, address] :
        {std::pair{"audio:/in/main", "audio:/out/cue"},
         std::pair{"audio:/out/main", "audio:/out/main"}})
    {
      combo->setEditText(typed);
      QKeyEvent enter{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
      QApplication::sendEvent(combo->lineEdit(), &enter);
      settle();
      CHECK(root.outlet->address().toString() == address);
      CHECK(QString{address}.endsWith(combo->currentText()));
    }

    // The audio device is not added to the explorer for that.
    CHECK(!shownInExplorer(doc->context().plugin<Explorer::DeviceDocumentPlugin>()));
    delete item;
  });
}

TEST_CASE("A level meter recovers from any value", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    score::LevelMeter meter;
    meter.resize(40, 200);
    meter.setScaleVisible(false);
    auto top_lit = [&] {
      const auto img = meter.grab().toImage();
      const auto c = img.pixelColor(img.width() / 2, img.height() / 8);
      return c.red() > 150;
    };
    using Channel = score::LevelMeter::Channel;
    const Channel loud{.peak = std::numeric_limits<float>::infinity(), .rms = 1.f};
    const Channel silence{};
    meter.setLevels({&loud, 1});
    CHECK(meter.anyClipped());
    CHECK(top_lit());
    for(int i = 0; i < 12; i++)
    {
      QThread::msleep(100);
      meter.setLevels({&silence, 1});
    }
    // 20 dB per second: the bar left the top of the scale.
    CHECK(!top_lit());

    auto press = [&](Qt::MouseButton b) {
      QMouseEvent e{QEvent::MouseButtonPress, QPointF{5., 50.}, QPointF{5., 50.}, b, b,
                    Qt::NoModifier};
      QApplication::sendEvent(&meter, &e);
    };
    press(Qt::RightButton);
    CHECK(meter.anyClipped());
    press(Qt::LeftButton);
    CHECK(!meter.anyClipped());
  });
}

TEST_CASE("Reconnecting an audio device that is connected changes nothing", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    const State::Address bus{"audio", {"gone"}};
    Device::FullAddressSettings s;
    s.address = bus;
    s.extendedAttributes["audio-kind"] = std::string{"virtual"};
    s.extendedAttributes["audio-channels"] = 2;
    dev->addAddress(s);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, dev->settings()});
    settle();
    REQUIRE(Device::try_getNodeFromAddress(plug.rootNode(), bus));

    auto w = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(w);
    Device::Node* node{};
    for(auto& n : plug.rootNode())
      if(n.is<Device::DeviceSettings>()
         && n.get<Device::DeviceSettings>().name == "audio")
        node = &n;
    REQUIRE(node);
    w->view()->setSelectedIndex(w->model()->modelIndexFromNode(*node, 0));
    settle();
    QAction* reconnect{};
    for(auto act : w->findChildren<QAction*>())
      if(act->text() == QObject::tr("Reconnect"))
        reconnect = act;
    REQUIRE(reconnect);
    reconnect->setEnabled(true);
    REQUIRE(w->view()->selectedIndexes().size() == 1);
    reconnect->trigger();
    CHECK(ossia::net::find_node(dev->getDevice()->get_root_node(), "/gone"));

    // The nodes of that time do not come back with a later reconnection.
    dev->removeNode(bus);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    const auto running = audio;
    audio.reset();
    dev->reconnect();
    audio = running;
    dev->reconnect();
    CHECK(!ossia::net::find_node(dev->getDevice()->get_root_node(), "/gone"));
  });
}

TEST_CASE("The cue bus says what it is for and cannot be removed", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = portStrip(*mixer, "/out/cue");
    REQUIRE(strip);
    auto title = titleOf(*strip, "/out/cue");
    REQUIRE(title);
    CHECK(title->whatsThis().contains("metronome"));

    bool seen = false;
    bool removable = true;
    QTimer::singleShot(0, [&] {
      if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
      {
        for(auto act : menu->actions())
          if(act->text() == QObject::tr("Remove"))
          {
            seen = true;
            removable = act->isEnabled();
          }
        menu->close();
      }
    });
    QContextMenuEvent ev{QContextMenuEvent::Mouse, QPoint{5, 5}, strip->mapToGlobal(QPoint{5, 5})};
    QApplication::sendEvent(strip, &ev);
    settle();

    CHECK(seen);
    CHECK(!removable);
  });
}

namespace
{
//! Opens the menu at a place of a widget and triggers an entry of it. Whether a
//! menu opened.
bool chooseInMenu(QWidget& w, QPoint at, const QString& submenu, const QString& entry)
{
  bool shown = false;
  QTimer::singleShot(0, &w, [&] {
    auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    if(!menu)
      return;
    shown = true;
    for(auto act : menu->actions())
    {
      if(!submenu.isEmpty() && act->text() == submenu && act->menu())
      {
        for(auto sub : act->menu()->actions())
          if(sub->text() == entry)
            sub->trigger();
      }
      else if(submenu.isEmpty() && act->text() == entry)
      {
        act->trigger();
      }
    }
    menu->close();
  });
  QContextMenuEvent ev{QContextMenuEvent::Mouse, at, w.mapToGlobal(at)};
  QApplication::sendEvent(&w, &ev);
  settle();
  return shown;
}
}

TEST_CASE("The buses have the order of the routing window", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    for(int i = 0; i < 2; i++)
      Audio::addBus(doc->context());
    settle();
    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    int x = -1;
    const auto buses = Audio::buses(doc->context());
    REQUIRE(buses.size() == 3);
    for(const auto& bus : buses)
    {
      auto strip = portStrip(*mixer, '/' + bus.address.path.join('/'));
      REQUIRE(strip);
      strip->parentWidget()->layout()->activate();
      CHECK(strip->x() > x);
      x = strip->x();
    }
  });
}

TEST_CASE("The strips of the ports that stay are kept", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    const QPointer cue = portStrip(*mixer, "/out/cue");
    const QPointer master = portStrip(*mixer, "/out/main");
    REQUIRE(cue);
    REQUIRE(master);

    const auto bus = Audio::addBus(doc->context());
    settle();
    CHECK(cue);
    CHECK(master);
    CHECK(portStrip(*mixer, "/out/cue") == cue);
    const QPointer added = portStrip(*mixer, "/bus");
    REQUIRE(added);

    auto routes = Audio::buses(doc->context()).back().settings;
    routes.outputs = {1, 0};
    Audio::changeBus(doc->context(), bus, routes);
    settle();
    CHECK(added);

    Audio::renameBus(doc->context(), bus, "fx");
    settle();
    CHECK(portStrip(*mixer, "/fx"));
    CHECK(!portStrip(*mixer, "/bus"));

    Audio::removeBus(doc->context(), {bus.device, {"fx"}});
    settle();
    CHECK(!portStrip(*mixer, "/fx"));
    CHECK(cue);
  });
}

TEST_CASE("What the menus and tabs of the mixer change", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& root = score::test::base_interval(*doc);
    CommandDispatcher<>{doc->context().commandStack}.submit<Scenario::Command::SetBus>(
        doc->context().model<Scenario::ScenarioDocumentModel>(), root, true);
    settle();
    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto group = groupStrip(*mixer, root.metadata().getName());
    auto cue = portStrip(*mixer, "/out/cue");
    auto master = portStrip(*mixer, "/out/main");
    REQUIRE(group);
    REQUIRE(cue);
    REQUIRE(master);

    SECTION("the width is that of the strips, not of the master")
    {
      const int wide = master->width();
      const int normal = cue->minimumWidth();
      REQUIRE(
          chooseInMenu(*cue, {5, 5}, QObject::tr("Strip width"), QObject::tr("Narrow")));
      CHECK(cue->minimumWidth() < normal);
      CHECK(master->minimumWidth() == wide);
      chooseInMenu(*cue, {5, 5}, QObject::tr("Strip width"), QObject::tr("Normal"));
    }

    SECTION("a right click on the balance does not open the menu of the strip")
    {
      auto pan = slider(*group, false);
      REQUIRE(pan);
      CHECK(!chooseInMenu(*pan, {5, 5}, {}, {}));
      CHECK(chooseInMenu(*group, {5, 5}, {}, {}));
    }

    SECTION("the balance is typed from the keyboard")
    {
      auto pan = slider(*group, false);
      REQUIRE(pan);
      QKeyEvent enter{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
      QApplication::sendEvent(pan, &enter);
      auto popup = openPopup();
      REQUIRE(popup);
      popup->close();
    }

    SECTION("the channel gains of a wide group")
    {
      CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetPan>(
          *root.outlet, ossia::pan_weight(200, 0.5));
      const auto gains = [&] {
        std::vector<QWidget*> res;
        for(auto w : QApplication::topLevelWidgets())
          if(w->isVisible() && w->windowTitle().contains(root.metadata().getName())
             && w->findChild<QScrollArea*>() && w->windowFlags() & Qt::Tool)
            if(w != mixer->window())
              res.push_back(w);
        return res;
      };
      for(int i = 0; i < 2; i++)
        REQUIRE(chooseInMenu(*group, {5, 5}, {}, QObject::tr("Channel gains...")));
      REQUIRE(gains().size() == 1);
      auto w = gains().front();
      CHECK(w->width() <= w->screen()->availableSize().width());
      CHECK(w->findChildren<score::DoubleSlider*>().size() == 200);

      // Closing it while a fader is held ends the edit.
      auto& stack = doc->commandStack();
      const int start = stack.currentIndex();
      auto fader = w->findChildren<score::DoubleSlider*>().front();
      mouse(*fader, QEvent::MouseButtonPress, {5., 50.});
      mouse(*fader, QEvent::MouseMove, {5., 40.});
      CHECK(root.outlet->pan()[0] != 0.5);
      w->close();
      CHECK(stack.currentIndex() == start + 1);
      stack.undo();
      CHECK(root.outlet->pan()[0] == 0.5);
    }

    SECTION("a section that unfolds has the height of its strips")
    {
      for(QWidget* w = mixer; w; w = w->parentWidget())
        w->show();
      settle();
      auto scroll = mixer->findChild<QScrollArea*>();
      REQUIRE(scroll);
      QAbstractButton* tab{};
      for(auto b : mixer->findChildren<QAbstractButton*>())
        if(b->isCheckable() && b->text() == QObject::tr("Groups"))
          tab = b;
      REQUIRE(tab);
      REQUIRE(tab->isChecked());
      const int height = scroll->minimumHeight();
      tab->click();
      settle();
      CHECK(scroll->minimumHeight() < height);
      tab->click();
      settle();
      CHECK(scroll->minimumHeight() == height);
    }
  });
}
