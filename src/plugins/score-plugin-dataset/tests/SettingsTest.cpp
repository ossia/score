// The settings of a Dataset, tabs of its editor, driven as a user does: each
// edit is one undo step,
// and a cable from a column's outlet stays on that column whatever the
// columns around it do, through undo and redo and through a file that is
// read again with another column in it.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Process/Commands/EditPort.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/CollapsibleSection.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/dataspace/dataspace.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QMenu>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QLabel>
#include <QFormLayout>
#include <QMenu>
#include <QStandardItemModel>
#include <QToolButton>
#include <QTemporaryDir>
#include <QThread>
#include <QPointer>
#include <QApplication>
#include <QMessageBox>
#include <QTimer>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/SettingsTabs.hpp>
#include <Dataset/Editor.hpp>
#include <Dataset/GpuOutputsEditor.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <QDir>
#include <QAbstractItemView>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegatePresenter.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>
#include <QScrollArea>
#include <QTableWidget>
#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include "PortsSnapshot.hpp"

#include <atomic>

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

ProcessModel& addDataset(score::Document& doc)
{
  auto* proc = dynamic_cast<ProcessModel*>(add_process(doc, datasetUuid, {}));
  REQUIRE(proc);
  return *proc;
}

void loadFile(score::Document& doc, ProcessModel& proc, const QString& path)
{
  Recipe r;
  r.format = "csv";
  r.timeColumn = 0;
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit(new SetRecipe{proc, r});
  disp.submit(new SetSource{proc, path});
  REQUIRE(waitFor([&] { return proc.status() == ProcessModel::Status::Ready; }));
}

//! The file read again has other columns: they are taken, as with the
//! settings' button, in a step. Before, the outlets are those of the steps.
void takeFileColumns(score::Document& doc, ProcessModel& proc)
{
  REQUIRE(proc.changedColumns());
  CHECK(!proc.columnChange().empty());
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new UpdateColumns{proc, *proc.changedColumns()});
  CHECK(proc.columnChange().empty());
}

//! Browse… as the user does: the file is probed on a worker, and the change
//! made once the probe is back.
void chooseFile(SettingsTabs& tabs, const QString& path)
{
  tabs.setFile(path);
  REQUIRE(waitFor([&] { return !tabs.choosingFile(); }));
}

//! With DATASET_SCREEN_DIR set, @p w saved there as @p name.png.
void screenshot(QWidget& w, const QString& name)
{
  const QByteArray env = qgetenv("DATASET_SCREEN_DIR");
  if(env.isEmpty())
    return;
  const QString out = QString::fromUtf8(env);
  QDir{}.mkpath(out);
  // Laid out as shown
  const bool hidden = !w.isVisible();
  if(hidden)
    w.show();
  QCoreApplication::processEvents();
  w.grab().save(out + "/" + name + ".png");
  if(hidden)
    w.hide();
}

//! Clicks the button named @p button in the next message box, once it is
//! open, noting its text; "" closes it. @p shot: its screenshot's name.
struct AnswerBox
{
  QTimer timer;
  bool asked{};
  QString text;

  explicit AnswerBox(QString button, QString shot = {})
  {
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this, button, shot] {
      auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      if(!box)
        return;
      timer.stop();
      asked = true;
      text = box->text();
      if(!shot.isEmpty())
        screenshot(*box, shot);
      if(auto* b = button.isEmpty() ? nullptr : box->findChild<QAbstractButton*>(button))
        b->click();
      else
        box->reject();
    });
    timer.start();
  }
};

void waitLoaded(ProcessModel& proc)
{
  REQUIRE(waitFor([&] { return proc.status() != ProcessModel::Status::Loading; }));
  REQUIRE(proc.status() == ProcessModel::Status::Ready);
}

QStringList outletNames(const ProcessModel& p)
{
  QStringList n;
  for(auto* o : p.outlets())
    n.push_back(o->name());
  return n;
}

Process::Outlet* outletNamed(const ProcessModel& p, const QString& name)
{
  for(auto* o : p.outlets())
    if(o->name() == name)
      return o;
  return nullptr;
}

//! Every cable's ends list it, every port's cables have it as an end.
void requireConsistentCables(
    const Scenario::ScenarioDocumentModel& sm,
    std::initializer_list<const Process::ProcessModel*> procs,
    const score::DocumentContext& ctx)
{
  for(auto* proc : procs)
  {
    auto check = [&](const Process::Port& port) {
      for(auto& path : port.cables())
      {
        INFO("port " << port.name().toStdString());
        auto* c = path.try_find(ctx);
        REQUIRE(c != nullptr);
        CHECK((c->source().try_find(ctx) == &port || c->sink().try_find(ctx) == &port));
      }
    };
    for(auto* p : proc->inlets())
      check(*p);
    for(auto* p : proc->outlets())
      check(*p);
  }
  for(auto& c : sm.cables)
  {
    auto* src = c.source().try_find(ctx);
    auto* snk = c.sink().try_find(ctx);
    REQUIRE(src);
    REQUIRE(snk);
    auto lists = [&](const Process::Port& p) {
      return ossia::any_of(p.cables(), [&](auto& path) {
        return path.unsafePath().vec().back().id() == c.id().val();
      });
    };
    CHECK(lists(*src));
    CHECK(lists(*snk));
  }
}

//! The outlet the cable leaves from, and the inlet it goes to.
std::pair<Process::Port*, Process::Port*> ends(
    const Scenario::ScenarioDocumentModel& sm, const Id<Process::Cable>& id,
    const score::DocumentContext& ctx)
{
  auto it = sm.cables.find(id);
  if(it == sm.cables.end())
    return {};
  return {it->source().try_find(ctx), it->sink().try_find(ctx)};
}

void uncheck(QListWidget& list, const QString& prefix, bool checked = false)
{
  for(int i = 0; i < list.count(); i++)
    if(list.item(i)->text().startsWith(prefix))
    {
      list.item(i)->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
      return;
    }
  FAIL("no column " << prefix.toStdString());
}

}

// The file gains a column: the table played has the columns expected only,
// a valid table, which embedded is read back from the document without the
// file.
TEST_CASE(
    "Dataset settings: a column the file gained is left out, also once embedded",
    "[dataset][settings][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/gained.csv";
    write_file(file, "time,a,b\n0,1,2\n1,2,3\n");
    auto doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    write_file(file, "time,a,b,c\n0,1,2,9\n1,2,3,9\n");
    data.reload();
    waitLoaded(data);
    REQUIRE(data.table());
    CHECK(data.table()->columns.size() == 2);
    CHECK(data.table()->valid());
    CHECK(data.columnChange().added == std::vector<std::string>{"c"});

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetStorage{data, StorageMode::Embedded});
    REQUIRE(QFile::remove(file));
    for(auto* reloaded : {reload_via_json(ctx, *doc), reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(reloaded);
      ProcessModel* back{};
      for(auto& p : base_interval(*reloaded).processes)
        if(auto dp = dynamic_cast<ProcessModel*>(&p))
          back = dp;
      REQUIRE(back);
      REQUIRE(back->table());
      CHECK(back->table()->columns.size() == 2);
      CHECK(back->table()->value(1, 1) == data.table()->value(1, 1));
    }
  });
}

TEST_CASE("Dataset settings: a cable stays on its column", "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/sensors.csv";
    write_file(file, "time,a,b,c\n0,1,2,3\n1,2,3,4\n2,3,4,5\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();

    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    loadFile(*doc, data, file);
    REQUIRE(outletNames(data) == QStringList{"a", "b", "c"});

    // b -> the Position inlet of another process
    auto* b = outletNamed(data, "b");
    REQUIRE(b);
    const auto cable = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *b, other.position()});
    REQUIRE(ends(sm, cable, dc) == std::pair<Process::Port*, Process::Port*>{b, &other.position()});

    auto onB = [&] {
      auto [src, snk] = ends(sm, cable, dc);
      return src && src->name() == "b" && src->id().val() == ProcessModel::columnOutletId(1)
             && snk == &other.position();
    };

    SettingsTabs inspector{data, dc, nullptr};
    auto* columns = inspector.findChild<QListWidget*>("columnList");
    REQUIRE(columns);
    REQUIRE(columns->count() == 3);

    // Another column goes: one step, the cable does not move
    const int before = stack.currentIndex();
    uncheck(*columns, "a");
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.selectedColumns() == std::vector<int>{1, 2});
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(onB());
    requireConsistentCables(sm, {&data, &other}, dc);

    // and comes back: as all of them
    uncheck(*columns, "a", true);
    CHECK(data.selectedColumns().empty());
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
    CHECK(onB());

    // The column of the cable goes: the cable with it
    uncheck(*columns, "b");
    CHECK(outletNames(data) == QStringList{"a", "c"});
    CHECK(sm.cables.find(cable) == sm.cables.end());
    CHECK(other.position().cables().empty());
    requireConsistentCables(sm, {&data, &other}, dc);

    // Undo gives it back, exactly
    stack.undo();
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
    CHECK(onB());
    CHECK(other.position().cables().size() == 1);
    requireConsistentCables(sm, {&data, &other}, dc);
    stack.redo();
    CHECK(sm.cables.find(cable) == sm.cables.end());
    stack.undo();
    CHECK(onB());
    stack.undo();
    stack.undo();
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
    CHECK(onB());
    stack.redo();
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(onB());
    requireConsistentCables(sm, {&data, &other}, dc);

    // The row and the flags outlets come and go after the columns
    auto* rowOutput = inspector.findChild<QComboBox*>("rowOutput");
    auto* missing = inspector.findChild<QComboBox*>("missing");
    REQUIRE(rowOutput);
    REQUIRE(missing);
    rowOutput->setCurrentIndex(int(RowOutput::Map));
    missing->setCurrentIndex(int(MissingPolicy::Flag));
    CHECK(outletNames(data) == QStringList{"b", "c", "Row", "Flags"});
    CHECK(onB());
    stack.undo();
    CHECK(outletNames(data) == QStringList{"b", "c", "Row"});
    CHECK(missing->currentIndex() == int(MissingPolicy::Hold));
    stack.undo();
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(rowOutput->currentIndex() == int(RowOutput::None));
    CHECK(onB());
    requireConsistentCables(sm, {&data, &other}, dc);

    // The file gains a column before b: the outlets stay until its columns
    // are taken; then b keeps its cable, on its new outlet
    write_file(file, "time,z,a,b,c\n0,9,1,2,3\n1,9,2,3,4\n2,9,3,4,5\n");
    data.reload();
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(data.columnChange().added == std::vector<std::string>{"z"});
    takeFileColumns(*doc, data);
    REQUIRE(data.table()->columns.size() == 4);
    CHECK(data.selectedColumns() == std::vector<int>{2, 3});
    CHECK(outletNames(data) == QStringList{"b", "c"});
    {
      auto [src, snk] = ends(sm, cable, dc);
      REQUIRE(src);
      CHECK(src == outletNamed(data, "b"));
      CHECK(src->id().val() == ProcessModel::columnOutletId(2));
      CHECK(snk == &other.position());
    }
    requireConsistentCables(sm, {&data, &other}, dc);
    // The inspector lists the new column
    CHECK(columns->count() == 4);

    // No time column any more: "time" becomes a column, b still has it
    auto* timeColumn = inspector.findChild<QComboBox*>("timeColumn");
    REQUIRE(timeColumn);
    CHECK(timeColumn->currentData().toInt() == 0);
    const int beforeRecipe = stack.currentIndex();
    timeColumn->setCurrentIndex(timeColumn->findData(-1));
    // Once its columns are read, on a worker
    CHECK(waitFor([&] { return stack.currentIndex() == beforeRecipe + 1; }));
    CHECK(data.recipe().timeColumn == -1);
    waitLoaded(data);
    REQUIRE(data.table()->columns.size() == 5);
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(ends(sm, cable, dc).first == outletNamed(data, "b"));
    requireConsistentCables(sm, {&data, &other}, dc);
  });
}

// Another file without the column of a cable: the cable goes with its outlet.
// Undone, the first file is read again and its cables come back, on the
// outlets they left; redone and undone again, the same.
TEST_CASE(
    "Dataset settings: a file changed then undone gives its cables back",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = canonical(dir.path()) + "/first.csv";
    const QString second = canonical(dir.path()) + "/second.csv";
    write_file(first, "time,a,b,c\n0,1,2,3\n1,2,3,4\n");
    write_file(second, "time,a,c,d\n0,1,3,4\n1,2,4,5\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    loadFile(*doc, data, first);
    REQUIRE(outletNames(data) == QStringList{"a", "b", "c"});

    const auto toPosition = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, toPosition, Process::CableType::ImmediateGlutton, *outletNamed(data, "b"),
        other.position()});
    const auto toSpeed = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, toSpeed, Process::CableType::ImmediateGlutton, *outletNamed(data, "c"),
        other.speed()});

    const auto firstRead = [&] {
      CHECK(data.source() == first);
      CHECK(outletNames(data) == QStringList{"a", "b", "c"});
      CHECK(
          ends(sm, toPosition, dc)
          == std::pair<Process::Port*, Process::Port*>{
              outletNamed(data, "b"), &other.position()});
      CHECK(
          ends(sm, toSpeed, dc)
          == std::pair<Process::Port*, Process::Port*>{
              outletNamed(data, "c"), &other.speed()});
      CHECK(other.position().cables().size() == 1);
      requireConsistentCables(sm, {&data, &other}, dc);
    };
    const auto secondRead = [&] {
      CHECK(data.source() == second);
      CHECK(outletNames(data) == QStringList{"a", "c", "d"});
      CHECK(sm.cables.find(toPosition) == sm.cables.end());
      CHECK(other.position().cables().empty());
      CHECK(ends(sm, toSpeed, dc).first == outletNamed(data, "c"));
      requireConsistentCables(sm, {&data, &other}, dc);
    };
    firstRead();

    SettingsTabs inspector{data, dc, nullptr};
    const int before = stack.currentIndex();
    chooseFile(inspector, second);
    CHECK(stack.currentIndex() == before + 1);
    waitLoaded(data);
    secondRead();

    for(int i = 0; i < 2; i++)
    {
      stack.undo();
      waitLoaded(data);
      firstRead();
      stack.redo();
      waitLoaded(data);
      secondRead();
    }

    // Embedded, then another file: undone, the embedded table comes back at
    // once, and its cables with it
    stack.undo();
    waitLoaded(data);
    firstRead();
    CommandDispatcher<>{dc.commandStack}.submit(new SetStorage{data, StorageMode::Embedded});
    {
      AnswerBox link{"linkNewFile"};
      chooseFile(inspector, second);
      CHECK(link.asked);
    }
    waitLoaded(data);
    CHECK(data.storage() == StorageMode::Reference);
    secondRead();
    stack.undo();
    CHECK(data.storage() == StorageMode::Embedded);
    CHECK(data.status() == ProcessModel::Status::Ready);
    firstRead();
    score::test::run_events_for(100);
    firstRead();
  });
}

