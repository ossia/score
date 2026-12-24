#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/Commands/Remove.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/AudioRouting.hpp>
#include <Audio/RoutingMatrix.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QScrollBar>
#include <QSpinBox>
#include <QTableView>
#include <QTimer>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
using Audio::RoutingMatrix;
using Audio::unrouted;

using D = RoutingMatrix::Direction;

std::vector<RoutingMatrix::Bus> twoBuses()
{
  Audio::BusSettings a{.outputs = {0, 1}};
  Audio::BusSettings b;
  b.channels = 3;
  return {{"a", a}, {"b", b}};
}

ossia::virtual_audio_parameter*
findBus(Dataflow::AudioDevice& dev, const std::string& path)
{
  auto node = ossia::net::find_node(dev.getDevice()->get_root_node(), path);
  return node ? dynamic_cast<ossia::virtual_audio_parameter*>(node->get_parameter())
              : nullptr;
}

Device::AddressSettings
portSettings(const QString& name, const std::string& kind, ossia::audio_mapping m)
{
  Device::AddressSettings s;
  s.name = name;
  s.extendedAttributes["audio-kind"] = kind;
  s.extendedAttributes["audio-channels"] = int(m.size());
  s.extendedAttributes["audio-mapping"] = std::move(m);
  return s;
}

//! An engine as opened on a card: only its channels matter here.
struct OpenedEngine final : ossia::audio_engine
{
  OpenedEngine(int inputs, int outputs)
  {
    effective_inputs = inputs;
    effective_outputs = outputs;
  }
  bool running() const override { return false; }
  void stop() override { }
};

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}
}

