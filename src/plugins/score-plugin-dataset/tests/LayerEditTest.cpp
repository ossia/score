// The Rows of a Dataset edited in the timeline, as a user does it: clicks,
// double-clicks and keys through the main window, the clipboard. Each edit
// one undo step that copies only the columns it touches.

#include "SensorsTable.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Monitoring/Paint.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QImage>
#include <QMainWindow>
#include <QMimeData>
#include <QPainter>
#include <QTemporaryDir>
#include <qpa/qwindowsysteminterface.h>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <array>
#include <cstring>
#include <fstream>

using namespace Dataset;
using namespace Dataset::test;

namespace
{
bool sameBits(float a, float b)
{
  return std::memcmp(&a, &b, sizeof(float)) == 0;
}

//! Every cell and statistic, floats bit for bit
bool sameTable(const TablePtr& a, const TablePtr& b)
{
  return a && b && sameContents(*a, *b);
}

/**
 * @brief A Dataset in a slot of an interval shown in full view, in the main
 * window, which has the focus: the clicks and keys go through the platform,
 * the score's shortcuts with them.
 */
struct Timeline
{
  const score::GUIApplicationContext& app;
  score::Document& doc;
  Scenario::IntervalModel* itv{};
  ProcessModel* proc{};
  Scenario::ScenarioDocumentPresenter* pr{};

  Timeline(const score::GUIApplicationContext& a, score::Document& d)
      : app{a}
      , doc{d}
  {
    auto& ctx = doc.context();
    auto& scenar = score::test::base_scenario(doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{ctx.commandStack}.submit(create);
    itv = &scenar.interval(id);

    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto* p = m.createProcessInNewSlot(
        *itv, Metadata<ConcreteKey_k, ProcessModel>::get(), {}, QPointF{});
    REQUIRE(p);
    m.commit();
    proc = qobject_cast<ProcessModel*>(p);
    REQUIRE(proc);

    pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        doc);
    REQUIRE(pr);
    REQUIRE(app.mainWindow);
    app.mainWindow->resize(1600, 1000);
    REQUIRE(score::test::showAndActivate(*app.mainWindow));
    pr->setDisplayedInterval(itv);
    itv->setSlotHeight(Scenario::SlotId{0, Scenario::Slot::FullView}, 420.);
    score::test::run_events_for(200);
  }

  void setTable(TablePtr t)
  {
    proc->setStorage(StorageMode::Embedded);
    proc->setTable(std::move(t));
    proc->setViewMode(ViewMode::Rows);
    score::test::run_events_for(100);
  }

  QGraphicsView& view() const { return pr->view().view(); }
  QWindow& window() const { return *app.mainWindow->windowHandle(); }

  bool inNode{};
  LayerView& layer() const
  {
    LayerView* best{};
    for(auto* item : pr->view().scene().items())
      if(auto v = dynamic_cast<LayerView*>(item);
         v && v->inNode() == inNode && v->isVisible())
        if(!best || v->width() > best->width())
          best = v;
    REQUIRE(best);
    return *best;
  }

  //! In the main window, of a point of the layer
  QPointF windowPos(QPointF local) const
  {
    const QPoint v = view().mapFromScene(layer().mapToScene(local));
    return QPointF{view().viewport()->mapTo(app.mainWindow, v)};
  }

  void mouse(
      QPointF local, QEvent::Type type, Qt::MouseButtons buttons, Qt::MouseButton b,
      Qt::KeyboardModifiers mods = {})
  {
    const QPointF w = windowPos(local);
    QWindowSystemInterface::handleMouseEvent(
        &window(), w, app.mainWindow->mapToGlobal(w), buttons, b, type, mods);
    QWindowSystemInterface::flushWindowSystemEvents();
  }
  void click(QPointF local, Qt::KeyboardModifiers mods = {})
  {
    mouse(local, QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton, mods);
    mouse(local, QEvent::MouseButtonRelease, Qt::NoButton, Qt::LeftButton, mods);
    score::test::settle(2);
  }
  void doubleClick(QPointF local)
  {
    click(local);
    click(local);
    score::test::settle(2);
  }
  void clickCell(int64_t row, int column, Qt::KeyboardModifiers mods = {})
  {
    const QPointF c = layer().cellCenter(row, column);
    REQUIRE(!c.isNull());
    click(c, mods);
  }
  void editCell(int64_t row, int column)
  {
    const QPointF c = layer().cellCenter(row, column);
    REQUIRE(!c.isNull());
    doubleClick(c);
  }

  void key(int k, Qt::KeyboardModifiers mods = {}, const QString& text = {})
  {
    QWindowSystemInterface::handleKeyEvent(&window(), QEvent::KeyPress, k, mods, text);
    QWindowSystemInterface::handleKeyEvent(&window(), QEvent::KeyRelease, k, mods, text);
    QWindowSystemInterface::flushWindowSystemEvents();
    score::test::settle(2);
  }
  void type(const QString& text)
  {
    for(QChar c : text)
      key(c.toUpper().unicode(), {}, QString{c});
  }

  int steps() const { return doc.commandStack().currentIndex(); }
  float at(int column, int64_t row, int k = 0) const
  {
    return proc->table()->numeric(column, row)[k];
  }

  QImage shot(QRectF local) const
  {
    const QRectF r = layer().mapRectToScene(local);
    QImage img{(r.size() * 2.).toSize(), QImage::Format_ARGB32_Premultiplied};
    img.fill(QColor(30, 30, 32));
    QPainter p{&img};
    p.setRenderHint(QPainter::Antialiasing);
    pr->view().scene().render(&p, QRectF{QPointF{}, img.size()}, r);
    return img;
  }
};

//! The Rows columns: temperature 0 … battery 5, state 6, accel x y z 7 8 9
constexpr int temperature = 0, humidity = 1, pressure = 2, state = 6, accelY = 8;
}

