#include <score_test/App.hpp>
#include <score_test/Project.hpp>

#include <Library/DiscoverNavigation.hpp>
#include <Library/LibrarySettings.hpp>
#include <Process/Preset.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/FilePath.hpp>
#include <core/command/CommandStack.hpp>

#include <QApplication>
#include <QAction>
#include <QMenu>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QTableView>
#include <QMainWindow>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>
#include <wobjectimpl.h>

namespace
{
const QString looperId = QStringLiteral("a0ad4227-ac3d-448b-a19b-19581ed4e2c6");
const QString missingId = QStringLiteral("eba4ec29-7c54-4c64-b874-12b87c37616a");

bool until(auto predicate)
{
  QElapsedTimer t; t.start();
  do { QApplication::processEvents(); if(predicate()) return true; QThread::msleep(2); }
  while(t.elapsed() < 5000);
  return false;
}
QByteArray bytes(const QString& path)
{
  QFile f{path}; REQUIRE(f.open(QIODevice::ReadOnly)); return f.readAll();
}
QString sha(const QByteArray& b)
{
  return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());
}
struct SettingsScope
{
  Library::Settings::Model& settings;
  QString root = settings.getRootPath();
  QVariant catalog = QSettings{}.value("Discover/TrustedLocalModelCatalog");
  QVariant source = QSettings{}.value("Discover/ModelPackagesSource");
  ~SettingsScope()
  {
    settings.setRootPath(root);
    auto restore = [](const QString& k, const QVariant& v) {
      if(v.isValid()) QSettings{}.setValue(k,v); else QSettings{}.remove(k);
    };
    restore("Discover/TrustedLocalModelCatalog",catalog); restore("Discover/ModelPackagesSource",source);
  }
};
QString loopFile(const Process::ProcessModel& proc, const score::DocumentContext& ctx)
{
  for(auto* in : proc.inlets())
    if(auto* c = qobject_cast<Process::ControlInlet*>(in); c && c->name() == "Loop file")
      return score::locateFilePath(score::test::control_string(*c), ctx);
  return {};
}
// Capture the desktop handoff rather than opening a file manager on the test desktop.
class RevealUrl final : public QObject
{
  W_OBJECT(RevealUrl)
public:
  RevealUrl() { QDesktopServices::setUrlHandler("file", this, "open"); }
  ~RevealUrl() override { QDesktopServices::unsetUrlHandler("file"); }
  void open(const QUrl& u) { url = u; }
  W_SLOT(open)
  QUrl url;
};
W_OBJECT_IMPL(RevealUrl)
}

