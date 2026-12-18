// The Dataset inspector driven as a user does: each edit is one undo step,
// and a cable from a column's outlet stays on that column whatever the
// columns around it do, through undo and redo and through a file that is
// read again with another column in it.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QListWidget>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Inspector.hpp>
#include <Dataset/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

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

bool itemEnabled(QComboBox& c, int i)
{
  auto* m = qobject_cast<QStandardItemModel*>(c.model());
  return m && m->item(i) && m->item(i)->isEnabled();
}
}

TEST_CASE("Dataset inspector: a cable stays on its column", "[dataset][inspector][cable]")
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

    InspectorWidget inspector{data, dc, nullptr};
    auto* columns = inspector.findChild<QListWidget*>("columns");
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

    // The file gains a column before b: b keeps its cable, on its new outlet
    write_file(file, "time,z,a,b,c\n0,9,1,2,3\n1,9,2,3,4\n2,9,3,4,5\n");
    data.reload();
    waitLoaded(data);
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
    CHECK(stack.currentIndex() == beforeRecipe + 1);
    CHECK(data.recipe().timeColumn == -1);
    waitLoaded(data);
    REQUIRE(data.table()->columns.size() == 5);
    CHECK(outletNames(data) == QStringList{"b", "c"});
    CHECK(ends(sm, cable, dc).first == outletNamed(data, "b"));
    requireConsistentCables(sm, {&data, &other}, dc);
  });
}

TEST_CASE(
    "Dataset inspector: a column selection is by name, through undo and reloads",
    "[dataset][inspector][columns]")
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

    // The file read again: b moves from 1 to 2, a new column takes 1
    write_file(file, "time,c,z,b,a\n0,3,9,2,1\n1,4,9,3,2\n2,5,9,4,3\n");
    data.reload();
    waitLoaded(data);
    CHECK(data.selectedColumns() == std::vector<int>{2, 0});
    CHECK(outletNames(data) == QStringList{"b", "c"});

    // The selections made before the reload are of b and c, not of 1 and 2
    stack.undo();
    CHECK(selectedNames() == QStringList{"b"});
    CHECK(outletNames(data) == QStringList{"b"});
    stack.undo();
    CHECK(data.selectedColumns().empty());
    CHECK(outletNames(data) == QStringList{"c", "z", "b", "a"});
    stack.redo();
    CHECK(selectedNames() == QStringList{"b"});
    CHECK(outletNames(data) == QStringList{"b"});
    stack.redo();
    CHECK(selectedNames() == QStringList{"b", "c"});

    // Saved, then the file changes again before the document is opened
    stack.undo();
    CHECK(selectedNames() == QStringList{"b"});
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
      CHECK(copy->selectedColumns() == std::vector<int>{0});
      CHECK(outletNames(*copy) == QStringList{"b"});
    }
  });
}

TEST_CASE(
    "Dataset inspector: another file keeps the settings only when its columns are the same",
    "[dataset][inspector]")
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

    InspectorWidget inspector{data, dc, nullptr};
    auto* time = inspector.findChild<QComboBox*>("timeColumn");
    REQUIRE(time);
    // The columns of the file are known once its probe is back
    REQUIRE(waitFor([&] { return time->findText("y") >= 0; }));

    // The same columns: the settings stay
    inspector.setFile(same);
    CHECK(data.source() == same);
    CHECK(data.recipe() == r);
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"y"});
    CHECK(data.table()->time.back() == 300'000'000);

    // Other columns: as Browse… suggests for that file
    REQUIRE(waitFor([&] { return time->findText("y") >= 0; }));
    inspector.setFile(other);
    QString error;
    const auto probe = ctx.interfaces<ReaderList>().forPath(other)->probe(other, error);
    REQUIRE(probe);
    CHECK(data.recipe() == probe->suggested);
    waitLoaded(data);
    CHECK(outletNames(data) == QStringList{"a", "b", "c"});
  });
}

TEST_CASE("Dataset inspector: one undo step per edit", "[dataset][inspector]")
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

    InspectorWidget inspector{data, dc, nullptr};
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

    oneStep(
        [&] { combo("timing")->setCurrentIndex(int(Timing::Internal)); },
        [&] { return data.timing() == Timing::Internal; });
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
      CHECK_FALSE(rate->isEnabled());
      oneStep(
          [&] {
        auto* unit = combo("timeUnit");
        unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
      },
          [&] { return data.recipe().timeUnit == TimeUnit::SampleIndex; });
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
      CHECK_FALSE(rate->isEnabled());
      waitLoaded(data);
    }

    // Storage: a referenced file can be embedded and referenced again
    auto* storage = combo("storage");
    CHECK(itemEnabled(*storage, 0));
    CHECK(itemEnabled(*storage, 1));
    oneStep(
        [&] { storage->setCurrentIndex(1); },
        [&] { return data.storage() == StorageMode::Embedded; });
    // Embedded: the recipe reads nothing
    CHECK_FALSE(combo("timeUnit")->isEnabled());

    // Without a file there is nothing to reference
    auto& lone = addDataset(*doc);
    lone.setStorage(StorageMode::Embedded);
    lone.setTable(data.table());
    InspectorWidget loneInspector{lone, dc, nullptr};
    auto* loneStorage = loneInspector.findChild<QComboBox*>("storage");
    REQUIRE(loneStorage);
    CHECK(loneStorage->currentIndex() == 1);
    CHECK_FALSE(itemEnabled(*loneStorage, 0));

    // A new process, nothing read yet: nothing to embed
    auto& empty = addDataset(*doc);
    InspectorWidget emptyInspector{empty, dc, nullptr};
    auto* emptyStorage = emptyInspector.findChild<QComboBox*>("storage");
    REQUIRE(emptyStorage);
    CHECK_FALSE(itemEnabled(*emptyStorage, 1));

    // Another file: its recipe and source as one step
    const QString json = canonical(dir.path()) + "/other.json";
    write_file(json, R"([{"time":0,"v":1},{"time":0.5,"v":2}])");
    const int before = stack.currentIndex();
    inspector.setFile(json);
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