TEST_CASE(
    "Dataset layer edit: a cell typed in place, one undo step", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    const TablePtr original = tl.proc->table();
    auto& layer = tl.layer();
    REQUIRE(layer.currentLayout().shown == ViewMode::Rows);
    REQUIRE(layer.currentLayout().columns.size() == 10);

    // A double-click on a cell edits it, its text selected
    const int before = tl.steps();
    tl.editCell(3, temperature);
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->hasFocus());
    CHECK(layer.cellEditor()->toPlainText() == cellEditText(*original, 0, -1, 3));
    tl.type("42.5");
    CHECK(layer.cellEditor()->toPlainText() == "42.5");
    // Nothing changes while it is typed
    CHECK(tl.proc->table() == original);

    // Enter: committed, one step, and the cell under it is current
    tl.key(Qt::Key_Return);
    CHECK(!layer.cellEditor());
    CHECK(tl.steps() == before + 1);
    CHECK(tl.at(0, 3) == 42.5f);
    CHECK(layer.cellSelection().row == 4);
    CHECK(layer.cellSelection().col == temperature);
    // Only that column was copied
    for(std::size_t c = 1; c < original->columns.size(); c++)
      if(original->columns[c].storage == Storage::Numeric)
        CHECK(
            tl.proc->table()->numericBlocks[original->columns[c].offset].identity()
            == original->numericBlocks[original->columns[c].offset].identity());

    // Undo gives the table back bit for bit
    tl.doc.commandStack().undo();
    CHECK(sameTable(tl.proc->table(), original));
    tl.doc.commandStack().redo();
    CHECK(tl.at(0, 3) == 42.5f);

    // Typing on a selected cell edits it with what is typed; Tab goes right
    tl.clickCell(5, humidity);
    CHECK(layer.cellSelection().row == 5);
    tl.type("7");
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->toPlainText() == "7");
    tl.key(Qt::Key_Tab);
    CHECK(tl.at(1, 5) == 7.f);
    CHECK(layer.cellSelection().row == 5);
    CHECK(layer.cellSelection().col == pressure);
    // Shift+Tab, back left, through an edit
    tl.key(Qt::Key_Return);
    REQUIRE(layer.cellEditor());
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("1000");
    tl.key(Qt::Key_Backtab, Qt::ShiftModifier);
    CHECK(tl.at(2, 5) == 1000.f);
    CHECK(layer.cellSelection().col == humidity);

    // Arrows move when nothing is typed
    tl.key(Qt::Key_Down);
    tl.key(Qt::Key_Right);
    CHECK(layer.cellSelection().row == 6);
    CHECK(layer.cellSelection().col == pressure);

    // Escape in the editor: nothing changes
    const int steps = tl.steps();
    tl.key(Qt::Key_F2);
    REQUIRE(layer.cellEditor());
    tl.type("123");
    tl.key(Qt::Key_Escape);
    CHECK(!layer.cellEditor());
    CHECK(tl.steps() == steps);
    CHECK(tl.at(2, 6) == original->numeric(2, 6)[0]);

    // A float of a vec3: only it changes
    tl.editCell(8, accelY);
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->toPlainText() == cellEditText(*original, 7, 1, 8));
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("-2");
    tl.key(Qt::Key_Return);
    CHECK(tl.at(7, 8, 1) == -2.f);
    CHECK(sameBits(tl.at(7, 8, 0), original->numeric(7, 8)[0]));
    CHECK(sameBits(tl.at(7, 8, 2), original->numeric(7, 8)[2]));

    // Text in a column of text
    tl.editCell(9, state);
    REQUIRE(layer.cellEditor());
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("jumping");
    tl.key(Qt::Key_Return);
    CHECK(tl.proc->table()->any(6, 9) == ossia::value{std::string("jumping")});
  });
}

TEST_CASE("Dataset layer edit: in the node too", "[dataset][layer][edit][node]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    tl.proc->setSize(QSizeF{700., 330.});
    tl.pr->setNodalMode(true);
    tl.inNode = true;
    score::test::run_events_for(200);
    const TablePtr original = tl.proc->table();
    auto& layer = tl.layer();
    REQUIRE(layer.currentLayout().shown == ViewMode::Rows);

    const auto nodePos
        = [&] { return static_cast<const Process::ProcessModel&>(*tl.proc).position(); };
    const QPointF nodeBefore = nodePos();
    const int before = tl.steps();
    tl.editCell(2, humidity);
    REQUIRE(layer.cellEditor());
    tl.type("64");
    tl.key(Qt::Key_Return);
    CHECK(tl.at(1, 2) == 64.f);
    CHECK(tl.steps() == before + 1);
    // The node was not dragged by the clicks
    CHECK(nodePos() == nodeBefore);
    tl.doc.commandStack().undo();
    CHECK(sameTable(tl.proc->table(), original));
  });
}

TEST_CASE(
    "Dataset layer edit: a drag never chooses the rows played",
    "[dataset][layer][edit][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));

    // The timeline's own drag: in the layer, then in the node
    for(const bool node : {false, true})
    {
      if(node)
      {
        tl.proc->setSize(QSizeF{700., 330.});
        tl.pr->setNodalMode(true);
        tl.inNode = true;
        score::test::run_events_for(200);
      }
      const auto nodePos = [&] {
        return static_cast<const Process::ProcessModel&>(*tl.proc).position();
      };
      for(const ViewMode mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
      {
        INFO("node " << node << ", mode " << int(mode));
        tl.proc->setViewMode(mode);
        score::test::run_events_for(50);
        auto& layer = tl.layer();
        const QRectF body = layer.currentLayout().body;
        const QPointF a{body.left() + 0.3 * body.width(), body.top() + 0.3 * body.height()};
        const QPointF b{body.left() + 0.7 * body.width(), body.top() + 0.6 * body.height()};
        const QPointF before = nodePos();
        const int steps = tl.steps();
        tl.mouse(a, QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
        tl.mouse((a + b) / 2., QEvent::MouseMove, Qt::LeftButton, Qt::NoButton);
        tl.mouse(b, QEvent::MouseMove, Qt::LeftButton, Qt::NoButton);
        tl.mouse(b, QEvent::MouseButtonRelease, Qt::NoButton, Qt::LeftButton);
        score::test::settle(2);
        CHECK(tl.proc->range() == RowRange{});
        CHECK(tl.steps() == steps);
        CHECK(nodePos() == before);
        // Rows: the drag selected cells
        if(mode == ViewMode::Rows)
        {
          REQUIRE(layer.hasCellSelection());
          const auto& sel = layer.cellSelection();
          CHECK(sel.row1 > sel.row0);
          CHECK(sel.col1 > sel.col0);
        }
        else
          CHECK(!layer.hasCellSelection());
      }
    }
  });
}

