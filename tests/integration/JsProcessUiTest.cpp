// The custom UI half of the Javascript process: JS/Qml/QmlObjects.hpp's
// ScriptUI, ComponentCache::getUi and ProcessModel::createItemForUI, all
// running on the ApplicationPlugin's m_scriptProcessUIEngine.
//
// A Javascript process carries two scripts, "Execution" and "UI", and the UI
// one is arbitrary QML out of a .score file. Loading it must report an error
// rather than crash, and above all it must not leave the process claiming a UI
// it cannot build: Process::ProcessFlags::ExternalEffect is what puts the
// button in the inspector, and hasExternalUI() is what Score.hasProcessUI()
// answers.

#include <score_test/App.hpp>
#include <score_test/Project.hpp>

#include <Library/LibrarySettings.hpp>
#include <Library/PresetItemModel.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/PresetTree.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Effect/EffectLayer.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QPointF>
#include <QQuickItem>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrl>

#include <memory>

#include <catch2/catch_test_macros.hpp>

namespace
{
const char* trivial_execution = R"_(import Score
Script {
  ValueOutlet { id: out; objectName: "out" }
  tick: function(token, state) { }
})_";

const char* valid_ui = R"_(import Score
import QtQuick
ScriptUI {
  width: 100
  height: 50
  Rectangle { anchors.fill: parent; color: "red" }
})_";

JS::ProcessModel& addJsProcess(
    score::Document& doc, const score::ApplicationContext& app, const QString& file = {})
{
  auto& interval
      = static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate())
            .baseInterval();

  auto& factories = app.interfaces<Process::ProcessFactoryList>();
  const auto js_key = UuidKey<Process::ProcessModel>::fromString(
      QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"));
  auto* factory = factories.get(js_key);
  REQUIRE(factory != nullptr);

  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
      interval, factory->concreteKey(),
      file.isEmpty() ? factory->customConstructionData() : file, QPointF{});

  JS::ProcessModel* js = nullptr;
  for(auto& p : interval.processes)
    if(auto* j = qobject_cast<JS::ProcessModel*>(&p))
      js = j;
  REQUIRE(js != nullptr);
  return *js;
}
}

TEST_CASE("The UI script of a Javascript process", "[integration][js][gui][ui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& js = addJsProcess(*doc, ctx);

    // JS::ProcessModel's own signals (errorMessage, uiScriptOk) cannot be
    // connected from here: the test binary links score_plugin_js while the
    // application loads plugins/libscore_plugin_js.so, so the class has two
    // metaobjects and QObject::connect on a pointer-to-member returns an
    // invalid Connection. Signals inherited from Process::ProcessModel
    // (score_lib_process, one copy) do connect, so the error paths below are
    // asserted on state rather than on signals.
    int flags_changed = 0;
    QObject::connect(
        &js, &Process::ProcessModel::flagsChanged, &js, [&] { flags_changed++; });

    // ---- no UI script at all ----------------------------------------------
    REQUIRE(js.setProgram(JS::QmlSource{trivial_execution, {}}).valid);
    CHECK_FALSE(js.hasExternalUI());
    CHECK(js.createItemForUI(doc->context()) == nullptr);
    // Showing a UI that does not exist is a no-op, not a crash.
    Process::setupExternalUI(js, doc->context(), true);
    Process::setupExternalUI(js, doc->context(), false);

    // ---- a UI script that loads -------------------------------------------
    REQUIRE(js.setProgram(JS::QmlSource{trivial_execution, valid_ui}).valid);
    CHECK(js.hasExternalUI());
    CHECK(flags_changed == 1);
    {
      auto* item = js.createItemForUI(doc->context());
      REQUIRE(item != nullptr);
      CHECK(item->width() == 100.);
      CHECK(item->height() == 50.);
      delete item;
    }

    // ---- a UI script that does not parse ----------------------------------
    REQUIRE(js.setProgram(JS::QmlSource{trivial_execution, "import Score\nScriptUI { ((("})
                .valid);
    CHECK_FALSE(js.hasExternalUI());
    CHECK(js.createItemForUI(doc->context()) == nullptr);
    CHECK(flags_changed == 2);

    // ---- a UI script whose root is not a ScriptUI -------------------------
    REQUIRE(
        js.setProgram(JS::QmlSource{trivial_execution, "import QtQuick\nItem { }"}).valid);
    CHECK_FALSE(js.hasExternalUI());
    CHECK(js.createItemForUI(doc->context()) == nullptr);

    // ---- a UI script importing a module that does not exist ---------------
    REQUIRE(js.setProgram(
                  JS::QmlSource{trivial_execution, "import NoSuchModule 9.9\nScriptUI { }"})
                .valid);
    CHECK_FALSE(js.hasExternalUI());

    // ---- the execution script is untouched by any of it --------------------
    CHECK(js.executionScript() == QString::fromUtf8(trivial_execution));
    CHECK(js.inlets().size() + js.outlets().size() >= 1);
  });
}

