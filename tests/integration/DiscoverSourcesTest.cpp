#include "DesktopHandoff.hpp"
#include <Library/ContentSource.hpp>
#include <Library/DiscoverNavigation.hpp>
#include <Library/LibrarySettings.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>
#if defined(SCORE_TEST_DISCOVER_TIMELINE)
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <core/command/CommandStack.hpp>
#include <score/tools/FilePath.hpp>
#include <score_test/Project.hpp>
#endif
#include <score_test/App.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <memory>
#include <catch2/catch_test_macros.hpp>

namespace
{
QWidget* selectSource(const score::GUIApplicationContext& ctx, const QString& title)
{
  Library::openDiscover(ctx);
  for(auto* widget : QApplication::allWidgets())
  {
    auto* list = qobject_cast<QListWidget*>(widget);
    if(!list || list->objectName() != "discoverResults") continue;
    const auto found = list->findItems(title, Qt::MatchStartsWith);
    if(found.size() != 1) continue;
    list->setCurrentItem(found.front());
    return list->parentWidget();
  }
  return nullptr;
}

template <typename Ready>
void waitForResult(QWidget* browser, Ready ready)
{
  QElapsedTimer elapsed; elapsed.start();
  while(!ready() && elapsed.elapsed() < 20000)
  {
    QCoreApplication::processEvents();
    QThread::msleep(10);
  }
  QStringList messages;
  for(auto* label : browser->findChildren<QLabel*>()) messages.append(label->text());
  INFO(messages.join('\n').toStdString());
  REQUIRE(ready());
}

std::unique_ptr<QMimeData> rowMime(QListWidget& rows)
{
  REQUIRE(rows.currentItem());
  REQUIRE(rows.currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
  return std::unique_ptr<QMimeData>{rows.model()->mimeData({rows.currentIndex()})};
}

std::unique_ptr<QMimeData> originalOffer(QListWidget& rows, const QString& suffix)
{
  auto mime = rowMime(rows);
  REQUIRE(mime);
  REQUIRE_FALSE(mime->hasUrls());
  REQUIRE(Process::deferredFileDropSuffix(*mime) == suffix);
  return mime;
}

void commitRow(QListWidget& rows, const QString& suffix, QString& delivered)
{
  auto mime = originalOffer(rows, suffix);
  REQUIRE(Process::commitDeferredFileDrop(*mime, rows, [&](const QMimeData& file) {
    REQUIRE(delivered.isEmpty());
    REQUIRE(file.urls().size() == 1);
    REQUIRE(file.urls().front().isLocalFile());
    delivered = file.urls().front().toLocalFile();
  }));
}

}

TEST_CASE("Selecting a source shows its controls without leaving the list", "[discover][gallery]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    DesktopHandoff desktop;
    auto* panel = selectSource(ctx, "The Met");
    REQUIRE(panel);
    auto* sources = panel->findChild<QListWidget*>("discoverResults");
    auto* met = panel->findChild<QWidget*>("metCollectionBrowser");
    REQUIRE(sources); REQUIRE(met);
    CHECK_FALSE(met->isHidden());
    CHECK(sources->findItems("Park Bench", Qt::MatchExactly).empty());
    auto* query = met->findChild<QLineEdit*>();
    REQUIRE(query);
    query->setText("oak");
    REQUIRE(selectSource(ctx, "The Last Museum") == panel);
    REQUIRE(panel->findChild<QWidget*>("museumArtworkLinks"));
    CHECK(met->isHidden());
    REQUIRE(selectSource(ctx, "The Met") == panel);
    CHECK_FALSE(met->isHidden());
    CHECK(query->text() == "oak");
    CHECK_FALSE(sources->isHidden());
    CHECK(desktop.url.isEmpty());
  });
}

