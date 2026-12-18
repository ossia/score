// The Dataset editor offscreen, driven as a user does: the grid reads the
// table where it is, the filter keeps the rows it says (never a missing
// cell), a drag on the plot chooses the rows played, and an edited cell is a
// new table, one undo step, undone bit for bit.

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/math/safe_math.hpp>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QMimeData>
#include <QLabel>
#include <QMouseEvent>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollBar>
#include <QSplitter>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Editor.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <score/model/Skin.hpp>
#include <Dataset/TableEdit.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <atomic>
#include <cstring>
#include <stdexcept>
#include <limits>

using namespace score::test;
using namespace Dataset;

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");

template <typename F>
bool waitFor(F&& pred, int ms = 10000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}

// 11 rows, one per second from 0 s.
//   speed: r * 1.5, missing at rows 2 and 9
//   pos:   (r, r + 10)
//   spec:  r % 3 floats
//   label: "row r", missing at row 5
TablePtr makeTable()
{
  TableBuilder b{4};
  b.setName(0, "speed");
  b.setUnit(0, "m/s");
  b.setName(1, "pos");
  b.setName(2, "spec");
  b.setName(3, "label");
  std::vector<float> list;
  for(int r = 0; r <= 10; r++)
  {
    b.time(int64_t(r) * 1'000'000'000);
    if(r == 2 || r == 9)
      b.missing(0);
    else
      b.number(0, r * 1.5, false);
    const float p[2]{float(r), float(r + 10)};
    b.list(1, p);
    list.clear();
    for(int k = 0; k < r % 3; k++)
      list.push_back(r + k * 0.5f);
    b.list(2, list);
    if(r == 5)
      b.missing(3);
    else
      b.text(3, "row " + std::to_string(r));
    b.endRow();
  }
  return b.finalize();
}

ProcessModel& addDataset(score::Document& doc)
{
  auto* proc = dynamic_cast<ProcessModel*>(add_process(doc, datasetUuid, {}));
  REQUIRE(proc);
  return *proc;
}

ProcessModel& embedded(score::Document& doc, TablePtr t)
{
  auto& data = addDataset(doc);
  data.setStorage(StorageMode::Embedded);
  data.setTable(std::move(t));
  return data;
}

QString cell(const TableModel& m, int row, int col, int role = Qt::DisplayRole)
{
  return m.data(m.index(row, col), role).toString();
}

std::vector<int64_t> shownRows(const TableModel& m)
{
  std::vector<int64_t> r;
  for(int i = 0; i < m.rowCount(); i++)
    r.push_back(m.tableRow(i));
  return r;
}

bool sameBits(const Table& a, const Table& b)
{
  if(a.numericBlocks.size() != b.numericBlocks.size())
    return false;
  for(std::size_t i = 0; i < a.numericBlocks.size(); i++)
  {
    const auto& x = a.numericBlocks[i];
    const auto& y = b.numericBlocks[i];
    if(x.size() != y.size()
       || (x.size() > 0
           && std::memcmp(x.data(), y.data(), x.size() * sizeof(float)) != 0))
      return false;
  }
  return sameContents(a, b);
}

void drag(QWidget& w, double x0, double x1)
{
  const double y = w.height() / 2.;
  auto send = [&](QEvent::Type type, double x, Qt::MouseButtons buttons) {
    const QPointF local{x, y};
    QMouseEvent e{type,        local,        w.mapToGlobal(local), Qt::LeftButton,
                  buttons,     Qt::NoModifier};
    QApplication::sendEvent(&w, &e);
  };
  send(QEvent::MouseButtonPress, x0, Qt::LeftButton);
  send(QEvent::MouseMove, (x0 + x1) / 2., Qt::LeftButton);
  send(QEvent::MouseMove, x1, Qt::LeftButton);
  send(QEvent::MouseButtonRelease, x1, Qt::NoButton);
}
}

TEST_CASE("Dataset editor: the grid reads the table", "[dataset][editor]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto table = makeTable();
    auto& data = embedded(*doc, table);
    Recipe r = data.recipe();
    r.timeUnit = TimeUnit::Milliseconds;
    data.setRecipe(r);

    Editor editor{data, doc->context(), nullptr};
    CHECK(data.externalUI == &editor);
    auto& m = editor.tableModel();
    // No copy: the table of the process
    CHECK(m.table() == data.table());
    CHECK(m.rowCount() == 11);
    CHECK(m.columnCount() == 5);

    CHECK(m.headerData(0, Qt::Horizontal, Qt::DisplayRole).toString() == "time (ms)");
    CHECK(m.headerData(1, Qt::Horizontal, Qt::DisplayRole).toString() == "speed (m/s)");
    CHECK(m.headerData(4, Qt::Horizontal, Qt::DisplayRole).toString() == "label");

    // Time, in the unit of the file
    CHECK(cell(m, 0, 0) == "0");
    CHECK(cell(m, 3, 0) == "3000");
    // Numeric, missing, vec, ragged, generic
    CHECK(cell(m, 3, 1) == "4.5");
    CHECK(cell(m, 2, 1).isEmpty());
    CHECK(cell(m, 4, 2) == "[4, 14]");
    CHECK(cell(m, 0, 3) == "[]");
    CHECK(cell(m, 5, 3) == "[5, 5.5]");
    CHECK(cell(m, 4, 4) == "row 4");
    CHECK(cell(m, 5, 4).isEmpty());
    // Only the cells can be edited, not the time
    CHECK_FALSE(m.flags(m.index(1, 0)) & Qt::ItemIsEditable);
    CHECK(m.flags(m.index(1, 1)) & Qt::ItemIsEditable);

    // The columns of the toolbar's menu
    auto* cols = editor.findChild<QListWidget*>("columns");
    REQUIRE(cols);
    REQUIRE(cols->count() == 4);
    CHECK(cols->item(0)->text() == "speed (m/s)");
    CHECK(cols->item(3)->text() == "label");

    // The checkboxes are the outlets: one undo step
    auto& stack = doc->commandStack();
    const int before = stack.currentIndex();
    cols->item(2)->setCheckState(Qt::Unchecked);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.selectedColumns() == std::vector<int>{0, 1, 3});
    stack.undo();
    CHECK(data.selectedColumns().empty());
    CHECK(cols->item(2)->checkState() == Qt::Checked);

    // Other time units, and no time column
    CHECK(timeText(*table, 3, TimeUnit::Seconds) == "3");
    CHECK(timeText(*table, 3, TimeUnit::Nanoseconds) == "3000000000");
    {
      TableBuilder b{1};
      b.time(1'700'000'000'123'456'789);
      b.number(0, 1., false);
      b.endRow();
      auto t = b.finalize();
      CHECK(timeText(*t, 0, TimeUnit::EpochMilliseconds) == "2023-11-14T22:13:20.123Z");
      CHECK(timeText(*t, 0, TimeUnit::EpochNanoseconds) == "2023-11-14T22:13:20.123456789Z");
    }
    {
      TableBuilder b{1};
      b.setRate(10.);
      for(int i = 0; i < 4; i++)
      {
        b.number(0, i, true);
        b.endRow();
      }
      auto t = b.finalize();
      CHECK(timeText(*t, 3, TimeUnit::Seconds) == "0.3");
    }
    {
      // Sample indices at 48 kHz: the index the file wrote, not its time
      TableBuilder b{1};
      b.setRate(48000.);
      for(int64_t idx : {0, 1, 13, 4'800'001})
      {
        b.time(*toNanoseconds(idx, TimeFormat{TimeUnit::SampleIndex, 48000.}));
        b.number(0, 1., false);
        b.endRow();
      }
      auto t = b.finalize();
      CHECK(timeText(*t, 1, TimeUnit::SampleIndex) == "1");
      CHECK(timeText(*t, 2, TimeUnit::SampleIndex) == "13");
      CHECK(timeText(*t, 3, TimeUnit::SampleIndex) == "4800001");
      CHECK(timeText(*t, 2, TimeUnit::Seconds) == "0.000270833");
    }
  });
}