// Each command that changes the outlets of a Dataset, undone, gives back its
// ports as they were (ids, names, types, addresses, units) and their cables
// at both ends; redone, those it made. At once for undo, and still once the
// file it goes back to is read again. Also the first file of an empty
// process, a file that cannot be read, and a read undone before its end.
TEST_CASE(
    "Dataset settings: undo and redo give back the outlets and their cables exactly",
    "[dataset][settings][cable][undo]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = canonical(dir.path()) + "/first.csv";
    const QString second = canonical(dir.path()) + "/second.csv";
    write_file(first, "time,a,b,c\n0,1,2,3\n1,2,3,4\n2,3,4,5\n");
    write_file(second, "time,a,c,d\n0,1,3,4\n1,2,4,5\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    auto& fresh = addDataset(*doc);
    loadFile(*doc, other, second);
    CommandDispatcher<> disp{dc.commandStack};

    const auto settle = [&] {
      REQUIRE(waitFor([&] {
        return data.status() != ProcessModel::Status::Loading
               && fresh.status() != ProcessModel::Status::Loading;
      }));
    };
    const auto state = [&] {
      requireCablesListedAtBothEnds(sm, {&data, &other, &fresh}, dc);
      return portsAndCables(sm, {&data, &other, &fresh}, dc);
    };
    const auto cable = [&](Process::Port& from, Process::Port& to) {
      disp.submit(new Dataflow::CreateCable{
          sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, from, to});
    };

    // Does it; undoes and redoes it twice. `changes`: the ports differ after.
    // Returns the state before.
    int checked = 0;
    const auto exact = [&](const char* what, bool changes, auto&& submit) {
      INFO(what);
      settle();
      const auto before = state();
      const int step = stack.currentIndex();
      submit();
      settle();
      REQUIRE(stack.currentIndex() == step + 1);
      const auto after = state();
      if(changes)
        CHECK(after != before);
      for(int i = 0; i < 2; i++)
      {
        stack.undo();
        CHECK(state() == before);
        settle();
        run_events_for(20);
        CHECK(state() == before);
        stack.redo();
        settle();
        run_events_for(20);
        CHECK(state() == after);
      }
      checked++;
      return before;
    };
    //! Undone once more, for the next one: as before it
    const auto undo = [&](const std::string& before) {
      stack.undo();
      settle();
      run_events_for(20);
      CHECK(state() == before);
    };

    // A cable into the process before it has a file
    cable(*outletNamed(other, "d"), data.position());

    // Its first file, read with the settings of an empty process: the time
    // is a column. Undone: no outlet, as before.
    exact("the first file of an empty process", true, [&] {
      disp.submit(new SetSource{data, first});
    });
    REQUIRE(outletNames(data) == QStringList{"time", "a", "b", "c"});

    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    exact("SetRecipe: a time column", true, [&] { disp.submit(new SetRecipe{data, r}); });
    REQUIRE(outletNames(data) == QStringList{"a", "b", "c"});

    // Cables from its outlets, and an address
    cable(*outletNamed(data, "b"), other.position());
    cable(*outletNamed(data, "c"), other.speed());
    {
      State::AddressAccessor a;
      a.address.device = "dev";
      a.address.path = {"a"};
      disp.submit(new Process::ChangePortAddress{*outletNamed(data, "a"), a});
    }

    // Another file without b: its cable goes with it
    auto before = exact("SetSource: another file", true, [&] {
      disp.submit(new SetSource{data, second});
    });
    CHECK(outletNames(data) == QStringList{"a", "c", "d"});
    undo(before);
    REQUIRE(outletNames(data) == QStringList{"a", "b", "c"});

    const ColumnGroups ac{{"ac", {"a", "c"}, ""}};
    before = exact("ChangeFile, with groups", true, [&] {
      changeFile(data, dc, second, r, false, &ac);
    });
    undo(before);

    before = exact("SetSelectedColumns", true, [&] {
      disp.submit(new SetSelectedColumns{data, std::vector<int>{0, 2}, dc});
    });
    undo(before);
    exact("SetGroups", true, [&] {
      disp.submit(new SetGroups{data, {{"ab", {"a", "b"}, ""}}, dc});
    });
    exact("SetRowOutput", true, [&] {
      disp.submit(new SetRowOutput{data, RowOutput::Map, dc});
    });
    exact("SetMissing", true, [&] {
      disp.submit(new SetMissing{data, MissingPolicy::Flag, dc});
    });
    exact("SetTimeOutput", true, [&] {
      disp.submit(new SetTimeOutput{data, TimeOutput::Seconds, dc});
    });
    cable(*outletNamed(data, "Time"), other.loop());
    exact("SetRowIndexOutput", true, [&] {
      disp.submit(new SetRowIndexOutput{data, true, dc});
    });
    exact("SetGroups, none", true, [&] { disp.submit(new SetGroups{data, {}, dc}); });
    exact("SetColumnUnit", true, [&] {
      disp.submit(new SetColumnUnit{data, "c", std::string{"distance.cm"}});
    });
    before = exact("SetRecipe: no time column", true, [&] {
      Recipe noTime = data.recipe();
      noTime.timeColumn = -1;
      disp.submit(new SetRecipe{data, noTime});
    });
    undo(before);
    exact("ChangeRowOrder", true, [&] {
      changeRowOrder(data, dc, RowOrder::RowNumber, "time");
    });

    // Embedded, then another file, linked or embedded
    exact("SetStorage", false, [&] {
      disp.submit(new SetStorage{data, StorageMode::Embedded});
    });
    before = exact("ChangeFile of an embedded process, linked", true, [&] {
      changeFile(data, dc, second, data.recipe(), false);
    });
    undo(before);
    exact("ChangeFile of an embedded process, embedded", true, [&] {
      changeFile(data, dc, second, data.recipe(), true);
    });
    exact("EditCell", false, [&] {
      disp.submit(new EditCell{data, 1, 1, Cell{{42.f}, {}, {}}});
    });

    // A process of no file: a file that cannot be read leaves no outlet
    cable(*outletNamed(other, "a"), fresh.position());
    before = exact("the first file of an empty process, unreadable", false, [&] {
      disp.submit(new SetSource{fresh, canonical(dir.path()) + "/missing.csv"});
    });
    CHECK(fresh.status() == ProcessModel::Status::Error);
    undo(before);

    // Undone while its file is still read: nothing of it stays
    {
      before = state();
      disp.submit(new SetSource{fresh, first});
      stack.undo();
      CHECK(state() == before);
      settle();
      run_events_for(50);
      CHECK(state() == before);
      stack.redo();
      settle();
      CHECK(outletNames(fresh) == QStringList{"time", "a", "b", "c"});
      stack.undo();
      CHECK(state() == before);
    }
    CHECK(checked == 19);
  });
}

namespace
{
//! A file of these columns and enough rows that reading it whole lasts:
//! the state right after a step is checked before its read ends.
void writeLongFile(const QString& path, const QByteArray& header)
{
  QByteArray csv = header + "\n";
  const int columns = int(header.count(',')) + 1;
  csv.reserve(64 * 300000);
  for(int i = 0; i < 300000; i++)
  {
    csv += QByteArray::number(i);
    for(int c = 1; c < columns; c++)
      csv += ',' + QByteArray::number(i % 97 + c);
    csv += '\n';
  }
  write_file(path, csv);
}

//! Two Datasets: `data` reads first.csv (a, b, c), `other` second.csv (a, c,
//! d). Cables at both ends of `data`: other's d into its Position, its b to
//! other's Position, its c to other's Speed.
struct FileChangeRig
{
  QTemporaryDir dir;
  QString first, second;
  score::Document* doc{};
  ProcessModel* data{};
  ProcessModel* other{};

  explicit FileChangeRig(const score::GUIApplicationContext& ctx)
  {
    REQUIRE(dir.isValid());
    first = canonical(dir.path()) + "/first.csv";
    second = canonical(dir.path()) + "/second.csv";
    write_file(first, "time,a,b,c\n0,1,2,3\n1,2,3,4\n2,3,4,5\n");
    writeLongFile(second, "time,a,c,d");
    doc = new_document(ctx);
    REQUIRE(doc);
    other = &addDataset(*doc);
    data = &addDataset(*doc);
    loadFile(*doc, *other, second);
    loadFile(*doc, *data, first);
    cable(*outletNamed(*other, "d"), data->position());
    cable(*outletNamed(*data, "b"), other->position());
    cable(*outletNamed(*data, "c"), other->speed());
  }

  Scenario::ScenarioDocumentModel& model() const
  {
    return score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
  }
  score::CommandStack& stack() const { return doc->commandStack(); }
  void cable(Process::Port& from, Process::Port& to) const
  {
    auto& sm = model();
    CommandDispatcher<>{doc->context().commandStack}.submit(new Dataflow::CreateCable{
        sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, from, to});
  }
  std::string state() const
  {
    requireCablesListedAtBothEnds(model(), {data, other}, doc->context());
    return portsAndCables(model(), {data, other}, doc->context());
  }
  bool reading() const { return data->status() == ProcessModel::Status::Loading; }
};
}

// Another file chosen with Browse…: its step makes the new file's outlets
// at once, the cable of the column it lacks gone with it, and its read only
// gives the data. Undone and redone: each side at once, the same once read.
// The order chosen in the settings: the time column's outlet with its step.
TEST_CASE(
    "Dataset settings: a file chosen makes its outlets with its step",
    "[dataset][settings][cable][undo][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    FileChangeRig rig{ctx};
    auto& data = *rig.data;
    auto& stack = rig.stack();
    const auto before = rig.state();

    SettingsTabs tabs{data, rig.doc->context(), nullptr};
    const int step = stack.currentIndex();
    chooseFile(tabs, rig.second);
    REQUIRE(stack.currentIndex() == step + 1);
    CHECK(rig.reading());
    const auto done = rig.state();
    CHECK(outletNames(data) == QStringList{"a", "c", "d"});
    CHECK(rig.other->position().cables().empty());
    CHECK(rig.other->speed().cables().size() == 1);
    waitLoaded(data);
    CHECK(rig.state() == done);
    CHECK(data.columnChange().empty());

    for(int i = 0; i < 2; i++)
    {
      stack.undo();
      CHECK(rig.state() == before);
      waitLoaded(data);
      CHECK(rig.state() == before);
      stack.redo();
      CHECK(rig.reading());
      CHECK(rig.state() == done);
      waitLoaded(data);
      CHECK(rig.state() == done);
    }

    // At its row number, the time column is a column: its outlet comes with
    // the step that chooses that order
    auto* order = tabs.findChild<QComboBox*>("rowOrder");
    REQUIRE(order);
    order->setCurrentIndex(order->findData(int(RowOrder::RowNumber)));
    REQUIRE(waitFor([&] { return stack.currentIndex() == step + 2; }));
    CHECK(rig.reading());
    CHECK(outletNames(data) == QStringList{"time", "a", "c", "d"});
    const auto ordered = rig.state();
    waitLoaded(data);
    CHECK(rig.state() == ordered);
    stack.undo();
    CHECK(rig.state() == done);
    waitLoaded(data);
    CHECK(rig.state() == done);
  });
}

// Redone before the file it chose is read: its outlets are there, so a step
// after it on one of them (a cable from d) is redone too, as it was made.
TEST_CASE(
    "Dataset settings: a file change redone before its read, then a step on its outlets",
    "[dataset][settings][cable][redo][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    FileChangeRig rig{ctx};
    auto& data = *rig.data;
    auto& stack = rig.stack();
    const auto before = rig.state();

    changeFile(data, rig.doc->context(), rig.second, data.recipe(), false);
    waitLoaded(data);
    REQUIRE(outletNames(data) == QStringList{"a", "c", "d"});
    rig.cable(*outletNamed(data, "d"), rig.other->loop());
    const auto cabled = rig.state();

    stack.undo();
    stack.undo();
    waitLoaded(data);
    CHECK(rig.state() == before);

    stack.redo();
    CHECK(rig.reading());
    stack.redo();
    CHECK(rig.reading());
    CHECK(rig.state() == cabled);
    REQUIRE(outletNamed(data, "d"));
    CHECK(outletNamed(data, "d")->cables().size() == 1);
    waitLoaded(data);
    CHECK(rig.state() == cabled);
  });
}

// The file changed on disk between the step and its redo: the outlets are
// those the step made; the read changes none. The column it lacks plays
// nothing and the settings say so; the user takes the file's columns in a
// step of their own.
TEST_CASE(
    "Dataset settings: a file whose columns changed on disk keeps the outlets of its step",
    "[dataset][settings][cable][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    FileChangeRig rig{ctx};
    auto& data = *rig.data;
    auto& stack = rig.stack();
    changeFile(data, rig.doc->context(), rig.second, data.recipe(), false);
    waitLoaded(data);
    rig.cable(*outletNamed(data, "d"), rig.other->loop());
    const auto cabled = rig.state();
    stack.undo();
    stack.undo();
    waitLoaded(data);

    // d is gone, e is new, before c
    writeLongFile(rig.second, "time,a,e,c");
    stack.redo();
    stack.redo();
    CHECK(rig.state() == cabled);
    waitLoaded(data);
    CHECK(rig.state() == cabled);
    CHECK(data.columnChange().missing == std::vector<std::string>{"d"});
    CHECK(data.columnChange().added == std::vector<std::string>{"e"});
    // The table has the columns of the outlets: d without a value
    REQUIRE(data.table());
    REQUIRE(data.table()->columns.size() == 3);
    CHECK(data.table()->columns[2].name == "d");
    CHECK(data.table()->columns[2].nonFinite == data.table()->rows);

    SettingsTabs tabs{data, rig.doc->context(), nullptr};
    auto* row = tabs.findChild<QWidget*>("columnChange");
    auto* update = tabs.findChild<QPushButton*>("updateColumns");
    REQUIRE(row);
    REQUIRE(update);
    CHECK(row->isVisibleTo(&tabs));
    CHECK(tabs.findChild<QLabel*>("columnChangeText")->text().contains("d"));

    const int step = stack.currentIndex();
    update->click();
    CHECK(stack.currentIndex() == step + 1);
    CHECK(outletNames(data) == QStringList{"a", "e", "c"});
    CHECK(rig.other->loop().cables().empty());
    CHECK(rig.other->speed().cables().size() == 1);
    CHECK(data.columnChange().empty());
    CHECK(!row->isVisibleTo(&tabs));
    const auto updated = rig.state();
    stack.undo();
    CHECK(rig.state() == cabled);
    CHECK(row->isVisibleTo(&tabs));
    stack.redo();
    CHECK(rig.state() == updated);
  });
}

// A document opened after its file changed on disk: the outlets and cables
// it was saved with stay, the column the file lacks plays nothing.
TEST_CASE(
    "Dataset settings: a document opened after its file changed keeps its outlets",
    "[dataset][settings][cable][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    FileChangeRig rig{ctx};
    const QString path = rig.dir.path() + "/doc.score";
    REQUIRE(ctx.docManager.saveDocumentAs(*rig.doc, path));
    const auto saved = rig.state();
    const auto dataId = rig.data->id();
    ctx.docManager.forceCloseDocument(ctx, *rig.doc);
    rig.doc = nullptr;
    rig.data = rig.other = nullptr;

    write_file(rig.first, "time,a,c,x\n0,1,3,4\n1,2,4,5\n");
    auto* doc = ctx.docManager.loadFile(ctx, path);
    REQUIRE(doc);
    QCoreApplication::processEvents();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    ProcessModel* data{};
    ProcessModel* other{};
    for(auto* p : doc->findChildren<ProcessModel*>())
      (p->id() == dataId ? data : other) = p;
    REQUIRE(data);
    REQUIRE(other);
    waitLoaded(*data);
    waitLoaded(*other);
    run_events_for(50);
    requireCablesListedAtBothEnds(sm, {data, other}, doc->context());
    CHECK(portsAndCables(sm, {data, other}, doc->context()) == saved);
    CHECK(data->columnChange().missing == std::vector<std::string>{"b"});
    CHECK(data->columnChange().added == std::vector<std::string>{"x"});
  });
}

// A column of the same name as an outlet the process adds: when that outlet
// comes, the column's outlet is renamed, and its cable stays with it.
TEST_CASE(
    "Dataset settings: a column named Row keeps its cable when the Row outlet comes",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/rows.csv";
    write_file(file, "time,Row,x\n0,5,1\n1,6,2\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    loadFile(*doc, data, file);
    REQUIRE(outletNames(data) == QStringList{"Row", "x"});

    const auto cable = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *outletNamed(data, "Row"),
        other.position()});
    const auto onColumn = [&] {
      auto [src, snk] = ends(sm, cable, dc);
      REQUIRE(src);
      CHECK(src->id().val() == ProcessModel::columnOutletId(0));
      CHECK(snk == &other.position());
      requireConsistentCables(sm, {&data, &other}, dc);
    };
    onColumn();

    SettingsTabs inspector{data, dc, nullptr};
    auto* rowOutput = inspector.findChild<QComboBox*>("rowOutput");
    REQUIRE(rowOutput);
    rowOutput->setCurrentIndex(int(RowOutput::Map));
    CHECK(outletNames(data) == QStringList{"Row_2", "x", "Row"});
    onColumn();
    CHECK(outletNamed(data, "Row")->cables().empty());
    stack.undo();
    CHECK(outletNames(data) == QStringList{"Row", "x"});
    onColumn();
    stack.redo();
    onColumn();
  });
}