TEST_CASE(
    "Dataset layer edit: text that does not fit is refused", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    const TablePtr original = tl.proc->table();
    auto& layer = tl.layer();

    const int before = tl.steps();
    tl.editCell(2, pressure);
    REQUIRE(layer.cellEditor());
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("abc");
    tl.key(Qt::Key_Return);
    // Still edited, the reason in the header, nothing changed
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->toPlainText() == "abc");
    CHECK(!layer.notice().isEmpty());
    CHECK(layer.notice().contains("pressure"));
    CHECK(tl.steps() == before);
    CHECK(tl.proc->table() == original);
    // Shown where the status is
    {
      const auto img = tl.shot(QRectF{0., 0., 600., DataView::headerHeight});
      bool warn = false;
      const QColor w = Process::Monitoring::warnColor();
      for(int y = 0; y < img.height() && !warn; y++)
        for(int x = 0; x < img.width() && !warn; x++)
        {
          const QColor c = img.pixelColor(x, y);
          warn = std::abs(c.red() - w.red()) < 30 && std::abs(c.green() - w.green()) < 30
                 && std::abs(c.blue() - w.blue()) < 30;
        }
      CHECK(warn);
    }

    // Fixed: accepted
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("990");
    tl.key(Qt::Key_Return);
    CHECK(!layer.cellEditor());
    CHECK(tl.at(2, 2) == 990.f);
    CHECK(tl.steps() == before + 1);
    CHECK(layer.notice().isEmpty());
  });
}

TEST_CASE(
    "Dataset layer edit: a block pasted, filled down, deleted", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    const TablePtr original = tl.proc->table();
    auto& layer = tl.layer();
    const auto block = [&](const TablePtr& t, int c) {
      return t->numericBlocks[t->columns[c].offset].identity();
    };

    // 3 rows × 2 columns, from humidity at row 10
    QGuiApplication::clipboard()->setText("1\t2\n3\t4\n5\t6\n");
    tl.clickCell(10, humidity);
    int before = tl.steps();
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    for(int r = 0; r < 3; r++)
    {
      CHECK(tl.at(1, 10 + r) == float(1 + 2 * r));
      CHECK(tl.at(2, 10 + r) == float(2 + 2 * r));
    }
    CHECK(tl.at(1, 13) == original->numeric(1, 13)[0]);
    CHECK(tl.at(3, 10) == original->numeric(3, 10)[0]);
    // Only those two columns copied
    const TablePtr pasted = tl.proc->table();
    for(int c : {0, 3, 4, 5, 7})
      CHECK(block(pasted, c) == block(original, c));
    CHECK(block(pasted, 1) != block(original, 1));
    CHECK(block(pasted, 2) != block(original, 2));
    CHECK(pasted->time.identity() == original->time.identity());
    // The cells pasted are selected
    CHECK(layer.cellSelection().row1 == 12);
    CHECK(layer.cellSelection().col1 == pressure);

    // One step undone
    tl.doc.commandStack().undo();
    CHECK(sameTable(tl.proc->table(), original));
    tl.doc.commandStack().redo();
    CHECK(tl.at(2, 12) == 6.f);

    // Copied back as tab-separated text
    tl.key(Qt::Key_C, Qt::ControlModifier);
    CHECK(QGuiApplication::clipboard()->text() == "1\t2\n3\t4\n5\t6\n");

    // Fill down: the first row of the selection, over rows 14–18
    tl.clickCell(14, temperature);
    tl.clickCell(18, pressure, Qt::ShiftModifier);
    CHECK(layer.cellSelection().row0 == 14);
    CHECK(layer.cellSelection().row1 == 18);
    before = tl.steps();
    tl.key(Qt::Key_D, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    for(int r = 15; r <= 18; r++)
      for(int c = 0; c < 3; c++)
        CHECK(sameBits(tl.at(c, r), original->numeric(c, 14)[0]));
    CHECK(sameBits(tl.at(0, 19), original->numeric(0, 19)[0]));

    // Delete: missing numbers and text, one step; the process stays
    tl.clickCell(22, pressure);
    tl.clickCell(23, state, Qt::ShiftModifier);
    before = tl.steps();
    tl.key(Qt::Key_Delete);
    CHECK(tl.steps() == before + 1);
    for(int r = 22; r <= 23; r++)
    {
      for(int c = 2; c <= 5; c++)
        CHECK(ossia::safe_isnan(tl.at(c, r)));
      CHECK(!tl.proc->table()->any(6, r).valid());
    }
    CHECK(!ossia::safe_isnan(tl.at(1, 22)));
    CHECK(tl.proc->table()->columns[2].nonFinite == original->columns[2].nonFinite + 2);
    tl.doc.commandStack().undo();
    CHECK(!ossia::safe_isnan(tl.at(2, 22)));

    // Pasted past the last column: clipped, and said
    QGuiApplication::clipboard()->setText("1\t2\t3\n");
    tl.clickCell(25, 9);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.at(7, 25, 2) == 1.f);
    CHECK(layer.notice().contains("2 columns"));

    // Text in a column of numbers: nothing pasted
    QGuiApplication::clipboard()->setText("1\tx\n");
    tl.clickCell(26, temperature);
    before = tl.steps();
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before);
    CHECK(sameBits(tl.at(0, 26), original->numeric(0, 26)[0]));
    CHECK(!layer.notice().isEmpty());
  });
}