TEST_CASE("The routing matrix routes buses", "[audio][routing]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    using map = ossia::int_vector;
    RoutingMatrix m{RoutingMatrix::Edition::Buses};
    m.setCardChannels(2, 4);
    m.setBuses(twoBuses());
    auto in = [&](int bus) { return m.buses()[bus].settings.inputs; };
    auto out = [&](int bus) { return m.buses()[bus].settings.outputs; };
    REQUIRE(m.grid(D::FromCard)->model()->columnCount() == 2);
    REQUIRE(m.grid(D::ToCard)->model()->columnCount() == 4);
    REQUIRE(m.grid(D::ToCard)->model()->rowCount() == 2);

    SECTION("a click routes a whole bus, a second one takes it away")
    {
      m.click(D::ToCard, 1, 0);
      CHECK(out(1) == map{0, 1, 2});
      CHECK(out(0) == map{0, 1});
      m.click(D::ToCard, 1, 2);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
    }

    SECTION("the channels past the last one of the card go nowhere")
    {
      m.click(D::ToCard, 1, 2);
      CHECK(out(1) == map{2, 3, unrouted});
    }

    SECTION("both sides of a bus are independent")
    {
      m.click(D::FromCard, 0, 0);
      CHECK(in(0) == map{0, 1});
      CHECK(out(0) == map{0, 1});
      m.clear(D::ToCard, 0);
      CHECK(in(0) == map{0, 1});
      CHECK(out(0) == map{unrouted, unrouted});
    }

    SECTION("an unfolded bus routes its channels one by one")
    {
      m.setUnfolded(1, true);
      REQUIRE(m.grid(D::ToCard)->model()->rowCount() == 5);
      m.click(D::ToCard, 3, 3);
      CHECK(out(1) == map{unrouted, 3, unrouted});
      m.click(D::ToCard, 3, 0);
      CHECK(out(1) == map{unrouted, 0, unrouted});
      m.click(D::ToCard, 3, 0);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
    }

    SECTION("with a handler, a gesture is asked for, not applied")
    {
      std::vector<std::pair<int, Audio::BusSettings>> asked;
      m.onChange = [&](int bus, const Audio::BusSettings& s) { asked.push_back({bus, s}); };
      m.click(D::ToCard, 1, 1);
      REQUIRE(asked.size() == 1);
      CHECK(asked[0].first == 1);
      CHECK(asked[0].second.outputs == map{1, 2, 3});
      CHECK(out(1) == map{unrouted, unrouted, unrouted});

      m.clear(D::ToCard, 1);
      CHECK(asked.size() == 1);
    }

    SECTION("a route to an output the card lacks shows, and can be taken away")
    {
      m.setCardChannels(2, 1);
      auto model = m.grid(D::ToCard)->model();
      REQUIRE(model->columnCount() == 2);
      CHECK(!model->headerData(0, Qt::Horizontal, Qt::ForegroundRole).isValid());
      CHECK(model->headerData(1, Qt::Horizontal, Qt::ForegroundRole).isValid());
      m.click(D::ToCard, 1, 1);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
      m.click(D::ToCard, 0, 1);
      CHECK(out(0) == map{unrouted, unrouted});
      CHECK(model->columnCount() == 1);
    }

    SECTION("the channels the card does not have open are dimmed, and can be routed")
    {
      auto model = m.grid(D::ToCard)->model();
      const auto dimmed = [&](int column) {
        return model->headerData(column, Qt::Horizontal, Qt::ForegroundRole).isValid();
      };
      const auto shade = [&](int column) {
        const auto g = m.grid(D::ToCard);
        const auto img = g->viewport()->grab().toImage();
        const auto c = QRectF(g->visualRect(model->index(0, column))).center();
        const auto dpr = img.devicePixelRatio();
        return img.pixel(int((c.x() + 6) * dpr), int((c.y() + 5) * dpr));
      };
      m.setBuses({{"a", {.outputs = {0, 3}}}});
      m.resize(1000, 200);
      m.show();
      QCoreApplication::processEvents();
      CHECK(!dimmed(3));
      CHECK(shade(0) == shade(3));

      m.setOpenChannels(2, 2);
      CHECK(model->columnCount() == 4);
      CHECK(!dimmed(1));
      CHECK(dimmed(2));
      CHECK(dimmed(3));
      CHECK(shade(0) != shade(3));
      CHECK(!m.grid(D::FromCard)
                 ->model()
                 ->headerData(1, Qt::Horizontal, Qt::ForegroundRole)
                 .isValid());

      m.clear(D::ToCard, 0);
      m.click(D::ToCard, 0, 2);
      CHECK(out(0) == map{2, 3});

      m.setCardChannels(2, 64);
      m.setOpenChannels(2, 12);
      m.setFoldOpen(D::ToCard, 0, false);
      CHECK(!dimmed(1)); // 9-16
      CHECK(dimmed(2));
      m.setOpenChannels(2, 0);
      CHECK(dimmed(0));
    }

    SECTION("with the mouse and the keyboard")
    {
      m.resize(m.sizeHint());
      m.show();
      auto g = m.grid(D::ToCard);
      const auto pos = QPointF(g->visualRect(g->model()->index(1, 1)).center());
      QMouseEvent press{QEvent::MouseButtonPress, pos, g->viewport()->mapToGlobal(pos),
                        Qt::LeftButton,           Qt::LeftButton, Qt::NoModifier};
      QCoreApplication::sendEvent(g->viewport(), &press);
      CHECK(out(1) == map{1, 2, 3});
      CHECK(m.currentBus() == 1);
      QKeyEvent space{QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier};
      QCoreApplication::sendEvent(g, &space);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
    }

    SECTION("the channels of a large card are folded")
    {
      m.setCardChannels(2, 1024);
      auto grid = m.grid(D::ToCard);
      auto model = grid->model();
      const auto header = [&](int column) {
        return model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
      };
      const auto cell = [&](int row, int column) {
        return model->index(row, column).data().toString();
      };
      const auto click = [&](int row, int column) {
        const auto idx = model->index(row, column);
        grid->scrollTo(idx);
        const auto pos = QPointF(grid->visualRect(idx).center());
        QMouseEvent press{
            QEvent::MouseButtonPress,
            pos,
            grid->viewport()->mapToGlobal(pos),
            Qt::LeftButton,
            Qt::LeftButton,
            Qt::NoModifier};
        QCoreApplication::sendEvent(grid->viewport(), &press);
      };
      m.resize(1200, 300);
      m.show();
      REQUIRE(model->columnCount() == 16);
      CHECK(header(0) == "1–64");
      CHECK(header(15) == "961–1024");
      auto labels = m.grid(D::ToCard)->horizontalHeader();
      for(int c = 0; c < labels->count(); c++)
        CHECK(labels->sectionSize(c) >= labels->sectionSizeHint(c));
      CHECK(cell(0, 0) == "1–2");

      // From the first channel of the column, and past its end.
      auto wide = twoBuses();
      wide[1].settings.channels = 100;
      m.setBuses(wide);
      click(1, 2);
      CHECK(out(1)[0] == 128);
      CHECK(out(1)[99] == 227);
      CHECK(cell(1, 2) == "129–192");
      CHECK(cell(1, 3) == "193–228");
      click(1, 3);
      CHECK(out(1) == map(100, unrouted));

      auto sparse = twoBuses();
      sparse[1].settings.outputs = {0, 63, unrouted};
      m.setBuses(sparse);
      CHECK(cell(1, 0) == "2/64");
      CHECK(model->index(1, 0).data(Qt::ToolTipRole).toString().endsWith(" 1, 64"));
      m.setBuses(wide);

      m.setFoldOpen(D::ToCard, 2, true);
      REQUIRE(model->columnCount() == 16 + 63);
      CHECK(header(1) == "65–128");
      CHECK(header(2) == "129");
      CHECK(header(66) == "193–256");
      click(1, 5);
      CHECK(out(1)[0] == 131);
      m.setFoldOpen(D::ToCard, 40, false);
      REQUIRE(model->columnCount() == 16);
      CHECK(cell(1, 2) == "132–192");

      // One channel needs to know which: its column unfolds.
      m.setBuses(twoBuses());
      m.setUnfolded(1, true);
      click(2, 15);
      CHECK(model->columnCount() == 16 + 63);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
      click(2, 78);
      CHECK(out(1) == map{1023, unrouted, unrouted});

      // It opens on what the current bus is routed to.
      m.setCurrentBus(1);
      grid->horizontalScrollBar()->setValue(0);
      const auto last = [&] { return grid->visualRect(model->index(1, 78)); };
      CHECK(!grid->viewport()->rect().intersects(last()));
      m.hide();
      m.show();
      CHECK(grid->viewport()->rect().contains(last()));

      m.setCardChannels(2, 8);
      CHECK(grid->columnWidth(0) == grid->columnWidth(7));
    }

    SECTION("the folds are those of the card")
    {
      const auto header = [&](int column) {
        return m.grid(D::ToCard)
            ->model()
            ->headerData(column, Qt::Horizontal, Qt::DisplayRole)
            .toString();
      };
      m.setCardChannels(2, 128);
      CHECK(header(0) == "1");
      m.setCardChannels(2, 1024);
      CHECK(header(0) == "1–64");
      m.setCardChannels(2, 33);
      CHECK(header(8) == "9–16");
      CHECK(header(11) == "33");
      CHECK(!m.grid(D::ToCard)
                 ->model()
                 ->headerData(11, Qt::Horizontal, Qt::ToolTipRole)
                 .toString()
                 .contains('\n'));
    }

    SECTION("the folds with the keyboard")
    {
      m.setCardChannels(2, 1024);
      m.setUnfolded(1, true);
      auto grid = m.grid(D::ToCard);
      const auto key = [&](Qt::Key k) {
        QKeyEvent e{QEvent::KeyPress, k, Qt::NoModifier};
        QApplication::sendEvent(grid, &e);
      };
      grid->setCurrentIndex(grid->model()->index(3, 15));
      key(Qt::Key_Space);
      CHECK(grid->model()->columnCount() == 16 + 63);
      CHECK(grid->currentIndex() == grid->model()->index(3, 15));
      key(Qt::Key_Space);
      CHECK(out(1) == map{unrouted, 960, unrouted});
      key(Qt::Key_Minus);
      CHECK(grid->model()->columnCount() == 16);
      CHECK(grid->currentIndex() == grid->model()->index(3, 15));
      key(Qt::Key_Plus);
      CHECK(grid->model()->columnCount() == 16 + 63);
    }

    SECTION("a double click on a folded channel only unfolds it")
    {
      m.setCardChannels(2, 1024);
      m.setUnfolded(1, true);
      m.resize(1200, 300);
      m.show();
      auto grid = m.grid(D::ToCard);
      const auto pos = QPointF(grid->visualRect(grid->model()->index(2, 3)).center());
      for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonDblClick})
      {
        QMouseEvent e{type,
                      pos,
                      grid->viewport()->mapToGlobal(pos),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::NoModifier};
        QApplication::sendEvent(grid->viewport(), &e);
      }
      CHECK(grid->model()->columnCount() == 16 + 63);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
    }

    SECTION("another card keeps the bus and the name being typed")
    {
      m.show();
      m.editName(1);
      const QPointer editor = m.findChild<QLineEdit*>();
      REQUIRE(editor);
      m.setCardChannels(2, 64);
      spin(20);
      CHECK(editor);
      CHECK(m.currentBus() == 1);
    }

    SECTION("a right click under the buses is not for the current one")
    {
      m.resize(600, 400);
      m.show();
      m.setCurrentBus(0);
      int removed = -1;
      m.onRemove = [&](int bus) { removed = bus; };
      QTableView* table{};
      for(auto v : m.findChildren<QTableView*>())
        if(v != m.grid(D::FromCard) && v != m.grid(D::ToCard))
          table = v;
      REQUIRE(table);
      const auto menuAt = [&](QPoint at) {
        bool shown = false;
        QTimer::singleShot(0, &m, [&] {
          if(auto menu = QApplication::activePopupWidget())
          {
            shown = true;
            menu->close();
          }
        });
        QContextMenuEvent e{
            QContextMenuEvent::Mouse, at, table->viewport()->mapToGlobal(at)};
        QApplication::sendEvent(table->viewport(), &e);
        spin(20);
        return shown;
      };
      CHECK(!menuAt(table->viewport()->rect().bottomLeft() + QPoint{40, -5}));
      CHECK(menuAt(table->visualRect(table->model()->index(1, 0)).center()));
      CHECK(removed == -1);
    }

    SECTION("a card of up to 32 channels shows them all")
    {
      m.setCardChannels(2, 32);
      CHECK(m.grid(D::ToCard)->model()->columnCount() == 32);
      m.setCardChannels(2, 64);
      CHECK(m.grid(D::ToCard)->model()->columnCount() == 8 + 7);
    }

    SECTION("the current bus stays when others come and go")
    {
      m.setCurrentBus(1);
      auto buses = twoBuses();
      buses.insert(buses.begin(), {"c", {}});
      m.setBuses(buses);
      CHECK(m.currentBus() == 2);
    }
  });
}