TEST_CASE("Dataset editor: the filter", "[dataset][editor][filter]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto table = makeTable();
    const auto rows = [&](const char* text) {
      QString error;
      auto f = parseFilter(*table, text, error);
      INFO(text << ": " << error.toStdString());
      REQUIRE(f);
      return filterRows(*table, *f);
    };
    using V = std::vector<int64_t>;
    CHECK(rows("speed > 9") == V{7, 8, 10});
    CHECK(rows("speed <= 3") == V{0, 1});
    // A missing cell matches nothing, not even !=
    CHECK(rows("speed != 4.5") == V{0, 1, 4, 5, 6, 7, 8, 10});
    CHECK(rows("speed == 4.5") == V{3});
    CHECK(rows("pos.1 >= 18 and time < 9.5") == V{8, 9});
    CHECK(rows("time >= 2 AND speed < 7") == V{3, 4});

    QString error;
    CHECK_FALSE(parseFilter(*table, "label > 1", error));
    CHECK_FALSE(error.isEmpty());
    CHECK_FALSE(parseFilter(*table, "pos > 1", error));
    CHECK_FALSE(parseFilter(*table, "nothing > 1", error));
    CHECK_FALSE(parseFilter(*table, "speed > fast", error));
    CHECK_FALSE(parseFilter(*table, "speed", error));
    // As the expressions read them: spaces anywhere or none, "and" in any
    // case between spaces, a newline a space but not in a name
    CHECK(rows("  speed   >   9  ") == V{7, 8, 10});
    CHECK(rows("speed>9") == V{7, 8, 10});
    CHECK(rows("speed > 9 aNd speed > 9") == V{7, 8, 10});
    CHECK(rows("speed > 9\n") == V{7, 8, 10});
    CHECK(rows("speed\n> 9") == V{7, 8, 10});
    CHECK_FALSE(parseFilter(*table, "spe\ned > 9", error));
    CHECK_FALSE(parseFilter(*table, "speed > 9 and", error));
    CHECK_FALSE(parseFilter(*table, "speed > 9and speed > 9", error));
    CHECK_FALSE(parseFilter(*table, " and ", error));

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, table);
    Editor editor{data, doc->context(), nullptr};
    auto& m = editor.tableModel();
    auto* status = editor.findChild<QLabel*>("status");
    REQUIRE(status);

    editor.setFilter("speed > 9");
    CHECK_FALSE(editor.filtering());
    CHECK(shownRows(m) == V{7, 8, 10});
    CHECK(m.headerData(1, Qt::Vertical, Qt::DisplayRole).toString() == "8");
    CHECK(cell(m, 1, 1) == "12");
    CHECK(status->text() == "3 of 11 rows");

    // An error shows every row and says why
    editor.setFilter("label > 1");
    CHECK(m.rowCount() == 11);
    CHECK_FALSE(status->text().isEmpty());
    editor.setFilter("");
    CHECK(m.rowCount() == 11);

    // A large table is filtered on a worker; a newer filter wins
    TableBuilder b{1};
    b.setName(0, "x");
    const int64_t n = Editor::asyncFilterRows * 3;
    b.reserve(n);
    for(int64_t i = 0; i < n; i++)
    {
      b.time(i * 1000);
      if(i % 10 == 0)
        b.missing(0);
      else
        b.number(0, double(i % 100), true);
      b.endRow();
    }
    auto& big = embedded(*doc, b.finalize());
    Editor bigEditor{big, doc->context(), nullptr};
    bigEditor.setFilter("x < 50");
    CHECK(bigEditor.filtering());
    bigEditor.setFilter("x >= 95");
    REQUIRE(waitFor([&] { return !bigEditor.filtering(); }));
    // Let a stale result arrive, if one were to be shown
    waitFor([] { return false; }, 100);
    auto& bm = bigEditor.tableModel();
    CHECK(bm.rowCount() == int(n / 100 * 5));
    CHECK(bm.tableRow(0) == 95);
    CHECK(bm.tableRow(bm.rowCount() - 1) == n - 1);
  });
}