TEST_CASE("A copied Javascript preset keeps its working UI after a move",
          "[integration][js][gui][ui][presets][files]")
{
  QString name;
  SECTION("unchanged") { name = "panel.qml"; }
  SECTION("shortened") { name = "panel." + QString(87, 'a') + ".qml"; }
#ifndef _WIN32
  SECTION("sanitized") { name = "panel|red.qml"; }
#endif
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = score::test::canonical(tmp.path());
    REQUIRE_FALSE(root.isEmpty());
    const QString source = root + "/source";
    const QString target = root + "/target";
    const QString file = source + '/' + name;
    const QByteArray ui = R"_(import Score
import QtQuick
import "." as Here
import "lib/panel.js" as Panel
ScriptUI {
  width: Panel.pixels()
  property url leaf: Qt.resolvedUrl("lib/size.js")
})_";
    const QByteArray panel
        = ".import \"size.js\" as Size\nfunction pixels() { return Size.px; }\n";
    const QByteArray size = "var px = 137;\n";
    score::test::write_file(file, trivial_execution);
    score::test::write_file(source + '/' + name.chopped(4) + ".ui.qml", ui);
    score::test::write_file(source + "/lib/panel.js", panel);
    score::test::write_file(source + "/lib/size.js", size);

    const auto checkPair = [&](score::Document& doc, const JS::ProcessModel& js,
                               const QString& path) {
      INFO(path.toStdString());
      REQUIRE(js.rootFile() == path);
      REQUIRE(js.followsRootFile());
      const QDir dir = QFileInfo{path}.dir();
      const auto bytes = [](const QString& file) {
        QFile f{file};
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
      };
      CHECK(dir.entryList({"*.qml"}, QDir::Files).size() == 2);
      const auto siblings = dir.entryList({"*.ui.qml"}, QDir::Files);
      REQUIRE(siblings.size() == 1);
      INFO(siblings.front().toStdString());
      CHECK(bytes(dir.filePath(siblings.front())) == ui);
      CHECK(bytes(path) == trivial_execution);
      CHECK(bytes(JS::ProcessModel::uiPathFor(path)) == ui);
      CHECK(bytes(dir.filePath("lib/panel.js")) == panel);
      CHECK(bytes(dir.filePath("lib/size.js")) == size);
      CHECK(js.currentExecutionObject() != nullptr);
      CHECK(js.executionScript().toUtf8() == trivial_execution);
      CHECK(js.uiScript().toUtf8() == ui);
      CHECK(js.hasExternalUI());
      const std::unique_ptr<QQuickItem> item{js.createItemForUI(doc.context())};
      CHECK(item != nullptr);
      if(item)
      {
        CHECK(item->width() == 137.);
        CHECK(
            item->property("leaf").toUrl().toLocalFile() == dir.filePath("lib/size.js"));
      }
    };

    auto& settings = ctx.settings<Library::Settings::Model>();
    const auto previous = settings.getPresetFiles();
    const auto library = settings.getRootPath();
    const auto restore = qScopeGuard([&] {
      settings.setPresetFiles(previous);
      settings.setRootPath(library);
    });
    settings.setRootPath(root + "/library");
    settings.setPresetFiles("Copy");
    REQUIRE(QDir{}.mkpath(settings.getUserPresetsPath()));
    auto* first = score::test::project_document(ctx, source);
    auto& js = addJsProcess(*first, ctx, file);
    checkPair(*first, js, file);
    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    plugin.clearPresets();
    Library::PresetItemModel model{ctx, nullptr};
    REQUIRE(model.savePreset(js));
    REQUIRE(plugin.presets.size() == 1);
    const QFileInfo saved{plugin.presets.front().path};
    REQUIRE(
        score::isUnderFolder(saved.canonicalFilePath(), settings.getUserPresetsPath()));
    plugin.clearPresets();
    ctx.docManager.forceCloseDocument(ctx, *first);
    REQUIRE(QDir{source}.removeRecursively());

    for(const auto& n : {name, score::sanitizeFileName(name)})
    {
      score::test::write_file(target + '/' + n, "import Score\nScript { ValueInlet { } }");
      score::test::write_file(
          JS::ProcessModel::uiPathFor(target + '/' + n),
          "import Score\nScriptUI { width: 13 }");
    }
    const QString kit = target + "/kit";
    REQUIRE(QDir{}.rename(saved.absolutePath(), kit));
    const auto preset = Process::Preset::fromFile(
        ctx.interfaces<Process::ProcessFactoryList>(), kit + '/' + saved.fileName());
    REQUIRE(preset);
    const auto& copy = preset->key.effect;
    REQUIRE(score::isUnderFolder(copy, kit));
    REQUIRE(QFileInfo{copy}.isFile());
    CHECK(QFileInfo{copy}.fileName() == score::sanitizeFileName(name));
    auto* second = score::test::project_document(ctx, target);
    auto& loaded = addJsProcess(*second, ctx);
    REQUIRE(Process::loadPreset(loaded, *preset, second->context()));
    checkPair(*second, loaded, copy);
    const auto id = loaded.id();
    REQUIRE(ctx.docManager.saveDocument(*second));
    ctx.docManager.forceCloseDocument(ctx, *second);

    // Reopen at a fresh URL so the first load cannot mask a stale relative import.
    const QString moved = root + "/moved";
    REQUIRE(QDir{}.rename(target, moved));
    auto* reopened = ctx.docManager.loadFile(ctx, moved + "/project.score");
    REQUIRE(reopened);
    auto& proc = score::test::base_interval(*reopened).processes.at(id);
    auto* again = qobject_cast<JS::ProcessModel*>(&proc);
    REQUIRE(again);
    const QString relative = QDir{target}.relativeFilePath(copy);
    checkPair(*reopened, *again, QDir{moved}.filePath(relative));
    ctx.docManager.forceCloseDocument(ctx, *reopened);
  });
}