TEST_CASE("Each routing edit is one undo step", "[audio][routing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& stack = doc->commandStack();
    auto& plug = dctx.plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    REQUIRE(dev->getProtocol());

    // The device is not in the explorer yet: its buses still show.
    REQUIRE(Audio::buses(dctx).size() == 1);
    const State::Address cue{"audio", {"out", "cue"}};
    CHECK(Audio::buses(dctx)[0].address == cue);

    SECTION("changing one shows the device")
    {
      auto s = Audio::buses(dctx)[0].settings;
      s.outputs = {1, 0};
      Audio::changeBus(dctx, cue, s);
      CHECK(stack.currentIndex() == 1);
      CHECK(Audio::buses(dctx)[0].settings.outputs == ossia::int_vector{1, 0});
      CHECK(findBus(*dev, "/out/cue")->output_mapping == ossia::audio_mapping{1, 0});
    }

    SECTION("a redo finds the bus on a card with other channels")
    {
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
      const auto running = audio;
      audio = std::make_shared<OpenedEngine>(2, 2);
      dev->reconnect();
      auto s = Audio::buses(dctx)[0].settings;
      s.outputs = {1, 0};
      Audio::changeBus(dctx, cue, s);
      stack.undo();
      audio = std::make_shared<OpenedEngine>(2, 4);
      dev->reconnect();
      stack.redo();
      REQUIRE(Audio::buses(dctx).size() == 1);
      CHECK(Audio::buses(dctx)[0].address == cue);
      CHECK(Audio::buses(dctx)[0].settings.outputs == ossia::int_vector{1, 0});
      for(const QString name : {"1", "2", "3", "4", "cue"})
      {
        INFO(name.toStdString());
        CHECK(Device::try_getNodeFromAddress(
            plug.rootNode(), State::Address{"audio", {"out", name}}));
      }
      audio = running;
      dev->reconnect();
    }

    SECTION("the buses of a device that is not in the explorer")
    {
      const auto bus = Audio::addBus(dctx);
      const auto shown = [&] {
        return Device::try_getNodeFromAddress(
            plug.rootNode(), State::Address{"audio", {}});
      };
      auto hide = [&] {
        auto node = shown();
        REQUIRE(node);
        CommandDispatcher<>{dctx.commandStack}.submit(
            new Explorer::Command::Remove{plug, *node});
        REQUIRE(!shown());
      };
      hide();
      REQUIRE(Audio::buses(dctx).size() == 2);
      const int start = stack.currentIndex();
      Audio::renameBus(dctx, bus, "fx");
      CHECK(stack.currentIndex() == start + 1);
      const State::Address fx{"audio", {"fx"}};
      REQUIRE(Audio::buses(dctx).size() == 2);
      CHECK(Audio::buses(dctx)[1].address == fx);

      hide();
      Audio::removeBus(dctx, fx);
      CHECK(Audio::buses(dctx).size() == 1);
      stack.undo();
      CHECK(Audio::buses(dctx).size() == 2);
    }

    SECTION("a name in use is refused when no card is open")
    {
      const auto first = Audio::addBus(dctx);
      const auto second = Audio::addBus(dctx);
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
      const auto running = audio;
      audio.reset();
      dev->reconnect();
      const int start = stack.currentIndex();
      Audio::renameBus(dctx, first, second.path.back());
      CHECK(stack.currentIndex() == start);
      CHECK(Audio::buses(dctx).size() == 3);
      audio = running;
      dev->reconnect();
    }

    SECTION("a fader records what the user asked, not what an automation left")
    {
      const auto bus = Audio::addBus(dctx);
      ossia::audio_parameter* p = findBus(*dev, "/bus");
      REQUIRE(p);
      Audio::PortGainGesture gesture;
      gesture.change(*p, 0.5);
      p->push_value(0.25f);
      gesture.end(dctx, *p);
      stack.undo();
      CHECK(p->gain() == 1.);
      stack.redo();
      CHECK(p->gain() == 0.5);
    }

    SECTION("adding, renaming, routing, removing")
    {
      const auto first = Audio::addBus(dctx);
      const auto second = Audio::addBus(dctx);
      CHECK(first == State::Address{"audio", {"bus"}});
      CHECK(second != first);
      CHECK(stack.currentIndex() == 2);
      REQUIRE(findBus(*dev, "/bus"));
      CHECK(Audio::buses(dctx).size() == 3);
      CHECK(Audio::buses(dctx)[0].address == cue);

      // A name in use, or one the card's channels are under, is refused.
      Audio::renameBus(dctx, first, second.path.back());
      Audio::renameBus(dctx, first, "out");
      CHECK(stack.currentIndex() == 2);
      auto& outlet = *score::test::base_interval(*doc).outlet;
      outlet.setAddress(State::AddressAccessor{first});
      Audio::renameBus(dctx, first, "fx");
      CHECK(outlet.address().address == State::Address{"audio", {"fx"}});
      stack.undo();
      CHECK(outlet.address().address == first);
      stack.redo();
      CHECK(outlet.address().address == State::Address{"audio", {"fx"}});
      CHECK(stack.currentIndex() == 3);
      const State::Address fx{"audio", {"fx"}};
      auto* p = findBus(*dev, "/fx");
      REQUIRE(p);
      CHECK(!findBus(*dev, "/bus"));

      Audio::BusSettings s;
      s.inputs = {0, unrouted};
      s.outputs = {unrouted, 0};
      Audio::changeBus(dctx, fx, s);
      CHECK(stack.currentIndex() == 4);
      CHECK(findBus(*dev, "/fx") == p);
      CHECK(p->input_mapping[0] == 0);
      CHECK(p->output_mapping[0] == unrouted);
      CHECK(p->output_mapping[1] == 0);
      spin(100);

      stack.undo();
      CHECK(p->input_mapping.empty());
      CHECK(p->output_mapping.empty());
      stack.redo();
      CHECK(p->output_mapping[1] == 0);

      Audio::removeBus(dctx, fx);
      CHECK(!findBus(*dev, "/fx"));
      stack.undo();
      REQUIRE(findBus(*dev, "/fx"));
      CHECK(findBus(*dev, "/fx")->output_mapping[1] == 0);
    }
  });
}

