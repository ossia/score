// A document restored after a crash is the one that was open: under the name
// it was saved under, not the one it had when the crash backup started.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score/command/CommandData.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/application/OpenDocumentsFile.hpp>
#include <core/document/DocumentBackups.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <ossia/detail/algorithms.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

TEST_CASE(
    "a document restored after a crash keeps the name it was saved under",
    "[integration][document][restore][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(doc->metadata().fileName().startsWith("Untitled"));

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("foo.score");
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));

    // What a restart after a crash does with the backups of the open documents.
    const auto before = ctx.docManager.documents();
    ctx.docManager.restoreDocuments(ctx);
    QApplication::processEvents();

    // Every open document is restored: the one saved is found by its file.
    score::Document* restored{};
    for(auto* d : ctx.docManager.documents())
      if(std::find(before.begin(), before.end(), d) == before.end()
         && d->metadata().fileName() == path)
        restored = d;
    REQUIRE(restored);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*restored);
    CHECK(model.baseInterval().metadata().getName() == "foo");
  });
}

TEST_CASE(
    "a document restored after a crash keeps the name its root interval was given",
    "[integration][document][restore][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("bar.score");
    {
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      model.baseInterval().metadata().setName("My Show");
      REQUIRE(ctx.docManager.saveDocument(*doc));
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }

    // Opened from its file, under the name it was saved with.
    auto opened = ctx.docManager.loadFile(ctx, path);
    REQUIRE(opened);
    QApplication::processEvents();
    CHECK(
        score::IDocument::get<Scenario::ScenarioDocumentModel>(*opened)
            .baseInterval()
            .metadata()
            .getName()
        == "My Show");

    const auto before = ctx.docManager.documents();
    ctx.docManager.restoreDocuments(ctx);
    QApplication::processEvents();

    score::Document* restored{};
    for(auto* d : ctx.docManager.documents())
      if(std::find(before.begin(), before.end(), d) == before.end()
         && d->metadata().fileName() == path)
        restored = d;
    REQUIRE(restored);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*restored);
    CHECK(model.baseInterval().metadata().getName() == "My Show");
  });
}

namespace
{
QtMessageHandler previousHandler{};
QString restoreWarnings;
void collectRestoreWarning(
    QtMsgType type, const QMessageLogContext& ctx, const QString& message)
{
  if(message.contains(QStringLiteral("could not be restored")))
    restoreWarnings += message;
  if(previousHandler)
    previousHandler(type, ctx, message);
}

//! A whole backup, with its checksum, whose model misses a part from `where` on
QByteArray backupOfAnotherVersion(const QByteArray& data, double where)
{
  QByteArray model, hash;
  QVector<QPair<QByteArray, QByteArray>> plugins;
  QDataStream reader{data};
  reader >> model >> plugins >> hash;
  REQUIRE(model.size() > 100);
  model.remove(int(model.size() * where), 5);

  QByteArray res;
  QDataStream writer{&res, QIODevice::WriteOnly};
  writer << model << plugins;
  writer << QCryptographicHash::hash(res, QCryptographicHash::Sha512);
  return res;
}
}