TEST_CASE(
    "Dataset layer edit: typing d on rows selected edits, only Ctrl+D fills",
    "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    const TablePtr original = tl.proc->table();
    auto& layer = tl.layer();
    const auto selectBlock = [&] {
      tl.clickCell(14, state);
      tl.clickCell(18, state, Qt::ShiftModifier);
      REQUIRE(layer.cellSelection().row1 == 18);
    };

    // "dog" typed over rows 14-18 of state: an edit of row 14 with that text
    const int before = tl.steps();
    selectBlock();
    tl.type("dog");
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->toPlainText() == "dog");
    CHECK(tl.steps() == before);
    CHECK(tl.proc->table() == original);
    tl.key(Qt::Key_Escape);
    CHECK(tl.steps() == before);
    CHECK(sameTable(tl.proc->table(), original));

    // Shift+D: a capital typed
    selectBlock();
    tl.key(Qt::Key_D, Qt::ShiftModifier, "D");
    REQUIRE(layer.cellEditor());
    CHECK(layer.cellEditor()->toPlainText() == "D");
    tl.key(Qt::Key_Escape);
    CHECK(tl.steps() == before);
    CHECK(sameTable(tl.proc->table(), original));

    // Ctrl+D fills
    selectBlock();
    tl.key(Qt::Key_D, Qt::ControlModifier);
    CHECK(!layer.cellEditor());
    CHECK(tl.steps() == before + 1);
    for(int r = 15; r <= 18; r++)
      CHECK(tl.proc->table()->any(6, r) == original->any(6, 14));
  });
}

TEST_CASE(
    "Dataset layer edit: int and bool columns keep their type", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    TableBuilder b{3};
    b.setName(0, "count");
    b.setName(1, "on");
    b.setName(2, "level");
    for(int r = 0; r < 50; r++)
    {
      b.time(r * 10'000'000);
      b.number(0, r, true);
      b.boolean(1, r % 2);
      b.number(2, r * 0.5, false);
      b.endRow();
    }
    tl.setTable(b.finalize());
    const TablePtr original = tl.proc->table();
    REQUIRE(original->columns[0].type == ossia::val_type::INT);
    REQUIRE(original->columns[1].type == ossia::val_type::BOOL);
    auto& layer = tl.layer();
    const int before = tl.steps();

    // 1.75 in an int column: shown 1, played 2, stored 1.75; refused
    tl.clickCell(2, 0);
    tl.type("1.75");
    tl.key(Qt::Key_Return);
    REQUIRE(layer.cellEditor());
    CHECK(layer.notice().contains("whole number"));
    CHECK(tl.steps() == before);
    CHECK(tl.proc->table() == original);
    tl.key(Qt::Key_Escape);

    // 5 in a bool column: refused; true accepted
    tl.clickCell(2, 1);
    tl.type("5");
    tl.key(Qt::Key_Return);
    REQUIRE(layer.cellEditor());
    CHECK(layer.notice().contains("true or false"));
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("true");
    tl.key(Qt::Key_Return);
    CHECK(!layer.cellEditor());
    CHECK(tl.proc->table()->value(1, 2) == ossia::value{true});

    // A pasted block too: nothing of it
    QGuiApplication::clipboard()->setText("7\n2.5\n");
    tl.clickCell(10, 0);
    const int pasted = tl.steps();
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == pasted);
    CHECK(tl.at(0, 10) == 10.f);
    CHECK(tl.at(0, 11) == 11.f);

    // A whole number: the same everywhere
    tl.clickCell(3, 0);
    tl.type("-12");
    tl.key(Qt::Key_Return);
    CHECK(tl.at(0, 3) == -12.f);
    CHECK(tl.proc->table()->value(0, 3) == ossia::value{-12});
    CHECK(cellEditText(*tl.proc->table(), 0, -1, 3) == "-12");
    // A float column takes any number
    tl.clickCell(3, 2);
    tl.type("1.75");
    tl.key(Qt::Key_Return);
    CHECK(tl.at(2, 3) == 1.75f);
  });
}