TEST_CASE("Dataset editor: a drag on the plot sets the rows played", "[dataset][editor][range]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    auto& stack = doc->commandStack();

    Editor editor{data, doc->context(), nullptr};
    editor.resize(1000, 700);
    editor.show();
    auto* plot = editor.findChild<QWidget*>("plot");
    auto* clear = editor.findChild<QToolButton*>("rangeChip");
    REQUIRE(plot);
    REQUIRE(clear);
    REQUIRE(waitFor([&] { return plot->width() > 100; }));
    // The chip is there when a range is
    CHECK(clear->isHidden());

    // 2.5 s to 7.5 s of the 10 s of the rows
    const double w = plot->width();
    const int before = stack.currentIndex();
    drag(*plot, 0.25 * w, 0.75 * w);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.range() == RowRange{3, 7});
    CHECK(!clear->isHidden());
    CHECK(clear->text() == QStringLiteral("3-7 s"));
    // The close mark is drawn by the chip, not a glyph of the text
    auto* chip = dynamic_cast<ChipButton*>(clear);
    REQUIRE(chip);
    CHECK(chip->closeMark());
    CHECK(!chip->text().contains(QChar(0x2715)));

    // Right to left is the same
    stack.undo();
    CHECK(data.range() == RowRange{});
    drag(*plot, 0.75 * w, 0.25 * w);
    CHECK(data.range() == RowRange{3, 7});
    stack.undo();
    CHECK(data.range() == RowRange{});
    stack.redo();
    CHECK(data.range() == RowRange{3, 7});

    // A click is not a selection: it picks the column of the card
    const int clicked = stack.currentIndex();
    // The last lane is "label": the middle of the view is another
    editor.setCardColumn(3);
    drag(*plot, 0.5 * w, 0.5 * w);
    CHECK(stack.currentIndex() == clicked);
    CHECK(editor.cardColumn() >= 0);
    CHECK(editor.cardColumn() != 3);

    // Clear: every row, one step
    clear->click();
    CHECK(data.range() == RowRange{});
    CHECK(stack.currentIndex() == clicked + 1);
    stack.undo();
    CHECK(data.range() == RowRange{3, 7});
  });
}

TEST_CASE("Dataset editor: editing an embedded table", "[dataset][editor][edit]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    auto& stack = doc->commandStack();
    const TablePtr original = data.table();

    Editor editor{data, doc->context(), nullptr};
    auto& m = editor.tableModel();
    auto* status = editor.findChild<QLabel*>("status");
    REQUIRE(status);

    int changes = 0;
    QObject::connect(&data, &ProcessModel::tableChanged, [&] { changes++; });

    // A number: a new table, which the executor is given
    int before = stack.currentIndex();
    REQUIRE(m.setData(m.index(3, 1), "42.25", Qt::EditRole));
    CHECK(stack.currentIndex() == before + 1);
    CHECK(changes == 1);
    REQUIRE(data.table() != original);
    CHECK(data.table()->numeric(0, 3)[0] == 42.25f);
    CHECK(data.table()->columns[0].max == 42.25f);
    CHECK(cell(m, 3, 1) == "42.25");
    // The original is untouched
    CHECK(original->numeric(0, 3)[0] == 4.5f);

    stack.undo();
    CHECK(changes == 2);
    CHECK(sameBits(*data.table(), *original));
    stack.redo();
    CHECK(data.table()->numeric(0, 3)[0] == 42.25f);
    stack.undo();

    // Text in a number column: refused, nothing done
    before = stack.currentIndex();
    CHECK_FALSE(m.setData(m.index(3, 1), "fast", Qt::EditRole));
    CHECK(stack.currentIndex() == before);
    CHECK_FALSE(status->text().isEmpty());
    CHECK(sameBits(*data.table(), *original));

    // Empty: a missing cell; a missing cell given a value, then undone
    REQUIRE(m.setData(m.index(4, 1), "", Qt::EditRole));
    CHECK_FALSE(ossia::safe_isfinite(data.table()->numeric(0, 4)[0]));
    CHECK(data.table()->columns[0].nonFinite == 3);
    REQUIRE(m.setData(m.index(2, 1), "1", Qt::EditRole));
    CHECK(data.table()->numeric(0, 2)[0] == 1.f);
    stack.undo();
    stack.undo();
    CHECK(sameBits(*data.table(), *original));

    // A vec2 takes two numbers
    CHECK_FALSE(m.setData(m.index(1, 2), "3", Qt::EditRole));
    REQUIRE(m.setData(m.index(1, 2), "3, 4", Qt::EditRole));
    CHECK(data.table()->numeric(1, 1)[0] == 3.f);
    CHECK(data.table()->numeric(1, 1)[1] == 4.f);

    // A ragged list of another length: the rows after it move
    REQUIRE(m.setData(m.index(4, 3), "[7, 8, 9]", Qt::EditRole));
    {
      const auto& t = *data.table();
      const auto l = t.list(2, 4);
      CHECK(std::vector<float>(l.begin(), l.end()) == std::vector<float>{7.f, 8.f, 9.f});
      const auto next = t.list(2, 5);
      CHECK(std::vector<float>(next.begin(), next.end()) == std::vector<float>{5.f, 5.5f});
      CHECK(t.valid());
    }

    // Generic: text, or a value score reads
    REQUIRE(m.setData(m.index(5, 4), "hello", Qt::EditRole));
    CHECK(data.table()->any(3, 5) == ossia::value{std::string("hello")});
    REQUIRE(m.setData(m.index(6, 4), "1.5", Qt::EditRole));
    CHECK(data.table()->any(3, 6) == ossia::value{1.5f});
    // What the grid gives to edit reads back the same
    const QString edit = cell(m, 5, 4, Qt::EditRole);
    REQUIRE(m.setData(m.index(5, 4), edit, Qt::EditRole));
    CHECK(data.table()->any(3, 5) == ossia::value{std::string("hello")});

    for(int i = 0; i < 5; i++)
      stack.undo();
    CHECK(sameBits(*data.table(), *original));

    // Through a filter: the row of the table
    editor.setFilter("speed > 9");
    REQUIRE(m.tableRow(0) == 7);
    REQUIRE(m.setData(m.index(0, 1), "-1", Qt::EditRole));
    CHECK(data.table()->numeric(0, 7)[0] == -1.f);
    stack.undo();
    CHECK(sameBits(*data.table(), *original));
  });
}

