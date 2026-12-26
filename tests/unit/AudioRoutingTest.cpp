#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/Commands/Add/AddAddress.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/Commands/Update/UpdateAddressSettings.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/AudioRouting.hpp>
#include <Audio/BusDialog.hpp>
#include <Audio/RoutingMatrix.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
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

constexpr int frames = 64;

//! What the card plays during a tick in which each channel of a bus gets a level.
std::vector<std::vector<float>> playOnCard(
    ossia::audio_protocol& proto, ossia::audio_parameter& bus,
    const std::vector<double>& levels, int outputs)
{
  std::vector<std::vector<float>> card(outputs, std::vector<float>(frames, 1.f));
  std::vector<float*> channels;
  for(auto& c : card)
    channels.push_back(c.data());
  ossia::audio_tick_state tick;
  tick.outputs = channels.data();
  tick.n_out = outputs;
  tick.frames = frames;

  proto.setup_buffers(tick);
  ossia::audio_port port;
  port.set_channels(levels.size());
  for(std::size_t c = 0; c < levels.size(); c++)
    port.channel(c).assign(frames, levels[c]);
  bus.push_value(port);
  proto.finish_tick(tick);
  proto.apply_main_gain(tick);
  proto.clear_buffers();
  return card;
}
}

TEST_CASE("The routing matrix routes buses", "[audio][routing]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    using map = ossia::int_vector;
    RoutingMatrix m;
    m.setCardChannels(2, 4);
    m.setBuses(twoBuses());
    auto in = [&](int bus) { return m.buses()[bus].settings.inputs; };
    auto out = [&](int bus) { return m.buses()[bus].settings.outputs; };
    const auto busTable = [&]() -> QTableView* {
      for(auto v : m.findChildren<QTableView*>())
        if(v != m.grid(D::FromCard) && v != m.grid(D::ToCard))
          return v;
      return nullptr;
    };
    REQUIRE(busTable());
    const auto type = [](auto& editor, const QString& text) {
      editor.selectAll();
      for(const QChar c : text)
      {
        QKeyEvent press{QEvent::KeyPress, 0, Qt::NoModifier, QString{c}};
        QApplication::sendEvent(&editor, &press);
      }
    };
    REQUIRE(m.grid(D::FromCard)->model()->columnCount() == 2);
    REQUIRE(m.grid(D::ToCard)->model()->columnCount() == 4);
    REQUIRE(m.grid(D::ToCard)->model()->rowCount() == 2);

    SECTION("a click routes a whole bus, a second one takes it away")
    {
      m.click(D::ToCard, 1, 0);
      CHECK(out(1) == map{0, 1, 2});
      CHECK(out(0) == map{0, 1});
      m.click(D::ToCard, 1, 0);
      CHECK(out(1) == map{unrouted, unrouted, unrouted});
    }

    SECTION("a click further inside a bus moves it")
    {
      m.click(D::ToCard, 1, 0);
      m.click(D::ToCard, 1, 1);
      CHECK(out(1) == map{1, 2, 3});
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
      m.click(D::ToCard, 1, 128);
      CHECK(out(1)[0] == 128);
      CHECK(out(1)[99] == 227);
      CHECK(cell(1, 2) == "129–192");
      CHECK(cell(1, 3) == "193–228");
      m.clear(D::ToCard, 1);
      CHECK(out(1) == map(100, unrouted));

      // A click on a group shows its channels: it does not route the bus.
      click(1, 2);
      CHECK(model->columnCount() == 16 + 63);
      CHECK(out(1) == map(100, unrouted));
      m.setFoldOpen(D::ToCard, 2, false);
      m.setCurrentBus(1);
      m.showChannel(D::ToCard, 316);
      CHECK(header(grid->currentIndex().column()) == "317");
      CHECK(grid->currentIndex().row() == 1);
      m.setFoldOpen(D::ToCard, grid->currentIndex().column(), false);
      REQUIRE(model->columnCount() == 16);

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
      const QPointer editor = busTable()->viewport()->findChild<QLineEdit*>();
      REQUIRE(editor);
      type(*editor, "xy");
      REQUIRE(editor->text() == "xy");
      m.setCardChannels(2, 64);
      spin(20);
      REQUIRE(editor);
      CHECK(editor->text() == "xy");
      CHECK(m.currentBus() == 1);
    }

    SECTION("other changes to the buses keep what is being typed")
    {
      m.show();
      auto buses = twoBuses();
      buses[0].settings.outputs = {1, 0};

      m.editName(1);
      const QPointer name = busTable()->viewport()->findChild<QLineEdit*>();
      REQUIRE(name);
      type(*name, "xy");
      m.setBuses(buses);
      REQUIRE(name);
      CHECK(name->text() == "xy");
      CHECK(m.buses()[1].name == "b");
      QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      QApplication::sendEvent(name, &esc);
      spin(20);

      busTable()->edit(busTable()->model()->index(1, 1));
      const QPointer count = busTable()->viewport()->findChild<QSpinBox*>();
      REQUIRE(count);
      type(*count, "7");
      REQUIRE(count->value() == 7);
      m.setBuses(twoBuses());
      REQUIRE(count);
      CHECK(count->value() == 7);
      CHECK(m.buses()[1].settings.channels == 3);
    }

    SECTION("a name being typed is that of its bus")
    {
      m.show();
      m.activateWindow();
      for(int i = 0; i < 100 && !m.isActiveWindow(); i++)
        spin(10);
      REQUIRE(m.isActiveWindow());
      std::vector<std::pair<QString, QString>> renamed;
      m.onRename = [&](int bus, const QString& name) {
        renamed.emplace_back(m.buses()[bus].name, name);
      };
      const auto typeName = [&](int bus) {
        m.editName(bus);
        auto name = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        REQUIRE(name);
        REQUIRE(busTable()->isAncestorOf(name));
        type(*name, "xy");
        spin(20);
      };

      // Another order, with as many channels
      std::vector<RoutingMatrix::Bus> buses{{"a", {}}, {"b", {}}};
      m.setBuses(buses);
      typeName(1);
      std::swap(buses[0], buses[1]);
      m.setBuses(buses);
      spin(20);
      busTable()->setFocus();
      spin(20);
      for(const auto& [before, after] : renamed)
        CHECK(before == "b");

      // The button that adds a bus does not take the focus.
      renamed.clear();
      typeName(1);
      m.onAdd = [&] {
        buses.insert(buses.begin(), {"c", {}});
        m.setBuses(buses);
      };
      for(auto b : m.findChildren<QToolButton*>())
        if(b->toolTip() == QObject::tr("Add a bus"))
          b->click();
      REQUIRE(m.buses().size() == 3);
      REQUIRE(renamed.size() == 1);
      CHECK(renamed[0] == std::pair<QString, QString>{"a", "xy"});
    }

    SECTION("a route in a column for several channels that the card lacks")
    {
      m.setCardChannels(2, 2);
      Audio::BusSettings wide, one;
      wide.setChannels(33);
      wide.outputs.resize(33);
      std::iota(wide.outputs.begin(), wide.outputs.end(), 2);
      one.outputs = {7, 1};
      m.setBuses({{"a", wide}, {"b", one}});
      m.setUnfolded(1, true);
      auto grid = m.grid(D::ToCard);
      REQUIRE(grid->model()->columnCount() == 3);
      m.resize(1200, 600);
      m.show();
      spin(20);
      // The first channel of "b"
      const auto at = grid->visualRect(grid->model()->index(2, 2)).center();
      for(const auto t : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
      {
        QMouseEvent e{
            t, QPointF(at), QPointF(grid->viewport()->mapToGlobal(at)), Qt::LeftButton,
            t == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
            Qt::NoModifier};
        QApplication::sendEvent(grid->viewport(), &e);
      }
      CHECK(m.buses()[1].settings.outputs == ossia::int_vector{unrouted, 1});
    }

    SECTION("a name nothing was typed in follows the bus")
    {
      m.show();
      m.editName(1);
      const QPointer name = busTable()->viewport()->findChild<QLineEdit*>();
      REQUIRE(name);
      auto buses = twoBuses();
      buses[1].name = "c";
      m.setBuses(buses);
      REQUIRE(name);
      CHECK(name->text() == "c");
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

    SECTION("an undo finds where a bus was on a card with less channels")
    {
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
      const auto running = audio;
      audio = std::make_shared<OpenedEngine>(2, 8);
      dev->reconnect();
      const auto bus = Audio::addBus(dctx);
      auto out = Device::try_getNodeFromAddress(
          plug.rootNode(), State::Address{"audio", {"out"}});
      REQUIRE(out);
      Device::AddressSettings nested;
      nested.name = "fx";
      Audio::describeBus(nested, {});
      CommandDispatcher<>{dctx.commandStack}.submit(new Explorer::Command::AddAddress{
          plug, Device::NodePath{*out}, InsertMode::AsChild, nested});
      const State::Address fx{"audio", {"out", "fx"}};
      REQUIRE(findBus(*dev, "/out/fx"));

      auto device = Device::try_getNodeFromAddress(
          plug.rootNode(), State::Address{"audio", {}});
      REQUIRE(device);
      CommandDispatcher<>{dctx.commandStack}.submit(
          new Explorer::Command::Remove{plug, *device});
      Audio::removeBus(dctx, fx);
      stack.undo();
      REQUIRE(findBus(*dev, "/out/fx"));

      audio = std::make_shared<OpenedEngine>(2, 2);
      dev->reconnect();
      stack.redo();
      CHECK(!findBus(*dev, "/out/fx"));
      stack.undo();
      CHECK(findBus(*dev, "/out/fx"));
      CHECK(findBus(*dev, "/bus"));
      audio = running;
      dev->reconnect();
    }

    SECTION("an undo in a device that has less addresses than before")
    {
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
      const auto running = audio;
      audio = std::make_shared<OpenedEngine>(2, 8);
      dev->reconnect();
      Audio::addBus(dctx);
      const auto out = [&] {
        return Device::try_getNodeFromAddress(
            plug.rootNode(), State::Address{"audio", {"out"}});
      };
      REQUIRE(out());
      const auto names = [&] {
        QStringList res;
        for(const auto& child : *out())
          res << child.get<Device::AddressSettings>().name;
        return res;
      };
      const auto before = names();
      REQUIRE(before.size() > 4);
      const auto last = before.back();

      CommandDispatcher<>{dctx.commandStack}.submit(
          new Explorer::Command::Remove{
              plug, Device::NodePath{out()->childAt(int(before.size()) - 1)}});
      REQUIRE(names() == before.mid(0, before.size() - 1));
      stack.undo();
      REQUIRE(names() == before);

      // Not a command: the device itself has less of them
      while(out()->childCount() > 3)
        plug.updateProxy.removeNode(
            Device::NodePath{*out()},
            out()->childAt(2).get<Device::AddressSettings>());
      const QStringList less{before[0], before[1], last};
      REQUIRE(names() == less);
      stack.redo();
      CHECK(names() == less.mid(0, 2));
      stack.undo();
      CHECK(names() == less);

      // And its other addresses have moved
      const auto device = Device::try_getNodeFromAddress(
          plug.rootNode(), State::Address{"audio", {}});
      REQUIRE(device);
      const auto position = Device::NodePath{*out()};
      REQUIRE(&device->childAt(0) != out());
      plug.updateProxy.removeNode(
          Device::NodePath{*device},
          device->childAt(0).get<Device::AddressSettings>());
      REQUIRE(!(Device::NodePath{*out()} == position));
      stack.redo();
      CHECK(names() == less.mid(0, 2));
      stack.undo();
      CHECK(names() == less);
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

    SECTION("a bus renamed in the device explorer")
    {
      const auto bus = Audio::addBus(dctx);
      auto& outlet = *score::test::base_interval(*doc).outlet;
      outlet.setAddress(State::AddressAccessor{bus});
      const auto rename = [&](const State::Address& from, const QString& to) {
        auto node = Device::try_getNodeFromAddress(plug.rootNode(), from);
        REQUIRE(node);
        const auto before = node->get<Device::AddressSettings>();
        auto after = before;
        after.name = to;
        if(!plug.explorer().checkAddressEditable(*node->parent(), before, after))
          return false;
        CommandDispatcher<>{dctx.commandStack}.submit(
            Explorer::Command::updateAddress(plug, *node, after));
        return true;
      };
      // What is sent to it follows.
      const State::Address fx{"audio", {"fx"}};
      REQUIRE(rename(bus, "fx"));
      CHECK(findBus(*dev, "/fx"));
      CHECK(outlet.address().address == fx);
      stack.undo();
      CHECK(findBus(*dev, "/bus"));
      CHECK(outlet.address().address == bus);

      // The device needs the cue bus and the channels of the card as they are.
      CHECK(!rename(cue, "click"));
      CHECK(!rename({"audio", {"out", "main"}}, "master"));
    }

    SECTION("renaming a bus moves what is sent to those under it")
    {
      const auto parent = Audio::addBus(dctx);
      auto node = Device::try_getNodeFromAddress(plug.rootNode(), parent);
      REQUIRE(node);
      Device::AddressSettings nested;
      nested.name = "a";
      Audio::describeBus(nested, {});
      CommandDispatcher<>{dctx.commandStack}.submit(new Explorer::Command::AddAddress{
          plug, Device::NodePath{*node}, InsertMode::AsChild, nested});
      REQUIRE(findBus(*dev, "/bus/a"));

      const State::Address before{"audio", {"bus", "a"}}, after{"audio", {"wet", "a"}};
      auto& outlet = *score::test::base_interval(*doc).outlet;
      outlet.setAddress(State::AddressAccessor{before});
      Audio::renameBus(dctx, parent, "wet");
      CHECK(findBus(*dev, "/wet/a"));
      CHECK(outlet.address().address == after);
      stack.undo();
      CHECK(findBus(*dev, "/bus/a"));
      CHECK(outlet.address().address == before);
      stack.redo();
      CHECK(findBus(*dev, "/wet/a"));
      CHECK(outlet.address().address == after);
    }

    SECTION("a name that is refused has a reason")
    {
      CHECK(dev->busNameProblem("fx").isEmpty());
      for(const char* name : {"", "été", "out", "a/b"})
        CHECK(!dev->busNameProblem(QString::fromUtf8(name)).isEmpty());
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

      auto proto
          = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
      REQUIRE(proto);
      const auto nameOf = [](Device::AddressDialog& dial) {
        return dial.findChild<QLineEdit*>({}, Qt::FindDirectChildrenOnly);
      };
      const auto accepts = [&](Device::AddressDialog& dial, const QString& name) {
        nameOf(dial)->setText(name);
        return dial.findChild<QDialogButtonBox*>()
            ->button(QDialogButtonBox::Ok)
            ->isEnabled();
      };
      std::unique_ptr<Device::AddressDialog> add{
          proto->makeAddAddressDialog(*dev, dctx, nullptr)};
      add->setParentAddress({"audio", {}});
      CHECK(nameOf(*add)->text() != first.path.back());
      CHECK(nameOf(*add)->text() != second.path.back());
      CHECK(!accepts(*add, first.path.back()));
      CHECK(accepts(*add, "fx"));

      auto node = Device::try_getNodeFromAddress(plug.rootNode(), first);
      REQUIRE(node);
      std::unique_ptr<Device::AddressDialog> edit{proto->makeEditAddressDialog(
          node->get<Device::AddressSettings>(), *dev, dctx, nullptr)};
      edit->setAddress(first);
      CHECK(!accepts(*edit, second.path.back()));
      CHECK(accepts(*edit, first.path.back()));
      CHECK(accepts(*edit, "fx"));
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

TEST_CASE("A channel of a bus that is not routed is silent", "[audio][routing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    const auto running = audio;
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const auto deviceOf = [](score::Document& d) {
      return static_cast<Dataflow::AudioDevice*>(
          d.context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    };
    auto* dev = deviceOf(*doc);
    REQUIRE(dev);
    audio = std::make_shared<OpenedEngine>(0, 2);
    REQUIRE(dev->reconnect());

    const auto bus = Audio::addBus(doc->context());
    Audio::changeBus(doc->context(), bus, {.outputs = {unrouted, 0}});
    const auto check = [](Dataflow::AudioDevice& d) {
      auto* p = findBus(d, "/bus");
      REQUIRE(p);
      REQUIRE(p->output_mapping == ossia::audio_mapping{unrouted, 0});
      const auto card = playOnCard(*d.getProtocol(), *p, {0.5, 0.25}, 2);
      CHECK(card[0] == std::vector<float>(frames, 0.25f));
      CHECK(card[1] == std::vector<float>(frames, 0.f));
    };
    check(*dev);

    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    auto* rdev = deviceOf(*reloaded);
    REQUIRE(rdev);
    audio = std::make_shared<OpenedEngine>(0, 2);
    REQUIRE(rdev->reconnect());
    check(*rdev);

    audio = running;
    dev->reconnect();
    rdev->reconnect();
  });
}

TEST_CASE("Explorer nodes dropped on an audio port go its way", "[audio][routing][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& stack = doc->commandStack();
    auto& plug = dctx.plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(plug.list().audioDevice());
    CommandDispatcher<>{dctx.commandStack}.submit(new Explorer::Command::LoadDevice{
        plug, plug.list().audioDevice()->settings()});

    auto& root = score::test::base_interval(*doc);
    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto& ports = ctx.interfaces<Process::PortFactoryList>();
    QWidget parent;
    QGraphicsScene scene;

    const auto check = [&](Process::Port& port, const QString& refused,
                           const QString& accepted, auto drop) {
      const auto dropNode = [&](const QString& name) {
        auto node = Device::try_getNodeFromAddress(
            plug.rootNode(), State::Address{"audio", {name, "main"}});
        REQUIRE(node);
        QMimeData mime;
        Mime<Device::NodeList>::Serializer s{mime};
        s.serialize({node});
        drop(mime);
      };
      port.setAddress({});
      const int start = stack.currentIndex();
      dropNode(refused);
      CHECK(port.address().address == State::Address{});
      CHECK(stack.currentIndex() == start);
      dropNode(accepted);
      CHECK(port.address().address == State::Address{"audio", {accepted, "main"}});
      CHECK(stack.currentIndex() == start + 1);
      stack.undo();
      REQUIRE(port.address().address == State::Address{});
    };

    const auto onCombo = [&](Process::Port& port) {
      return [combo = Process::makePortAddressCombo(port, dctx, &parent)](
                 const QMimeData& mime) {
        QDragEnterEvent enter{
            QPoint{5, 5}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
        QApplication::sendEvent(combo, &enter);
        CHECK(enter.isAccepted());
        QDropEvent e{{5., 5.}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
        QApplication::sendEvent(combo, &e);
      };
    };
    const auto onItem = [&](auto& port) {
      auto item = ports.get(port.concreteKey())
                      ->makePortItem(port, presenter->context(), nullptr, &scene);
      scene.addItem(item);
      return [&scene, item](const QMimeData& mime) {
        QGraphicsSceneDragDropEvent e{QEvent::GraphicsSceneDrop};
        e.setMimeData(&mime);
        e.setPossibleActions(Qt::CopyAction);
        e.setDropAction(Qt::CopyAction);
        scene.sendEvent(item, &e);
      };
    };

    {
      INFO("inspector");
      check(*root.outlet, "in", "out", onCombo(*root.outlet));
      check(*root.inlet, "out", "in", onCombo(*root.inlet));
    }
    {
      INFO("port item");
      check(*root.outlet, "in", "out", onItem(*root.outlet));
      check(*root.inlet, "out", "in", onItem(*root.inlet));
    }
  });
}

TEST_CASE(
    "The explorer's address dialogs apply to the address they were opened for",
    "[audio][explorer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& plug = dctx.plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    const auto bus = Audio::addBus(dctx);
    auto* widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    widget->window()->show();
    spin(50);

    const auto nodeAt = [&](const QStringList& path) {
      return Device::try_getNodeFromAddress(
          plug.rootNode(), State::Address{"audio", path});
    };
    const auto select = [&](const QStringList& path) {
      auto node = nodeAt(path);
      REQUIRE(node);
      widget->view()->selectionModel()->setCurrentIndex(
          widget->proxyIndex(plug.explorer().modelIndexFromNode(*node, 0)),
          QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      spin(20);
    };
    const auto trigger = [&](const QString& text) {
      for(auto* act : widget->findChildren<QAction*>())
        if(act->text() == text && act->isEnabled())
          return act->trigger();
      FAIL("no action " << text.toStdString());
    };
    const auto dialog = []() -> Device::AddressDialog* {
      for(auto w : QApplication::topLevelWidgets())
        if(auto d = dynamic_cast<Device::AddressDialog*>(w); d && d->isVisible())
          return d;
      return nullptr;
    };
    // What refreshing a device does: other nodes, not always in the same order.
    const auto replaceNodes = [&] {
      auto shown = nodeAt({});
      std::vector<const Device::Node*> children;
      for(const auto& n : *shown)
        children.push_back(&n);
      Device::Node other{shown->get<Device::DeviceSettings>(), nullptr};
      for(auto it = children.rbegin(); it != children.rend(); ++it)
        other.push_back(**it);
      return plug.explorer().replaceDevice(std::move(other));
    };
    const auto accept = [](Device::AddressDialog& d, const QString& name) {
      d.findChild<QLineEdit*>({}, Qt::FindDirectChildrenOnly)->setText(name);
      d.accept();
    };

    select(bus.path);
    trigger(QObject::tr("Edit"));
    {
      const QPointer<QDialog> dial = dialog();
      REQUIRE(dial);
      REQUIRE(replaceNodes());
      accept(*dialog(), "fx");
      spin(20);
      score::test::flush_deferred_deletes();
      CHECK(!dial);
    }
    REQUIRE(nodeAt({"fx"}));
    CHECK(!nodeAt(bus.path));
    CHECK(nodeAt({"in"}));
    CHECK(nodeAt({"out"}));
    CHECK(findBus(*dev, "/fx"));

    // Nothing is edited when the address is gone, and the dialog is not leaked.
    select({"fx"});
    trigger(QObject::tr("Edit"));
    {
      const QPointer<QDialog> dial = dialog();
      REQUIRE(dial);
      doc->commandStack().undo();
      const int start = doc->commandStack().currentIndex();
      accept(*dialog(), "wet");
      spin(20);
      score::test::flush_deferred_deletes();
      CHECK(!dial);
      CHECK(doc->commandStack().currentIndex() == start);
      CHECK(nodeAt(bus.path));
      CHECK(!nodeAt({"wet"}));
    }

    select(bus.path);
    bool opened = false;
    QTimer::singleShot(0, widget, [&] {
      auto dial = dialog();
      if(!dial)
        return;
      opened = true;
      replaceNodes();
      accept(*dial, "x");
    });
    trigger(dev->addNodeText());
    REQUIRE(opened);
    CHECK(nodeAt({bus.path.back(), "x"}));
    CHECK(findBus(*dev, "/bus/x"));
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

    // Or one under it.
    {
      auto& plug = dctx.plugin<Explorer::DeviceDocumentPlugin>();
      auto node = Device::try_getNodeFromAddress(plug.rootNode(), bus);
      REQUIRE(node);
      Device::AddressSettings nested;
      nested.name = "a";
      Audio::describeBus(nested, {});
      CommandDispatcher<>{dctx.commandStack}.submit(new Explorer::Command::AddAddress{
          plug, Device::NodePath{*node}, InsertMode::AsChild, nested});
      spin(50);
      REQUIRE(matrix->buses().size() == 3);
      matrix->onRename(1, "fx");
      matrix->click(D::ToCard, 2, 0);
      REQUIRE(Audio::buses(dctx)[2].address == State::Address{"audio", {"fx", "a"}});
      CHECK(Audio::buses(dctx)[2].settings.outputs == ossia::int_vector{0, 1});
      for(int i = 0; i < 3; i++)
        doc->commandStack().undo();
      spin(50);
    }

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

TEST_CASE("Resizing a bus made for a larger card keeps its routes", "[audio][routing]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    auto& set = ctx.settings<Audio::Settings::Model>();
    const auto running = audio;
    const auto outputs = set.getDefaultOut();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    auto proto
        = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
    REQUIRE(proto);
    set.setDefaultOut(2);
    audio = std::make_shared<OpenedEngine>(0, 2);
    REQUIRE(Audio::routableChannels().second == 2);

    std::unique_ptr<Device::AddressDialog> dial{proto->makeEditAddressDialog(
        portSettings("w", "out", {0, 1, 2, 3, 4, 5, 6, 7}), *dev, doc->context(),
        nullptr)};
    auto count = dial->findChild<QSpinBox*>();
    REQUIRE(count);
    const auto mapping = [&] {
      return ossia::any_cast<ossia::audio_mapping>(
          dial->getSettings().extendedAttributes.at("audio-mapping"));
    };
    count->setValue(9);
    CHECK(mapping() == ossia::audio_mapping{0, 1, 2, 3, 4, 5, 6, 7, unrouted});
    count->setValue(4);
    CHECK(mapping() == ossia::audio_mapping{0, 1, 2, 3});

    set.setDefaultOut(outputs);
    audio = running;
  });
}

TEST_CASE("The channels of a bus are read and written as text", "[audio][routing]")
{
  using map = ossia::int_vector;
  const auto text = [](const map& m) { return Audio::channelsText(m).toStdString(); };
  CHECK(text({}) == "");
  CHECK(text({316}) == "317");
  CHECK(text({316, 317}) == "317–318");
  CHECK(text({7, 6, 5, 0}) == "8–6, 1");
  CHECK(text({0, unrouted, 2}) == "1, -, 3");
  CHECK(text({unrouted, unrouted, 4, 4}) == "-, -, 5, 5");
  CHECK(text({1, 0, unrouted}) == "2–1, -");

  CHECK(Audio::readChannels(u"") == map{});
  CHECK(Audio::readChannels(u" 1 - 3 ; 8,") == map{0, 1, 2, 7});
  CHECK(Audio::readChannels(u"3-1") == map{2, 1, 0});
  CHECK(Audio::readChannels(u"-,1024") == map{unrouted, 1023});
  CHECK(Audio::readChannels(u"1-1024")->size() == 1024);
  for(auto wrong : {u"0", u"1025", u"a", u"1-", u"-3", u"1--2", u"1,,2", u"1 2", u"1-1024,1"})
    CHECK(!Audio::readChannels(wrong));

  for(const map& m : {map{316, 317}, map{7, 6, 5, 0}, map{0, unrouted, 2}, map{1, 0, unrouted}})
    CHECK(Audio::readChannels(Audio::channelsText(m)) == m);
}

TEST_CASE("A bus is connected from its dialog", "[audio][routing][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using map = ossia::int_vector;
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    const auto running = audio;
    audio = std::make_shared<OpenedEngine>(512, 512);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        dctx.plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const auto other = Audio::addBus(dctx);
    Audio::changeBus(dctx, other, {.outputs = {10, 11}});
    auto proto
        = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
    REQUIRE(proto);

    std::unique_ptr<Device::AddressDialog> dial{
        proto->makeAddAddressDialog(*dev, dctx, nullptr)};
    dial->setParentAddress({dev->settings().name, {}});
    dial->show();
    auto field = dial->findChild<QLineEdit*>("outputs");
    auto view = dial->findChild<QListView*>("outputs");
    auto status = dial->findChild<QLabel*>("outputs");
    auto count = dial->findChild<QSpinBox*>();
    auto ok = dial->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    REQUIRE((field && view && status && count && ok));
    const auto key = [&](int k, const QString& text = {}) {
      QKeyEvent press{QEvent::KeyPress, k, Qt::NoModifier, text};
      QCoreApplication::sendEvent(field, &press);
    };
    const auto type = [&](const QString& text) {
      field->selectAll();
      key(Qt::Key_Delete);
      for(auto c : text)
        key(0, c);
    };
    const auto click = [&](int channel, Qt::KeyboardModifiers m = Qt::NoModifier) {
      const auto idx = view->model()->index(channel, 0);
      view->scrollTo(idx);
      const auto pos = QPointF(view->visualRect(idx).center());
      for(auto [t, buttons] :
          {std::pair{QEvent::MouseButtonPress, Qt::LeftButton},
           std::pair{QEvent::MouseButtonRelease, Qt::NoButton}})
      {
        QMouseEvent e{t, pos, view->viewport()->mapToGlobal(pos), Qt::LeftButton,
                      buttons, m};
        QCoreApplication::sendEvent(view->viewport(), &e);
      }
    };
    const auto outputs
        = [&] { return Audio::readBus(dial->getSettings().extendedAttributes).outputs; };

    // The name of the other bus is not proposed again.
    CHECK(dial->getSettings().name != other.path.back());
    CHECK(ok->isEnabled());
    CHECK(view->model()->index(10, 0).data(Qt::ToolTipRole).toString().contains(
        other.path.back()));

    SECTION("one number is where the whole bus starts")
    {
      type("317");
      CHECK(outputs() == map{316, 317});
      CHECK(field->text() == "317");
      key(Qt::Key_Return);
      CHECK(field->text() == "317–318");
      count->setValue(8);
      CHECK(field->text() == "317–324");
      count->setValue(2);
      CHECK(outputs() == map{316, 317});
      type("");
      CHECK(outputs() == map{});
    }
    SECTION("more channels than the bus has make it larger")
    {
      type("1-8");
      CHECK(count->value() == 8);
      CHECK(outputs().size() == 8);
      type("1-3");
      CHECK(count->value() == 3);
    }
    SECTION("the map and the field show the same")
    {
      click(316);
      CHECK(outputs() == map{316, 317});
      CHECK(field->text() == "317–318");
      click(20, Qt::ControlModifier);
      CHECK(outputs() == map{316, 317, 20});
      CHECK(count->value() == 3);
      click(20, Qt::ControlModifier);
      CHECK(count->value() == 2);
      click(316);
      CHECK(outputs() == map{});
    }
    SECTION("what is not connected is said")
    {
      count->setValue(512);
      type("294");
      CHECK(status->text().contains("219"));
      status->linkActivated("fit");
      CHECK(outputs().size() == 512);
      CHECK(field->text() == "1–512");
      CHECK(status->text().isEmpty());
    }
    SECTION("what cannot be read is refused")
    {
      type("1-");
      CHECK(!ok->isEnabled());
      type("1-2");
      CHECK(ok->isEnabled());
    }
    dial.reset();
    audio = running;
  });
}