TEST_CASE(
    "Dataset layer edit: cells copied, cut and pasted as they were",
    "[dataset][layer][edit][clipboard]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    const std::array<std::string, 7> labels{
        "a,b", "c,d", "12", "x\ty", "line\nbreak", "say \"hi\"", "plain"};
    TableBuilder b{4};
    b.setName(0, "label");
    b.setName(1, "mixed");
    b.setName(2, "n");
    b.setName(3, "count");
    for(int r = 0; r < 60; r++)
    {
      b.time(r * 10'000'000);
      if(r == 6)
        b.missing(0);
      else
        b.text(0, labels[r % labels.size()]);
      if(r % 2)
        b.value(1, std::vector<ossia::value>{r, 2});
      else
        b.text(1, "[" + std::to_string(r) + ", 4]");
      if(r == 3)
        b.missing(2);
      else
        b.number(2, 0.1 * r + 1e-7, false);
      b.number(3, r, true);
      b.endRow();
    }
    tl.setTable(b.finalize());
    const TablePtr original = tl.proc->table();
    REQUIRE(original->columns[0].storage == Storage::Generic);
    REQUIRE(original->columns[1].storage == Storage::Generic);
    auto& layer = tl.layer();
    REQUIRE(layer.currentLayout().columns.size() == 4);
    auto* clipboard = QGuiApplication::clipboard();
    const auto table = [&] { return tl.proc->table(); };
    // A cell maybe out of the rows shown: the table shows it. Not clicked:
    // two clicks at the same place would be a double-click, an edit
    const auto select = [&](int64_t row, int column) {
      layer.selectCell(row, column);
      score::test::settle(2);
      REQUIRE(layer.cellSelection().row == row);
    };

    // A column of text with commas, tabs, line breaks and quotes: the same
    // values back, "12" still text
    tl.clickCell(0, 0);
    tl.clickCell(6, 0, Qt::ShiftModifier);
    tl.key(Qt::Key_C, Qt::ControlModifier);
    const QString copied = clipboard->text();
    {
      const auto grid = parseDelimited(copied);
      CHECK(grid.size() == 7);
      for(int r = 0; r < 7 && r < std::ssize(grid); r++)
      {
        INFO("row " << r);
        CHECK(grid[r].size() == 1);
        CHECK(grid[r][0] == (r == 6 ? QString{} : QString::fromStdString(labels[r])));
      }
    }
    int before = tl.steps();
    select(20, 0);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    for(int r = 0; r < 7; r++)
    {
      INFO("row " << r);
      CHECK(table()->any(0, 20 + r) == original->any(0, r));
      // Not split into the next column
      CHECK(table()->any(1, 20 + r) == original->any(1, 20 + r));
    }
    CHECK(table()->any(0, 22).get_type() == ossia::val_type::STRING);
    CHECK(!table()->any(0, 26).valid());

    // The same text from another application: the same shape
    {
      auto* m = new QMimeData;
      m->setText(copied);
      clipboard->setMimeData(m);
    }
    select(30, 0);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    for(int r = 0; r < 7; r++)
    {
      INFO("row " << r);
      if(r != 2)
        CHECK(table()->any(0, 30 + r) == original->any(0, r));
      CHECK(table()->any(1, 30 + r) == original->any(1, 30 + r));
    }

    // Two columns cut, pasted elsewhere, undone: lists stay lists, text text
    select(8, 1);
    tl.key(Qt::Key_Down, Qt::ShiftModifier);
    tl.key(Qt::Key_Right, Qt::ShiftModifier);
    tl.key(Qt::Key_Right, Qt::ShiftModifier);
    REQUIRE(layer.cellSelection().row1 == 9);
    REQUIRE(layer.cellSelection().col1 == 3);
    before = tl.steps();
    tl.key(Qt::Key_X, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    CHECK(!table()->any(1, 8).valid());
    CHECK(ossia::safe_isnan(tl.at(2, 9)));
    select(40, 1);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 2);
    for(int r = 0; r < 2; r++)
    {
      INFO("row " << r);
      CHECK(table()->any(1, 40 + r) == original->any(1, 8 + r));
      CHECK(sameBits(tl.at(2, 40 + r), original->numeric(2, 8 + r)[0]));
      CHECK(tl.at(3, 40 + r) == float(8 + r));
    }
    CHECK(table()->any(1, 41).get_type() == ossia::val_type::LIST);
    CHECK(table()->any(1, 40).get_type() == ossia::val_type::STRING);
    tl.doc.commandStack().undo();
    tl.doc.commandStack().undo();
    CHECK(tl.steps() == before);
    CHECK(table()->any(1, 8) == original->any(1, 8));
    CHECK(sameBits(tl.at(2, 9), original->numeric(2, 9)[0]));
    CHECK(table()->any(1, 40) == original->any(1, 40));

    // A missing cell copied makes a cell missing, from score or as text
    select(3, 2);
    tl.key(Qt::Key_C, Qt::ControlModifier);
    select(50, 2);
    before = tl.steps();
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    CHECK(ossia::safe_isnan(tl.at(2, 50)));
    clipboard->setText("\n");
    select(51, 2);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 2);
    CHECK(ossia::safe_isnan(tl.at(2, 51)));

    // Nothing copied: nothing pasted
    clipboard->setText(QString{});
    select(52, 2);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 2);
    CHECK(layer.notice().contains("Nothing"));
  });
}

TEST_CASE(
    "Dataset layer edit: grouped columns edit their members", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    TableBuilder b{4};
    for(int c = 0; c < 4; c++)
      b.setName(c, std::array{"pos_x", "pos_y", "pos_z", "gain"}[c]);
    for(int r = 0; r < 50; r++)
    {
      b.time(r * 10'000'000);
      for(int c = 0; c < 4; c++)
        b.number(c, r * 10 + c, false);
      b.endRow();
    }
    tl.setTable(b.finalize());
    CommandDispatcher<>{doc->context().commandStack}.submit(new SetGroups{
        *tl.proc, ColumnGroups{{"pos", {"pos_x", "pos_y", "pos_z"}, {}}},
        doc->context()});
    score::test::run_events_for(50);
    auto& layer = tl.layer();
    // pos x y z, gain
    REQUIRE(layer.currentLayout().columns.size() == 4);

    QGuiApplication::clipboard()->setText("7\t8\t9\t10\n");
    tl.clickCell(5, 0);
    const int before = tl.steps();
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before + 1);
    for(int c = 0; c < 4; c++)
      CHECK(tl.at(c, 5) == float(7 + c));
    tl.doc.commandStack().undo();
    for(int c = 0; c < 4; c++)
      CHECK(tl.at(c, 5) == float(50 + c));
  });
}

TEST_CASE(
    "Dataset layer edit: keys go to the cells, not the score", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    const auto id = tl.proc->id();
    const auto has
        = [&] { return tl.itv->processes.find(id) != tl.itv->processes.end(); };
    auto& sel = doc->context().selectionStack;

    // Without cells selected, Delete removes the process selected: the key
    // goes through the score's shortcuts in this window
    const auto selectProcess = [&] {
      Selection s;
      s.append(tl.proc);
      score::SelectionDispatcher{sel}.select(s);
    };
    selectProcess();
    tl.view().setFocus();
    score::test::settle(2);
    tl.key(Qt::Key_Delete);
    REQUIRE(!has());
    tl.doc.commandStack().undo();
    REQUIRE(has());
    tl.proc = qobject_cast<ProcessModel*>(&*tl.itv->processes.find(id));
    REQUIRE(tl.proc);
    tl.proc->setViewMode(ViewMode::Rows);
    score::test::run_events_for(100);

    // A cell selected: Delete empties it, the process stays
    tl.clickCell(4, temperature);
    selectProcess();
    score::test::settle(2);
    REQUIRE(tl.layer().hasCellSelection());
    tl.key(Qt::Key_Delete);
    CHECK(has());
    CHECK(ossia::safe_isnan(tl.at(0, 4)));
    // And the space bar is not typed in the cell: it plays
    tl.key(Qt::Key_Space, {}, " ");
    CHECK(!tl.layer().cellEditor());
    // Escape lets the score have the keys again
    tl.key(Qt::Key_Escape);
    CHECK(!tl.layer().hasCellSelection());
  });
}