TEST_CASE("Dataset editor: a cell edit copies its column only", "[dataset][editor][edit]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    constexpr int cols = 100;
    constexpr int64_t rows = 100'000;
    TableBuilder b{cols};
    b.reserve(rows);
    for(int64_t r = 0; r < rows; r++)
    {
      b.time(r * 1'000'000);
      for(int c = 0; c < cols; c++)
        b.number(c, double(r) * 0.5 + c, false);
      b.endRow();
    }
    auto& data = embedded(*doc, b.finalize());
    const TablePtr original = data.table();
    REQUIRE(original->numericBlocks.size() == std::size_t(cols));

    // What copying every block of the table costs
    QElapsedTimer timer;
    timer.start();
    {
      Table full = *original;
      for(auto& block : full.numericBlocks)
        (void)block.mut();
      (void)full.time.mut();
      REQUIRE(full.numericBlocks[0].identity() != original->numericBlocks[0].identity());
    }
    const auto fullNs = timer.nsecsElapsed();

    constexpr int column = 37;
    constexpr int64_t row = 54'321;
    // What the edit costs to the table: the command also rebuilds the outlets
    timer.restart();
    const TablePtr probe = withCell(*original, row, column, Cell{{42.f}, {}});
    const auto editNs = timer.nsecsElapsed();
    REQUIRE(probe);

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new EditCell{data, row, column, Cell{{42.f}, {}}});

    const TablePtr edited = data.table();
    REQUIRE(edited != original);
    CHECK(edited->numeric(column, row)[0] == 42.f);
    CHECK(original->numeric(column, row)[0] == float(double(row) * 0.5 + column));
    CHECK(edited->time.identity() == original->time.identity());
    for(int c = 0; c < cols; c++)
    {
      const auto off = edited->columns[c].offset;
      INFO("column " << c);
      if(c == column)
        CHECK(edited->numericBlocks[off].identity() != original->numericBlocks[off].identity());
      else
        CHECK(edited->numericBlocks[off].identity() == original->numericBlocks[off].identity());
    }
    // One column of a hundred
    INFO("edit " << editNs / 1000 << " us, copy of the table " << fullNs / 1000 << " us");
    CHECK(editNs * 5 < fullNs);

    auto& stack = doc->commandStack();
    stack.undo();
    CHECK(sameBits(*data.table(), *original));
    for(int c = 0; c < cols; c++)
      if(c != column)
        CHECK(
            data.table()->numericBlocks[c].identity()
            == original->numericBlocks[c].identity());
    stack.redo();
    CHECK(data.table()->numeric(column, row)[0] == 42.f);
    CHECK(sameContents(*data.table(), *edited));
  });
}

TEST_CASE("Dataset editor: a referenced table is embedded to be edited", "[dataset][editor][edit]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/data.csv";
    write_file(file, "time,x\n0,1\n1,2\n2,3\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    {
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, file});
    }
    REQUIRE(waitFor([&] { return data.status() == ProcessModel::Status::Ready; }));
    REQUIRE(data.storage() == StorageMode::Reference);
    const TablePtr read = data.table();

    auto& stack = doc->commandStack();
    Editor editor{data, doc->context(), nullptr};
    auto& m = editor.tableModel();

    // Not embedded: nothing changes
    int asked = 0;
    editor.setEmbedConfirmation([&] {
      asked++;
      return false;
    });
    int before = stack.currentIndex();
    CHECK_FALSE(m.setData(m.index(1, 1), "20", Qt::EditRole));
    CHECK(asked == 1);
    CHECK(stack.currentIndex() == before);
    CHECK(data.storage() == StorageMode::Reference);
    CHECK(data.table() == read);

    // Invalid text is refused before asking
    CHECK_FALSE(m.setData(m.index(1, 1), "twenty", Qt::EditRole));
    CHECK(asked == 1);

    // Embedded, then edited, in one step
    editor.setEmbedConfirmation([&] {
      asked++;
      return true;
    });
    REQUIRE(m.setData(m.index(1, 1), "20", Qt::EditRole));
    CHECK(asked == 2);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.storage() == StorageMode::Embedded);
    CHECK(data.table()->numeric(0, 1)[0] == 20.f);
    // The file is not written
    QFile f{file};
    REQUIRE(f.open(QIODevice::ReadOnly));
    CHECK(f.readAll() == "time,x\n0,1\n1,2\n2,3\n");

    stack.undo();
    CHECK(stack.currentIndex() == before);
    CHECK(data.storage() == StorageMode::Reference);
    CHECK(sameBits(*data.table(), *read));

    // Now embedded: no question
    stack.redo();
    REQUIRE(m.setData(m.index(2, 1), "30", Qt::EditRole));
    CHECK(asked == 2);
  });
}

namespace
{
//! A streamed table's pages read from memory, held while `hold` is set
struct HeldPages final : RowSource
{
  TablePtr table;
  mutable std::atomic<int> reads{}, inFlight{}, mostInFlight{}, throws{};
  std::atomic<bool> hold{true};
  bool read(int64_t first, int64_t count, Table& out, QString&) const override
  {
    reads++;
    const int n = ++inFlight;
    for(int m = mostInFlight; n > m && !mostInFlight.compare_exchange_weak(m, n);)
      ;
    while(hold)
      QThread::msleep(1);
    inFlight--;
    if(throws > 0)
    {
      throws--;
      throw std::runtime_error("the disk went away");
    }
    prepareChunk(*table, count, out);
    const auto& c = table->columns[0];
    auto& dst = out.numericBlocks[c.offset].mut();
    const auto& src = table->numericBlocks[c.offset];
    std::copy_n(src.begin() + first, count, dst.begin());
    return true;
  }
};
}

