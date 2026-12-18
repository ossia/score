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
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QLabel>
#include <QFormLayout>
#include <QMenu>
#include <QStandardItemModel>
#include <QToolButton>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Inspector.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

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

// Another file without the column of a cable: the cable goes with its outlet.
// Undone, the first file is read again and its cables come back, on the
// outlets they left; redone and undone again, the same.
TEST_CASE(
    "Dataset inspector: a file changed then undone gives its cables back",
    "[dataset][inspector][cable]")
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

    InspectorWidget inspector{data, dc, nullptr};
    const int before = stack.currentIndex();
    inspector.setFile(second);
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
    inspector.setFile(second);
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

// A column of the same name as an outlet the process adds: when that outlet
// comes, the column's outlet is renamed, and its cable stays with it.
TEST_CASE(
    "Dataset inspector: a column named Row keeps its cable when the Row outlet comes",
    "[dataset][inspector][cable]")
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

    InspectorWidget inspector{data, dc, nullptr};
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
    "Dataset inspector: the Time and Index outlets keep their cables",
    "[dataset][inspector][cable]")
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

    InspectorWidget inspector{data, dc, nullptr};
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

    // The file read again with a new column: the outlets after it keep theirs
    write_file(file, "time,z,a,b\n0,9,1,2\n1,9,2,3\n2,9,3,4\n");
    data.reload();
    waitLoaded(data);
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
    "Dataset inspector: columns grouped as one vector outlet", "[dataset][inspector][groups]")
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

    InspectorWidget inspector{data, dc, nullptr};
    auto* columns = inspector.findChild<QListWidget*>("columns");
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
    CHECK(columns->item(0)->text().contains(QStringLiteral("→ position")));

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

TEST_CASE(
    "Dataset inspector: a file too large to play from the file is loaded whole only when asked",
    "[dataset][inspector]")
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
    InspectorWidget inspector{data, doc->context(), nullptr};
    auto* tooLarge = inspector.findChild<QWidget*>("tooLarge");
    auto* loadWhole = inspector.findChild<QPushButton*>("loadWhole");
    REQUIRE(tooLarge);
    REQUIRE(loadWhole);
    CHECK_FALSE(tooLarge->isVisibleTo(&inspector));

    inspector.setFile(file);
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

TEST_CASE("Dataset inspector: the records of the file not read as they are", "[dataset][inspector]")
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
    InspectorWidget inspector{data, doc->context(), nullptr};
    auto* label = inspector.findChild<QLabel*>("malformed");
    REQUIRE(label);
    CHECK_FALSE(label->isVisibleTo(&inspector));
    loadFile(*doc, data, bad);
    CHECK(label->isVisibleTo(&inspector));
    CHECK(label->text().contains("2 record(s) with more fields than the columns, the first at record 70"));
    // Read: the rows are there
    CHECK(data.table()->rows == 70);
    loadFile(*doc, data, good);
    CHECK_FALSE(label->isVisibleTo(&inspector));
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
      // Times in a unit: no rate to ask, not even greyed
      CHECK(rate->isHidden());
      oneStep(
          [&] {
        auto* unit = combo("timeUnit");
        unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
      },
          [&] { return data.recipe().timeUnit == TimeUnit::SampleIndex; });
      CHECK_FALSE(rate->isHidden());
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
      CHECK(rate->isHidden());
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
    CHECK(storageState->text() == "Linked to the file");
    oneStep([&] { embed->click(); }, [&] { return data.storage() == StorageMode::Embedded; });
    CHECK(stack.undoable().top()->description() == "Embed data");
    CHECK_FALSE(embed->isVisibleTo(&inspector));
    CHECK(storageState->text() == "Embedded in the document");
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
    InspectorWidget loneInspector{lone, dc, nullptr};
    auto* loneEmbed = loneInspector.findChild<QPushButton*>("embed");
    REQUIRE(loneEmbed);
    CHECK_FALSE(loneEmbed->isVisibleTo(&loneInspector));

    // A new process, nothing read yet: nothing to embed
    auto& empty = addDataset(*doc);
    InspectorWidget emptyInspector{empty, dc, nullptr};
    auto* emptyEmbed = emptyInspector.findChild<QPushButton*>("embed");
    REQUIRE(emptyEmbed);
    CHECK_FALSE(emptyEmbed->isEnabled());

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