TEST_CASE("The routing window follows the document", "[audio][routing][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    const auto bus = Audio::addBus(dctx);
    Audio::showAudioRouting(dctx, bus);
    auto window = [] {
      QWidget* res{};
      for(auto w : QApplication::topLevelWidgets())
        if(w->objectName() == "AudioRouting" && w->isVisible())
          res = w;
      return res;
    };
    REQUIRE(window());
    auto m = window()->findChildren<QTableView*>().front()->parentWidget();
    auto matrix = dynamic_cast<RoutingMatrix*>(m);
    REQUIRE(matrix);
    REQUIRE(matrix->buses().size() == 2);
    CHECK(matrix->currentBus() == 1);

    // Asking again shows the same window.
    auto w = window();
    Audio::showAudioRouting(dctx, {"audio", {"out", "cue"}});
    CHECK(window() == w);
    CHECK(matrix->currentBus() == 0);

    matrix->click(D::ToCard, 1, 0);
    CHECK(Audio::buses(dctx)[1].settings.outputs == ossia::int_vector{0, 1});
    doc->commandStack().undo();
    spin(50);
    CHECK(matrix->buses()[1].settings.outputs == ossia::int_vector{unrouted, unrouted});
    // The click that ends the typing of a name routes that bus.
    matrix->onRename(1, "fx");
    matrix->click(D::ToCard, 1, 0);
    REQUIRE(Audio::buses(dctx)[1].address == State::Address{"audio", {"fx"}});
    CHECK(Audio::buses(dctx)[1].settings.outputs == ossia::int_vector{0, 1});
    doc->commandStack().undo();
    doc->commandStack().undo();
    spin(50);

    // The outputs asked for that the engine did not open are dimmed.
    {
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
      auto& set = ctx.settings<Audio::Settings::Model>();
      auto dev = dctx.plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
      REQUIRE(dev);
      const auto running = audio;
      const int saved = set.getDefaultOut();
      const auto dimmed = [&](int column) {
        return matrix->grid(D::ToCard)
            ->model()
            ->headerData(column, Qt::Horizontal, Qt::ForegroundRole)
            .isValid();
      };
      set.setDefaultOut(4);
      audio = std::make_shared<OpenedEngine>(0, 2);
      dev->reconnect();
      spin(50);
      CHECK(matrix->cardChannels(D::ToCard) == 4);
      CHECK(!dimmed(1));
      CHECK(dimmed(2));
      audio = std::make_shared<OpenedEngine>(0, 4);
      dev->reconnect();
      spin(50);
      CHECK(!dimmed(2));
      set.setDefaultOut(saved);
      audio = running;
      dev->reconnect();
      spin(50);
    }

    // Delete on a channel of a bus is not for the whole bus.
    matrix->setUnfolded(1, true);
    QTableView* table{};
    for(auto v : matrix->findChildren<QTableView*>())
      if(v != matrix->grid(D::ToCard) && v != matrix->grid(D::FromCard))
        table = v;
    REQUIRE(table);
    table->setCurrentIndex(table->model()->index(2, 0));
    QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
    QApplication::sendEvent(table, &del);
    CHECK(Audio::buses(dctx).size() == 2);
    table->setCurrentIndex(table->model()->index(1, 0));
    QApplication::sendEvent(table, &del);
    CHECK(Audio::buses(dctx).size() == 1);
    doc->commandStack().undo();
    spin(50);

    doc->commandStack().undo();
    spin(50);
    CHECK(matrix->buses().size() == 1);

    // The metronome's bus stays.
    matrix->setCurrentBus(0);
    int removes = 0;
    for(auto b : w->findChildren<QToolButton*>())
    {
      if(b->toolTip() != QObject::tr("Remove the bus"))
        continue;
      removes++;
      CHECK(!b->isEnabled());
    }
    CHECK(removes == 1);

    QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QApplication::sendEvent(w, &esc);
    spin(50);
    CHECK(!window());
  });
}