// The grid of a streamed table scrolled quickly over 40 pages while its file
// is slow: two pages read at once, the last asked first, the oldest dropped;
// a read that throws is answered; a closed grid reads nothing more.
TEST_CASE("Dataset editor: the pages of a slow streamed table", "[dataset][editor][stream]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    constexpr int64_t pages = 60;
    TableBuilder b{1};
    b.setName(0, "v");
    for(int64_t r = 0; r < pages * TableModel::pageRows; r++)
    {
      b.time(r * 1'000'000);
      b.number(0, double(r), false);
      b.endRow();
    }
    auto source = std::make_shared<HeldPages>();
    source->table = b.finalize();
    auto stream = std::make_shared<Stream>();
    stream->source = source;
    stream->schema = *source->table;

    auto m = std::make_unique<TableModel>();
    m->setStream(stream, TimeUnit::Seconds);
    const auto ask = [&](int64_t page) {
      return cell(*m, int(page * TableModel::pageRows), 1);
    };
    for(int64_t p = 0; p < 40; p++)
      CHECK(ask(p) == QStringLiteral("..."));
    run_events_for(100);
    CHECK(source->mostInFlight <= int(TableModel::maxReads));
    CHECK(source->reads <= int(TableModel::maxReads));
    CHECK(m->pendingPages() <= TableModel::maxPages + TableModel::maxReads);

    source->hold = false;
    REQUIRE(waitFor([&] { return m->pendingPages() == 0; }));
    CHECK(source->mostInFlight <= int(TableModel::maxReads));
    // The two first, then the 32 last asked, the last first; the 6 between
    // were scrolled away. The 32 pages kept are those read last: 8 to 39.
    CHECK(source->reads == int(TableModel::maxReads + TableModel::maxPages));
    CHECK(ask(39) == QStringLiteral("9984"));
    CHECK(ask(8) == QStringLiteral("2048"));

    // A read that throws is answered: the page is read again when shown
    source->throws = 1;
    CHECK(ask(50) == QStringLiteral("..."));
    REQUIRE(waitFor([&] { return m->pendingPages() == 0; }));
    CHECK(ask(50) == QStringLiteral("..."));
    REQUIRE(waitFor([&] { return ask(50) == QStringLiteral("12800"); }));

    // Closed while its file is slow: the pages not started are not read
    source->hold = true;
    const int before = source->reads;
    for(int64_t p = 51; p < 59; p++)
      (void)ask(p);
    run_events_for(100);
    const int started = source->reads - before;
    CHECK(started <= int(TableModel::maxReads));
    m.reset();
    source->hold = false;
    run_events_for(300);
    CHECK(source->reads - before == started);
  });
}

TEST_CASE("Dataset editor: millions of rows", "[dataset][editor][large]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const int64_t n = 2'000'000;
    TableBuilder b{2};
    b.setName(0, "a");
    b.setName(1, "b");
    b.reserve(n);
    for(int64_t i = 0; i < n; i++)
    {
      b.time(i * 1'000'000);
      b.number(0, double(i), true);
      b.number(1, std::sin(i * 0.01), false);
      b.endRow();
    }
    auto& data = embedded(*doc, b.finalize());

    QElapsedTimer timer;
    timer.start();
    Editor editor{data, doc->context(), nullptr};
    editor.resize(1000, 700);
    editor.show();
    auto* view = editor.findChild<QTableView*>("table");
    REQUIRE(view);
    QCoreApplication::processEvents();
    timer.restart();

    // Scrolling paints the rows shown, wherever they are: no row is measured
    // or copied. About 30 ms in a debug build.
    for(int k = 0; k <= 20; k++)
    {
      view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum() * k / 20);
      (void)view->viewport()->grab();
    }
    const auto scroll = timer.elapsed();
    CHECK(editor.tableModel().rowCount() == n);
    CHECK(cell(editor.tableModel(), int(n - 1), 1) == QString::number(n - 1));
    CHECK(scroll < 1000);
  });
}

TEST_CASE("Dataset editor: the card of a column", "[dataset][editor][card]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    Editor editor{data, doc->context(), nullptr};
    const auto text = [&](const char* name) {
      auto* l = editor.findChild<QLabel*>(name);
      REQUIRE(l);
      return l->text();
    };
    auto* box = editor.findChild<QComboBox*>("cardColumn");
    REQUIRE(box);
    REQUIRE(box->count() == 4);

    // The first column with an outlet
    CHECK(editor.cardColumn() == 0);
    CHECK(box->currentText() == "speed");
    // The ossia unit the outlet declares; the file's text in the tooltip
    CHECK(text("cardUnit") == "speed.m/s");
    CHECK(editor.findChild<QLabel*>("cardUnit")->toolTip().contains("In the file: m/s."));
    CHECK(text("cardType") == "float (numeric)");
    CHECK(text("cardMin") == "0");
    CHECK(text("cardMax") == "15");
    // 0, 1.5, 4.5, ... 15 without rows 2 and 9
    CHECK(text("cardMean") == QString::number((0 + 1 + 3 + 4 + 5 + 6 + 7 + 8 + 10) * 1.5 / 9., 'g', 6));
    CHECK(text("cardMissing") == "2");

    // Its histogram counts the values that are there
    auto* chart = editor.findChild<QWidget*>("cardChart");
    REQUIRE(chart);

    // Chosen in its box, or from the grid
    box->setCurrentIndex(1);
    CHECK(editor.cardColumn() == 1);
    CHECK(text("cardType") == "vec2");
    CHECK(text("cardUnit") == QStringLiteral("—"));
    auto* view = editor.findChild<QTableView*>("table");
    REQUIRE(view);
    view->setCurrentIndex(editor.tableModel().index(2, 3));
    CHECK(editor.cardColumn() == 2);
    CHECK(box->currentIndex() == 2);
    CHECK(text("cardType") == "lists");
    view->setCurrentIndex(editor.tableModel().index(2, 4));
    CHECK(text("cardType") == "string");
    CHECK(text("cardMissing") == "1");
    CHECK(text("cardMin").isEmpty());

    // Follows the table: an edited cell changes the statistics
    editor.setCardColumn(0);
    REQUIRE(editor.tableModel().setData(editor.tableModel().index(3, 1), "100", Qt::EditRole));
    CHECK(text("cardMax") == "100");
    doc->commandStack().undo();
    CHECK(text("cardMax") == "15");

    // The card can be put away
    auto* toggle = editor.findChild<QToolButton*>("cardToggle");
    auto* card = editor.findChild<QWidget*>("card");
    REQUIRE(toggle);
    REQUIRE(card);
    editor.show();
    CHECK(card->isVisible());
    toggle->click();
    CHECK_FALSE(card->isVisible());
    toggle->click();
    CHECK(card->isVisible());
  });
}