TEST_CASE("Catalog installs a dependency, applies and drops a native preset, and reopens offline", "[integration][discover][catalog][gui]")
{
  QTemporaryDir temp;
  REQUIRE(temp.isValid());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    SettingsScope config{ctx.settings<Library::Settings::Model>()};
    const auto root = temp.filePath("Library");
    const auto pack = root + "/packages/kits";
    REQUIRE(QDir{}.mkpath(pack)); config.settings.setRootPath(root);
    QSettings{}.remove("Discover/TrustedLocalModelCatalog"); QSettings{}.remove("Discover/ModelPackagesSource");
    auto* doc = score::test::project_document(ctx, temp.path()); REQUIRE(doc);
    auto* proc = score::test::add_process(*doc,looperId,{}); REQUIRE(proc);
    auto* other = score::test::new_document(ctx); REQUIRE(other);
    ctx.docManager.setCurrentDocument(ctx, doc);
    score::SelectionDispatcher{doc->context().selectionStack}.select(*proc);
    const auto sourceFile = pack + "/kick.wav";
    score::test::write_wav(sourceFile,0.05);
    const auto wav = bytes(sourceFile);
    const QString value = QStringLiteral("<LIBRARY>:packages/kits/kick.wav");
    Process::Preset p; p.name = "Practice loop"; p.key.key = proc->concreteKey(); p.key.effect = proc->effect();
    QJsonArray record{20,QJsonObject{{"String",value}},"Loop file"};
    p.data = QJsonDocument{QJsonArray{QJsonValue{record}}}.toJson(QJsonDocument::Compact);
    const auto original = p.toJson(); const auto originalJson = QJsonDocument::fromJson(original).object();
    score::test::write_file(pack + "/Kick.scp",original);
    const QJsonArray members{QJsonObject{{"path","kick.wav"},{"source","kits/kick.wav"},{"size",qint64(wav.size())},{"sha256",sha(wav)}}};
    QJsonObject entry{{"id","practice-loop"},{"name",p.name},{"kind","preset"},{"pack","Practice kit"},
                      {"outcome","rehearse a rhythm"},{"language","English"},{"task","looping"},{"tags",QJsonArray{"audio"}},
                      {"factory",originalJson["Key"]},{"presetPath","kits/Kick.scp"},{"presetSha256",sha(original)},{"preset",originalJson},
                      {"members",members},{"bindings",QJsonArray{QJsonObject{{"inlet",20},{"value",value},{"path","kick.wav"}}}},
                      {"blockers",QJsonArray{}},{"rights","Locally generated audio"},{"evidence","Native score looper with a file input"}};
    auto missing = entry; missing["id"] = "unavailable"; missing["name"] = "Not installed add-on";
    auto absentPreset = originalJson;
    missing["factory"] = QJsonObject{{"Uuid",missingId},{"Effect",""}};
    absentPreset["Key"] = missing.value("factory");
    missing["preset"] = absentPreset;
    const auto absentBytes = QJsonDocument(absentPreset).toJson();
    missing["presetPath"] = "kits/Absent.scp"; missing["presetSha256"] = sha(absentBytes);
    score::test::write_file(pack + "/Absent.scp", absentBytes);
    QJsonObject dataset{{"id","practice-dataset"},{"name","Practice recordings"},{"kind","dataset"},{"pack","Practice kit"},
                        {"members",members},{"blockers",QJsonArray{}},{"attribution","Fixture recording"}};
    const auto catalog = temp.filePath("catalog.json");
    score::test::write_file(catalog,QJsonDocument{QJsonObject{{"schema",1},{"items",QJsonArray{entry,missing,dataset}}}}.toJson());

    REQUIRE(ctx.mainWindow);
    ctx.mainWindow->show();
    Library::openDiscover(ctx,QStringLiteral("f4a5b6c7-d8e9-0123-4567-89abcdef0123"),{});
    QWidget* browser{};
    for(auto* w : QApplication::allWidgets()) if(w->objectName() == "discoverModelBrowser") browser = w;
    REQUIRE(browser);
    REQUIRE(until([&] { return browser->isVisible(); }));
    auto child = [&]<typename T>(const char* name) { auto* w = browser->findChild<T*>(name); REQUIRE(w); return w; };
    auto button = [&](const char* name) { return child.template operator()<QPushButton>(name); };
    auto action = [&](const char* name) { return child.template operator()<QAction>(name); };
    auto* list = child.template operator()<QTableView>("modelResults");
    auto* info = child.template operator()<QPlainTextEdit>("modelDetails");
    auto* state = child.template operator()<QLabel>("modelStatus");
    auto* query = child.template operator()<QLineEdit>("modelQuery");
    auto* file = child.template operator()<QLineEdit>("modelCatalogPath");
    auto* primary = child.template operator()<QToolButton>("modelPrimaryAction");
    auto* more = child.template operator()<QToolButton>("modelActions");
    auto* summary = child.template operator()<QLabel>("modelSummary");
    auto* inspect = child.template operator()<QToolButton>("modelInspect");
    auto* sources = child.template operator()<QToolButton>("modelSources");
    CHECK(list->model()->rowCount() == 0);
    Library::openDiscover(ctx,looperId,proc->effect());
    sources->click(); REQUIRE(until([&] { return file->isVisible() && file->isEnabled(); }));
    file->setText(catalog); Q_EMIT file->returnPressed();
    REQUIRE(until([&] { return list->model()->rowCount() == 1 && list->currentIndex().data(Qt::UserRole) == "practice-loop"; }));
    CHECK_FALSE(info->isVisible());
    inspect->click();
    REQUIRE(info->isVisible());
    auto* model = list->model();
    CHECK(model->index(0, 0).data().toString() == p.name);
    CHECK(model->index(0, 1).data().toString() == "preset");
    CHECK(model->index(0, 2).data().toString() == "Practice kit");
    list->setCurrentIndex(model->index(0, 2));
    button("modelFiles")->click();
    auto* manifest = child.template operator()<QTableView>("modelFileList");
    CHECK(manifest->model()->index(0, 0).data().toString() == "kick.wav");
    CHECK(manifest->model()->index(0, 1).data().toLongLong() == wav.size());
    CHECK(manifest->model()->index(0, 4).data().toString() == sha(wav));
    manifest->window()->close();
    file->window()->close();
    CHECK(browser->property("discoverFactoryFilter").toString() == looperId);
    browser->setProperty("discoverEffectFilter", "different-effect"); CHECK(list->model()->rowCount() == 0);
    browser->setProperty("discoverEffectFilter", proc->effect());
    query->setText("ENGLISH rehearse looping"); REQUIRE(list->model()->rowCount() == 1);
    REQUIRE(list->model()->flags(list->currentIndex()).testFlag(Qt::ItemIsDragEnabled));
    {
      const std::unique_ptr<QMimeData> offered{model->mimeData(list->selectionModel()->selectedIndexes())};
      REQUIRE(offered);
      CHECK_FALSE(offered->hasUrls()); // A drag offer is not an installed file.
    }
    auto* install = action("modelInstall"); auto* apply = action("modelApply");
    CHECK(primary->defaultAction() == action("modelEstimate"));
    CHECK(more->menu()->actions().contains(action("modelUsePack")));
    const auto before = doc->commandStack().size();
    action("modelUsePack")->trigger(); REQUIRE(until([&] { return apply->isEnabled(); }));
    CHECK(doc->commandStack().size() == before);
    {
      const std::unique_ptr<QMimeData> ext{list->model()->mimeData({list->currentIndex()})};
      REQUIRE(ext); CHECK(ext->urls().value(0).toLocalFile() == QFileInfo(pack + "/Kick.scp").canonicalFilePath());
    }
    action("modelEstimate")->trigger(); button("modelCancel")->click();
    REQUIRE(until([&] { return state->text().contains("cancelled", Qt::CaseInsensitive); }));
    CHECK_FALSE(install->isEnabled());
    action("modelEstimate")->trigger(); REQUIRE(until([&] { return install->isEnabled(); }));
    CHECK(info->toPlainText().contains("download"));
    install->trigger(); REQUIRE(until([&] { return apply->isEnabled() && summary->text().contains("Verified managed files"); }));
    REQUIRE(doc->commandStack().size() == before);
    const auto selectedCells = list->selectionModel()->selectedIndexes();
    REQUIRE(selectedCells.size() == 3);
    const std::unique_ptr<QMimeData> drag{model->mimeData(selectedCells)};
    REQUIRE(drag); REQUIRE(drag->urls().size() == 1); REQUIRE(drag->urls().front().isLocalFile());
    CHECK(drag->urls().front().toLocalFile() != pack + "/Kick.scp");
    REQUIRE(QFile::remove(pack + "/Kick.scp")); REQUIRE(QFile::remove(sourceFile));

    // Verification is asynchronous. Deselect before completion: never apply to the old or next target.
    apply->trigger(); doc->context().selectionStack.deselect();
    REQUIRE(until([&] { return state->text().contains("no preset applied"); }));
    CHECK(doc->commandStack().size() == before);
    score::SelectionDispatcher{doc->context().selectionStack}.select(*proc);
    REQUIRE(apply->isEnabled()); apply->trigger();
    ctx.docManager.setCurrentDocument(ctx,other);
    REQUIRE(until([&] { return state->text().contains("no preset applied"); }));
    CHECK(doc->commandStack().size() == before);
    ctx.docManager.setCurrentDocument(ctx,doc);
    score::SelectionDispatcher{doc->context().selectionStack}.select(*proc);
    REQUIRE(apply->isEnabled()); apply->trigger();
    REQUIRE(until([&] { return doc->commandStack().size() == before + 1; }));
    const auto managed = loopFile(*proc,doc->context()); REQUIRE(bytes(managed) == wav);
    CHECK(managed.startsWith(root + "/library-assets/layouts/"));
    doc->commandStack().undo(); CHECK(loopFile(*proc,doc->context()) != managed);
    doc->commandStack().redo(); CHECK(loopFile(*proc,doc->context()) == managed);

    const auto dropId = UuidKey<Scenario::IntervalDropHandler>::fromString(QStringLiteral("93d1dd9d-5923-4bc2-8c52-cbe0677a3202"));
    auto* handler = ctx.interfaces<Scenario::IntervalDropHandlerList>().get(dropId); REQUIRE(handler);
    REQUIRE(handler->drop(doc->context(),score::test::base_interval(*doc),QPointF{},*drag));
    REQUIRE(ctx.docManager.saveDocument(*doc)); ctx.docManager.forceCloseDocument(ctx,*doc);
    auto* reopened = ctx.docManager.loadFile(ctx,temp.filePath("project.score")); REQUIRE(reopened);
    int found = 0;
    for(const auto& instance : score::test::base_interval(*reopened).processes)
      if(instance.concreteKey() == p.key.key) { ++found; CHECK(loopFile(instance,reopened->context()) == managed); }
    CHECK(found == 2); CHECK(bytes(managed) == wav);

    // The source is gone; restore the missing publication from the managed byte cache.
    REQUIRE(QFile::remove(drag->urls().front().toLocalFile()));
    action("modelVerify")->trigger();
    REQUIRE(until([&] { return info->toPlainText().contains("Needs repair"); }));
    CHECK_FALSE(list->model()->flags(list->currentIndex()).testFlag(Qt::ItemIsDragEnabled));
    CHECK(primary->defaultAction() == action("modelRepair"));
    primary->click();
    REQUIRE(until([&] { return info->toPlainText().contains("Repair estimate"); }));
    primary->click();
    REQUIRE(until([&] { return info->toPlainText().contains("Verified managed files"); }));
    CHECK(QFileInfo::exists(drag->urls().front().toLocalFile()));

    // Missing plug-ins remain discoverable; data installation is not runtime qualification.
    button("modelClearProcessFilter")->click(); query->clear();
    list->sortByColumn(1, Qt::AscendingOrder);
    CHECK(model->index(0, 0).data(Qt::UserRole).toString() == "practice-dataset");
    CHECK(list->currentIndex().data(Qt::UserRole).toString() == "practice-loop");
    list->sortByColumn(1, Qt::DescendingOrder);
    CHECK(model->index(model->rowCount() - 1, 0).data(Qt::UserRole).toString() == "practice-dataset");
    CHECK(list->currentIndex().data(Qt::UserRole).toString() == "practice-loop");
    query->setText("unavailable");
    REQUIRE(list->model()->rowCount() == 1); CHECK(info->toPlainText().contains("Missing process plug-in")); CHECK_FALSE(apply->isEnabled());
    primary->click(); REQUIRE(until([&] { return install->isEnabled(); }));
    CHECK(primary->defaultAction() == install);
    primary->click(); REQUIRE(until([&] { return info->toPlainText().contains("Verified managed files"); }));
    CHECK_FALSE(apply->isEnabled());
    CHECK_FALSE(list->model()->flags(list->currentIndex()).testFlag(Qt::ItemIsDragEnabled));
    query->setText("practice-dataset"); REQUIRE(list->model()->rowCount() == 1);
    CHECK_FALSE(apply->isVisible());
    primary->click(); REQUIRE(until([&] { return install->isEnabled(); }));
    primary->click(); auto* reveal = action("modelReveal"); REQUIRE(until([&] { return reveal->isEnabled(); }));
    CHECK(primary->defaultAction() == action("modelOpenMedia"));
    CHECK(more->menu()->actions().contains(reveal));
    const std::unique_ptr<QMimeData> subset{list->model()->mimeData({list->currentIndex()})}; REQUIRE(subset);
    const auto dir = subset->urls().value(0).toLocalFile(); CHECK(QFileInfo(dir).isDir()); CHECK(bytes(dir + "/kick.wav") == wav);
    CHECK(info->toPlainText().contains("Fixture recording"));
    RevealUrl desktop; reveal->trigger(); CHECK(desktop.url.toLocalFile() == dir);

    // A first-use drop checks the budget, then dispatches the verified SCP to the
    // original interval. Cancelling consent must leave both the score and the library alone.
    const auto fresh = temp.filePath("fresh");
    const auto freshPack = fresh + "/packages/kits";
    REQUIRE(QDir{}.mkpath(freshPack));
    score::test::write_file(freshPack + "/Kick.scp", original);
    score::test::write_file(freshPack + "/kick.wav", wav);
    config.settings.setRootPath(fresh);
    query->setText("practice-loop");
    REQUIRE(until([&] { return model->rowCount() == 1 && list->currentIndex().data(Qt::UserRole) == "practice-loop"
                               && model->flags(list->currentIndex()).testFlag(Qt::ItemIsDragEnabled); }));
    auto& interval = score::test::base_interval(*reopened);
    const auto initialCount = interval.processes.size();
    auto dropPreset = [&](QMessageBox::StandardButton answer) {
      const std::unique_ptr<QMimeData> offered{model->mimeData({list->currentIndex()})};
      REQUIRE(offered);
      CHECK_FALSE(offered->hasUrls());
      REQUIRE(ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(reopened->context(), interval, {}, *offered));
      QMessageBox* confirm{};
      REQUIRE(until([&] {
        confirm = browser->findChild<QMessageBox*>();
        return confirm && confirm->isVisible();
      }));
      CHECK(interval.processes.size() == initialCount);
      confirm->button(answer)->click();
      QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    dropPreset(QMessageBox::Cancel);
    CHECK(interval.processes.size() == initialCount);
    dropPreset(QMessageBox::Yes);
    REQUIRE(until([&] { return interval.processes.size() == initialCount + 1; }));
    reopened->commandStack().undo();
    CHECK(interval.processes.size() == initialCount);
  });
}
