#include <Process/MissingFiles.hpp>
#include <Process/ProjectConsolidation.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

using namespace score::test;
using namespace Dataset;

namespace
{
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

//! A Dataset reading `path`, set as the inspector will set it, loaded.
ProcessModel& addDataset(score::Document& doc, const QString& path)
{
  auto* proc = dynamic_cast<ProcessModel*>(
      add_process(doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
  REQUIRE(proc);
  Recipe r;
  r.format = "csv";
  r.timeColumn = 0;
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit(new SetRecipe{*proc, r});
  disp.submit(new SetSource{*proc, path});
  REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
  return *proc;
}

int64_t loadedRows(ProcessModel& proc)
{
  // A reload in flight leaves the previous table: wait for the new one
  REQUIRE(waitFor([&] { return proc.status() != ProcessModel::Status::Loading; }));
  REQUIRE(proc.status() == ProcessModel::Status::Ready);
  REQUIRE(proc.table());
  return proc.table()->rows;
}
}

TEST_CASE("Dataset files: a missing file is found and relinked", "[dataset][files]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir projectDir, oldDir, newDir;
    REQUIRE(projectDir.isValid());
    REQUIRE(oldDir.isValid());
    REQUIRE(newDir.isValid());
    const QString project = canonical(projectDir.path());
    const QString oldData = canonical(oldDir.path());
    const QString newData = canonical(newDir.path());

    write_file(oldData + "/sensors.csv", "time,x\n0,1\n0.5,2\n1,3\n");
    auto* doc = project_document(ctx, project);
    auto& proc = addDataset(*doc, oldData + "/sensors.csv");
    CHECK(loadedRows(proc) == 3);

    {
      const auto report = Process::scanMissingFiles(doc->context());
      const auto* e = entry_for(report, "sensors.csv");
      REQUIRE(e);
      CHECK(e->action == Process::FileAction::Unchanged);
      CHECK(e->kind == score::FileKind::Data);
      CHECK(e->storedPath == oldData + "/sensors.csv");
    }

    // The file moves and grows a row
    REQUIRE(QFile::remove(oldData + "/sensors.csv"));
    write_file(newData + "/sensors.csv", "time,x\n0,1\n0.5,2\n1,3\n1.5,4\n");

    const auto missing = Process::scanMissingFiles(doc->context());
    REQUIRE(missing.count(Process::FileAction::Missing) == 1);
    const auto* gone = entry_for(missing, "sensors.csv");
    REQUIRE(gone);
    CHECK(gone->action == Process::FileAction::Missing);
    CHECK_FALSE(gone->owner.isEmpty());

    QHash<QString, QString> chosen;
    chosen.insert(gone->storedPath, newData + "/sensors.csv");
    const auto report = Process::relinkFiles(doc->context(), chosen);
    CHECK(report.count(Process::FileAction::Relinked) == 1);
    CHECK(proc.source() == newData + "/sensors.csv");
    // Read again, from where it went
    CHECK(loadedRows(proc) == 4);
    CHECK(
        Process::scanMissingFiles(doc->context()).count(Process::FileAction::Missing)
        == 0);

    // One undo step, which points at the old place again
    doc->commandStack().undo();
    CHECK(proc.source() == oldData + "/sensors.csv");
    REQUIRE(waitFor([&] { return proc.status() == ProcessModel::Status::Error; }));
  });
}

TEST_CASE("Dataset files: consolidation collects a referenced file", "[dataset][files]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir projectDir, dataDir;
    REQUIRE(projectDir.isValid());
    REQUIRE(dataDir.isValid());
    const QString project = canonical(projectDir.path());
    const QString data = canonical(dataDir.path());

    write_file(data + "/run.csv", "time,x\n0,1\n0.25,2\n");
    write_file(data + "/kept.csv", "time,x\n0,5\n");
    auto* doc = project_document(ctx, project);
    auto& proc = addDataset(*doc, data + "/run.csv");
    auto& embedded = addDataset(*doc, data + "/kept.csv");
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetStorage{embedded, StorageMode::Embedded});

    const auto report = Process::consolidateProjectFiles(doc->context(), {});
    CHECK(report.count(Process::FileAction::Failed) == 0);
    const auto* e = entry_for(report, "run.csv");
    REQUIRE(e);
    CHECK(e->destinationPath == project + "/Data/run.csv");
    // The table is in the document: its file is not needed
    CHECK(!entry_for(report, "kept.csv"));
    CHECK(!QFileInfo::exists(project + "/Data/kept.csv"));

    CHECK(QFileInfo::exists(project + "/Data/run.csv"));
    CHECK(proc.source() == "<PROJECT>:Data/run.csv");
    CHECK(embedded.source() == data + "/kept.csv");

    // Read from the copy, even once the original is gone
    REQUIRE(QFile::remove(data + "/run.csv"));
    proc.reload();
    CHECK(loadedRows(proc) == 2);
  });
}