TEST_CASE(
    "Dataset settings: the Time and Index outlets keep their cables",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/sensors.csv";
    write_file(file, "time,a,b\n0,1,2\n1,2,3\n2,3,4\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();

    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    loadFile(*doc, data, file);

    SettingsTabs inspector{data, dc, nullptr};
    auto* timeOutput = inspector.findChild<QComboBox*>("timeOutput");
    auto* rowIndex = inspector.findChild<QCheckBox*>("rowIndexOutput");
    REQUIRE(timeOutput);
    REQUIRE(rowIndex);
    CHECK(timeOutput->currentIndex() == int(TimeOutput::None));

    // One step each, after the columns; milliseconds the first unit offered
    const int before = stack.currentIndex();
    timeOutput->setCurrentIndex(int(TimeOutput::Milliseconds));
    rowIndex->setChecked(true);
    CHECK(stack.currentIndex() == before + 2);
    REQUIRE(outletNames(data) == QStringList{"a", "b", "Time", "Index"});
    auto* time = outletNamed(data, "Time");
    CHECK(time->id().val() == ProcessModel::timeOutletId);
    CHECK(outletNamed(data, "Index")->id().val() == ProcessModel::rowIndexOutletId);
    CHECK(time->unit().get() == ossia::parse_pretty_unit("time.ms"));

    const auto cable = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *time, other.position()});
    auto onTime = [&] {
      auto [src, snk] = ends(sm, cable, dc);
      return src && src->name() == "Time" && src->id().val() == ProcessModel::timeOutletId
             && snk == &other.position();
    };
    REQUIRE(onTime());

    // Another unit: the same outlet, its cable, the new unit
    timeOutput->setCurrentIndex(int(TimeOutput::Seconds));
    CHECK(onTime());
    CHECK(outletNamed(data, "Time")->unit().get() == ossia::parse_pretty_unit("time.second"));
    stack.undo();
    CHECK(onTime());
    CHECK(outletNamed(data, "Time")->unit().get() == ossia::parse_pretty_unit("time.ms"));
    CHECK(timeOutput->currentIndex() == int(TimeOutput::Milliseconds));
    requireConsistentCables(sm, {&data, &other}, dc);

    // As in the file: no unit, the same outlet and its cable
    REQUIRE(timeOutput->count() == 4);
    CHECK(timeOutput->itemText(int(TimeOutput::Raw)) == "As in the file");
    CHECK(!timeOutput->itemData(int(TimeOutput::Raw), Qt::ToolTipRole).toString().isEmpty());
    timeOutput->setCurrentIndex(int(TimeOutput::Raw));
    CHECK(data.timeOutput() == TimeOutput::Raw);
    CHECK(onTime());
    CHECK(outletNamed(data, "Time")->unit().get() == ossia::unit_t{});
    stack.undo();
    CHECK(outletNamed(data, "Time")->unit().get() == ossia::parse_pretty_unit("time.ms"));

    // The file read again with a new column, taken: the outlets after it
    // keep theirs
    write_file(file, "time,z,a,b\n0,9,1,2\n1,9,2,3\n2,9,3,4\n");
    data.reload();
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "b", "Time", "Index"});
    takeFileColumns(*doc, data);
    CHECK(outletNames(data) == QStringList{"z", "a", "b", "Time", "Index"});
    CHECK(onTime());
    requireConsistentCables(sm, {&data, &other}, dc);

    // Index goes, then Time and its cable
    rowIndex->setChecked(false);
    CHECK(outletNames(data) == QStringList{"z", "a", "b", "Time"});
    CHECK(onTime());
    timeOutput->setCurrentIndex(int(TimeOutput::None));
    CHECK(outletNames(data) == QStringList{"z", "a", "b"});
    CHECK(sm.cables.find(cable) == sm.cables.end());
    stack.undo();
    CHECK(onTime());
    requireConsistentCables(sm, {&data, &other}, dc);
  });
}

TEST_CASE(
    "Dataset settings: columns grouped as one vector outlet", "[dataset][settings][groups]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/motion.csv";
    write_file(
        file,
        "time,x (m),y (m),z (m),yaw (deg),pitch (deg),roll (deg),label\n"
        "0,1,2,3,10,20,30,a\n1,2,3,4,11,21,31,b\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    auto& other = addDataset(*doc);
    loadFile(*doc, data, file);
    REQUIRE(outletNames(data) == QStringList{"x", "y", "z", "yaw", "pitch", "roll", "label"});

    SettingsTabs inspector{data, dc, nullptr};
    auto* columns = inspector.findChild<QListWidget*>("columnList");
    auto* group = inspector.findChild<QPushButton*>("group");
    auto* ungroup = inspector.findChild<QPushButton*>("ungroup");
    auto* suggest = inspector.findChild<QPushButton*>("suggestGroups");
    REQUIRE(columns);
    REQUIRE(group);
    REQUIRE(ungroup);
    REQUIRE(suggest);
    const auto select = [&](std::initializer_list<int> rows) {
      columns->clearSelection();
      for(int r : rows)
        columns->item(r)->setSelected(true);
    };

    // Two numbers to group; not text, not one alone
    select({0});
    CHECK(!group->isEnabled());
    select({0, 6});
    CHECK(!group->isEnabled());
    select({0, 1, 2});
    REQUIRE(group->isEnabled());
    CHECK(!ungroup->isEnabled());

    // The menu: a plain vec3, or with a unit
    group->menu()->aboutToShow();
    auto* asPosition = group->menu()->findChild<QAction*>("position.cart3D");
    REQUIRE(asPosition);
    REQUIRE(group->menu()->findChild<QAction*>("vec"));
    const int before = stack.currentIndex();
    asPosition->trigger();
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(data.groups().size() == 1);
    CHECK(data.groups()[0].members == std::vector<std::string>{"x", "y", "z"});
    CHECK(outletNames(data) == QStringList{"position", "yaw", "pitch", "roll", "label"});
    auto* pos = outletNamed(data, "position");
    CHECK(pos->unit().get() == ossia::unit_t{ossia::cartesian_3d_u{}});
    // The list says where each column is played
    CHECK(columns->item(0)->text() == QStringLiteral("x (m) in position"));

    // A cable on the group
    const auto cable = getStrongId(sm.cables);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *pos, other.position()});
    const auto onGroup = [&] {
      auto [src, snk] = ends(sm, cable, dc);
      return src && src->name() == "position" && snk == &other.position();
    };
    REQUIRE(onGroup());

    // The rest as the names suggest: yaw pitch roll in degrees
    suggest->click();
    REQUIRE(data.groups().size() == 2);
    CHECK(data.groups()[1].unit == "orientation.euler");
    CHECK(outletNames(data) == QStringList{"position", "orientation", "label"});
    CHECK(onGroup());

    // The file read again with a column before them: the groups and the cable
    // stay
    write_file(
        file,
        "time,n,x (m),y (m),z (m),yaw (deg),pitch (deg),roll (deg),label\n"
        "0,9,1,2,3,10,20,30,a\n1,9,2,3,4,11,21,31,b\n");
    data.reload();
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"position", "orientation", "label"});
    takeFileColumns(*doc, data);
    CHECK(outletNames(data) == QStringList{"n", "position", "orientation", "label"});
    CHECK(onGroup());
    requireConsistentCables(sm, {&data, &other}, dc);

    // Ungrouped: the columns again, the cable of the group goes with it; undo
    // gives both back
    select({1});
    REQUIRE(ungroup->isEnabled());
    ungroup->click();
    CHECK(data.groups().size() == 1);
    CHECK(outletNames(data) == QStringList{"n", "x", "y", "z", "orientation", "label"});
    CHECK(sm.cables.find(cable) == sm.cables.end());
    stack.undo();
    CHECK(outletNames(data) == QStringList{"n", "position", "orientation", "label"});
    CHECK(onGroup());
    requireConsistentCables(sm, {&data, &other}, dc);
  });
}

TEST_CASE(
    "Dataset settings: a column selection is by name, through undo and reloads",
    "[dataset][settings][columns]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/sensors.csv";
    write_file(file, "time,a,b,c\n0,1,2,3\n1,2,3,4\n2,3,4,5\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);

    auto selectedNames = [&] {
      QStringList n;
      for(int c : data.selectedColumns())
        n.push_back(QString::fromStdString(data.table()->columns[c].name));
      return n;
    };

    CommandDispatcher<> disp{dc.commandStack};
    disp.submit(new SetSelectedColumns{data, {1}, dc});
    REQUIRE(outletNames(data) == QStringList{"b"});
    disp.submit(new SetSelectedColumns{data, {1, 2}, dc});
    REQUIRE(outletNames(data) == QStringList{"b", "c"});

    // The file read again: b moves from 1 to 2, a new column takes 1. The
    // outlets stay those of the steps, the table is of their columns
    write_file(file, "time,c,z,b,a\n0,3,9,2,1\n1,4,9,3,2\n2,5,9,4,3\n");
    data.reload();
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(selectedNames() == QStringList{"b", "c"});
    CHECK(data.columnChange().added == std::vector<std::string>{"z"});
    CHECK(data.columnChange().missing.empty());

    // The file's columns taken, in a step: the columns chosen are b and c,
    // wherever they are now
    REQUIRE(data.changedColumns());
    disp.submit(new UpdateColumns{data, *data.changedColumns()});
    CHECK(data.selectedColumns() == std::vector<int>{2, 0});
    CHECK(outletNames(data) == QStringList{"b", "c"});

    // The selections made before are of b and c, not of 1 and 2
    stack.undo();
    CHECK(selectedNames() == QStringList{"b", "c"});
    stack.undo();
    CHECK(selectedNames() == QStringList{"b"});
    CHECK(outletNames(data) == QStringList{"b"});
    stack.undo();
    CHECK(data.selectedColumns().empty());
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
    stack.redo();
    CHECK(selectedNames() == QStringList{"b"});
    CHECK(outletNames(data) == QStringList{"b"});
    stack.redo();
    stack.redo();
    CHECK(data.selectedColumns() == std::vector<int>{2, 0});
    CHECK(outletNames(data) == QStringList{"b", "c"});

    // Saved, then the file's columns move again before the document is
    // opened: the same columns, in another order, change nothing
    write_file(file, "time,b,a,c,z\n0,2,1,3,9\n1,3,2,4,9\n2,4,3,5,9\n");
    for(auto* loaded :
        {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(loaded);
      ProcessModel* copy{};
      for(auto& p : base_interval(*loaded).processes)
        if(auto d = qobject_cast<ProcessModel*>(&p))
          copy = d;
      REQUIRE(copy);
      waitLoaded(*copy);
      CHECK(copy->columnChange().empty());
      CHECK(copy->selectedColumns() == std::vector<int>{2, 0});
      CHECK(outletNames(*copy) == QStringList{"b", "c"});
    }
  });
}

TEST_CASE(
    "Dataset settings: another file keeps the settings only when its columns are the same",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = canonical(dir.path()) + "/first.csv";
    const QString same = canonical(dir.path()) + "/same.csv";
    const QString other = canonical(dir.path()) + "/other.csv";
    write_file(first, "time;x;y\n0;1;2\n100;2;3\n200;3;4\n");
    write_file(same, "time;x;y\n0;5;6\n300;6;7\n");
    write_file(other, "t,a,b,c\n0,1,2,3\n0.5,2,3,4\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& data = addDataset(*doc);

    // Settings the probe would not suggest: milliseconds, y only
    Recipe r;
    r.format = "csv";
    r.delimiter = ';';
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    r.columns = {2};
    {
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, first});
    }
    waitLoaded(data);

    SettingsTabs inspector{data, dc, nullptr};
    auto* time = inspector.findChild<QComboBox*>("timeColumn");
    REQUIRE(time);
    // The columns of the file are known once its probe is back
    REQUIRE(waitFor([&] { return time->findText("y") >= 0; }));

    // The same columns: the settings stay
    chooseFile(inspector, same);
    CHECK(data.source() == same);
    CHECK(data.recipe() == r);
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"y"});
    CHECK(data.table()->time.back() == 300'000'000);

    // Other columns: as Browse… suggests for that file
    REQUIRE(waitFor([&] { return time->findText("y") >= 0; }));
    chooseFile(inspector, other);
    QString error;
    const auto probe = ctx.interfaces<ReaderList>().forPath(other)->probe(other, error);
    REQUIRE(probe);
    CHECK(data.recipe() == probe->suggested);
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
  });
}

TEST_CASE(
    "Dataset settings: a file too large to play from the file is loaded whole only when asked",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // About 1.6 MB of JSON, which cannot be played from the file
    const QString file = canonical(dir.path()) + "/big.json";
    {
      QByteArray json = "[";
      for(int i = 0; i < 40'000; i++)
        json += (i ? "," : "") + QByteArray{"{\"time\":"} + QByteArray::number(i)
                + ".5,\"value\":" + QByteArray::number(i % 97) + ",\"pad\":\"xxxx\"}";
      json += "]";
      write_file(file, json);
    }
    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    SettingsTabs inspector{data, doc->context(), nullptr};
    auto* tooLarge = inspector.findChild<QWidget*>("tooLarge");
    auto* loadWhole = inspector.findChild<QPushButton*>("loadWhole");
    REQUIRE(tooLarge);
    REQUIRE(loadWhole);
    CHECK_FALSE(tooLarge->isVisibleTo(&inspector));

    chooseFile(inspector, file);
    REQUIRE(waitFor([&] { return data.status() != ProcessModel::Status::Loading; }));
    // Not read silently: an error, the size, and the choice
    CHECK(data.status() == ProcessModel::Status::Error);
    CHECK(!data.table());
    CHECK(data.wholeFileSize() > 1'000'000);
    CHECK(data.loadError().contains("big.json"));
    CHECK(tooLarge->isVisibleTo(&inspector));
    CHECK(loadWhole->text().startsWith("Load the whole file anyway ("));

    loadWhole->click();
    waitLoaded(data);
    CHECK(!data.stream());
    REQUIRE(data.table());
    CHECK(data.table()->rows == 40'000);
    CHECK_FALSE(tooLarge->isVisibleTo(&inspector));
    // Read again: still whole, the answer holds for this file
    data.reload();
    waitLoaded(data);
    CHECK(data.table()->rows == 40'000);
    settings.setMemoryBudget(budget);
  });
}

TEST_CASE("Dataset settings: the records of the file not read as they are", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString bad = canonical(dir.path()) + "/bad.csv";
    const QString good = canonical(dir.path()) + "/good.csv";
    {
      // Two records past the first 64 have one more field
      QByteArray csv = "time,a\n";
      for(int i = 0; i < 70; i++)
        csv += QByteArray::number(i) + ",1" + (i >= 68 ? ",7" : "") + "\n";
      write_file(bad, csv);
    }
    write_file(good, "time,a\n0,1\n1,2\n");
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    SettingsTabs inspector{data, doc->context(), nullptr};
    auto* label = inspector.findChild<QLabel*>("malformed");
    REQUIRE(label);
    CHECK_FALSE(label->isVisibleTo(&inspector));
    loadFile(*doc, data, bad);
    CHECK(label->isVisibleTo(&inspector));
    CHECK(label->text().contains("2 row(s) with extra fields, first at row 70 (ignored)"));
    // Read: the rows are there
    CHECK(data.table()->rows == 70);
    loadFile(*doc, data, good);
    CHECK_FALSE(label->isVisibleTo(&inspector));
  });
}