TEST_CASE(
    "Dataset layer edit: the table stays while cells are selected",
    "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(2000));
    auto& layer = tl.layer();
    const auto top = [&] {
      return layer.dataView().rowsShown(layer.currentLayout(), layer.playhead()).first;
    };

    // Playing: the table follows the row playing
    tl.proc->setPlayhead(500, 4.5, 500, 500);
    score::test::settle(2);
    const int64_t following = top();
    tl.proc->setPlayhead(900, 8.1, 900, 900);
    score::test::settle(2);
    CHECK(top() == following + 400);

    // A cell selected, then edited: the table stays
    const int64_t row = top() + 3;
    tl.clickCell(row, humidity);
    const int64_t pinned = top();
    CHECK(pinned == following + 400);
    tl.proc->setPlayhead(1200, 10.8, 1200, 1200);
    score::test::settle(2);
    CHECK(top() == pinned);
    tl.key(Qt::Key_Return);
    REQUIRE(layer.cellEditor());
    tl.proc->setPlayhead(1500, 13.5, 1500, 1500);
    score::test::settle(2);
    CHECK(top() == pinned);
    // The cell edited is shown, the editor over it
    CHECK(!layer.cellCenter(row, humidity).isNull());
    CHECK(layer.cellEditor()->isVisible());
    CHECK(layer.cellEditor()
              ->mapRectToParent(layer.cellEditor()->boundingRect())
              .contains(layer.cellCenter(row, humidity)));
    tl.key(Qt::Key_Escape);
    // Down past the last row shown: the table scrolls to keep it shown
    const int shown = layer.dataView().rowsFullyShown(layer.currentLayout());
    for(int i = 0; i < shown + 5; i++)
      tl.key(Qt::Key_Down);
    CHECK(layer.cellSelection().row == row + shown + 5);
    CHECK(!layer.cellCenter(row + shown + 5, humidity).isNull());

    // Unselected: it follows the playhead again
    tl.key(Qt::Key_Escape);
    CHECK(!layer.hasCellSelection());
    tl.proc->setPlayhead(1600, 14.4, 1600, 1600);
    score::test::settle(2);
    CHECK(top() == following + 1100);
  });
}

TEST_CASE(
    "Dataset layer edit: a referenced table is embedded first", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/data.csv";
    {
      QFile f{file};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("time,x,y\n0,1,10\n1,2,20\n2,3,30\n3,4,40\n");
    }
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    {
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{*tl.proc, r});
      disp.submit(new SetSource{*tl.proc, file});
    }
    REQUIRE(score::test::wait_until([&] {
      return tl.proc->status() == ProcessModel::Status::Ready;
    }));
    REQUIRE(tl.proc->storage() == StorageMode::Reference);
    tl.proc->setViewMode(ViewMode::Rows);
    score::test::run_events_for(100);
    const TablePtr read = tl.proc->table();
    auto& layer = tl.layer();

    int asked = 0;
    layer.setEmbedConfirmation([&] {
      asked++;
      return false;
    });
    const int before = tl.steps();
    tl.clickCell(1, 0);
    tl.type("20");
    tl.key(Qt::Key_Return);
    CHECK(asked == 1);
    CHECK(tl.steps() == before);
    CHECK(tl.proc->storage() == StorageMode::Reference);
    CHECK(tl.proc->table() == read);
    CHECK(layer.notice().contains("Embed"));
    // Still being typed
    REQUIRE(layer.cellEditor());
    tl.key(Qt::Key_Escape);

    // A paste asks too
    QGuiApplication::clipboard()->setText("5\t50\n");
    tl.clickCell(2, 0);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(asked == 2);
    CHECK(tl.proc->table() == read);

    // Accepted: embedded, then edited
    layer.setEmbedConfirmation([&] {
      asked++;
      return true;
    });
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(asked == 3);
    CHECK(tl.steps() == before + 1);
    CHECK(tl.proc->storage() == StorageMode::Embedded);
    CHECK(tl.at(0, 2) == 5.f);
    CHECK(tl.at(1, 2) == 50.f);
    QFile f{file};
    REQUIRE(f.open(QIODevice::ReadOnly));
    CHECK(f.readAll() == "time,x,y\n0,1,10\n1,2,20\n2,3,30\n3,4,40\n");
    // One undo: the file referenced again, its table
    tl.doc.commandStack().undo();
    CHECK(tl.steps() == before);
    CHECK(tl.proc->storage() == StorageMode::Reference);
    CHECK(tl.proc->source() == file);
    CHECK(sameTable(tl.proc->table(), read));
    // One redo: embedded and edited
    tl.doc.commandStack().redo();
    CHECK(tl.steps() == before + 1);
    CHECK(tl.proc->storage() == StorageMode::Embedded);
    CHECK(tl.at(0, 2) == 5.f);
    CHECK(tl.at(1, 2) == 50.f);
  });
}

TEST_CASE(
    "Dataset layer edit: a table read again while asking to embed is not edited",
    "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/data.csv";
    {
      QFile f{file};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("time,x,y\n0,1,10\n1,2,20\n2,3,30\n3,4,40\n");
    }
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    {
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{*tl.proc, r});
      disp.submit(new SetSource{*tl.proc, file});
    }
    REQUIRE(score::test::wait_until([&] {
      return tl.proc->status() == ProcessModel::Status::Ready;
    }));
    tl.proc->setViewMode(ViewMode::Rows);
    score::test::run_events_for(100);
    auto& layer = tl.layer();

    // While the question is shown the file is read again, with other rows
    TableBuilder b{2};
    b.setName(0, "x");
    b.setName(1, "y");
    for(int r = 0; r < 4; r++)
    {
      b.time(int64_t(r) * 1'000'000'000);
      b.number(0, 100 + r, true);
      b.number(1, 1000 + r, true);
      b.endRow();
    }
    const TablePtr reread = b.finalize();
    layer.setEmbedConfirmation([&] {
      tl.proc->setTable(reread);
      return true;
    });
    QGuiApplication::clipboard()->setText("5\t50\n");
    const int before = tl.steps();
    tl.clickCell(2, 0);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before);
    CHECK(tl.proc->storage() == StorageMode::Reference);
    CHECK(tl.proc->table() == reread);
    CHECK(layer.notice().contains("changed"));
  });
}