TEST_CASE("An unimported Objaverse row verifies and drops the original book GLB", "[discover][gallery][drop]")
{
  QTemporaryDir temp;
  REQUIRE(temp.isValid());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Library::Settings::Model>();
    const QString old = settings.getRootPath();
    auto restore = qScopeGuard([&] { settings.setRootPath(old); });
    settings.setRootPath(temp.path());
#if defined(SCORE_TEST_DISCOVER_TIMELINE)
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
#endif
    auto* overview = selectSource(ctx, "Objaverse");
    REQUIRE(overview);
    auto* panel = overview->parentWidget();
    auto* rows = panel->findChild<QListWidget*>("objaverseResults");
    auto* query = panel->findChild<QLineEdit*>("objaverseQuery");
    REQUIRE(rows); REQUIRE(query);
    waitForResult(panel, [&] { return rows->count() > 0; });
    const QString uid = QStringLiteral("045b91b6257141d285c74a6bf1fceb9c");
    query->setText(uid);
    QKeyEvent submit{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
    QCoreApplication::sendEvent(query, &submit);
    REQUIRE(rows->count() == 1);

    const auto folder = QDir{settings.getUserLibraryPath()}.filePath("medias/Objaverse/" + uid);
    REQUIRE(QDir{}.mkpath(folder));
    const QString title = QStringLiteral("Book01 0.1x0.2x0.3");
    const QString file = folder + '/' + title + ".glb";
    const QString receipt = folder + "/.metadata/" + uid + ".json";
    REQUIRE(QFile::copy(QStringLiteral(SCORE_TEST_BOOK_MODEL), file));
    originalOffer(*rows, "glb").reset(); // cancelled drag
    QCoreApplication::processEvents();
    REQUIRE_FALSE(QFile::exists(receipt));

#if defined(SCORE_TEST_DISCOVER_TIMELINE)
    if(Scenario::IntervalDropHandlerList::acceptsFile(doc->context(), QStringLiteral("glb")))
    {
      auto& interval = score::test::base_interval(*doc);
      auto& stack = doc->commandStack();
      const auto initialProcesses = interval.processes.size();
      const int command = stack.currentIndex();
      {
        auto mime = originalOffer(*rows, "glb");
        REQUIRE(ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(doc->context(), interval, {}, *mime));
      }
      waitForResult(panel, [&] { return interval.processes.size() == initialProcesses + 1; });
      bool matched{};
      for(auto& process : interval.processes)
        if(auto* port = score::test::file_control(process))
          matched |= score::locateFilePath(score::test::control_string(*port), doc->context()) == file
                     && process.metadata().getName() == title;
      REQUIRE(matched);
      REQUIRE(stack.currentIndex() == command + 1);
      stack.undo(); REQUIRE(interval.processes.size() == initialProcesses);
      stack.redo(); REQUIRE(interval.processes.size() == initialProcesses + 1);
      const auto saved = score::test::save_as_json(*doc);
      CHECK(saved.contains(R"("Book01 0.1x0.2x0.3")"));
      CHECK(saved.contains("/Book01 0.1x0.2x0.3.glb"));
    }
    else
#endif
    {
      QString delivered;
      commitRow(*rows, "glb", delivered);
      waitForResult(panel, [&] { return !delivered.isEmpty(); });
      CHECK(delivered == file);
    }
    REQUIRE(QFile::exists(receipt));
    const auto& sources = ctx.interfaces<Library::ContentSourceList>();
    const auto source = std::find_if(sources.begin(), sources.end(), [](const auto& s) { return s.name() == "Objaverse"; });
    REQUIRE(source != sources.end());
    const auto credit = (*source).mediaCreditForFile(file, settings.getUserLibraryPath(), {});
    CHECK(credit.projectCopy);
    CHECK(credit.credit.contains(title + " by moyicat"));
    const auto local = rowMime(*rows);
    REQUIRE(local);
    CHECK(local->urls() == QList<QUrl>{QUrl::fromLocalFile(file)});
  });
}

TEST_CASE("Website-only providers cannot open a native acquisition session", "[discover][policy]")
{
  const auto old = qgetenv("SCORE_DISCOVER_WEBSITE_ONLY");
  auto restore = qScopeGuard([&] {
    if(old.isNull()) qunsetenv("SCORE_DISCOVER_WEBSITE_ONLY");
    else qputenv("SCORE_DISCOVER_WEBSITE_ONLY", old);
  });
  qputenv("SCORE_DISCOVER_WEBSITE_ONLY", "www.metmuseum.org");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* overview = selectSource(ctx, "The Met");
    REQUIRE(overview);
    auto* action = overview->template findChild<QPushButton*>("browseDiscoverSelection");
    REQUIRE(action);
    DesktopHandoff desktop;
    action->click();
    CHECK(desktop.url == QUrl{"https://www.metmuseum.org/"});
    auto* rows = overview->findChild<QListWidget*>("discoverResults");
    REQUIRE(rows);
    CHECK_FALSE(rows->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
    CHECK_FALSE(overview->parentWidget()->template findChild<QWidget*>("metCollectionBrowser"));
    // Native sources stay registered: disabling acquisition must not discard offline rights records.
    const auto& sources = ctx.template interfaces<Library::ContentSourceList>();
    CHECK(std::any_of(sources.begin(), sources.end(), [](const auto& source) { return source.homepage().host() == "www.metmuseum.org"; }));
  });
}