TEST_CASE("Dataset settings: one undo step per edit", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/ticks.csv";
    write_file(file, "t,x\n0,1\n1000,2\n2000,3\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);

    SettingsTabs inspector{data, dc, nullptr};
    auto combo = [&](const char* name) {
      auto* c = inspector.findChild<QComboBox*>(name);
      REQUIRE(c);
      return c;
    };

    auto oneStep = [&](auto&& edit, auto&& check) {
      const int before = stack.currentIndex();
      edit();
      CHECK(stack.currentIndex() == before + 1);
      CHECK(check());
      stack.undo();
      CHECK_FALSE(check());
      stack.redo();
      CHECK(check());
    };

    auto segmented = [&](const char* name) {
      auto* c = inspector.findChild<Segmented*>(name);
      REQUIRE(c);
      return c;
    };
    oneStep(
        [&] { segmented("timing")->button(int(Timing::Internal))->click(); },
        [&] { return data.timing() == Timing::Internal; });
    CHECK(segmented("timing")->currentIndex() == int(Timing::Internal));
    // The same option again: nothing
    {
      const int before = stack.currentIndex();
      segmented("timing")->button(int(Timing::Internal))->click();
      CHECK(stack.currentIndex() == before);
    }
    oneStep(
        [&] { combo("interpolation")->setCurrentIndex(int(Interpolation::Cubic)); },
        [&] { return data.interpolation() == Interpolation::Cubic; });

    // The unit reads the file again
    oneStep(
        [&] {
      auto* unit = combo("timeUnit");
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Milliseconds)));
    },
        [&] { return data.recipe().timeUnit == TimeUnit::Milliseconds; });
    waitLoaded(data);
    CHECK(data.table()->time.back() == 2'000'000'000);

    // Sample indices: the rate is asked for them, and reads the file again
    {
      auto* rate = inspector.findChild<QDoubleSpinBox*>("rate");
      REQUIRE(rate);
      // Times in a unit: no rate to ask, not even greyed; it is in a row
      // with what the rows last
      CHECK(rate->parentWidget()->isHidden());
      oneStep(
          [&] {
        auto* unit = combo("timeUnit");
        unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
      },
          [&] { return data.recipe().timeUnit == TimeUnit::SampleIndex; });
      CHECK_FALSE(rate->parentWidget()->isHidden());
      CHECK(rate->isEnabled());
      CHECK(rate->suffix().contains("samples"));
      waitLoaded(data);
      rate->setValue(500.);
      const int before = stack.currentIndex();
      rate->editingFinished();
      CHECK(stack.currentIndex() == before + 1);
      CHECK(data.recipe().rate == 500.);
      waitLoaded(data);
      // Index 2000 at 500 per second
      CHECK(data.table()->time.back() == 4'000'000'000);
      stack.undo();
      stack.undo();
      CHECK(data.recipe().timeUnit == TimeUnit::Milliseconds);
      CHECK(rate->parentWidget()->isHidden());
      waitLoaded(data);
    }

    // Storage: a referenced file is embedded by one action, one step, and
    // nothing offers to go back to the file but undo
    auto* embed = inspector.findChild<QPushButton*>("embed");
    auto* storageState = inspector.findChild<QLabel*>("storageState");
    REQUIRE(embed);
    REQUIRE(storageState);
    CHECK(inspector.findChildren<Segmented*>("storage").isEmpty());
    CHECK(embed->isVisibleTo(&inspector));
    CHECK(embed->isEnabled());
    CHECK(storageState->text() == "Linked");
    oneStep([&] { embed->click(); }, [&] { return data.storage() == StorageMode::Embedded; });
    CHECK(stack.undoable().top()->description() == "Embed data");
    CHECK_FALSE(embed->isVisibleTo(&inspector));
    CHECK(storageState->text() == "Embedded");
    for(auto* w : inspector.findChildren<QAbstractButton*>())
      if(w->isVisibleTo(&inspector))
        CHECK_FALSE(w->text().contains("Link", Qt::CaseInsensitive));
    // Embedded: the recipe reads nothing
    CHECK_FALSE(combo("timeUnit")->isEnabled());
    // Undo links it again
    stack.undo();
    CHECK(data.storage() == StorageMode::Reference);
    CHECK(embed->isVisibleTo(&inspector));
    stack.redo();
    CHECK(data.storage() == StorageMode::Embedded);

    // Embedded without a file: nothing to do
    auto& lone = addDataset(*doc);
    lone.setStorage(StorageMode::Embedded);
    lone.setTable(data.table());
    SettingsTabs loneInspector{lone, dc, nullptr};
    auto* loneEmbed = loneInspector.findChild<QPushButton*>("embed");
    REQUIRE(loneEmbed);
    CHECK_FALSE(loneEmbed->isVisibleTo(&loneInspector));

    // A new process, nothing read yet: nothing to embed
    auto& empty = addDataset(*doc);
    SettingsTabs emptyInspector{empty, dc, nullptr};
    auto* emptyEmbed = emptyInspector.findChild<QPushButton*>("embed");
    REQUIRE(emptyEmbed);
    CHECK_FALSE(emptyEmbed->isEnabled());

    // Another file: its recipe and source as one step
    const QString json = canonical(dir.path()) + "/other.json";
    write_file(json, R"([{"time":0,"v":1},{"time":0.5,"v":2}])");
    const int before = stack.currentIndex();
    {
      AnswerBox link{"linkNewFile"};
      chooseFile(inspector, json);
      CHECK(link.asked);
    }
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.source() == json);
    CHECK(data.recipe().format == "json");
    CHECK(data.storage() == StorageMode::Reference);
    waitLoaded(data);
    CHECK(data.table()->rows == 2);
    stack.undo();
    CHECK(data.source() == file);
    CHECK(data.recipe().format == "csv");
    CHECK(data.storage() == StorageMode::Embedded);
    // The table embedded before, and no read of the file replaces it
    waitFor([] { return false; }, 200);
    CHECK(data.status() == ProcessModel::Status::Ready);
    REQUIRE(data.table());
    CHECK(data.table()->rows == 3);
    CHECK(data.table()->columns[0].name == "x");
  });
}

TEST_CASE("Dataset settings: sections, the rate where it applies, a real column list", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();

    SECTION("the rate: without a time column and for sample indices only")
    {
      const QString file = canonical(dir.path()) + "/t.csv";
      write_file(file, "t,x\n0,1\n1,2\n2,3\n");
      auto& data = addDataset(*doc);
      loadFile(*doc, data, file);
      SettingsTabs inspector{data, dc, nullptr};
      auto* rate = inspector.findChild<QDoubleSpinBox*>("rate");
      auto* unit = inspector.findChild<QComboBox*>("timeUnit");
      auto* column = inspector.findChild<QComboBox*>("timeColumn");
      REQUIRE(rate);
      REQUIRE(unit);
      REQUIRE(column);
      // The rate is in a row with what the rows last
      const auto shown
          = [](QWidget* w) { return !w->isHidden() && !w->parentWidget()->isHidden(); };
      // Seconds
      CHECK(shown(unit));
      CHECK_FALSE(shown(rate));
      for(int u = 0; u <= int(lastTimeUnit); u++)
      {
        INFO(timeUnitName(TimeUnit(u)).toStdString());
        unit->setCurrentIndex(unit->findData(u));
        // Some units cannot read "0": the file is in error, the row stays
        REQUIRE(waitFor([&] { return data.status() != ProcessModel::Status::Loading; }));
        CHECK(shown(rate) == (TimeUnit(u) == TimeUnit::SampleIndex));
      }
      // Seconds again: the last unit, compact dates, does not read "0"
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Seconds)));
      waitLoaded(data);
      // No time column: the rows at a rate, and no unit
      column->setCurrentIndex(column->findData(-1));
      REQUIRE(waitFor([&] { return data.recipe().timeColumn == -1; }));
      waitLoaded(data);
      CHECK(shown(rate));
      CHECK(rate->suffix().contains("rows"));
      CHECK_FALSE(shown(unit));
      doc->commandStack().undo();
      waitLoaded(data);
      CHECK(shown(unit));
    }

    SECTION("the columns: as tall as their rows, scrolled and searched past twelve")
    {
      for(int n : {3, 20})
      {
        INFO(n << " columns");
        QString csv = "t";
        for(int c = 0; c < n; c++)
          csv += QStringLiteral(",col%1").arg(c);
        csv += "\n0";
        for(int c = 0; c < n; c++)
          csv += ",1";
        csv += "\n";
        const QString file = canonical(dir.path()) + QStringLiteral("/c%1.csv").arg(n);
        write_file(file, csv.toUtf8());
        auto& data = addDataset(*doc);
        loadFile(*doc, data, file);
        SettingsTabs inspector{data, dc, nullptr};
        inspector.resize(640, 1200);
        inspector.setCurrentWidget(inspector.findChild<QWidget*>("columnsPage"));
        inspector.show();
        auto* columns = inspector.findChild<QListWidget*>("columnList");
        auto* search = inspector.findChild<QLineEdit*>("columnListSearch");
        REQUIRE(columns);
        REQUIRE(search);
        REQUIRE(columns->count() == n);
        const int row = columns->sizeHintForRow(0);
        REQUIRE(row > 0);
        // Not one row tall: every row up to maxColumnRows
        CHECK(columns->height() >= std::min(n, SettingsTabs::maxColumnRows) * row);
        CHECK(columns->height() <= SettingsTabs::maxColumnRows * row + 10);
        CHECK(search->isVisible() == (n > SettingsTabs::searchColumns));
        if(n > SettingsTabs::searchColumns)
        {
          search->setText("col1");
          int visible = 0;
          for(int i = 0; i < n; i++)
            visible += !columns->item(i)->isHidden();
          // col1, col10 ... col19
          CHECK(visible == 11);
        }
        inspector.close();
      }
    }

    SECTION("the tabs, and the parts of a tab that fold")
    {
      const QString file = canonical(dir.path()) + "/s.csv";
      write_file(file, "t,x,y\n0,1,2\n1,2,3\n");
      auto& data = addDataset(*doc);
      loadFile(*doc, data, file);
      SettingsTabs inspector{data, dc, nullptr};
      inspector.resize(640, 900);
      inspector.show();
      QCoreApplication::processEvents();

      QStringList tabs{"Source", "Playback", "Columns"};
      if constexpr(ProcessModel::gpuAvailable())
        tabs << "GPU outputs";
      QStringList shown;
      for(int i = 0; i < inspector.count(); i++)
        shown << inspector.tabText(i);
      CHECK(shown == tabs);

      // A few rows per tab: nothing folds, no tab tooltip restates its name
      CHECK(inspector.findChildren<score::CollapsibleSection*>().isEmpty());
      for(int i = 0; i < inspector.count(); i++)
        CHECK(inspector.tabToolTip(i).isEmpty());
      // Each row in its tab, shown with it: the time in Source, the outlets in
      // Playback, the conversion in Columns
      const std::pair<const char*, const char*> parts[]{
          {"timeColumn", "sourcePage"}, {"rowOrder", "sourcePage"},
          {"rowOutput", "playbackPage"}, {"rowIndexOutput", "playbackPage"},
          {"maxEvents", "playbackPage"}, {"convert", "columnsPage"}};
      for(auto [name, page] : parts)
      {
        INFO(name);
        auto* w = inspector.findChild<QWidget*>(name);
        REQUIRE(w);
        auto* p = inspector.findChild<QWidget*>(page);
        REQUIRE(p);
        CHECK(p->isAncestorOf(w));
        inspector.setCurrentWidget(p);
        QCoreApplication::processEvents();
        CHECK(w->isVisible());
      }

      // The GPU outputs: their editor, a tab of its own
      if constexpr(ProcessModel::gpuAvailable())
      {
        auto* add = inspector.findChild<QPushButton*>("gpuAddBuffer");
        REQUIRE(add);
        CHECK(inspector.findChild<QWidget*>("gpuPage")->isAncestorOf(add));
        CHECK_FALSE(add->isVisible());
        inspector.setCurrentWidget(inspector.findChild<QWidget*>("gpuPage"));
        CHECK(add->isVisible());
      }
      inspector.close();
    }

    SECTION("the file chip and the actions")
    {
      const QString file = canonical(dir.path()) + "/sensors.csv";
      write_file(file, "t,x\n0,1\n1,2\n");
      auto& data = addDataset(*doc);
      loadFile(*doc, data, file);
      SettingsTabs inspector{data, dc, nullptr};
      auto* chip = inspector.findChild<QToolButton*>("source");
      REQUIRE(chip);
      CHECK(chip->text() == "sensors.csv");
      CHECK(chip->toolTip() == file);
      auto* reload = inspector.findChild<QAction*>("reload");
      auto* reveal = inspector.findChild<QAction*>("reveal");
      auto* browse = inspector.findChild<QAction*>("browse");
      REQUIRE(reload);
      REQUIRE(reveal);
      REQUIRE(browse);
      CHECK(reload->isEnabled());
      CHECK(reveal->isEnabled());
      // Reload reads the file again
      write_file(file, "t,x\n0,1\n1,2\n2,3\n");
      reload->trigger();
      waitLoaded(data);
      CHECK(data.table()->rows == 3);

      // The settings are tabs of the editor; the conversion is a button of
      // the Columns tab, on the row under the list
      CHECK_FALSE(inspector.findChild<QPushButton*>("editor"));
      auto* convert = inspector.findChild<QPushButton*>("convert");
      REQUIRE(convert);
      CHECK(convert->text() == QStringLiteral("Convert to automations..."));
      CHECK(inspector.findChild<QWidget*>("columnsPage")->isAncestorOf(convert));
      inspector.resize(640, 1000);
      inspector.setCurrentWidget(inspector.findChild<QWidget*>("playbackPage"));
      inspector.show();

      // Row outlet and events per tick: rows of the tab, nothing folds them
      auto* rowOutput = inspector.findChild<QComboBox*>("rowOutput");
      REQUIRE(rowOutput);
      CHECK(rowOutput->isVisible());
      inspector.close();
    }
  });
}

namespace
{
//! Probes that wait until released, counted: a sheet read whole, a file
//! another read holds.
struct StalledReader final : Reader
{
  SCORE_CONCRETE("5b1e3f9a-7c2d-4e8b-9a61-0d4c7e2f8b13")
public:
  static inline std::atomic_int reprobes{};
  static inline std::atomic_bool released{};

  QString format() const noexcept override { return QStringLiteral("stalled"); }
  QSet<QString> extensions() const noexcept override
  {
    return {QStringLiteral("stalled")};
  }
  std::optional<Probe> probe(const QString& path, QString& error) const override
  {
    return reprobe(path, {}, error);
  }
  std::optional<Probe> reprobe(const QString&, const Recipe&, QString&) const override
  {
    reprobes++;
    while(!released)
      QThread::msleep(1);
    Probe p;
    p.names = {"t", "x", "y"};
    p.preview = {{"0", "1", "2"}};
    return p;
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString& error) const override
  {
    error = QStringLiteral("not read in this test");
    return {};
  }
};
}

TEST_CASE(
    "Dataset settings: a file slow to probe does not hold the inspector",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("stalled")))
      readers.insert(std::make_unique<StalledReader>());
    StalledReader::released = false;
    StalledReader::reprobes = 0;

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/data.stalled";
    {
      QFile f{file};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("x");
    }
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    {
      Recipe r;
      r.format = "stalled";
      r.timeColumn = 0;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, file});
    }
    REQUIRE(data.storage() == StorageMode::Reference);

    // Selected again and again while its probe does not come back: each
    // inspector is shown at once, then closed with the probe in flight
    for(int i = 0; i < 2; i++)
    {
      QElapsedTimer t;
      t.start();
      auto inspector = std::make_unique<SettingsTabs>(data, doc->context(), nullptr);
      CHECK(t.elapsed() < 500);
      CHECK(inspector->busy());
    }

    // An inspector kept: the changes of the process that do not change how
    // the file is read do not probe it again
    auto inspector = std::make_unique<SettingsTabs>(data, doc->context(), nullptr);
    CHECK(inspector->busy());
    {
      Recipe r = data.recipe();
      r.timeColumn = 1;
      CommandDispatcher<>{doc->context().commandStack}.submit(new SetRecipe{data, r});
    }
    score::test::run_events_for(100);

    // Released: the columns of the file listed
    StalledReader::released = true;
    REQUIRE(waitFor([&] { return !inspector->busy(); }));
    auto* timeColumn = inspector->findChild<QComboBox*>("timeColumn");
    REQUIRE(timeColumn);
    QStringList names;
    for(int i = 0; i < timeColumn->count(); i++)
      names << timeColumn->itemText(i);
    CHECK(names == QStringList{"None", "t", "x", "y"});
    CHECK(timeColumn->currentData().toInt() == 1);
    // The probes of the inspectors closed ended without them; one per
    // inspector
    score::test::run_events_for(200);
    CHECK(StalledReader::reprobes == 3);
  });
}