TEST_CASE("The port dialog keeps what it does not edit", "[audio][routing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        dctx.plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto proto
        = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
    REQUIRE(proto);

    auto edit = [&](const Device::AddressSettings& s) {
      std::unique_ptr<Device::AddressDialog> dial{
          proto->makeEditAddressDialog(s, *dev, dctx, nullptr)};
      REQUIRE(dial);
      return dial->getSettings();
    };

    auto out = portSettings("pa", "out", {unrouted, 1});
    out.extendedAttributes["audio-gain"] = 0.5;
    auto res = edit(out);
    CHECK(
        ossia::any_cast<ossia::audio_mapping>(res.extendedAttributes.at("audio-mapping"))
        == ossia::audio_mapping{unrouted, 1});
    CHECK(ossia::any_cast<double>(res.extendedAttributes.at("audio-gain")) == 0.5);

    res = edit(portSettings("wide", "out", {0, 999}));
    CHECK(
        ossia::any_cast<ossia::audio_mapping>(res.extendedAttributes.at("audio-mapping"))
        == ossia::audio_mapping{0, 999});

    Device::AddressSettings virt;
    virt.name = "bus";
    virt.extendedAttributes["audio-kind"] = std::string{"virtual"};
    virt.extendedAttributes["audio-channels"] = 4;
    res = edit(virt);
    CHECK(
        ossia::any_cast<std::string>(res.extendedAttributes.at("audio-kind"))
        == "virtual");
    CHECK(ossia::any_cast<int>(res.extendedAttributes.at("audio-channels")) == 4);
    CHECK(!res.extendedAttributes.contains("audio-mapping"));
  });
}