TEST_CASE("Dataset editor: the toolbar's reading and columns", "[dataset][editor]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    auto& stack = doc->commandStack();
    Editor editor{data, doc->context(), nullptr};
    editor.resize(1000, 640);
    editor.show();
    waitFor([] { return false; }, 100);
    auto* curves = editor.findChild<QToolButton*>("modeCurves");
    auto* strip = editor.findChild<QToolButton*>("modeStrip");
    auto* rows = editor.findChild<QToolButton*>("modeRows");
    auto* delta = editor.findChild<QToolButton*>("delta");
    REQUIRE(curves);
    REQUIRE(strip);
    REQUIRE(rows);
    REQUIRE(delta);
    CHECK(curves->isChecked());
    CHECK_FALSE(delta->isVisible());

    // The layer's reading: one undo step, and the layer's change shows here
    int before = stack.currentIndex();
    strip->click();
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.viewMode() == ViewMode::Strip);
    CHECK(strip->isChecked());
    CHECK(delta->isVisible());
    delta->click();
    CHECK(data.stripDelta());
    CHECK(stack.currentIndex() == before + 2);
    stack.undo();
    stack.undo();
    CHECK(data.viewMode() == ViewMode::Curves);
    CHECK(curves->isChecked());
    CHECK_FALSE(delta->isChecked());
    data.setViewMode(ViewMode::Rows);
    CHECK(rows->isChecked());
    CHECK_FALSE(delta->isVisible());

    // The columns: searched, all, none then one
    auto* list = editor.findChild<QListWidget*>("columns");
    auto* search = editor.findChild<QLineEdit*>("columnSearch");
    auto* all = editor.findChild<QToolButton*>("allColumns");
    auto* none = editor.findChild<QToolButton*>("noColumns");
    REQUIRE(list);
    REQUIRE(search);
    REQUIRE(all);
    REQUIRE(none);
    search->setText("p");
    CHECK_FALSE(list->item(0)->isHidden()); // speed
    CHECK_FALSE(list->item(1)->isHidden()); // pos
    CHECK_FALSE(list->item(2)->isHidden()); // spec
    CHECK(list->item(3)->isHidden());       // label
    search->setText("pos");
    // None of the ones shown: the others stay, one step
    before = stack.currentIndex();
    none->click();
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.selectedColumns() == std::vector<int>{0, 2, 3});
    CHECK(list->item(1)->checkState() == Qt::Unchecked);
    // None of all of them: nothing to play, nothing done until one is
    // checked again
    search->clear();
    none->click();
    CHECK(stack.currentIndex() == before + 1);
    list->item(3)->setCheckState(Qt::Checked);
    CHECK(stack.currentIndex() == before + 2);
    CHECK(data.selectedColumns() == std::vector<int>{3});
    all->click();
    CHECK(stack.currentIndex() == before + 3);
    CHECK(data.selectedColumns().empty());
  });
}

TEST_CASE("Dataset editor: narrow, its parts are stacked", "[dataset][editor]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    Editor editor{data, doc->context(), nullptr};
    // A window, whatever it was docked in
    CHECK(editor.size() == QSize(1000, 640));
    editor.show();
    auto* split = editor.findChild<QSplitter*>("split");
    REQUIRE(split);
    REQUIRE(waitFor([&] { return editor.width() >= 1000; }));
    CHECK(split->orientation() == Qt::Horizontal);

    // A side panel's width
    editor.resize(360, 900);
    REQUIRE(waitFor([&] { return editor.width() == 360; }));
    CHECK(split->orientation() == Qt::Vertical);
    auto* card = editor.findChild<QWidget*>("card");
    auto* plot = editor.findChild<QWidget*>("plot");
    REQUIRE(card);
    REQUIRE(plot);
    CHECK(card->geometry().top() > plot->geometry().bottom());

    editor.resize(Editor::narrowWidth + 10, 640);
    REQUIRE(waitFor([&] { return editor.width() == Editor::narrowWidth + 10; }));
    CHECK(split->orientation() == Qt::Horizontal);

    // Docked, then out of the dock: the size of a window again
    QWidget dock;
    dock.resize(300, 1200);
    editor.setParent(&dock);
    editor.resize(300, 1200);
    editor.setParent(nullptr);
    CHECK(editor.size() == QSize(1000, 640));
    editor.close();
  });
}