// Only b of a, b, c, d is read: b cannot become the time, which would leave no
// column and read all the others instead. Two columns read: the other stays.
TEST_CASE("Dataset settings: the only column read cannot become the time", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    const QString file = canonical(dir.path()) + "/abcd.csv";
    write_file(file, "time,a,b,c,d\n0,1,2,3,4\n1,2,3,4,5\n2,3,4,5,6\n");
    auto& data = addDataset(*doc);
    const auto columnNames = [&] {
      QStringList n;
      for(const auto& c : data.table()->columns)
        n.push_back(QString::fromStdString(c.name));
      return n;
    };
    for(const std::vector<int> read : {std::vector<int>{2}, std::vector<int>{2, 3}})
    {
      INFO("columns read: " << read.size());
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      r.columns = read;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, file});
      waitLoaded(data);
      REQUIRE(columnNames() == (read.size() == 1 ? QStringList{"b"} : QStringList{"b", "c"}));

      SettingsTabs inspector{data, doc->context(), nullptr};
      REQUIRE(waitFor([&] { return !inspector.busy(); }));
      auto* timeColumn = inspector.findChild<QComboBox*>("timeColumn");
      REQUIRE(timeColumn);
      const int b = timeColumn->findData(2);
      REQUIRE(b >= 0);
      auto* items = qobject_cast<QStandardItemModel*>(timeColumn->model());
      REQUIRE(items);
      const int before = stack.currentIndex();
      timeColumn->setCurrentIndex(b);
      if(read.size() == 1)
      {
        // Not offered, and refused if chosen anyway
        CHECK_FALSE(items->item(b)->isEnabled());
        CHECK(stack.currentIndex() == before);
        CHECK(data.recipe() == r);
        CHECK(timeColumn->currentData().toInt() == 0);
        waitLoaded(data);
        CHECK(columnNames() == QStringList{"b"});
      }
      else
      {
        CHECK(items->item(b)->isEnabled());
        CHECK(waitFor([&] { return stack.currentIndex() == before + 1; }));
        CHECK(data.recipe().timeColumn == 2);
        CHECK(data.recipe().columns == std::vector<int>{3});
        waitLoaded(data);
        CHECK(columnNames() == QStringList{"c"});
        stack.undo();
        CHECK(data.recipe() == r);
        waitLoaded(data);
        CHECK(columnNames() == QStringList{"b", "c"});
      }
    }
  });
}

// The panel as a form: the fields of every section start at one x, an option
// not chosen and "Group as" read as buttons, the file's name reads from its
// start, the columns say their unit and type and can be checked all at once.
TEST_CASE(
    "Dataset settings: one column of labels, buttons that look like buttons",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file
        = canonical(dir.path()) + "/a rather long name for a file of sensors.csv";
    write_file(file, "time,x (m),y (m),state\n0,1,2,a\n1,2,3,b\n");
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    auto& stack = doc->commandStack();

    SettingsTabs inspector{data, dc, nullptr};
    inspector.resize(640, 1000);
    inspector.show();
    const auto showPage = [&](const char* page) {
      inspector.setCurrentWidget(inspector.findChild<QWidget*>(page));
      for(int i = 0; i < 5; i++)
        QCoreApplication::processEvents();
    };

    // Every field shown starts at one x, in every tab, in a part that folds
    // or not
    std::vector<std::pair<QString, int>> fields;
    for(const char* page : {"sourcePage", "playbackPage", "columnsPage"})
    {
      showPage(page);
      for(auto* form : inspector.findChildren<QFormLayout*>())
      {
        if(!form->parentWidget() || !form->parentWidget()->isVisible())
          continue;
        for(int r = 0; r < form->rowCount(); r++)
        {
          auto* label = form->itemAt(r, QFormLayout::LabelRole);
          auto* field = form->itemAt(r, QFormLayout::FieldRole);
          if(!label || !label->widget() || !label->widget()->isVisible() || !field)
            continue;
          const QPoint at
              = form->parentWidget()->mapTo(&inspector, field->geometry().topLeft());
          fields.emplace_back(static_cast<QLabel*>(label->widget())->text(), at.x());
        }
      }
    }
    REQUIRE(fields.size() >= 8);
    for(const auto& [label, x] : fields)
    {
      INFO(label.toStdString());
      CHECK(std::abs(x - fields.front().second) <= 1);
    }

    // The Index outlet is a row of the form, labelled as its siblings
    {
      auto* index = inspector.findChild<QCheckBox*>("rowIndexOutput");
      REQUIRE(index);
      CHECK(index->text().isEmpty());
      bool labelled = false;
      for(auto* f : inspector.findChildren<QFormLayout*>())
        if(auto* l = qobject_cast<QLabel*>(f->labelForField(index)))
          labelled = l->text() == "Index outlet";
      CHECK(labelled);
    }

    // Wording
    auto* missing = inspector.findChild<QComboBox*>("missing");
    REQUIRE(missing);
    const QFormLayout* form{};
    for(auto* f : inspector.findChildren<QFormLayout*>())
      if(f->labelForField(missing))
        form = f;
    REQUIRE(form);
    CHECK(static_cast<QLabel*>(form->labelForField(missing))->text() == "Missing values");

    // The stream's line is a row of its own, not shown without a stream: no
    // gap in Source
    auto* streamInfo = inspector.findChild<QLabel*>("streamInfo");
    REQUIRE(streamInfo);
    for(auto* f : inspector.findChildren<QFormLayout*>())
      if(f->indexOf(streamInfo) >= 0)
        CHECK_FALSE(f->isRowVisible(streamInfo));

    // The unchosen option is framed: it reads as a button to click
    {
      showPage("playbackPage");
      auto* storage = inspector.findChild<QWidget*>("timing");
      REQUIRE(storage);
      const QImage img = inspector.grab().toImage();
      const double dpr = img.devicePixelRatio();
      // "Own clock", not chosen: its top edge against its fill
      const QRect r{storage->mapTo(&inspector, QPoint{storage->width() * 3 / 4, 0}), QSize{1, 1}};
      const QRgb edge = img.pixel(int(r.x() * dpr), int((r.y() + 0.5) * dpr));
      const QRgb fill
          = img.pixel(int((r.x() + storage->width() / 5) * dpr), int((r.y() + 3) * dpr));
      const int diff = std::abs(qRed(edge) - qRed(fill)) + std::abs(qGreen(edge) - qGreen(fill))
                       + std::abs(qBlue(edge) - qBlue(fill));
      CHECK(diff > 40);
    }

    // The file's name from its start, elided in its middle, whole in the tooltip
    {
      showPage("sourcePage");
      auto* chip = inspector.findChild<QToolButton*>("source");
      REQUIRE(chip);
      CHECK(chip->toolTip() == file);
      const QImage img = chip->grab().toImage();
      const QRgb bg = img.pixel(img.width() / 2, 2);
      int leftmost = -1;
      for(int x = 0; x < img.width() && leftmost < 0; x++)
        for(int y = img.height() / 4; y < img.height() * 3 / 4; y++)
        {
          const QRgb px = img.pixel(x, y);
          if(std::abs(qGray(px) - qGray(bg)) > 60)
          {
            leftmost = x;
            break;
          }
        }
      CHECK(leftmost >= 0);
      CHECK(leftmost <= int(12 * img.devicePixelRatio()));
    }

    // "Group as" drawn as Ungroup and Suggest are
    auto* group = inspector.findChild<QPushButton*>("group");
    REQUIRE(group);
    CHECK(group->menu());

    // The columns: their unit and type; all of them, none until one is
    // checked
    auto* columns = inspector.findChild<QListWidget*>("columnList");
    auto* all = inspector.findChild<QPushButton*>("columnListAll");
    auto* none = inspector.findChild<QPushButton*>("columnListNone");
    REQUIRE(columns);
    REQUIRE(all);
    REQUIRE(none);
    REQUIRE(columns->count() == 3);
    // A number's type goes without saying
    CHECK(columns->item(0)->text() == "x (m)");
    CHECK(columns->item(2)->text() == "state (string)");
    CHECK(columns->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
    // Every row shown, no scroll bar for three
    CHECK(columns->verticalScrollBar()->maximum() == 0);
    const int before = stack.currentIndex();
    none->click();
    CHECK(stack.currentIndex() == before);
    columns->item(1)->setCheckState(Qt::Checked);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.selectedColumns() == std::vector<int>{1});
    all->click();
    CHECK(stack.currentIndex() == before + 2);
    CHECK(data.selectedColumns().empty());
    inspector.close();
  });
}

TEST_CASE(
    "Dataset settings: the inspector shows the ports only, the editor the settings",
    "[dataset][settings][inspector]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/points.csv";
    QString csv = "t,x,y,z,r,g,b\n";
    for(int i = 0; i < 50; i++)
      csv += QStringLiteral("%1,%2,%3,%4,%5,%6,%7\n")
                 .arg(i * 0.1)
                 .arg(std::cos(i * 0.3))
                 .arg(std::sin(i * 0.3))
                 .arg(i * 0.02)
                 .arg(i / 50.)
                 .arg(1 - i / 50.)
                 .arg(0.5);
    write_file(file, csv.toUtf8());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    const auto col = [](const char* c) {
      return GpuSource{GpuSource::Column, c, -1, 0, 0.f};
    };
    if constexpr(ProcessModel::gpuAvailable())
    {
      // A buffer of x y z, and coloured points, their colour a plane of its own
      GpuOutputs outs;
      outs.push_back(newGpuOutput(GpuOutputKind::Buffer, outs));
      outs[0].fields[0] = {"pos", GpuSemantic::Custom, {col("x"), col("y"), col("z")}, GpuScalar::F32, 0};
      outs[0].fields.push_back({"t", GpuSemantic::Custom, {{GpuSource::Time, {}, -1, 0, 0.f}}, GpuScalar::F32, 0});
      outs.push_back(newGpuOutput(GpuOutputKind::Geometry, outs));
      outs[1].fields[0].sources = {col("x"), col("y"), col("z")};
      outs[1].fields.push_back({"", GpuSemantic::Color, {col("r"), col("g"), col("b")}, GpuScalar::UNorm8, 1});
      CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{data, outs, dc});
    }

    // The inspector as score makes it for the process
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(dc, {&data}, nullptr);
    REQUIRE(widgets.size() == 1);
    std::unique_ptr<QWidget> inspector{widgets.front()};
    CHECK(!inspector->findChild<QWidget*>("tabs"));
    CHECK(!inspector->findChild<QWidget*>("gpuOutputsEditor"));
    for(const char* name :
        {"source", "storage", "timing", "interpolation", "missing", "timeColumn", "columnList",
         "group", "convert", "gpuAddBuffer", "rowIndexOutput"})
    {
      INFO(name);
      CHECK(!inspector->findChild<QObject*>(QString::fromLatin1(name)));
    }
    // Its parts are those of every process: its timing and its ports
    QStringList parts;
    for(auto* s : inspector->findChildren<score::CollapsibleSection*>())
      parts << s->objectName();
    parts.sort();
    CHECK(parts == QStringList{"PortListInputs", "PortListOutputs", "Timing"});
    auto* outputs = inspector->findChild<QWidget*>("PortListOutputsRows");
    REQUIRE(outputs);
    // Every outlet there, the GPU ones included
    for(auto* o : data.outlets())
    {
      INFO(o->name().toStdString());
      bool found = false;
      for(auto* l : outputs->findChildren<QLabel*>())
        found = found || l->text() == o->name() || l->toolTip().contains(o->name());
      for(auto* l : outputs->findChildren<QWidget*>())
        found = found || l->toolTip() == o->name();
      CHECK(found);
    }

    // The editor: the data, then the settings
    Editor editor{data, dc, nullptr};
    auto& tabs = editor.tabs();
    QStringList names;
    for(int i = 0; i < tabs.count(); i++)
      names << tabs.tabText(i);
    QStringList want{"Data", "Source", "Playback", "Columns"};
    if constexpr(ProcessModel::gpuAvailable())
      want << "GPU outputs";
    CHECK(names == want);
    CHECK(tabs.currentIndex() == 0);
    CHECK(editor.findChild<QToolButton*>("source"));
    CHECK(editor.findChild<QListWidget*>("columnList"));
    // The editor's own column chooser and the tab's are distinct
    CHECK(editor.findChildren<QListWidget*>("columns").size() == 1);

    // With DATASET_SCREEN_DIR set: the inspector and each tab
    if(const QByteArray env = qgetenv("DATASET_SCREEN_DIR"); !env.isEmpty())
    {
      const QString out = QString::fromUtf8(env);
      QDir{}.mkpath(out);
      inspector->resize(340, 1000);
      inspector->show();
      QCoreApplication::processEvents();
      inspector->grab().save(out + "/inspector-default.png");
      for(auto* s : inspector->findChildren<score::CollapsibleSection*>())
        s->setExpanded(true);
      QCoreApplication::processEvents();
      if(auto* column = inspector->findChild<QScrollArea*>("ProcessInspectorColumn"))
      {
        auto* content = column->widget();
        content->resize(column->viewport()->width(), content->sizeHint().height());
        QCoreApplication::processEvents();
        content->grab().save(out + "/inspector-expanded.png");
      }
      inspector->hide();

      editor.resize(1000, 640);
      editor.show();
      const char* files[]{"editor-data", "editor-source", "editor-playback", "editor-columns",
                          "editor-gpu-buffer"};
      for(int i = 0; i < tabs.count(); i++)
      {
        tabs.setCurrentIndex(i);
        for(int k = 0; k < 5; k++)
          QCoreApplication::processEvents();
        editor.grab().save(out + "/" + files[i] + ".png");
      }
      if constexpr(ProcessModel::gpuAvailable())
      {
        auto* gpu = static_cast<GpuOutputsEditor*>(editor.findChild<QWidget*>("gpuOutputsEditor"));
        REQUIRE(gpu);
        gpu->setCurrentKey(data.gpuOutputs()[1].key);
        for(int k = 0; k < 5; k++)
          QCoreApplication::processEvents();
        editor.grab().save(out + "/editor-gpu-geometry.png");
      }
      editor.hide();
    }
  });
}

namespace
{
//! Probes that wait until released (or 5 s), noting the thread they run on.
struct GateReader final : Reader
{
  SCORE_CONCRETE("0c7d2f61-4a8e-4f0b-b3d5-6e1a9c2b7f40")
public:
  static inline std::atomic_bool released{};
  static inline std::atomic_bool timedOut{};
  static inline std::atomic_int probes{};
  static inline std::atomic<QThread*> thread{};