TEST_CASE("The Met can import a live eligible original and verify its offline credit", "[discover][met][live]")
{
  if(!qEnvironmentVariableIsSet("SCORE_TEST_LIVE_MET")) SKIP("Opt in with SCORE_TEST_LIVE_MET=1; uses the museum API and its image host.");
  QTemporaryDir temp;
  REQUIRE(temp.isValid());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Library::Settings::Model>();
    const QString oldRoot = settings.getRootPath();
    auto restore = qScopeGuard([&] { settings.setRootPath(oldRoot); });
    settings.setRootPath(temp.path());
    auto* overview = selectSource(ctx, "The Met");
    REQUIRE(overview);
    overview->window()->resize(1280, 900);
    overview->window()->show();
    auto* browser = overview->parentWidget()->findChild<QWidget*>("metCollectionBrowser");
    REQUIRE(browser);
    auto waitFor = [&](auto ready) { waitForResult(browser, ready); };
    browser->findChild<QLineEdit*>()->setText("https://www.metmuseum.org/art/collection/search/212157");
    browser->findChild<QPushButton*>("searchMetCollection")->click();
    auto* acquire = browser->findChild<QPushButton*>("importMetImage");
    waitFor([&] { return acquire->isEnabled(); });
    auto* results = browser->findChild<QListWidget*>("metArtworkResults");
    auto* preview = browser->findChild<QLabel*>("metArtworkPreview");
    REQUIRE(results);
    REQUIRE(preview);
    waitFor([&] { return results->currentItem() && !results->currentItem()->icon().isNull()
                         && !preview->pixmap().isNull(); });
    QString delivered;
    commitRow(*results, "jpg", delivered);
    waitFor([&] { return !delivered.isEmpty(); });
    QDirIterator images(settings.getUserLibraryPath(), {"*.jpg"}, QDir::Files, QDirIterator::Subdirectories);
    REQUIRE(images.hasNext());
    const auto file = images.next();
    CHECK(delivered == file);
    const auto local = rowMime(*results);
    REQUIRE(local);
    CHECK(local->urls() == QList<QUrl>{QUrl::fromLocalFile(file)});
    const auto& providers = ctx.interfaces<Library::ContentSourceList>();
    const auto it = std::find_if(providers.begin(), providers.end(), [](const auto& s) { return s.homepage().host() == "www.metmuseum.org"; });
    REQUIRE(it != providers.end());
    const auto credit = (*it).mediaCreditForFile(file, settings.getUserLibraryPath(), {});
    CHECK_FALSE(credit.sha256.isEmpty());
    CHECK(credit.credit.contains("212157"));
    CHECK(credit.projectCopy);
  });
}

TEST_CASE("A catalog search imports the selected real 3D asset and its verified credit", "[discover][mesh][live]")
{
  if(!qEnvironmentVariableIsSet("SCORE_TEST_LIVE_3D")) SKIP("Opt in with SCORE_TEST_LIVE_3D=1; downloads selected preview and small GLB");
  bool objaverse{};
  SECTION("ToxSam collection registry") { objaverse = false; }
  SECTION("Objaverse LVIS index") { objaverse = true; }
  QTemporaryDir temp; REQUIRE(temp.isValid());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Library::Settings::Model>();
    const QString old = settings.getRootPath();
    auto restore = qScopeGuard([&] { settings.setRootPath(old); });
    settings.setRootPath(temp.path());
    const QString provider = objaverse ? QStringLiteral("Objaverse") : QStringLiteral("ToxSam");
    auto* overview = selectSource(ctx, provider);
    REQUIRE(overview);
    overview->window()->resize(1280, 900);
    overview->window()->show();
    auto* panel = overview->parentWidget();
    auto* query = panel->findChild<QLineEdit*>(objaverse ? "objaverseQuery" : "toxSamQuery");
    auto* rows = panel->findChild<QListWidget*>(objaverse ? "objaverseResults" : "toxSamResults");
    auto* preview = panel->findChild<QLabel*>(objaverse ? "objaversePreview" : "toxSamPreview");
    auto* acquire = panel->findChild<QPushButton*>(objaverse ? "importObjaverseModel" : "importToxSamModel");
    REQUIRE(query); REQUIRE(rows); REQUIRE(preview); REQUIRE(acquire);
    query->setText(objaverse ? "045b91b6257141d285c74a6bf1fceb9c" : "UpperLights02");
    QKeyEvent submit{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
    QCoreApplication::sendEvent(query, &submit);
    waitForResult(panel, [&] { return rows->count() == 1; });
    rows->setCurrentRow(0);
    waitForResult(panel, [&] { return acquire->isEnabled() && !preview->pixmap().isNull() && !rows->item(0)->icon().isNull(); });
    QString imported;
    commitRow(*rows, "glb", imported);
    waitForResult(panel, [&] { return !imported.isEmpty(); });
    const auto local = rowMime(*rows);
    REQUIRE(local);
    CHECK(local->urls() == QList<QUrl>{QUrl::fromLocalFile(imported)});
    QFile file{imported}; REQUIRE(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    CHECK(bytes.startsWith("glTF"));
    CHECK(bytes.size() == (objaverse ? 5864 : 1776));
    if(objaverse) CHECK(QFileInfo{imported}.fileName() == "Book01 0.1x0.2x0.3.glb");
    const auto& sources = ctx.interfaces<Library::ContentSourceList>();
    const auto source = std::find_if(sources.begin(), sources.end(), [&](const auto& s) { return s.name().startsWith(provider); });
    REQUIRE(source != sources.end());
    const auto credit = (*source).mediaCreditForFile(imported, settings.getUserLibraryPath(), {});
    CHECK(credit.sha256 == QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    CHECK(credit.credit.contains(objaverse ? "moyicat" : "Polygonal Mind", Qt::CaseInsensitive));
  });
}
