// A document carrying its own copy of a library script can be brought back in
// line with that file: the process reports that the two differ, and hands out
// the command that replaces the copy. Nothing happens on its own -- the user
// asks for it, and can undo it. What counts is whether the file moved on since
// the script was taken from it: the user's own edits, however far they go, are
// not a reason to offer the file back.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Process/Preset.hpp>
#include <Process/ProcessList.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <JS/JSProcessModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QFile>
#include <QPointF>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
const auto js_key = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"));

QString script_saying(const QString& what)
{
  return QStringLiteral(R"_(import Score 1.0
Script {
  ValueInlet { id: in1 }
  ValueOutlet { id: out1 }
  property string origin: "%1"
  function onTick(oldtime, time, position, offset) { }
}
)_")
      .arg(what);
}

void write(const QString& path, const QString& content)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  f.write(content.toUtf8());
}

Scenario::IntervalModel& root_interval(score::Document& doc)
{
  return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).baseInterval();
}

std::vector<JS::ProcessModel*> all_js(Scenario::IntervalModel& interval)
{
  std::vector<JS::ProcessModel*> res;
  for(auto& p : interval.processes)
    if(auto* j = qobject_cast<JS::ProcessModel*>(&p))
      res.push_back(j);
  return res;
}

JS::ProcessModel* add_js(score::Document& doc, const QString& path)
{
  auto& interval = root_interval(doc);
  auto& factories = doc.context().app.interfaces<Process::ProcessFactoryList>();
  auto* factory = factories.get(js_key);
  REQUIRE(factory != nullptr);

  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
      interval, factory->concreteKey(), path, QPointF{});

  auto js = all_js(interval);
  REQUIRE(!js.empty());
  return js.back();
}

JS::ProcessModel& only_js(score::Document& doc)
{
  auto js = all_js(root_interval(doc));
  REQUIRE(js.size() == 1);
  return *js[0];
}

// What documents and presets saved before the version of the file was
// recorded look like
QByteArray without_root_hash(const QByteArray& json)
{
  static const QRegularExpression re{QStringLiteral(R"_("RootHash"\s*:\s*\d+\s*,?)_")};
  QString str = QString::fromUtf8(json);
  REQUIRE(str.contains(re));
  str.remove(re);
  return str.toUtf8();
}

score::Document* load_json(const score::GUIApplicationContext& ctx, const QByteArray& json)
{
  auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
  auto* doc = ctx.docManager.loadDocument(
      ctx, QStringLiteral("old"), json, JSONObject::type(), *delegates.begin());
  QApplication::processEvents();
  return doc;
}

const QString rewrittenUi = QStringLiteral("import QtQuick 2.15\nRectangle { }\n");
}