  QString format() const noexcept override { return QStringLiteral("gate"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("gate")}; }
  std::optional<Probe> probe(const QString&, QString&) const override
  {
    probes++;
    thread = QThread::currentThread();
    QElapsedTimer t;
    t.start();
    while(!released && t.elapsed() < 5000)
      QThread::msleep(1);
    timedOut = timedOut || !released;
    Probe p;
    p.names = {"t", "x"};
    p.preview = {{"0", "1"}};
    p.suggested.format = format();
    p.suggested.timeColumn = 0;
    return p;
  }
  //! Reads wait for readReleased while set; what they read is refused when
  //! refuseRead is
  static inline std::atomic_bool holdRead{};
  static inline std::atomic_bool refuseRead{};
  TablePtr read(const QString&, const Recipe&, Progress&, QString& error) const override
  {
    QElapsedTimer held;
    held.start();
    while(holdRead && held.elapsed() < 5000)
      QThread::msleep(1);
    timedOut = timedOut || holdRead;
    if(refuseRead)
    {
      error = QStringLiteral("refused");
      return {};
    }
    TableBuilder b{1};
    b.setName(0, "x");
    for(int i = 0; i < 2; i++)
    {
      b.time(i * 1'000'000'000LL);
      b.number(0, i + 1, true);
      b.endRow();
    }
    return b.finalize();
  }
};

void installGate(const score::GUIApplicationContext& ctx)
{
  auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
  if(!readers.forFormat(QStringLiteral("gate")))
    readers.insert(std::make_unique<GateReader>());
  GateReader::released = false;
  GateReader::timedOut = false;
  GateReader::probes = 0;
  GateReader::thread = nullptr;
  GateReader::holdRead = false;
  GateReader::refuseRead = false;
}
}

// Browse…: the file chosen is probed on a worker. The chip says "Reading…"
// meanwhile and nothing changes; then one step. An answer is dropped when a
// newer file was chosen, when the process got another file meanwhile, and
// when the process is gone.
TEST_CASE(
    "Dataset settings: a file chosen is probed on a worker, a stale answer dropped",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    installGate(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString csv = canonical(dir.path()) + "/first.csv";
    write_file(csv, "time,a\n0,1\n1,2\n");
    const auto gate = [&](const char* name) {
      const QString f = canonical(dir.path()) + "/" + name + ".gate";
      write_file(f, "x");
      return f;
    };
    const QString a = gate("a"), b = gate("b"), c = gate("c"), d = gate("d");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, csv);
    SettingsTabs tabs{data, dc, nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    auto* chip = tabs.findChild<QToolButton*>("source");
    REQUIRE(chip);

    // Asked: back at once, the chip reading, nothing changed while the
    // worker holds the probe and the GUI goes on
    int before = stack.currentIndex();
    QElapsedTimer t;
    t.start();
    tabs.setFile(a);
    CHECK(t.elapsed() < 1000);
    CHECK(tabs.choosingFile());
    // The name of the file chosen, a busy bar under it
    CHECK(chip->text() == "a.gate");
    auto* reading = tabs.findChild<QWidget*>("reading");
    REQUIRE(reading);
    CHECK(reading->isVisibleTo(&tabs));
    tabs.resize(640, 420);
    screenshot(tabs, "source-reading");
    score::test::run_events_for(150);
    CHECK(tabs.choosingFile());
    CHECK(data.source() == csv);
    CHECK(stack.currentIndex() == before);

    // A newer choice: the first answer is dropped, the second is one step
    tabs.setFile(b);
    CHECK(chip->text() == "b.gate");
    CHECK(reading->isVisibleTo(&tabs));
    GateReader::released = true;
    REQUIRE(waitFor([&] { return !tabs.choosingFile(); }));
    score::test::run_events_for(100);
    CHECK(data.source() == b);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(chip->text() == "b.gate");
    CHECK_FALSE(reading->isVisibleTo(&tabs));
    CHECK(GateReader::thread.load() != QThread::currentThread());
    CHECK_FALSE(GateReader::timedOut);
    waitLoaded(data);

    // The process gets another file while the probe is out: dropped
    GateReader::released = false;
    before = stack.currentIndex();
    tabs.setFile(c);
    CommandDispatcher<>{dc.commandStack}.submit(new SetSource{data, csv});
    GateReader::released = true;
    REQUIRE(waitFor([&] { return !tabs.choosingFile(); }));
    score::test::run_events_for(100);
    CHECK(data.source() == csv);
    CHECK(stack.currentIndex() == before + 1);
    waitLoaded(data);

    // The process removed, its editor with it, while the probe is out
    GateReader::released = false;
    auto& other = addDataset(*doc);
    auto* editor = new Editor{other, dc, nullptr};
    QPointer<SettingsTabs> otherTabs = &editor->tabs();
    otherTabs->setFile(d);
    REQUIRE(otherTabs->choosingFile());
    before = stack.currentIndex();
    CommandDispatcher<>{dc.commandStack}.submit(new Scenario::Command::RemoveProcessFromInterval{
        base_interval(*doc), other.id()});
    CHECK(!otherTabs);
    GateReader::released = true;
    score::test::run_events_for(300);
    CHECK(stack.currentIndex() == before + 1);
    stack.undo();
    auto& interval = base_interval(*doc);
    ProcessModel* back{};
    for(auto& p : interval.processes)
      if(auto* ds = qobject_cast<ProcessModel*>(&p); ds && ds != &data)
        back = ds;
    REQUIRE(back);
    CHECK(back->source().isEmpty());
    CHECK_FALSE(GateReader::timedOut);
  });
}

// Another file for a process that embeds its table: asked each time whether
// to embed the new file too or to link it, one step either way; undone, the
// table embedded before is back, whatever became of its file.
TEST_CASE(
    "Dataset settings: another file for an embedded process, embedded or linked as asked",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = canonical(dir.path()) + "/first.csv";
    const QString second = canonical(dir.path()) + "/second.csv";
    write_file(first, "time,a,b\n0,1,2\n1,2,3\n");
    write_file(second, "time,c\n0,7\n1,8\n2,9\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, first);
    CommandDispatcher<>{dc.commandStack}.submit(new SetStorage{data, StorageMode::Embedded});
    // The embedded table, edited: no file holds it
    CommandDispatcher<>{dc.commandStack}.submit(new EditCell{data, 0, 0, Cell{{42.f}, {}}});
    const TablePtr embedded = data.table();
    REQUIRE(embedded->numeric(0, 0)[0] == 42.f);
    QFile::remove(first);
    SettingsTabs tabs{data, dc, nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));

    const auto firstState = [&] {
      CHECK(data.source() == first);
      CHECK(data.storage() == StorageMode::Embedded);
      CHECK(data.status() == ProcessModel::Status::Ready);
      CHECK(data.table() == embedded);
      CHECK(outletNames(data) == QStringList{"a", "b"});
    };

    SECTION("embedded too")
    {
      const int before = stack.currentIndex();
      AnswerBox answer{"embedNewFile", "question-embed-new-file"};
      chooseFile(tabs, second);
      CHECK(answer.asked);
      CHECK(answer.text == "Embed second.csv or link it?");
      waitLoaded(data);
      CHECK(stack.currentIndex() == before + 1);
      CHECK(data.source() == second);
      CHECK(data.storage() == StorageMode::Embedded);
      CHECK(data.embedsTable());
      CHECK(data.table()->rows == 3);
      CHECK(outletNames(data) == QStringList{"c"});
      // Saved: the new table in the document
      CHECK(score::test::save_as_json(*doc).contains("\"Storage\":1"));

      stack.undo();
      score::test::run_events_for(100);
      firstState();
      stack.redo();
      waitLoaded(data);
      CHECK(data.storage() == StorageMode::Embedded);
      CHECK(data.table()->rows == 3);
      CHECK(outletNames(data) == QStringList{"c"});
      stack.undo();
      score::test::run_events_for(100);
      firstState();
    }
    SECTION("linked")
    {
      const int before = stack.currentIndex();
      AnswerBox answer{"linkNewFile"};
      chooseFile(tabs, second);
      CHECK(answer.asked);
      waitLoaded(data);
      CHECK(stack.currentIndex() == before + 1);
      CHECK(data.source() == second);
      CHECK(data.storage() == StorageMode::Reference);
      CHECK(data.table()->rows == 3);
      stack.undo();
      score::test::run_events_for(100);
      firstState();
    }
    SECTION("cancelled: nothing")
    {
      const int before = stack.currentIndex();
      AnswerBox answer{""};
      chooseFile(tabs, second);
      CHECK(answer.asked);
      score::test::run_events_for(100);
      CHECK(stack.currentIndex() == before);
      firstState();
    }
  });
}

// Source > Time > Rows: the order of the rows, one step each. As stored, the
// rows of the file in its order; by row number, the time column an outlet,
// also with columns chosen one by one, the rate shown and the unit not.
TEST_CASE("Dataset settings: the order of the rows", "[dataset][settings][order]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/back.csv";
    write_file(file, "time,a,b\n0,1,2\n2,2,3\n1,3,4\n");
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    SettingsTabs tabs{data, dc, nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    auto* rows = tabs.findChild<QComboBox*>("rowOrder");
    auto* rate = tabs.findChild<QDoubleSpinBox*>("rate");
    auto* unit = tabs.findChild<QComboBox*>("timeUnit");
    REQUIRE(rows);
    REQUIRE(rate);
    REQUIRE(unit);
    const auto shown = [&](QWidget* w) { return w->isVisibleTo(&tabs); };
    CHECK(shown(rows));
    CHECK(rows->isEnabled());
    CHECK(rows->currentData().toInt() == int(RowOrder::Sorted));
    REQUIRE(rows->count() == 4);
    CHECK(rows->itemText(0) == "By time");
    CHECK(rows->itemText(1) == "File order, late rows at once");
    CHECK(rows->itemText(2) == "File order, late rows skipped");
    CHECK(rows->itemText(3) == "File order, at the rate");
    // Each says what it does
    for(int i = 0; i < rows->count(); i++)
      CHECK(!rows->itemData(i, Qt::ToolTipRole).toString().isEmpty());
    auto* reverse = tabs.findChild<QCheckBox*>("reverseRows");
    REQUIRE(reverse);
    CHECK(reverse->text() == "Last row first");
    CHECK(shown(reverse));
    // By time is never reversed
    CHECK_FALSE(reverse->isEnabled());
    {
      QLabel* label{};
      for(auto* f : tabs.findChildren<QFormLayout*>())
        if(auto* l = qobject_cast<QLabel*>(f->labelForField(rows->parentWidget())))
          label = l;
      REQUIRE(label);
      CHECK(label->text() == "Order");
    }
    CHECK_FALSE(shown(rate));
    const auto column = [&](int c) {
      std::vector<float> v;
      for(int64_t r = 0; r < data.table()->rows; r++)
        v.push_back(data.table()->numeric(c, r)[0]);
      return v;
    };
    CHECK(column(0) == std::vector<float>{1, 3, 2});

    const auto choose = [&](RowOrder o) {
      const int before = stack.currentIndex();
      rows->setCurrentIndex(rows->findData(int(o)));
      // At the rate, the time column is a column: once the columns are read
      CHECK(waitFor([&] { return stack.currentIndex() == before + 1; }));
      CHECK(stack.undoable().top()->description() == "Set row order");
      CHECK(data.recipe().order == o);
      waitLoaded(data);
    };

    tabs.resize(640, 420);
    choose(RowOrder::AsStored);
    screenshot(tabs, "source-rows-as-stored");
    if(!qgetenv("DATASET_SCREEN_DIR").isEmpty())
    {
      tabs.show();
      rows->showPopup();
      screenshot(*rows->view()->window(), "source-rows-choices");
      rows->hidePopup();
      tabs.hide();
    }
    CHECK(column(0) == std::vector<float>{1, 2, 3});
    CHECK(data.table()->time == std::vector<int64_t>{0, 2'000'000'000, 2'000'000'000});
    CHECK(outletNames(data) == QStringList{"a", "b"});
    CHECK(reverse->isEnabled());

    // Late rows left out, and said under the file
    choose(RowOrder::SkipLate);
    CHECK(column(0) == std::vector<float>{1, 2});
    CHECK(data.table()->lateRows == 1);
    auto* note = tabs.findChild<QLabel*>("malformed");
    REQUIRE(note);
    CHECK(note->text() == "1 late row(s) left out: earlier than a row before");
    CHECK(shown(note));
    screenshot(tabs, "source-rows-late-skipped");

    // Last row first: one step; rows at 1 s, 2 s, and 0 s left out
    {
      const int before = stack.currentIndex();
      reverse->setChecked(true);
      CHECK(stack.currentIndex() == before + 1);
      CHECK(stack.undoable().top()->description() == "Set row order");
      CHECK(data.recipe().order == RowOrder::SkipLateReversed);
      waitLoaded(data);
    }
    CHECK(column(0) == std::vector<float>{3, 2});
    // Another order keeps the box
    {
      const int before = stack.currentIndex();
      rows->setCurrentIndex(rows->findData(int(RowOrder::AsStored)));
      CHECK(stack.currentIndex() == before + 1);
      CHECK(data.recipe().order == RowOrder::AsStoredReversed);
      waitLoaded(data);
    }
    CHECK(column(0) == std::vector<float>{3, 2, 1});
    CHECK_FALSE(shown(note));
    screenshot(tabs, "source-rows-last-first");
    // By time: the box unchecked and disabled
    choose(RowOrder::Sorted);
    CHECK_FALSE(reverse->isChecked());
    CHECK_FALSE(reverse->isEnabled());
    CHECK(column(0) == std::vector<float>{1, 3, 2});
    stack.undo();
    waitLoaded(data);
    CHECK(data.recipe().order == RowOrder::AsStoredReversed);
    CHECK(reverse->isChecked());
    {
      const int before = stack.currentIndex();
      reverse->setChecked(false);
      CHECK(stack.currentIndex() == before + 1);
      CHECK(data.recipe().order == RowOrder::AsStored);
      waitLoaded(data);
    }

    choose(RowOrder::RowNumber);
    CHECK(data.table()->time.empty());
    CHECK(outletNames(data) == QStringList{"time", "a", "b"});
    CHECK(shown(rate));
    CHECK_FALSE(shown(unit));
    CHECK(rate->suffix() == " rows/s");
    screenshot(tabs, "source-rows-by-row-number");

    stack.undo();
    waitLoaded(data);
    CHECK(rows->currentData().toInt() == int(RowOrder::AsStored));
    CHECK(outletNames(data) == QStringList{"a", "b"});
    CHECK_FALSE(shown(rate));
    CHECK(shown(unit));

    // Only b chosen: by row number, b and the time column
    CommandDispatcher<>{dc.commandStack}.submit(new SetSelectedColumns{data, {1}, dc});
    CHECK(outletNames(data) == QStringList{"b"});
    choose(RowOrder::RowNumber);
    CHECK(outletNames(data) == QStringList{"b", "time"});
    stack.undo();
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"b"});
    CHECK(data.recipe().order == RowOrder::AsStored);

    // Embedded: the table stays as it was read
    CommandDispatcher<>{dc.commandStack}.submit(new SetStorage{data, StorageMode::Embedded});
    CHECK_FALSE(rows->isEnabled());

    // No time column: no order
    auto& plain = addDataset(*doc);
    const QString values = canonical(dir.path()) + "/values.csv";
    write_file(values, "a,b\n1,2\n");
    {
      Recipe r;
      r.format = "csv";
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetRecipe{plain, r});
      disp.submit(new SetSource{plain, values});
    }
    waitLoaded(plain);
    SettingsTabs plainTabs{plain, dc, nullptr};
    auto* plainRows = plainTabs.findChild<QComboBox*>("rowOrder");
    REQUIRE(plainRows);
    CHECK_FALSE(plainRows->isVisibleTo(&plainTabs));
  });
}

// A file with a time column chosen with Browse…: by time, whatever its
// size, without a question. Settings > Data has no size that decides it.
TEST_CASE("Dataset settings: a file chosen plays by time whatever its size", "[dataset][settings][order]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // 1.2 MB, its times going back now and then
    QByteArray text = "time,x\n";
    for(int i = 0; i < 100'000; i++)
      text += QByteArray::number(i % 1000 == 999 ? i - 500 : i) + ",1234567\n";
    const QString big = canonical(dir.path()) + "/big.csv";
    write_file(big, text);
    REQUIRE(QFileInfo{big}.size() > (int64_t(1) << 20));

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    SettingsTabs tabs{data, doc->context(), nullptr};
    {
      AnswerBox answer{QString{}};
      chooseFile(tabs, big);
      score::test::run_events_for(100);
      CHECK_FALSE(answer.asked);
    }
    CHECK(data.recipe().order == RowOrder::Sorted);
    waitLoaded(data);
    REQUIRE(data.table()->rows == 100'000);
    CHECK(std::is_sorted(data.table()->time.begin(), data.table()->time.end()));

    // The size above which earlier builds asked is gone from the settings
    CHECK_FALSE(QSettings{}.contains(QStringLiteral("Dataset/SortQuestion")));
    // Settings > Data, without it
    if(!qgetenv("DATASET_SCREEN_DIR").isEmpty())
    {
      auto& settings = ctx.settings<Settings::Model>();
      // Not interfaces<>(): its dynamic_cast fails in a test of a plug-in,
      // the list's type not being exported from score's base library
      auto* factories
          = ctx.components.findInterfaces<score::SettingsDelegateFactoryList>();
      REQUIRE(factories);
      auto* factory = factories->get(
          UuidKey<score::SettingsDelegateFactory>::fromString(
              QStringLiteral("19b5604d-e68f-4b5a-82c3-1345e6119c69")));
      REQUIRE(factory);
      std::unique_ptr<score::GlobalSettingsView> view{factory->makeView()};
      std::unique_ptr<score::GlobalSettingsPresenter> presenter{
          factory->makePresenter(settings, *view, nullptr)};
      QWidget* page = view->getWidget();
      page->resize(560, 240);
      screenshot(*page, "settings-data");
    }
  });
}