TEST_CASE("Typing a channel count in the port dialog keeps the routes", "[audio][routing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto proto
        = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
    REQUIRE(proto);

    const ossia::audio_mapping eight{7, 6, 5, 4, 3, 2, 1, 0};
    std::unique_ptr<Device::AddressDialog> dial{proto->makeEditAddressDialog(
        portSettings("w", "out", eight), *dev, doc->context(), nullptr)};
    dial->show();
    auto count = dial->findChild<QSpinBox*>();
    REQUIRE(count);
    count->selectAll();
    for(auto [key, text] : {std::pair{Qt::Key_1, "1"}, std::pair{Qt::Key_2, "2"}})
    {
      QKeyEvent press{QEvent::KeyPress, key, Qt::NoModifier, QString::fromLatin1(text)};
      QApplication::sendEvent(count, &press);
    }
    count->interpretText();
    REQUIRE(count->value() == 12);

    auto mapping = [&] {
      return ossia::any_cast<ossia::audio_mapping>(
          dial->getSettings().extendedAttributes.at("audio-mapping"));
    };
    auto twelve = eight;
    twelve.resize(12, unrouted);
    CHECK(mapping() == twelve);

    count->setValue(2);
    CHECK(mapping() == ossia::audio_mapping{7, 6});
  });
}