TEST_CASE(
    "A frozen copy of a library script knows when the file moved on",
    "[integration][js][library][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir lib;
    REQUIRE(lib.isValid());
    const QString qml = lib.path() + "/greet.qml";
    write(qml, script_saying("v1"));
    write(lib.path() + "/greet.ui.qml", "import QtQuick 2.15\nItem { }\n");

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* js = add_js(*doc, qml);
    REQUIRE(js != nullptr);
    REQUIRE(js->rootFile() == qml);

    SECTION("a script still identical to its file has nothing to update")
    {
      CHECK(!js->externalSourceOutOfDate());
      CHECK(js->refreshFromExternalSource(doc->context()) == nullptr);
    }

    SECTION("a script written in the document has no file to follow")
    {
      auto* own = add_js(*doc, {});
      REQUIRE(own != js);
      CHECK(own->rootFile().isEmpty());
      CHECK(!own->externalSourceOutOfDate());
      CHECK(own->refreshFromExternalSource(doc->context()) == nullptr);
    }

    SECTION("a copy that differs from the file can be brought back in line")
    {
      REQUIRE(js->setProgram({script_saying("frozen"), js->uiScript()}).valid);
      write(qml, script_saying("v2"));

      auto* reloaded = score::test::reload_via_json(ctx, *doc);
      REQUIRE(reloaded != nullptr);
      auto rjs = all_js(root_interval(*reloaded));
      REQUIRE(rjs.size() == 1);
      auto* proc = rjs[0];

      // The document loads exactly as it was saved: no silent update.
      CHECK(proc->executionScript().contains("frozen"));
      CHECK(proc->externalSourceOutOfDate());

      auto* cmd = proc->refreshFromExternalSource(reloaded->context());
      REQUIRE(cmd != nullptr);
      CommandDispatcher<>{reloaded->context().commandStack}.submit(cmd);

      CHECK(proc->executionScript().contains("v2"));
      CHECK(!proc->externalSourceOutOfDate());

      reloaded->commandStack().undo();

      CHECK(proc->executionScript().contains("frozen"));
      CHECK(proc->externalSourceOutOfDate());

      reloaded->commandStack().redo();

      CHECK(proc->executionScript().contains("v2"));
      CHECK(!proc->externalSourceOutOfDate());
    }

    SECTION("a script rewritten in the document is not offered the file it replaced")
    {
      REQUIRE(js->setProgram({script_saying("something else entirely"), rewrittenUi})
                  .valid);
      CHECK(!js->followsRootFile());
      CHECK(!js->externalSourceOutOfDate());
      CHECK(js->refreshFromExternalSource(doc->context()) == nullptr);

      for(auto* reloaded :
          {score::test::reload_via_json(ctx, *doc),
           score::test::reload_via_bytes(ctx, *doc)})
      {
        REQUIRE(reloaded != nullptr);
        auto& proc = only_js(*reloaded);
        CHECK(proc.executionScript().contains("something else entirely"));
        CHECK(!proc.externalSourceOutOfDate());
      }

      // A new version of the file is news again, for the copy as it was saved
      write(qml, script_saying("v2"));
      for(auto* reloaded :
          {score::test::reload_via_json(ctx, *doc),
           score::test::reload_via_bytes(ctx, *doc)})
      {
        REQUIRE(reloaded != nullptr);
        auto& proc = only_js(*reloaded);
        CHECK(proc.executionScript().contains("something else entirely"));
        CHECK(proc.externalSourceOutOfDate());
      }
    }

    SECTION("a script edited after an update is not offered that version again")
    {
      REQUIRE(js->setProgram({script_saying("frozen"), js->uiScript()}).valid);
      write(qml, script_saying("v2"));
      auto* reloaded = score::test::reload_via_json(ctx, *doc);
      REQUIRE(reloaded != nullptr);
      auto& proc = only_js(*reloaded);
      REQUIRE(proc.externalSourceOutOfDate());

      auto* cmd = proc.refreshFromExternalSource(reloaded->context());
      REQUIRE(cmd != nullptr);
      CommandDispatcher<>{reloaded->context().commandStack}.submit(cmd);
      REQUIRE(proc.followsRootFile());

      REQUIRE(proc.setProgram({script_saying("mine"), rewrittenUi}).valid);
      CHECK(!proc.externalSourceOutOfDate());
    }

    SECTION("a document saved before versions were recorded compares the file "
            "with its copy")
    {
      REQUIRE(js->setProgram({script_saying("frozen"), js->uiScript()}).valid);
      REQUIRE(!js->externalSourceOutOfDate());

      auto* old = load_json(ctx, without_root_hash(score::test::save_as_json(*doc)));
      REQUIRE(old != nullptr);
      auto& proc = only_js(*old);
      CHECK(proc.executionScript().contains("frozen"));
      CHECK(proc.externalSourceOutOfDate());
    }

    SECTION("a preset of a rewritten script carries the version it was taken from")
    {
      REQUIRE(js->setProgram({script_saying("something else entirely"), rewrittenUi})
                  .valid);
      const auto preset = static_cast<const Process::ProcessModel&>(*js).savePreset();
      CHECK(preset.data.contains("RootHash"));

      auto* other = add_js(*doc, qml);
      REQUIRE(other != js);
      REQUIRE(other->followsRootFile());
      auto& otherBase = static_cast<Process::ProcessModel&>(*other);

      otherBase.loadPreset(preset);
      CHECK(other->executionScript().contains("something else entirely"));
      CHECK(!other->externalSourceOutOfDate());

      write(qml, script_saying("v2"));
      otherBase.loadPreset(preset);
      CHECK(other->externalSourceOutOfDate());
    }

    SECTION("a preset saved before versions were recorded compares the file with "
            "its script")
    {
      REQUIRE(js->setProgram({script_saying("frozen"), js->uiScript()}).valid);
      auto preset = static_cast<const Process::ProcessModel&>(*js).savePreset();
      preset.data = without_root_hash(preset.data);

      auto* other = add_js(*doc, qml);
      REQUIRE(other != js);
      static_cast<Process::ProcessModel&>(*other).loadPreset(preset);
      CHECK(other->executionScript().contains("frozen"));
      CHECK(other->externalSourceOutOfDate());
    }

    SECTION("a file that is gone has nothing to offer")
    {
      REQUIRE(js->setProgram({script_saying("frozen"), js->uiScript()}).valid);
      REQUIRE(QFile::remove(qml));

      auto* reloaded = score::test::reload_via_json(ctx, *doc);
      REQUIRE(reloaded != nullptr);
      auto rjs = all_js(root_interval(*reloaded));
      REQUIRE(rjs.size() == 1);

      CHECK(rjs[0]->rootFile() == qml);
      CHECK(!rjs[0]->externalSourceOutOfDate());
      CHECK(rjs[0]->refreshFromExternalSource(reloaded->context()) == nullptr);
    }
  });
}