TEST_CASE("Dataset layer edit: a streamed table is not edited", "[dataset][layer][edit]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/big.csv";
    {
      // Over the budget of 1 MB
      std::ofstream f{file.toStdString()};
      f << "t,a\n";
      for(int r = 0; r < 200'000; r++)
        f << r << ',' << (r % 1000) * 0.25 << '\n';
    }
    auto& settings = app.settings<Dataset::Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    {
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      r.timeUnit = TimeUnit::Milliseconds;
      tl.proc->setRecipe(r);
      tl.proc->setSource(file);
    }
    REQUIRE(score::test::wait_until([&] {
      return tl.proc->status() == ProcessModel::Status::Ready;
    }));
    REQUIRE(tl.proc->stream());
    tl.proc->setViewMode(ViewMode::Rows);
    score::test::run_events_for(100);
    auto& layer = tl.layer();

    const int before = tl.steps();
    tl.editCell(2, 0);
    CHECK(!layer.cellEditor());
    CHECK(layer.notice() == streamedReadOnlyText());
    tl.clickCell(3, 0);
    tl.key(Qt::Key_Delete);
    QGuiApplication::clipboard()->setText("1\n");
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(tl.steps() == before);
    CHECK(layer.notice() == streamedReadOnlyText());
    settings.setMemoryBudget(budget);
  });
}

// The start offset of the process, from its inspector: in the timeline the
// layer is moved by it, the data with it. The reading switch, the header, the
// lane labels and the table of Rows stay in the slot, which the data still
// fills to its end.
TEST_CASE(
    "Dataset layer: the start offset moves the data, not what is drawn over it",
    "[dataset][layer][offset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    tl.proc->setTiming(Timing::FollowsParent);
    CommandDispatcher<> disp{doc->context().commandStack};

    const auto sceneShot = [&](QRectF r) {
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(QColor(30, 30, 32));
      QPainter p{&img};
      tl.pr->view().scene().render(&p, QRectF{QPointF{}, img.size()}, r);
      return img;
    };
    const auto closeTo = [](QPointF a, QPointF b) {
      return std::abs(a.x() - b.x()) < 0.5 && std::abs(a.y() - b.y()) < 0.5;
    };
    const auto nearRect = [&](QRectF a, QRectF b) {
      return closeTo(a.topLeft(), b.topLeft()) && closeTo(a.bottomRight(), b.bottomRight());
    };

    for(const auto mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
    {
      INFO("view mode " << int(mode));
      tl.proc->setViewMode(mode);
      score::test::run_events_for(100);

      struct Seen
      {
        QPointF origin, modeSwitch;
        double pxPerNs{};
        bool switchShown{};
        QRectF visible, header;
        std::vector<QRectF> lanes, columns;
        QImage headerPixels;
      };
      const auto seen = [&] {
        auto& layer = tl.layer();
        const auto l = layer.currentLayout();
        Seen s;
        s.origin = layer.mapToScene(QPointF{});
        s.modeSwitch = layer.modeSwitch()->scenePos();
        s.switchShown = layer.modeSwitch()->isVisible();
        s.pxPerNs = layer.pxPerNs();
        s.visible = layer.mapRectToScene(l.visible);
        s.header = layer.mapRectToScene(l.header);
        for(const auto& lane : l.lanes)
          s.lanes.push_back(layer.mapRectToScene(lane.rect));
        for(const auto& c : l.columns)
          s.columns.push_back(layer.mapRectToScene(c.rect));
        // The name, the status and the grid, in the part of the slot shown
        s.headerPixels = sceneShot(
            QRectF{s.visible.left(), s.header.top(), s.visible.width(), s.header.height()});
        return s;
      };

      const Seen before = seen();
      REQUIRE(before.switchShown);
      // Wide enough for the 2 s the offset moves the data by
      REQUIRE(before.visible.width() > 500.);

      // 2 s of a 10 s box
      disp.submit<Process::SetStartOffset>(*tl.proc, TimeVal::fromMsecs(2000.));
      score::test::run_events_for(100);
      const Seen after = seen();

      // The data, from the start of the layer, 2 s earlier, at the same scale
      CHECK(after.origin.x() < before.origin.x() - 50.);
      CHECK(after.pxPerNs == before.pxPerNs);
      CHECK(after.switchShown);
      CHECK(closeTo(after.modeSwitch, before.modeSwitch));
      CHECK(nearRect(after.visible, before.visible));
      // The lanes, under the data, at the same heights; their labels in the
      // visible part
      const auto sameRows = [](QRectF a, QRectF b) {
        return std::abs(a.top() - b.top()) < 0.5 && std::abs(a.bottom() - b.bottom()) < 0.5;
      };
      CHECK(sameRows(after.header, before.header));
      REQUIRE(after.lanes.size() == before.lanes.size());
      for(std::size_t i = 0; i < before.lanes.size(); i++)
        CHECK(sameRows(after.lanes[i], before.lanes[i]));
      REQUIRE(after.columns.size() == before.columns.size());
      for(std::size_t i = 0; i < before.columns.size(); i++)
        CHECK(nearRect(after.columns[i], before.columns[i]));
      CHECK(after.headerPixels == before.headerPixels);

      doc->commandStack().undo();
      score::test::run_events_for(100);
      CHECK(closeTo(tl.layer().mapToScene(QPointF{}), before.origin));
    }

    // A node shows the process from its start: nothing moves
    tl.proc->setViewMode(ViewMode::Curves);
    tl.proc->setSize(QSizeF{700., 330.});
    tl.pr->setNodalMode(true);
    tl.inNode = true;
    score::test::run_events_for(200);
    auto& node = tl.layer();
    const QPointF origin = node.mapToScene(QPointF{});
    const QPointF modeSwitch = node.modeSwitch()->scenePos();
    const double width = node.width();
    disp.submit<Process::SetStartOffset>(*tl.proc, TimeVal::fromMsecs(2000.));
    score::test::run_events_for(100);
    CHECK(closeTo(tl.layer().mapToScene(QPointF{}), origin));
    CHECK(closeTo(tl.layer().modeSwitch()->scenePos(), modeSwitch));
    CHECK(tl.layer().width() == width);
  });
}