TEST_CASE(
    "a backup that cannot be read is kept and does not prevent restoring the others",
    "[integration][document][restore][gui]")
{
  const bool damaged = GENERATE(false, true);
  const auto cut = GENERATE(0.05, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9);
  score::test::run_in_gui_app([damaged, cut](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const QString path = dir.filePath("good.score");
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));

    const auto backups = score::DocumentBackups::restorableDocuments();
    const auto good
        = ossia::find_if(backups, [&](auto& b) { return b.filePath == path; });
    REQUIRE(good != backups.end());
    auto data = good->doc;
    REQUIRE(data.size() > 100);
    if(damaged)
      data.remove(int(data.size() * cut), 5);
    else
      data = backupOfAnotherVersion(data, cut);
    const QString badModel = dir.filePath("bad.model");
    const QString badCommands = dir.filePath("bad.commands");
    for(const auto& [name, content] :
        {std::pair{badModel, data}, std::pair{badCommands, good->commands}})
    {
      QFile f{name};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(content);
    }
    {
      QSettings s{score::OpenDocumentsFile::path(), QSettings::IniFormat};
      auto docs = s.value("score/docs").toMap();
      docs[badModel] = QStringList{"bad.score", badCommands, "bad.score"};
      s.setValue("score/docs", docs);
    }

    const auto before = ctx.docManager.documents();
    restoreWarnings.clear();
    previousHandler = qInstallMessageHandler(collectRestoreWarning);
    ctx.docManager.restoreDocuments(ctx);
    qInstallMessageHandler(previousHandler);
    QApplication::processEvents();

    INFO((damaged ? "damaged" : "of another version") << " at " << cut);
    INFO(restoreWarnings.toStdString());
    CHECK(restoreWarnings.contains(QStringLiteral("bad.score")));
    // Refused by its checksum, or while the model is read
    CHECK(restoreWarnings.contains(QStringLiteral("Invalid file.")) == damaged);
    CHECK(ctx.docManager.documents().size() == before.size() + backups.size());
    CHECK(QFile::exists(badModel));
    CHECK(QFile::exists(badCommands));
    CHECK_FALSE(QFile::exists(good->docPath));
  });
}

namespace
{
QString replayWarnings;
void collectReplayWarning(
    QtMsgType type, const QMessageLogContext& ctx, const QString& message)
{
  if(message.contains(QStringLiteral("could not be replayed")))
    replayWarnings += message;
  if(previousHandler)
    previousHandler(type, ctx, message);
}

//! The edits of a backup: one control set to a value whose type number is
//! unknown, 261, which wraps around to an impulse in 8 bits.
QByteArray editsWithAnUnknownValue()
{
  QByteArray data;
  {
    QDataStream s(&data, QIODevice::Append);
    s.setVersion(QDataStream::Qt_DefaultCompiledVersion);
    DataStreamInput inp{s};
    inp << Path<Process::ControlInlet>{} << ossia::value{};
    s << quint64{261} << int32_t(0xDEADBEEF);
  }

  score::CommandData cmd;
  cmd.parentKey = Process::CommandFactoryName();
  cmd.commandKey = Process::SetControlValue::static_key();
  cmd.data = data;

  QByteArray res;
  DataStream::Serializer s{&res};
  s.readFrom(std::vector<score::CommandData>{cmd});
  s.readFrom(std::vector<score::CommandData>{});
  s.insertDelimiter();
  return res;
}
}

TEST_CASE(
    "a backup whose edits cannot all be replayed is kept",
    "[integration][document][restore][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const QString path = dir.filePath("good.score");
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));

    const auto backups = score::DocumentBackups::restorableDocuments();
    const auto good
        = ossia::find_if(backups, [&](auto& b) { return b.filePath == path; });
    REQUIRE(good != backups.end());

    const QString badModel = dir.filePath("bad.model");
    const QString badCommands = dir.filePath("bad.commands");
    for(const auto& [name, content] :
        {std::pair{badModel, good->doc}, std::pair{badCommands, editsWithAnUnknownValue()}})
    {
      QFile f{name};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(content);
    }
    {
      QSettings s{score::OpenDocumentsFile::path(), QSettings::IniFormat};
      auto docs = s.value("score/docs").toMap();
      docs[badModel] = QStringList{"bad.score", badCommands, "bad.score"};
      s.setValue("score/docs", docs);
    }

    const auto before = ctx.docManager.documents();
    replayWarnings.clear();
    previousHandler = qInstallMessageHandler(collectReplayWarning);
    ctx.docManager.restoreDocuments(ctx);
    // The edits are replayed once the restored documents are shown
    QApplication::processEvents();
    qInstallMessageHandler(previousHandler);

    INFO(replayWarnings.toStdString());
    CHECK(replayWarnings.contains(QStringLiteral("bad.score")));
    CHECK(!replayWarnings.contains(path));

    // Restored, without the edit
    CHECK(ctx.docManager.documents().size() == before.size() + backups.size() + 1);
    score::Document* restored{};
    for(auto* d : ctx.docManager.documents())
      if(d->metadata().fileName() == QStringLiteral("bad.score"))
        restored = d;
    REQUIRE(restored);
    CHECK(restored->commandStack().size() == 0);

    // and what it had is kept, while the good backup is removed
    CHECK(QFile::exists(badModel));
    CHECK(QFile::exists(badCommands));
    CHECK_FALSE(QFile::exists(good->docPath));
    CHECK_FALSE(QFile::exists(good->commandsPath));
  });
}

