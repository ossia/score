// A document whose Dataset changed files, made again after a crash from its
// backup: the steps replayed before any file is read give the ports and the
// cables they made.

#include "PortsSnapshot.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentBackupManager.hpp>
#include <core/document/DocumentBackups.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <algorithm>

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

void waitLoaded(ProcessModel& proc)
{
  REQUIRE(waitFor([&] { return proc.status() != ProcessModel::Status::Loading; }));
  REQUIRE(proc.status() == ProcessModel::Status::Ready);
}

ProcessModel& addDataset(score::Document& doc)
{
  auto* proc = dynamic_cast<ProcessModel*>(
      add_process(doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
  REQUIRE(proc);
  return *proc;
}

Process::Outlet* outletNamed(const ProcessModel& p, const QString& name)
{
  for(auto* o : p.outlets())
    if(o->name() == name)
      return o;
  return nullptr;
}

void cable(score::Document& doc, Process::Port& from, Process::Port& to)
{
  auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, from, to});
}

std::string state(score::Document& doc, ProcessModel& a, ProcessModel& b)
{
  auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  requireCablesListedAtBothEnds(sm, {&a, &b}, doc.context());
  return portsAndCables(sm, {&a, &b}, doc.context());
}
}

TEST_CASE(
    "Dataset: file changes replayed after a crash give their outlets and cables",
    "[dataset][restore][cable][columns]")
{
  // The list of documents to restore is in the temporary folder: this one's,
  // not that of tests running beside it
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  qputenv("TMPDIR", QFile::encodeName(tmp.path()));

  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = canonical(dir.path()) + "/first.csv";
    const QString second = canonical(dir.path()) + "/second.csv";
    write_file(first, "time,a,b,c\n0,1,2,3\n1,2,3,4\n2,3,4,5\n");
    // Long enough that its read lasts past the replay
    QByteArray csv = "time,a,c,d\n";
    for(int i = 0; i < 300000; i++)
      csv += QByteArray::number(i) + ",1,2," + QByteArray::number(i % 97) + "\n";
    write_file(second, csv);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& other = addDataset(*doc);
    auto& data = addDataset(*doc);
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    for(auto [p, f] : {std::pair{&other, second}, std::pair{&data, first}})
    {
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{*p, r});
      disp.submit(new SetSource{*p, f});
      waitLoaded(*p);
    }
    cable(*doc, *outletNamed(other, "d"), data.position());
    cable(*doc, *outletNamed(data, "b"), other.position());
    cable(*doc, *outletNamed(data, "c"), other.speed());

    // The second file, a cable from its d; then the first again, undone:
    // its step is on the redo stack
    changeFile(data, doc->context(), second, data.recipe(), false);
    waitLoaded(data);
    REQUIRE(outletNamed(data, "d"));
    cable(*doc, *outletNamed(data, "d"), other.loop());
    changeFile(data, doc->context(), first, data.recipe(), false);
    waitLoaded(data);
    doc->commandStack().undo();
    waitLoaded(data);
    const auto expected = state(*doc, data, other);

    // What a restart after a crash does with the backup of this document
    const auto open = ctx.docManager.documents();
    const QString commands = doc->backupManager()->commandFileName();
    bool found = false;
    for(const auto& backup : score::DocumentBackups::restorableDocuments())
      if(backup.commandsPath == commands)
      {
        found = true;
        ctx.docManager.restoreDocument(
            ctx, backup, *ctx.interfaces<score::DocumentDelegateList>().begin());
      }
    REQUIRE(found);
    QCoreApplication::processEvents();
    std::vector<score::Document*> made;
    for(auto* d : ctx.docManager.documents())
      if(std::ranges::find(open, d) == open.end())
        made.push_back(d);
    REQUIRE(made.size() == 1);
    auto* restored = made.front();
    ProcessModel* rdata{};
    ProcessModel* rother{};
    for(auto* p : restored->findChildren<ProcessModel*>())
      (p->id() == data.id() ? rdata : rother) = p;
    REQUIRE(rdata);
    REQUIRE(rother);

    // Replayed, the second file is being read: its outlets and cables are there
    CHECK(rdata->status() == ProcessModel::Status::Loading);
    CHECK(state(*restored, *rdata, *rother) == expected);
    waitLoaded(*rdata);
    CHECK(state(*restored, *rdata, *rother) == expected);

    // Its redo stack: the first file again, as here
    restored->commandStack().redo();
    doc->commandStack().redo();
    CHECK(state(*restored, *rdata, *rother) == state(*doc, data, other));
    waitLoaded(*rdata);
    waitLoaded(data);
    CHECK(state(*restored, *rdata, *rother) == state(*doc, data, other));
  });
}