// Under its own clock, the layer draws the rows at the time scale, and a
// start offset (in score time) moves them by what it lasts there: as the
// executor plays them (ExecutorTest, "rows play at the time scale").
TEST_CASE(
    "Dataset layer: the time scale and the start offset draw as they play",
    "[dataset][layer][offset][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(200));
    tl.proc->setTiming(Timing::Internal);
    CommandDispatcher<> disp{doc->context().commandStack};
    score::test::run_events_for(100);

    const double unscaled = tl.layer().pxPerNs();
    REQUIRE(unscaled > 0.);
    // 1 s of data in 2 s: twice as wide
    disp.submit(new SetTimeScale{*tl.proc, TimeScale{1, ScaleUnit::Second, 2, ScaleUnit::Second}});
    score::test::run_events_for(100);
    const double scaled = tl.layer().pxPerNs();
    CHECK(scaled == Catch::Approx(2. * unscaled));
    // Speed multiplies it
    tl.proc->speed().setValue(4.f);
    score::test::run_events_for(50);
    CHECK(tl.layer().pxPerNs() == Catch::Approx(unscaled / 2.));
    tl.proc->speed().setValue(1.f);
    score::test::run_events_for(50);

    // 2 s of score: 1 s of data, 1 s of data drawn further left
    const double before = tl.layer().mapToScene(QPointF{}).x();
    disp.submit<Process::SetStartOffset>(*tl.proc, TimeVal::fromMsecs(2000.));
    score::test::run_events_for(100);
    const double after = tl.layer().mapToScene(QPointF{}).x();
    CHECK(tl.layer().pxPerNs() == Catch::Approx(scaled));
    CHECK(before - after == Catch::Approx(1e9 * scaled).margin(0.5));

    // Undone: as without a scale
    doc->commandStack().undo();
    doc->commandStack().undo();
    score::test::run_events_for(100);
    CHECK(tl.layer().pxPerNs() == Catch::Approx(unscaled));
  });
}

TEST_CASE("Dataset layer edit: screenshots", "[dataset][layer][edit][shots]")
{
  const auto dir = qEnvironmentVariable("DATASET_EDIT_SHOTS");
  if(dir.isEmpty())
    return;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    tl.setTable(sensors(400));
    auto& layer = tl.layer();
    const auto save = [&](const char* name) {
      score::test::run_events_for(50);
      app.mainWindow->grab().save(QStringLiteral("%1/%2.png").arg(dir, name));
      tl.shot(QRectF{0., 0., 900., 260.})
          .save(QStringLiteral("%1/%2_layer.png").arg(dir, name));
    };
    tl.clickCell(5, humidity);
    save("selected");
    tl.clickCell(9, state, Qt::ShiftModifier);
    save("range");
    tl.editCell(6, pressure);
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("1012.5");
    save("editing");
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("abc");
    tl.key(Qt::Key_Return);
    save("refused");
    tl.key(Qt::Key_Escape);
    QGuiApplication::clipboard()->setText("1\t2\n3\t4\n5\t6\n");
    tl.clickCell(10, humidity);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    save("pasted");

    tl.key(Qt::Key_Escape);
    tl.proc->setSize(QSizeF{460., 330.});
    tl.pr->setNodalMode(true);
    tl.inNode = true;
    score::test::run_events_for(200);
    tl.clickCell(3, temperature);
    tl.clickCell(6, pressure, Qt::ShiftModifier);
    tl.editCell(8, humidity);
    tl.key(Qt::Key_A, Qt::ControlModifier);
    tl.type("49.5");
    score::test::run_events_for(50);
    tl.shot(tl.layer().boundingRect().adjusted(-8., -30., 8., 8.))
        .save(QStringLiteral("%1/node_editing.png").arg(dir));
  });
}

TEST_CASE(
    "Dataset layer edit: integers kept exactly are deleted, cut and filled",
    "[dataset][layer][edit][exact]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Timeline tl{app, *doc};
    TableBuilder b{1};
    b.setName(0, "id");
    for(int r = 0; r < 20; r++)
    {
      b.time(r * 500'000'000LL);
      b.number(0, double(16777217 + 2 * r), true);
      b.endRow();
    }
    tl.setTable(b.finalize());
    const TablePtr original = tl.proc->table();
    REQUIRE(original->columns[0].exact >= 0);
    const auto exact = [&](int64_t r) { return *tl.proc->table()->exact(0, r); };

    // Deleted: missing everywhere, also for what plays
    tl.clickCell(2, 0);
    const int before = tl.steps();
    tl.key(Qt::Key_Delete);
    REQUIRE(tl.steps() == before + 1);
    CHECK(ossia::safe_isnan(tl.at(0, 2)));
    CHECK(exact(2) == missingInteger);
    CHECK(!tl.proc->table()->value(0, 2).valid());
    CHECK(exact(1) == 16777219);
    tl.doc.commandStack().undo();
    CHECK(sameTable(tl.proc->table(), original));
    CHECK(exact(2) == 16777221);

    // Copied two rows down
    tl.clickCell(1, 0);
    tl.key(Qt::Key_C, Qt::ControlModifier);
    tl.clickCell(3, 0);
    tl.key(Qt::Key_V, Qt::ControlModifier);
    CHECK(exact(3) == 16777219);

    // Filled down
    tl.clickCell(5, 0);
    tl.clickCell(7, 0, Qt::ShiftModifier);
    tl.key(Qt::Key_D, Qt::ControlModifier);
    CHECK(exact(6) == exact(5));
    CHECK(exact(7) == exact(5));
    CHECK(exact(8) == 16777217 + 16);
  });
}