TEST_CASE(
    "Dataset cells: a range over every tier is one command", "[dataset][editor][edit]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = embedded(*doc, makeTable());
    const TablePtr original = data.table();
    const auto& t = *original;
    const auto list = [](const Table& t, int c, int64_t r) {
      const auto l = t.list(c, r);
      return std::vector<float>(l.begin(), l.end());
    };

    // Rows 3–6 of speed, pos, spec, label
    const int columns[]{0, 1, 2, 3};
    CellRange r = cellsOf(t, 3, 4, columns);
    REQUIRE(r.columns.size() == 4);
    REQUIRE(cellsFit(t, r));
    // As they are: the same table
    CHECK(sameBits(*withCells(t, r), t));

    ossia::safe_set_nan(r.columns[0].floats[1]); // speed, row 4
    r.columns[1].floats[2 * 2 + 1] = 99.f;       // pos[1], row 5
    REQUIRE(setCell(r.columns[2], t.columns[2], 0, Cell{{1.f, 2.f, 3.f, 4.f}, {}}));
    REQUIRE(setCell(r.columns[2], t.columns[2], 2, Cell{})); // row 5, was 3 floats
    REQUIRE(setCell(r.columns[3], t.columns[3], 3, Cell{{}, std::string{"x"}}));
    // A numeric cell of another width does not fit
    CHECK(!setCell(r.columns[1], t.columns[1], 0, Cell{{1.f}, {}}));

    auto& stack = doc->commandStack();
    const int before = stack.currentIndex();
    CommandDispatcher<>{doc->context().commandStack}.submit(new EditCell{data, r});
    CHECK(stack.currentIndex() == before + 1);
    {
      const auto& e = *data.table();
      CHECK(e.valid());
      CHECK(ossia::safe_isnan(e.numeric(0, 4)[0]));
      CHECK(e.columns[0].nonFinite == t.columns[0].nonFinite + 1);
      CHECK(e.numeric(1, 5)[1] == 99.f);
      CHECK(e.numeric(1, 5)[0] == 5.f);
      CHECK(list(e, 2, 3) == std::vector<float>{1.f, 2.f, 3.f, 4.f});
      CHECK(list(e, 2, 5).empty());
      // The lists around it moved, unchanged
      for(int64_t row : {0, 1, 2, 4, 6, 7, 8, 9, 10})
        CHECK(list(e, 2, row) == list(t, 2, row));
      CHECK(e.any(3, 6) == ossia::value{std::string{"x"}});
      CHECK(e.any(3, 7) == t.any(3, 7));
    }

    stack.undo();
    CHECK(sameBits(*data.table(), t));
    stack.redo();
    const TablePtr edited = data.table();

    // The command as the history saves it, then redone and undone
    {
      stack.undo();
      EditCell saved{data, r};
      EditCell loaded;
      loaded.deserialize(saved.serialize());
      loaded.redo(doc->context());
      CHECK(sameContents(*data.table(), *edited));
      loaded.undo(doc->context());
      CHECK(sameBits(*data.table(), t));
    }

    // What does not fit
    {
      CHECK(cellsOf(t, 9, 3, columns).columns.empty());
      CHECK(cellsOf(t, -1, 1, columns).columns.empty());
      const int twice[]{0, 0};
      CHECK(!cellsFit(t, cellsOf(t, 0, 1, twice)));
      CellRange bad = cellsOf(t, 0, 2, columns);
      bad.columns[1].floats.pop_back();
      CHECK(!cellsFit(t, bad));
      CHECK(!withCells(t, bad));
    }
  });
}