namespace
{
//! A file of two tables, as an HDF5 file of datasets: "/small" of one
//! column, "/data" of a time and two columns.
struct PartsReader final : Reader
{
  SCORE_CONCRETE("5b2e8c14-7d3a-4f69-a0c1-3e9d6f8b2a57")
public:
  QString format() const noexcept override { return QStringLiteral("parts"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("parts")}; }
  std::optional<Probe> probe(const QString& path, QString& error) const override
  {
    return reprobe(path, Recipe{}, error);
  }
  std::optional<Probe>
  reprobe(const QString&, const Recipe& hint, QString&) const override
  {
    Probe p;
    p.parts = {QStringLiteral("/small"), QStringLiteral("/data")};
    p.partDetails = {QStringLiteral("2 rows, int8"), QStringLiteral("3 rows × 3 columns, float32")};
    p.suggested.format = format();
    p.suggested.sheetOrDataset
        = hint.sheetOrDataset == "/small" ? QStringLiteral("/small") : QStringLiteral("/data");
    if(p.suggested.sheetOrDataset == "/data")
    {
      p.names = {"t", "a", "b"};
      p.preview = {{"0", "1", "2"}, {"1", "3", "4"}};
      p.suggested.timeColumn = 0;
    }
    else
    {
      p.names = {"m"};
      p.preview = {{"5"}, {"6"}};
    }
    return p;
  }
  TablePtr read(const QString&, const Recipe& r, Progress&, QString&) const override
  {
    const bool data = r.sheetOrDataset == "/data";
    const auto cols = detail::selectedColumns(r, data ? 3 : 1);
    TableBuilder b{cols.size()};
    for(std::size_t k = 0; k < cols.size(); k++)
      b.setName(k, data ? std::string(1, "tab"[cols[k]]) : std::string("m"));
    b.setRate(r.rate);
    for(int i = 0; i < (data ? 3 : 2); i++)
    {
      if(r.timeColumn >= 0)
        b.time(i * 1'000'000'000LL);
      for(std::size_t k = 0; k < cols.size(); k++)
        b.number(k, i + cols[k], true);
      b.endRow();
    }
    return b.finalize();
  }
};
}

// HDF5 datasets, NetCDF variables, sheets: the table read is chosen in the
// editor among the file's, each with what it holds; another table is one
// undo step that also takes back the columns chosen in the first.
TEST_CASE("Dataset settings: the table of a file of several", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("parts")))
      readers.insert(std::make_unique<PartsReader>());
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/two.parts";
    write_file(file, "x");
    const QString csv = canonical(dir.path()) + "/one.csv";
    write_file(csv, "time,a\n0,1\n1,2\n");

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    {
      Recipe r;
      r.format = QStringLiteral("parts");
      r.sheetOrDataset = QStringLiteral("/small");
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, file});
      REQUIRE(waitFor([&] { return data.status() == ProcessModel::Status::Ready; }));
      disp.submit(new SetSelectedColumns{data, std::vector<int>{0}, dc});
    }
    const ColumnSelection fewer = data.selection();
    REQUIRE(fewer.size() == 1);

    SettingsTabs tabs{data, dc, nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    auto* part = tabs.findChild<QComboBox*>("part");
    REQUIRE(part);
    CHECK(part->isVisibleTo(&tabs));
    CHECK(part->isEnabled());
    QStringList labels;
    for(int i = 0; i < part->count(); i++)
      labels << part->itemText(i);
    CHECK(labels == QStringList{"/small (2 rows, int8)", "/data (3 rows × 3 columns, float32)"});
    CHECK(part->currentData().toString() == "/small");
    tabs.resize(640, 420);
    screenshot(tabs, "source-part");

    // Another table: its time column and all its columns, one step
    const int before = stack.currentIndex();
    part->setCurrentIndex(1);
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.recipe().sheetOrDataset == "/data");
    CHECK(data.recipe().timeColumn == 0);
    CHECK(data.selection().empty());
    REQUIRE(waitFor([&] {
      return data.status() == ProcessModel::Status::Ready && data.table()
             && data.table()->columns.size() == 2;
    }));
    CHECK(data.table()->columns[0].name == "a");
    CHECK(part->currentData().toString() == "/data");

    // Undone: the first table and its column
    stack.undo();
    CHECK(data.recipe().sheetOrDataset == "/small");
    CHECK(data.selection() == fewer);
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    CHECK(part->currentData().toString() == "/small");
    stack.redo();
    CHECK(data.recipe().sheetOrDataset == "/data");
    CHECK(data.selection().empty());

    // A file of one table: nothing to choose
    {
      Recipe r;
      r.format = QStringLiteral("csv");
      r.timeColumn = 0;
      CommandDispatcher<> disp{dc.commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, csv});
    }
    REQUIRE(waitFor([&] { return !tabs.busy() && data.status() == ProcessModel::Status::Ready; }));
    CHECK_FALSE(part->isVisibleTo(&tabs));
  });
}

// The time scale in the Source tab: one undo step per change, what the rows
// last at it; the box is resized only when asked, in one step.
TEST_CASE("Dataset settings: the time scale and Resize the box", "[dataset][settings][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/ten.csv";
    write_file(file, "time,x\n0,1\n4,2\n10,3\n");
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    auto* itv = qobject_cast<Scenario::IntervalModel*>(data.parent());
    REQUIRE(itv);
    auto& stack = doc->commandStack();
    SettingsTabs tabs{data, doc->context(), nullptr};
    auto* data_ = tabs.findChild<QSpinBox*>("scaleData");
    auto* score = tabs.findChild<QSpinBox*>("scaleScore");
    auto* scoreUnit = tabs.findChild<QComboBox*>("scaleScoreUnit");
    auto* result = tabs.findChild<QLabel*>("scaleResult");
    auto* resize = tabs.findChild<QPushButton*>("resizeBox");
    REQUIRE(data_);
    REQUIRE(score);
    REQUIRE(scoreUnit);
    REQUIRE(result);
    REQUIRE(resize);
    // The row says "Time unit" as the import dialog does, and "Scale" under it
    {
      const auto label = [&](QWidget* w) {
        for(auto* form : tabs.findChildren<QFormLayout*>())
          if(auto* l = qobject_cast<QLabel*>(form->labelForField(w)))
            return l->text();
        return QString{};
      };
      CHECK(label(tabs.findChild<QWidget*>("timeUnit")) == "Time unit");
      CHECK(label(tabs.findChild<QWidget*>("scale")->parentWidget()) == "Scale");
    }

    // 1:1: the 10 s of the rows, next to the scale
    CHECK(result->text() == "10 s");

    // A number: one step when entered, however many steps the arrows took
    const int before = stack.currentIndex();
    score->setValue(2);
    score->setValue(3);
    CHECK(stack.currentIndex() == before);
    Q_EMIT score->editingFinished();
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.timeScale() == TimeScale{1, ScaleUnit::Second, 3, ScaleUnit::Second});
    CHECK(result->text() == "30 s");
    // Left again unchanged: no step
    Q_EMIT score->editingFinished();
    CHECK(stack.currentIndex() == before + 1);
    // A unit: one step
    scoreUnit->setCurrentIndex(scoreUnit->findData(int(ScaleUnit::Minute)));
    CHECK(stack.currentIndex() == before + 2);
    CHECK(data.timeScale() == TimeScale{1, ScaleUnit::Second, 3, ScaleUnit::Minute});
    CHECK(result->text() == "30 min 0 s");
    // The box did not follow
    const TimeVal box = itv->duration.defaultDuration();
    CHECK(box != TimeVal::fromMsecs(1'800'000.));
    CHECK(resize->isVisibleTo(&tabs));
    // The box's own length, and how the rows play in it
    auto* boxResult = tabs.findChild<QLabel*>("boxResult");
    REQUIRE(boxResult);
    CHECK(boxResult->isVisibleTo(&tabs));
    CHECK(boxResult->text().startsWith("Box "));
    CHECK(boxResult->toolTip().contains("follow the box"));
    tabs.resize(760, 360);
    screenshot(tabs, "source-scale");

    // Undone: the scale and the widgets back
    stack.undo();
    CHECK(data.timeScale() == TimeScale{1, ScaleUnit::Second, 3, ScaleUnit::Second});
    CHECK(scoreUnit->currentData().toInt() == int(ScaleUnit::Second));
    stack.redo();
    CHECK(data_->value() == 1);

    // Resize the box: one step, as long as the rows at the scale
    const int beforeResize = stack.currentIndex();
    resize->click();
    CHECK(stack.currentIndex() == beforeResize + 1);
    CHECK(itv->duration.defaultDuration() == TimeVal::fromMsecs(1'800'000.));
    CHECK(itv->duration.defaultDuration() == *data.scaledDuration());
    CHECK_FALSE(resize->isVisibleTo(&tabs));
    stack.undo();
    CHECK(itv->duration.defaultDuration() == box);
    CHECK(resize->isVisibleTo(&tabs));
  });
}

// Months of data counted on the calendar: offered for months and years of
// dates, one undo step, and what the rows last says it.
TEST_CASE("Dataset settings: months on the calendar", "[dataset][settings][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/monthly.csv";
    QString csv = "time,x\n";
    for(int k = 0; k < 13; k++)
      csv += QStringLiteral("%1-%2-01,%3\n")
                 .arg(2024 + k / 12)
                 .arg(k % 12 + 1, 2, 10, QChar('0'))
                 .arg(k);
    write_file(file, csv.toUtf8());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    {
      Recipe iso = data.recipe();
      iso.timeUnit = TimeUnit::Iso8601;
      CommandDispatcher<>{doc->context().commandStack}.submit(new SetRecipe{data, iso});
      REQUIRE(waitFor([&] { return data.status() == ProcessModel::Status::Ready; }));
    }
    REQUIRE(isAbsolute(data.recipe().timeUnit));
    auto& stack = doc->commandStack();
    SettingsTabs tabs{data, doc->context(), nullptr};
    auto* calendar = tabs.findChild<QCheckBox*>("scaleCalendar");
    auto* dataUnit = tabs.findChild<QComboBox*>("scaleDataUnit");
    auto* result = tabs.findChild<QLabel*>("scaleResult");
    REQUIRE(calendar);
    REQUIRE(dataUnit);
    REQUIRE(result);
    // Seconds of data: nothing to count on the calendar
    CHECK(calendar->isHidden());

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetTimeScale{data, TimeScale{1, ScaleUnit::Month, 1, ScaleUnit::Second}});
    CHECK(!calendar->isHidden());
    CHECK(calendar->isEnabled());
    CHECK(!calendar->isChecked());
    // 366 days of 2024, 30.44 days a month
    CHECK(result->text() == "12.02 s");

    const int before = stack.currentIndex();
    calendar->click();
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.timeScale().calendar);
    CHECK(data.calendar() == Calendar::Months);
    CHECK(result->text() == "12 s");
    stack.undo();
    CHECK(!data.timeScale().calendar);
    CHECK(!calendar->isChecked());
    stack.redo();
    CHECK(calendar->isChecked());

    // Years too; not days
    dataUnit->setCurrentIndex(dataUnit->findData(int(ScaleUnit::Year)));
    CHECK(!calendar->isHidden());
    CHECK(data.timeScale().dataUnit == ScaleUnit::Year);
    CHECK(data.calendar() == Calendar::Years);
    dataUnit->setCurrentIndex(dataUnit->findData(int(ScaleUnit::Day)));
    CHECK(calendar->isHidden());
    CHECK(data.calendar() == Calendar::None);

    // Times that are not dates: offered, not available
    dataUnit->setCurrentIndex(dataUnit->findData(int(ScaleUnit::Month)));
    Recipe seconds = data.recipe();
    seconds.timeUnit = TimeUnit::Seconds;
    CommandDispatcher<>{doc->context().commandStack}.submit(new SetRecipe{data, seconds});
    CHECK(!calendar->isEnabled());
    CHECK(data.calendar() == Calendar::None);
  });
}

// Rows at a rate, as in the import dialog: the rate says how long they last,
// written next to it; the scale is not offered, unless a document has one
// other than 1:1, which is shown rather than hidden.
TEST_CASE("Dataset settings: rows at a rate last what the rate says", "[dataset][settings][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/untimed.csv";
    write_file(file, "x,y\n1,2\n2,3\n3,4\n4,5\n5,6\n");
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    {
      Recipe r;
      r.format = "csv";
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{data, r});
      disp.submit(new SetSource{data, file});
      REQUIRE(waitFor([&] { return data.status() == ProcessModel::Status::Ready; }));
    }
    REQUIRE(data.recipe().timeColumn < 0);
    SettingsTabs tabs{data, doc->context(), nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    auto* rate = tabs.findChild<QDoubleSpinBox*>("rate");
    auto* rateResult = tabs.findChild<QLabel*>("rateResult");
    auto* scale = tabs.findChild<QWidget*>("scale");
    REQUIRE(rate);
    REQUIRE(rateResult);
    REQUIRE(scale);
    CHECK_FALSE(rate->parentWidget()->isHidden());
    CHECK_FALSE(rateResult->isHidden());
    CHECK(scale->parentWidget()->isHidden());
    // 5 rows at 1 row/s: 4 s from the first to the last
    CHECK(rateResult->text() == "4 s");

    // 2 rows a second: one step, 2 s
    const int before = stack.currentIndex();
    rate->setValue(2.);
    Q_EMIT rate->editingFinished();
    CHECK(stack.currentIndex() == before + 1);
    waitLoaded(data);
    CHECK(rateResult->text() == "2 s");

    // A scale from elsewhere: shown, as it changes what the rows last
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetTimeScale{data, TimeScale{1, ScaleUnit::Second, 2, ScaleUnit::Second}});
    CHECK_FALSE(scale->parentWidget()->isHidden());
    CHECK(rateResult->text() == "4 s");
    stack.undo();
    CHECK(scale->parentWidget()->isHidden());
    CHECK(rateResult->text() == "2 s");
  });
}

// The rows played in the Source tab, as in the import dialog: from 1 to the
// count of rows, one undo step per number entered; the editor's range is the
// same.
TEST_CASE("Dataset settings: the rows played, from a row to a row", "[dataset][settings][range]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/ten.csv";
    QByteArray csv = "time,x\n";
    for(int i = 0; i < 10; i++)
      csv += QByteArray::number(i) + "," + QByteArray::number(i) + "\n";
    write_file(file, csv);
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& data = addDataset(*doc);
    loadFile(*doc, data, file);
    SettingsTabs tabs{data, doc->context(), nullptr};
    REQUIRE(waitFor([&] { return !tabs.busy(); }));
    auto* from = tabs.findChild<QSpinBox*>("rowFrom");
    auto* to = tabs.findChild<QSpinBox*>("rowTo");
    auto* result = tabs.findChild<QLabel*>("scaleResult");
    REQUIRE(from);
    REQUIRE(to);
    REQUIRE(result);
    CHECK(from->value() == 1);
    CHECK(to->value() == 10);
    CHECK(to->maximum() == 10);
    CHECK(result->text() == "9 s");

    // Up to row 5: one step when entered
    const int before = stack.currentIndex();
    to->setValue(5);
    CHECK(stack.currentIndex() == before);
    Q_EMIT to->editingFinished();
    CHECK(stack.currentIndex() == before + 1);
    CHECK(data.range() == RowRange{0, 4});
    CHECK(result->text() == "4 s");
    // From row 3: another
    from->setValue(3);
    Q_EMIT from->editingFinished();
    CHECK(stack.currentIndex() == before + 2);
    CHECK(data.range() == RowRange{2, 4});
    CHECK(result->text() == "2 s");

    // Undone: the widgets follow
    stack.undo();
    CHECK(from->value() == 1);
    CHECK(to->value() == 5);
    stack.undo();
    CHECK(data.range() == RowRange{});
    CHECK(to->value() == 10);
    // Set elsewhere (the editor's time range): shown
    CommandDispatcher<>{doc->context().commandStack}.submit(new SetRange{data, RowRange{6, 8}});
    CHECK(from->value() == 7);
    CHECK(to->value() == 9);
  });
}

// JSON lines whose key "b" first appears at row 100, past the rows a probe
// reads: its outlet is there from the start, and its cells survive embedding.
TEST_CASE("Dataset settings: a JSON lines key first seen late has its outlet", "[dataset][settings][json]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/late.jsonl";
    std::string text;
    for(int r = 0; r < 150; r++)
    {
      text += "{\"t\":" + std::to_string(r) + ",\"a\":" + std::to_string(r);
      if(r >= 100)
        text += ",\"b\":" + std::to_string(2 * r);
      text += "}\n";
    }
    write_file(file, QByteArray::fromStdString(text));
    auto doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{data, r});
    disp.submit(new SetSource{data, file});
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "b"});
    REQUIRE(data.table());
    REQUIRE(data.table()->columns.size() == 2);
    CHECK(data.table()->value(1, 120) == ossia::value{240});

    disp.submit(new SetStorage{data, StorageMode::Embedded});
    REQUIRE(QFile::remove(file));
    auto* reloaded = reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    ProcessModel* back{};
    for(auto& p : base_interval(*reloaded).processes)
      if(auto dp = dynamic_cast<ProcessModel*>(&p))
        back = dp;
    REQUIRE(back);
    REQUIRE(back->table());
    REQUIRE(back->table()->columns.size() == 2);
    CHECK(back->table()->value(1, 120) == ossia::value{240});
  });
}