TEST_CASE("a model that cannot be loaded is not kept", "[integration][document][restore]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    for(auto& factory : ctx.interfaces<score::DocumentDelegateList>())
    {
      DataStream::Deserializer nothing{QByteArray{}};
      score::DocumentDelegateModel* model{};
      CHECK_THROWS(factory.load(
          VisitorVariant{nothing, DataStream::type()}, doc->context(), model,
          &doc->model()));
      CHECK(!model);
    }
  });
}

TEST_CASE(
    "a device of a protocol that is not there is kept, never connected",
    "[integration][document][restore][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    Device::DeviceSettings settings;
    settings.name = "elsewhere";
    settings.protocol
        = UuidKey<Device::ProtocolFactory>{"5a0b3ab5-6d1c-4f0b-93a0-4b3b0e0a7c11"};
    const Device::Node node{settings, nullptr};

    const auto created = plug.createDeviceFromNode(node);
    CHECK(created.get<Device::DeviceSettings>().name == "elsewhere");
    const auto device = plug.list().findDevice("elsewhere");
    REQUIRE(device);
    CHECK(!device->connected());
  });
}

TEST_CASE(
    "a backup with a process that is not there is restored up to it",
    "[integration][document][restore][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using Scenario::Command::AddOnlyProcessToInterval;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const QString path = dir.filePath("missing.score");
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));

    const auto interval = [](score::Document& d) -> Scenario::IntervalModel& {
      return score::IDocument::get<Scenario::ScenarioDocumentModel>(d).baseInterval();
    };
    const auto known = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
    const UuidKey<Process::ProcessModel> unknown{"0d4f9a52-7f0e-4b57-8f43-6f2f0a4a5d10"};
    const auto count = interval(*doc).processes.size();
    for(int i = 0; i < 2; i++)
      doc->commandStack().redoAndPush(
          new AddOnlyProcessToInterval{interval(*doc), known, QString{}, QPointF{}});
    REQUIRE(interval(*doc).processes.size() == count + 2);

    const AddOnlyProcessToInterval missing{
        interval(*doc), unknown, QString{}, QPointF{}};
    CHECK_THROWS(missing.redo(doc->context()));
    CHECK(interval(*doc).processes.size() == count + 2);

    const auto backups = score::DocumentBackups::restorableDocuments();
    const auto backup
        = ossia::find_if(backups, [&](auto& b) { return b.filePath == path; });
    REQUIRE(backup != backups.end());

    const auto bytes = [](const auto& key) {
      QByteArray b;
      DataStream::Serializer s{&b};
      s.readFrom(key);
      return b;
    };
    auto commands = backup->commands;
    const auto from = bytes(known);
    const auto to = bytes(unknown);
    const auto last = commands.lastIndexOf(from);
    REQUIRE(last > commands.indexOf(from));
    commands.replace(last, from.size(), to);
    {
      QFile f{backup->commandsPath};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(commands);
    }

    const auto before = ctx.docManager.documents();
    ctx.docManager.restoreDocuments(ctx);
    QApplication::processEvents();

    score::Document* restored{};
    for(auto* d : ctx.docManager.documents())
      if(!ossia::contains(before, d) && d->metadata().fileName() == path)
        restored = d;
    REQUIRE(restored);
    CHECK(interval(*restored).processes.size() == count + 1);
    CHECK(restored->commandStack().undoable().size() == 1);
  });
}