TEST_CASE("Dataset cells: text copied and pasted", "[dataset][editor][edit]")
{
  // The values of cells copied are read through score's serialization
  run_in_app([](const score::GUIApplicationContext&) {
    using Grid = std::vector<std::vector<QString>>;
    CHECK(parseDelimited("1\t2\n3\t4\n") == Grid{{"1", "2"}, {"3", "4"}});
    CHECK(parseDelimited("1\t2\r\n3\t\r\n") == Grid{{"1", "2"}, {"3", ""}});
    // One cell: the whole text, commas and all
    CHECK(parseDelimited("[1, 2]") == Grid{{"[1, 2]"}});
    // Lines without tabs: comma-separated, quotes keep a comma in a cell
    CHECK(
        parseDelimited("1,2\n\"[3, 4]\",\"a \"\"b\"\"\"\n")
        == Grid{{"1", "2"}, {"[3, 4]", "a \"b\""}});

    // Text written for other applications reads back in the same shape
    for(const Grid& g :
        {Grid{{"a,b"}, {"c,d"}}, Grid{{"x\ty", "say \"hi\""}, {"line\nbreak", ""}},
         Grid{{"[1, 2]"}}, Grid{{"\"quoted\""}}, Grid{{"a\nb"}}, Grid{{""}, {"z"}}})
    {
      const QString text = delimitedText(g);
      INFO(text.toStdString());
      CHECK(parseDelimited(text) == g);
    }
    // A payload that is not of this format: its text is used
    {
      QMimeData m;
      m.setData(cellsMimeType(), QByteArray("\x44\x53\x43\x31\x7f\xff\xff\xff", 8));
      m.setText("1\t2\n");
      const auto c = clipboardCells(&m);
      REQUIRE(c);
      CHECK(!c->exact);
      CHECK(c->text == Grid{{"1", "2"}});
      QMimeData empty;
      CHECK(!clipboardCells(&empty));
    }

    // What a cell copies reads back as the same cell
    const auto t = makeTable();
    QString error;
    for(int64_t row = 0; row < t->rows; row++)
    {
      INFO("row " << row);
      for(int c : {0, 2, 3})
      {
        const auto cell = parseCell(*t, c, cellEditText(*t, c, -1, row), error);
        REQUIRE(cell);
        const auto old = cellOf(*t, row, c);
        CHECK(cell->value == old.value);
        REQUIRE(cell->floats.size() == old.floats.size());
        // memcmp takes no null pointer, even for 0 bytes
        CHECK((
            old.floats.empty()
            || std::memcmp(cell->floats.data(), old.floats.data(), old.floats.size() * 4)
                   == 0));
      }
      for(int k : {0, 1})
      {
        const auto f = parseComponent(*t, 1, cellEditText(*t, 1, k, row), error);
        REQUIRE(f);
        CHECK(*f == t->numeric(1, row)[k]);
      }
    }
    CHECK(!parseComponent(*t, 1, "a", error));
    CHECK(ossia::safe_isnan(*parseComponent(*t, 1, "", error)));
    CHECK(!parseComponent(*t, 3, "1", error));

    // Copied from the table: the same cells, missing ones too
    {
      const std::pair<int, int> sources[]{{0, -1}, {1, 1}, {2, -1}, {3, -1}};
      std::unique_ptr<QMimeData> m{cellsMimeData(*t, sources, 0, t->rows - 1)};
      const auto c = clipboardCells(m.get());
      REQUIRE(c);
      REQUIRE(c->exact);
      REQUIRE(c->rows() == std::size_t(t->rows));
      for(int64_t row = 0; row < t->rows; row++)
      {
        INFO("row " << row);
        REQUIRE(c->columns(row) == 4);
        for(int i : {0, 2, 3})
        {
          const auto cell = cellFromValue(*t, sources[i].first, c->values[row][i], error);
          REQUIRE(cell);
          const auto old = cellOf(*t, row, sources[i].first);
          CHECK(cell->value == old.value);
          REQUIRE(cell->floats.size() == old.floats.size());
          CHECK((
              old.floats.empty()
              || std::memcmp(cell->floats.data(), old.floats.data(), old.floats.size() * 4)
                     == 0));
        }
        const auto f = componentFromValue(*t, 1, c->values[row][1], error);
        REQUIRE(f);
        CHECK(*f == t->numeric(1, row)[1]);
      }
      // And as text, in the same shape
      CHECK(parseDelimited(m->text()).size() == std::size_t(t->rows));
    }

    // An int column takes whole numbers, a bool one 0, 1, true or false
    TableBuilder b{2};
    b.setName(0, "count");
    b.setName(1, "on");
    b.time(0);
    b.number(0, 2, true);
    b.boolean(1, true);
    b.endRow();
    const auto typed = b.finalize();
    REQUIRE(typed->columns[0].type == ossia::val_type::INT);
    REQUIRE(typed->columns[1].type == ossia::val_type::BOOL);
    CHECK(!parseCell(*typed, 0, "inf", error));
    for(const char* bad : {"1.75", "3e10", "[1.5]"})
    {
      INFO(bad);
      CHECK(!parseCell(*typed, 0, bad, error));
      CHECK(error.contains("whole number"));
    }
    CHECK(parseCell(*typed, 0, "-7", error)->floats == std::vector<float>{-7.f});
    CHECK(ossia::safe_isnan(parseCell(*typed, 0, "", error)->floats[0]));
    for(const char* bad : {"5", "0.5", "-1"})
    {
      INFO(bad);
      CHECK(!parseCell(*typed, 1, bad, error));
      CHECK(error.contains("true or false"));
    }
    CHECK(parseCell(*typed, 1, "false", error)->floats == std::vector<float>{0.f});
    CHECK(parseCell(*typed, 1, "1", error)->floats == std::vector<float>{1.f});
    CHECK(parseCell(*typed, 1, cellEditText(*typed, 1, -1, 0), error)->floats
          == std::vector<float>{1.f});
  });
}

// The time-range chip's close mark: a cross of the stroke of score's other
// close marks, light on the chip at rest, the skin's accent under the mouse,
// and away from the text (it was the style's dialog close icon: dark on the
// dark chip).
TEST_CASE("Dataset editor: the time-range chip's close mark reads on the chip", "[dataset][editor][range]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    const auto& skin = score::Skin::instance();
    ChipButton chip{QStringLiteral("3-7 s"), nullptr};
    chip.setCloseMark(true);
    chip.resize(chip.sizeHint());
    // Room for the text and the mark
    ChipButton plain{QStringLiteral("3-7 s"), nullptr};
    CHECK(chip.sizeHint().width() == plain.sizeHint().width() + ChipButton::closeMarkRoom);
    const QRectF mark = chip.closeMarkRect();
    CHECK(mark.width() == ChipButton::closeMarkSide);
    CHECK(mark.right() <= chip.width() - 6.);
    CHECK(std::abs(mark.center().y() - chip.height() / 2.) <= 0.5);

    // The brightest pixel of the mark against the chip's fill
    const auto strongest = [&](const QImage& img) {
      const QColor fill = img.pixelColor(int(mark.left()) - 3, chip.height() / 2);
      int best = 0;
      QColor at;
      for(int y = int(mark.top()); y <= int(mark.bottom()); y++)
        for(int x = int(mark.left()); x <= int(mark.right()); x++)
        {
          const QColor c = img.pixelColor(x, y);
          const int d = std::abs(c.red() - fill.red()) + std::abs(c.green() - fill.green())
                        + std::abs(c.blue() - fill.blue());
          if(d > best)
          {
            best = d;
            at = c;
          }
        }
      return std::pair{best, at};
    };
    const auto [rest, restColor] = strongest(chip.grab().toImage());
    INFO("rest " << restColor.name().toStdString());
    // As light as score's close_off icon on the chip: far from its fill
    CHECK(rest > 300);
    CHECK(restColor.red() == restColor.green());

    // Under the mouse: the accent
    chip.setAttribute(Qt::WA_UnderMouse, true);
    const auto [hover, hoverColor] = strongest(chip.grab().toImage());
    INFO("hover " << hoverColor.name().toStdString());
    CHECK(hover > 200);
    const QColor accent = skin.Emphasis1.main.brush.color();
    CHECK(std::abs(hoverColor.green() - accent.green()) < 40);
    CHECK(std::abs(hoverColor.blue() - accent.blue()) < 40);
    CHECK(hoverColor.red() < 100);

    // No mark: nothing drawn there
    plain.setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    plain.resize(chip.size());
    const QImage none = plain.grab().toImage();
    const QColor fill = none.pixelColor(int(mark.left()) - 3, chip.height() / 2);
    for(int x = int(mark.left()); x <= int(mark.right()); x++)
      CHECK(none.pixelColor(x, int(mark.center().y())) == fill);
  });
}