namespace
{
//! An embedded process of a file `a,b` with 2 rows, and a .gate file whose
//! read can be held or refused.
struct EmbeddedRig
{
  QTemporaryDir dir;
  QString first, gate;
  score::Document* doc{};
  ProcessModel* data{};

  explicit EmbeddedRig(const score::GUIApplicationContext& ctx, bool embed = true)
  {
    installGate(ctx);
    GateReader::released = true;
    REQUIRE(dir.isValid());
    first = canonical(dir.path()) + "/first.csv";
    gate = canonical(dir.path()) + "/other.gate";
    write_file(first, "time,a,b\n0,1,2\n1,2,3\n");
    write_file(gate, "x");
    doc = new_document(ctx);
    REQUIRE(doc);
    data = &addDataset(*doc);
    loadFile(*doc, *data, first);
    if(embed)
      submit(new SetStorage{*data, StorageMode::Embedded});
  }
  void submit(score::Command* c) { CommandDispatcher<>{doc->context().commandStack}.submit(c); }
  void changeToGate()
  {
    Recipe r;
    r.format = "gate";
    r.timeColumn = 0;
    changeFile(*data, doc->context(), gate, r, true, nullptr, nullptr, nullptr, nullptr);
  }
};
}

// Redone at once, as a click on the last entry of the history does: the edit
// is of the table of the new file, still being read when it is redone.
TEST_CASE(
    "Dataset settings: a file changed then a cell edited, undone and redone at once",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    EmbeddedRig rig{ctx};
    auto& data = *rig.data;
    auto& stack = rig.doc->commandStack();
    rig.changeToGate();
    waitLoaded(data);
    REQUIRE(outletNames(data) == QStringList{"x"});
    rig.submit(new EditCell{data, 1, 0, Cell{{42.f}, {}}});
    REQUIRE(data.table()->numeric(0, 1)[0] == 42.f);

    stack.undo();
    stack.undo();
    REQUIRE(outletNames(data) == QStringList{"a", "b"});
    GateReader::holdRead = true;
    stack.redo();
    stack.redo();
    GateReader::holdRead = false;
    waitLoaded(data);
    CHECK(data.source() == rig.gate);
    CHECK(outletNames(data) == QStringList{"x"});
    CHECK(data.table()->numeric(0, 0)[0] == 1.f);
    CHECK(data.table()->numeric(0, 1)[0] == 42.f);

    // The edit undone while the file is still read
    stack.undo();
    stack.undo();
    GateReader::holdRead = true;
    stack.redo();
    stack.redo();
    stack.undo();
    GateReader::holdRead = false;
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"x"});
    CHECK(data.table()->numeric(0, 1)[0] == 2.f);
    CHECK_FALSE(GateReader::timedOut);
  });
}

// The table there is not that of the file named while it is read, nor when it
// cannot be: it is not saved, embedded or edited as if it were.
TEST_CASE(
    "Dataset settings: the table of the file before is not taken for the new file's",
    "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto reloaded = [&](score::Document& doc) -> ProcessModel& {
      auto* loaded = score::test::reload_via_json(ctx, doc);
      REQUIRE(loaded);
      ProcessModel* copy{};
      for(auto& p : base_interval(*loaded).processes)
        if(auto d = qobject_cast<ProcessModel*>(&p))
          copy = d;
      REQUIRE(copy);
      return *copy;
    };
    SECTION("the new file cannot be read")
    {
      EmbeddedRig rig{ctx};
      GateReader::refuseRead = true;
      rig.changeToGate();
      REQUIRE(waitFor([&] { return rig.data->status() == ProcessModel::Status::Error; }));
      auto& copy = reloaded(*rig.doc);
      REQUIRE(waitFor([&] { return copy.status() != ProcessModel::Status::Loading; }));
      CHECK(copy.source() == rig.gate);
      CHECK(copy.status() == ProcessModel::Status::Error);
      CHECK((!copy.table() || copy.table()->columns.size() != 2));
      // An edit would make it the document's
      CHECK(!submitCells(
                 *rig.data, rig.doc->context().commandStack,
                 cellsOf(*rig.data->table(), 0, 1, std::vector<int>{0}), {})
                 .isEmpty());
      // Undone: the table embedded before
      rig.doc->commandStack().undo();
      CHECK(rig.data->status() == ProcessModel::Status::Ready);
      CHECK(outletNames(*rig.data) == QStringList{"a", "b"});
    }
    SECTION("saved while the new file is read")
    {
      EmbeddedRig rig{ctx};
      GateReader::holdRead = true;
      rig.changeToGate();
      REQUIRE(rig.data->status() == ProcessModel::Status::Loading);
      const auto json = score::test::save_as_json(*rig.doc);
      GateReader::holdRead = false;
      waitLoaded(*rig.data);
      CHECK_FALSE(json.contains("\"Table\""));
      CHECK(score::test::save_as_json(*rig.doc).contains("\"Table\""));
    }
    SECTION("Embed while another file is read")
    {
      EmbeddedRig rig{ctx, false};
      SettingsTabs tabs{*rig.data, rig.doc->context(), nullptr};
      auto* embed = tabs.findChild<QPushButton*>("embed");
      REQUIRE(embed);
      REQUIRE(embed->isEnabled());
      GateReader::holdRead = true;
      Recipe r;
      r.format = "gate";
      r.timeColumn = 0;
      rig.submit(new SetRecipe{*rig.data, r});
      rig.submit(new SetSource{*rig.data, rig.gate});
      REQUIRE(rig.data->status() == ProcessModel::Status::Loading);
      embed->click();
      GateReader::holdRead = false;
      waitLoaded(*rig.data);
      CHECK(outletNames(*rig.data) == QStringList{"x"});
      CHECK(embed->isEnabled());
      embed->click();
      CHECK(rig.data->storage() == StorageMode::Embedded);
      CHECK(outletNames(*rig.data) == QStringList{"x"});
    }
  });
}

// The address given to an outlet goes with it when a file without its column
// is read; undone, it is back with it, as its cables are.
TEST_CASE(
    "Dataset settings: a file changed then undone gives its outlets their address back",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    EmbeddedRig rig{ctx, false};
    auto& data = *rig.data;
    const auto parsed = State::Address::fromString(QStringLiteral("foo:/bar"));
    REQUIRE(parsed);
    const State::AddressAccessor address{*parsed};
    outletNamed(data, "b")->setAddress(address);
    const QString second = canonical(rig.dir.path()) + "/second.csv";
    write_file(second, "time,a\n0,1\n1,2\n");
    rig.submit(new SetSource{data, second});
    waitLoaded(data);
    REQUIRE(outletNames(data) == QStringList{"a"});
    rig.doc->commandStack().undo();
    waitLoaded(data);
    REQUIRE(outletNames(data) == QStringList{"a", "b"});
    CHECK(outletNamed(data, "b")->address() == address);
    CHECK(outletNamed(data, "a")->address().address.device.isEmpty());
  });
}

// Undone before the new file is read, no outlet went: its cables are not to
// be restored by the next table, one of them deleted meanwhile.
TEST_CASE(
    "Dataset settings: a cable deleted after an undone file change stays deleted",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    EmbeddedRig rig{ctx};
    auto& data = *rig.data;
    auto& other = addDataset(*rig.doc);
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*rig.doc);
    const auto cable = getStrongId(sm.cables);
    rig.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *outletNamed(data, "b"),
        other.position()});
    GateReader::holdRead = true;
    rig.changeToGate();
    rig.doc->commandStack().undo();
    GateReader::holdRead = false;
    // The read undone installs nothing
    run_events_for(200);
    CHECK(data.status() == ProcessModel::Status::Ready);
    CHECK(outletNames(data) == QStringList{"a", "b"});
    REQUIRE(sm.cables.find(cable) != sm.cables.end());
    rig.submit(new Dataflow::RemoveCable{sm, sm.cables.at(cable)});
    REQUIRE(sm.cables.find(cable) == sm.cables.end());
    rig.submit(new EditCell{data, 0, 0, Cell{{42.f}, {}}});
    CHECK(sm.cables.find(cable) == sm.cables.end());
  });
}

// Undone after the new file was read: the cable of an outlet it did not have
// comes back with it.
TEST_CASE(
    "Dataset settings: the cables of an embedded table come back when another file is undone",
    "[dataset][settings][cable]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    EmbeddedRig rig{ctx};
    auto& data = *rig.data;
    auto& other = addDataset(*rig.doc);
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*rig.doc);
    const auto cable = getStrongId(sm.cables);
    rig.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *outletNamed(data, "b"),
        other.position()});
    rig.changeToGate();
    waitLoaded(data);
    REQUIRE(outletNames(data) == QStringList{"x"});
    rig.doc->commandStack().undo();
    run_events_for(200);
    CHECK(data.status() == ProcessModel::Status::Ready);
    CHECK(data.storage() == StorageMode::Embedded);
    CHECK(outletNames(data) == QStringList{"a", "b"});
    CHECK(sm.cables.find(cable) != sm.cables.end());
  });
}

// More digits than its field shows: leaving the field changes nothing.
TEST_CASE("Dataset settings: a rate of many digits is kept", "[dataset][settings]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    EmbeddedRig rig{ctx, false};
    Recipe r;
    r.format = "csv";
    r.timeColumn = -1;
    r.rate = 29.9700299;
    rig.submit(new SetRecipe{*rig.data, r});
    waitLoaded(*rig.data);
    SettingsTabs tabs{*rig.data, rig.doc->context(), nullptr};
    auto* rate = tabs.findChild<QDoubleSpinBox*>("rate");
    REQUIRE(rate);
    const int before = rig.doc->commandStack().currentIndex();
    Q_EMIT rate->editingFinished();
    CHECK(rig.doc->commandStack().currentIndex() == before);
    CHECK(rig.data->recipe().rate == 29.9700299);
    rate->setValue(12.);
    Q_EMIT rate->editingFinished();
    CHECK(rig.data->recipe().rate == 12.);
  });
}

// A CSV file of 3000 columns over 400 short rows, 4.8 MB once read, its
// times going back: it cannot be played from the file. Past a budget of
// 1 MiB, "Load the whole file anyway" reads it, the checks of the reader
// included.
TEST_CASE("Dataset settings: a CSV file too large to stream loads whole when asked", "[dataset][settings][csv]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/wide.csv";
    {
      QByteArray csv = "time";
      for(int c = 1; c < 3000; c++)
        csv += ",c" + QByteArray::number(c);
      csv += "\n";
      for(int r = 0; r < 400; r++)
        csv += QByteArray::number(r % 2 ? 399 - r : r) + ",1\n";
      write_file(file, csv);
    }
    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    SettingsTabs inspector{data, doc->context(), nullptr};
    auto* loadWhole = inspector.findChild<QPushButton*>("loadWhole");
    REQUIRE(loadWhole);
    chooseFile(inspector, file);
    REQUIRE(waitFor([&] { return data.status() != ProcessModel::Status::Loading; }));
    CHECK(data.status() == ProcessModel::Status::Error);
    CHECK(data.wholeFileSize() > 1'000'000);

    loadWhole->click();
    REQUIRE(waitFor([&] { return data.status() != ProcessModel::Status::Loading; }));
    INFO(data.loadError().toStdString());
    REQUIRE(data.status() == ProcessModel::Status::Ready);
    REQUIRE(data.table());
    CHECK(data.table()->rows == 400);
    CHECK(data.table()->columns.size() == 2999u);
    settings.setMemoryBudget(budget);
  });
}

// JSON lines whose key "pressure [Pa]" first appears at row 100: named and
// with its unit as the keys of the rows probed are, its cells kept, also
// once embedded and reloaded.
TEST_CASE("Dataset settings: a JSON lines key with a unit first seen late keeps its cells", "[dataset][settings][json]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/late-unit.jsonl";
    std::string text;
    for(int r = 0; r < 150; r++)
    {
      text += "{\"t\":" + std::to_string(r) + ",\"a\":" + std::to_string(r);
      if(r >= 100)
        text += ",\"pressure [Pa]\":" + std::to_string(2 * r);
      text += "}\n";
    }
    write_file(file, QByteArray::fromStdString(text));
    auto doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{data, r});
    disp.submit(new SetSource{data, file});
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "pressure"});
    REQUIRE(data.table());
    REQUIRE(data.table()->columns.size() == 2);
    CHECK(data.table()->columns[1].unit == "Pa");
    CHECK(data.table()->value(1, 120) == ossia::value{240});

    disp.submit(new SetStorage{data, StorageMode::Embedded});
    REQUIRE(QFile::remove(file));
    auto* reloaded = reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    ProcessModel* back{};
    for(auto& p : base_interval(*reloaded).processes)
      if(auto dp = dynamic_cast<ProcessModel*>(&p))
        back = dp;
    REQUIRE(back);
    REQUIRE(back->table());
    REQUIRE(back->table()->columns.size() == 2);
    CHECK(back->table()->columns[1].unit == "Pa");
    CHECK(back->table()->value(1, 120) == ossia::value{240});
  });
}

// A JSON array of 2000 objects, 170 KB, whose key "pressure [Pa]" first
// appears in object 1500, past the beginning a probe reads: its column is
// there from the start, named and with its unit, its cells kept, also once
// embedded and reloaded.
TEST_CASE("Dataset settings: a key of a JSON array first seen late keeps its cells", "[dataset][settings][json]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/late-array.json";
    std::string text = "[";
    for(int r = 0; r < 2000; r++)
    {
      text += (r ? ",\n" : "\n") + std::string("{\"t\":") + std::to_string(r) + ",\"a\":"
              + std::to_string(r) + ",\"pad\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"";
      if(r >= 1500)
        text += ",\"pressure [Pa]\":" + std::to_string(2 * r);
      text += "}";
    }
    text += "\n]\n";
    // Past the 64 KiB a probe reads: the first 1500 objects are more
    REQUIRE(text.find("pressure") > 64 * 1024);
    write_file(file, QByteArray::fromStdString(text));
    auto doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{data, r});
    disp.submit(new SetSource{data, file});
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "pad", "pressure"});
    REQUIRE(data.table());
    REQUIRE(data.table()->columns.size() == 3);
    CHECK(data.table()->columns[2].unit == "Pa");
    CHECK(data.table()->value(2, 1600) == ossia::value{3200});

    disp.submit(new SetStorage{data, StorageMode::Embedded});
    REQUIRE(QFile::remove(file));
    auto* reloaded = reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    ProcessModel* back{};
    for(auto& p : base_interval(*reloaded).processes)
      if(auto dp = dynamic_cast<ProcessModel*>(&p))
        back = dp;
    REQUIRE(back);
    REQUIRE(back->table());
    REQUIRE(back->table()->columns.size() == 3);
    CHECK(back->table()->columns[2].unit == "Pa");
    CHECK(back->table()->value(2, 1600) == ossia::value{3200});
  });
}

// A JSON array of 20000 rows [t, 0], the last one [t, 0, 42]: past the 64 KiB
// a probe reads, its third column is there from the start, its cell kept,
// also once embedded and reloaded.
TEST_CASE("Dataset settings: a column of a JSON array of arrays first seen late keeps its cells", "[dataset][settings][json]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/late-width.json";
    constexpr int n = 20000;
    std::string text = "[";
    for(int r = 0; r < n; r++)
      text += (r ? ",\n[" : "\n[") + std::to_string(r) + (r + 1 < n ? ",0]" : ",0,42]");
    text += "\n]\n";
    REQUIRE(text.size() > 64 * 1024);
    write_file(file, QByteArray::fromStdString(text));
    auto doc = new_document(ctx);
    REQUIRE(doc);
    auto& data = addDataset(*doc);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{data, r});
    disp.submit(new SetSource{data, file});
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"col1", "col2"});
    REQUIRE(data.table());
    REQUIRE(data.table()->columns.size() == 2);
    CHECK(data.table()->value(1, n - 1) == ossia::value{42});

    disp.submit(new SetStorage{data, StorageMode::Embedded});
    REQUIRE(QFile::remove(file));
    auto* reloaded = reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    ProcessModel* back{};
    for(auto& p : base_interval(*reloaded).processes)
      if(auto dp = dynamic_cast<ProcessModel*>(&p))
        back = dp;
    REQUIRE(back);
    REQUIRE(back->table());
    REQUIRE(back->table()->columns.size() == 2);
    CHECK(back->table()->value(1, n - 1) == ossia::value{42});
  });
}