TEST_CASE("Dataset inspector: sections, the rate where it applies, a real column list", "[dataset][inspector]")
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
      InspectorWidget inspector{data, dc, nullptr};
      auto* rate = inspector.findChild<QDoubleSpinBox*>("rate");
      auto* unit = inspector.findChild<QComboBox*>("timeUnit");
      auto* column = inspector.findChild<QComboBox*>("timeColumn");
      REQUIRE(rate);
      REQUIRE(unit);
      REQUIRE(column);
      const auto shown = [](QWidget* w) { return !w->isHidden(); };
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
      // No time column: the rows at a rate, and no unit
      column->setCurrentIndex(column->findData(-1));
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
        InspectorWidget inspector{data, dc, nullptr};
        inspector.resize(310, 1200);
        inspector.show();
        auto* columns = inspector.findChild<QListWidget*>("columns");
        auto* search = inspector.findChild<QLineEdit*>("columnSearch");
        REQUIRE(columns);
        REQUIRE(search);
        REQUIRE(columns->count() == n);
        const int row = columns->sizeHintForRow(0);
        REQUIRE(row > 0);
        // Not one row tall: every row up to twelve
        CHECK(columns->height() >= std::min(n, InspectorWidget::maxColumnRows) * row);
        CHECK(columns->height() <= InspectorWidget::maxColumnRows * row + 10);
        CHECK(search->isVisible() == (n > InspectorWidget::searchColumns));
        if(n > InspectorWidget::searchColumns)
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

    SECTION("the sections: flat headers that fold their content")
    {
      const QString file = canonical(dir.path()) + "/s.csv";
      write_file(file, "t,x,y\n0,1,2\n1,2,3\n");
      auto& data = addDataset(*doc);
      loadFile(*doc, data, file);
      InspectorWidget inspector{data, dc, nullptr};
      inspector.resize(310, 1400);
      inspector.show();
      QCoreApplication::processEvents();

      const auto section = [&](const QString& title) -> score::CollapsibleSection* {
        for(auto* s : inspector.findChildren<score::CollapsibleSection*>())
          if(s->header()->text() == title)
            return s;
        return nullptr;
      };
      QStringList titles{"Source", "Time", "Playback", "Advanced", "Columns", "Convert"};
      if constexpr(ProcessModel::gpuAvailable())
        titles << "GPU";
      for(const auto& t : titles)
      {
        INFO(t.toStdString());
        auto* s = section(t);
        REQUIRE(s);
        CHECK(s->header()->isVisible());
        // As the other sections of score: a flat header of the palette
        CHECK(s->header()->height() == 24);
        CHECK(s->header()->width() == s->width());
      }
      CHECK(inspector.findChildren<score::CollapsibleSection*>().size() == titles.size());

      // Advanced is in Playback, folded at first; the GPU outputs in GPU
      auto* advanced = section("Advanced");
      CHECK(section("Playback")->content()->isAncestorOf(advanced));
      CHECK_FALSE(advanced->isExpanded());
      auto* rowOutput = inspector.findChild<QComboBox*>("rowOutput");
      REQUIRE(rowOutput);
      CHECK(advanced->content()->isAncestorOf(rowOutput));
      CHECK_FALSE(rowOutput->isVisible());
      advanced->header()->click();
      CHECK(advanced->isExpanded());
      CHECK(rowOutput->isVisible());
      advanced->header()->click();
      CHECK_FALSE(rowOutput->isVisible());
      if constexpr(ProcessModel::gpuAvailable())
      {
        auto* add = inspector.findChild<QPushButton*>("gpuAddBuffer");
        REQUIRE(add);
        CHECK(section("GPU")->content()->isAncestorOf(add));
        CHECK(add->isVisible());
      }

      // Folding a section hides its rows, not its header nor the next section
      auto* columnsSection = section("Columns");
      auto* columns = inspector.findChild<QListWidget*>("columns");
      auto* group = inspector.findChild<QPushButton*>("group");
      REQUIRE(columns);
      REQUIRE(group);
      CHECK(columns->isVisible());
      const int before = inspector.sizeHint().height();
      columnsSection->header()->click();
      QCoreApplication::processEvents();
      CHECK_FALSE(columnsSection->isExpanded());
      CHECK_FALSE(columns->isVisible());
      CHECK_FALSE(group->isVisible());
      CHECK(columnsSection->header()->isVisible());
      CHECK(section("Source")->content()->isVisible());
      CHECK(inspector.sizeHint().height() < before);
      columnsSection->setExpanded(true);
      CHECK(columns->isVisible());
      inspector.close();
    }

    SECTION("the file chip, the actions and Advanced")
    {
      const QString file = canonical(dir.path()) + "/sensors.csv";
      write_file(file, "t,x\n0,1\n1,2\n");
      auto& data = addDataset(*doc);
      loadFile(*doc, data, file);
      InspectorWidget inspector{data, dc, nullptr};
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

      // The editor opens from the process's own button above the sections;
      // the conversion is in a section of its own
      CHECK_FALSE(inspector.findChild<QPushButton*>("editor"));
      auto* convert = inspector.findChild<QPushButton*>("convert");
      REQUIRE(convert);
      CHECK(convert->text() == QStringLiteral("To automations…"));
      auto* convertSection = inspector.findChild<score::CollapsibleSection*>("convertSection");
      REQUIRE(convertSection);
      CHECK(convertSection->content()->isAncestorOf(convert));
      inspector.resize(310, 1000);
      inspector.show();

      // Row outlet and events per tick are folded away
      auto* rowOutput = inspector.findChild<QComboBox*>("rowOutput");
      REQUIRE(rowOutput);
      CHECK_FALSE(rowOutput->isVisible());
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
    "Dataset inspector: a file slow to probe does not hold the inspector",
    "[dataset][inspector]")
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
      auto inspector = std::make_unique<InspectorWidget>(data, doc->context(), nullptr);
      CHECK(t.elapsed() < 500);
      CHECK(inspector->busy());
    }

    // An inspector kept: the changes of the process that do not change how
    // the file is read do not probe it again
    auto inspector = std::make_unique<InspectorWidget>(data, doc->context(), nullptr);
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
TEST_CASE("Dataset inspector: the only column read cannot become the time", "[dataset][inspector]")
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

      InspectorWidget inspector{data, doc->context(), nullptr};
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
        CHECK(stack.currentIndex() == before + 1);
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
    "Dataset inspector: one column of labels, buttons that look like buttons",
    "[dataset][inspector]")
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

    InspectorWidget inspector{data, dc, nullptr};
    inspector.resize(310, 1400);
    inspector.show();
    auto* advanced = inspector.findChild<score::CollapsibleSection*>("advanced");
    REQUIRE(advanced);
    advanced->setExpanded(true);
    REQUIRE(waitFor([&] { return advanced->content()->isVisible(); }));
    QCoreApplication::processEvents();

    // Every field shown starts at one x, in a section or in Advanced
    std::vector<std::pair<QString, int>> fields;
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
        const QPoint at = form->parentWidget()->mapTo(&inspector, field->geometry().topLeft());
        fields.emplace_back(static_cast<QLabel*>(label->widget())->text(), at.x());
      }
    }
    REQUIRE(fields.size() >= 8);
    for(const auto& [label, x] : fields)
    {
      INFO(label.toStdString());
      CHECK(std::abs(x - fields.front().second) <= 1);
    }

    // Even gaps: Advanced is as far from the row above it as a section is
    // from the one before
    {
      auto* storage = inspector.findChild<QWidget*>("storage");
      auto* missingBox = inspector.findChild<QComboBox*>("missing");
      score::CollapsibleSection* time{};
      for(auto* sec : inspector.findChildren<score::CollapsibleSection*>())
        if(sec->header()->text() == "Time")
          time = sec;
      REQUIRE(storage);
      REQUIRE(missingBox);
      REQUIRE(time);
      const auto bottom = [&](QWidget* w) { return w->mapTo(&inspector, QPoint{0, w->height()}).y(); };
      const auto top = [&](QWidget* w) { return w->mapTo(&inspector, QPoint{}).y(); };
      const int sectionGap = top(time->header()) - bottom(storage);
      const int advancedGap = top(advanced->header()) - bottom(missingBox);
      CHECK(std::abs(sectionGap - advancedGap) <= 2);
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
    auto* columns = inspector.findChild<QListWidget*>("columns");
    auto* all = inspector.findChild<QPushButton*>("allColumns");
    auto* none = inspector.findChild<QPushButton*>("noColumns");
    REQUIRE(columns);
    REQUIRE(all);
    REQUIRE(none);
    REQUIRE(columns->count() == 3);
    CHECK(columns->item(0)->text() == "x (distance.m, int)");
    CHECK(columns->item(2)->text() == "state (text)");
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