// Embedded with no table in the document yet: the drop of a file to embed
// saved before its read ends. The file is still what the document needs, so
// the missing-file scan and the consolidation see it.
TEST_CASE(
    "Dataset files: an embedded table not read yet keeps its file", "[dataset][files]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir projectDir, dataDir;
    REQUIRE(projectDir.isValid());
    REQUIRE(dataDir.isValid());
    const QString project = canonical(projectDir.path());
    const QString data = canonical(dataDir.path());
    write_file(data + "/run.csv", "time,x\n0,1\n0.25,2\n");

    auto* doc = project_document(ctx, project);
    auto* proc = dynamic_cast<ProcessModel*>(
        add_process(*doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    // As the drop does: the read starts, then Embedded, in the same step
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{*proc, r});
    disp.submit(new SetSource{*proc, data + "/run.csv"});
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    REQUIRE(proc->storage() == StorageMode::Embedded);
    REQUIRE(!proc->table());
    // Saved now, in either format
    const QByteArray json = score::test::save_as_json(*doc);
    const QByteArray bytes = doc->saveAsByteArray();
    REQUIRE(!proc->table());

    {
      const auto scan = Process::scanMissingFiles(doc->context());
      const auto* e = entry_for(scan, "run.csv");
      REQUIRE(e);
      CHECK(e->action == Process::FileAction::Unchanged);
    }

    const auto report = Process::consolidateProjectFiles(doc->context(), {});
    const auto* e = entry_for(report, "run.csv");
    REQUIRE(e);
    CHECK(e->destinationPath == project + "/Data/run.csv");
    CHECK(proc->source() == "<PROJECT>:Data/run.csv");

    // Once read, the table is in the document: the file is not needed
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    REQUIRE(proc->table());
    CHECK(!entry_for(Process::scanMissingFiles(doc->context()), "run.csv"));

    // Those documents read the table from the file, which they list
    auto& delegate = *ctx.interfaces<score::DocumentDelegateList>().begin();
    for(auto* reloaded :
        {ctx.docManager.loadDocument(ctx, "json", json, JSONObject::type(), delegate),
         ctx.docManager.loadDocument(ctx, "bytes", bytes, DataStream::type(), delegate)})
    {
      REQUIRE(reloaded);
      ProcessModel* back{};
      for(auto& p : score::test::base_interval(*reloaded).processes)
        if(auto dp = dynamic_cast<ProcessModel*>(&p))
          back = dp;
      REQUIRE(back);
      CHECK(back->storage() == StorageMode::Embedded);
      CHECK(back->source() == data + "/run.csv");
      if(!back->table())
        CHECK(entry_for(Process::scanMissingFiles(reloaded->context()), "run.csv"));
      REQUIRE(waitFor([&] { return back->status() == ProcessModel::Status::Ready; }));
      REQUIRE(back->table());
      CHECK(back->table()->rows == 2);
    }
  });
}

// Embedded, but larger than the memory budget: played from its file, which
// the document does not hold. Its file stays one the document needs.
TEST_CASE(
    "Dataset files: an embedded table streamed from its file keeps its file",
    "[dataset][files][stream]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir projectDir, dataDir;
    REQUIRE(projectDir.isValid());
    REQUIRE(dataDir.isValid());
    const QString project = canonical(projectDir.path());
    const QString data = canonical(dataDir.path());
    {
      // About 2 MB
      QByteArray csv = "time,x\n";
      for(int i = 0; i < 160'000; i++)
        csv += QByteArray::number(i) + "," + QByteArray::number(i % 97) + "\n";
      write_file(data + "/big.csv", csv);
    }
    auto& settings = ctx.settings<Dataset::Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = project_document(ctx, project);
    auto* proc = dynamic_cast<ProcessModel*>(
        add_process(*doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{*proc, r});
    disp.submit(new SetSource{*proc, data + "/big.csv"});
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    settings.setMemoryBudget(budget);
    REQUIRE(proc->stream());
    REQUIRE(proc->storage() == StorageMode::Embedded);

    const auto scan = Process::scanMissingFiles(doc->context());
    const auto* e = entry_for(scan, "big.csv");
    REQUIRE(e);
    CHECK(e->action == Process::FileAction::Unchanged);
    const auto report = Process::consolidateProjectFiles(doc->context(), {});
    REQUIRE(entry_for(report, "big.csv"));
    CHECK(QFileInfo::exists(project + "/Data/big.csv"));
    CHECK(proc->source() == "<PROJECT>:Data/big.csv");
  });
}
