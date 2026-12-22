// The tabs of the open documents: the file's name rather than its path,
// "Untitled" numbered for those never saved, a dot while there are changes to
// save, the current one underlined, a button for a new document, and
// Ctrl+Tab / Ctrl+Shift+Tab to go through them.

#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/Window.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <score/model/Skin.hpp>

#include <QAction>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

TEST_CASE("The documents' tabs", "[integration][gui][documents]")
{
  // The tabs over the documents: HeaderBarTest has the ones in the header
  qputenv("SCORE_WINDOW_FRAME", "system");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    window->resize(1400, 900);
    window->show();

    auto a = score::test::new_document(ctx);
    auto b = score::test::new_document(ctx);
    REQUIRE(a);
    REQUIRE(b);
    score::test::settle();
    auto& tabs = *window->centralTabs;
    const int ia = tabs.indexOf(a->view()->widget());
    const int ib = tabs.indexOf(b->view()->widget());
    REQUIRE(ia != -1);
    REQUIRE(ib != -1);

    SECTION("Their text in the colours of the skin chosen")
    {
      const auto read = [](const char* path) {
        QFile f{QString::fromUtf8(path)};
        REQUIRE(f.open(QFile::ReadOnly));
        return QJsonDocument::fromJson(f.readAll()).object();
      };
      auto& bar = *tabs.tabBar();
      const auto expected = [&](int i) {
        const auto& pal = bar.palette();
        return i == bar.currentIndex() ? pal.color(QPalette::HighlightedText)
                                       : pal.color(QPalette::WindowText).darker(130);
      };
      auto& skin = score::Skin::instance();
      for(const char* path : {":/skin/CatppuccinLatteSkin.json", ":/skin/DefaultSkin.json"})
      {
        CAPTURE(path);
        const QColor before = bar.tabTextColor(ia == bar.currentIndex() ? ib : ia);
        skin.load(read(path));
        score::test::settle();
        for(int i : {ia, ib})
          CHECK(bar.tabTextColor(i) == expected(i));
        CHECK(bar.tabTextColor(ia == bar.currentIndex() ? ib : ia) != before);
      }
    }

    SECTION("The file's name, the path in the tooltip")
    {
      a->metadata().setFileName("/some/folder/My piece.score");
      score::test::settle();
      CHECK(tabs.tabText(ia) == "My piece");
      CHECK(tabs.tabToolTip(ia).endsWith("My piece.score"));
      CHECK(tabs.tabToolTip(ia).contains("folder"));
    }

    SECTION("Documents never saved: Untitled, numbered")
    {
      // Named Untitled.<random>, without a folder: not "Untitled — ."
      a->metadata().setFileName("Untitled.taft71");
      b->metadata().setFileName("Untitled.berg36");
      score::test::settle();
      // Other documents may be open before these: numbered in the tabs' order
      const int first = std::min(ia, ib), second = std::max(ia, ib);
      CHECK(tabs.tabText(first).startsWith("Untitled"));
      CHECK(tabs.tabText(second).startsWith("Untitled "));
      CHECK(tabs.tabText(first) != tabs.tabText(second));
      CHECK(!tabs.tabText(first).contains(QChar(0x2014)));
      CHECK(!tabs.tabText(second).contains(QChar(0x2014)));
      b->metadata().setFileName("/some/folder/Untitled.score");
      score::test::settle();
      CHECK(tabs.tabText(ia) == "Untitled");
      CHECK(tabs.tabText(ib) == "Untitled");
    }

    SECTION("Two files of the same name show their folder")
    {
      a->metadata().setFileName("/some/a/show.score");
      b->metadata().setFileName("/some/b/show.score");
      score::test::settle();
      CHECK(tabs.tabText(ia) == QStringLiteral("show \u2014 a"));
      CHECK(tabs.tabText(ib) == QStringLiteral("show \u2014 b"));
      b->metadata().setFileName("/some/b/other.score");
      score::test::settle();
      CHECK(tabs.tabText(ia) == "show");
      CHECK(tabs.tabText(ib) == "other");
    }

    SECTION("A dot while there are changes to save")
    {
      // Drawn in a slot of its own: the name and the width do not change
      auto bar = tabs.tabBar();
      const QString clean = tabs.tabText(ia);
      const int width = bar->tabRect(ia).width();
      CHECK(!bar->tabData(ia).toBool());

      auto& scenar = score::test::base_scenario(*a);
      CommandDispatcher<>{a->context().commandStack}.submit(
          new Scenario::Command::CreateInterval_State_Event_TimeSync{
              scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3,
              false});
      score::test::settle();
      CHECK(bar->tabData(ia).toBool());
      CHECK(tabs.tabText(ia) == clean);
      CHECK(bar->tabRect(ia).width() == width);
      // The other document is untouched
      CHECK(!bar->tabData(ib).toBool());

      a->commandStack().undo();
      score::test::settle();
      CHECK(!bar->tabData(ia).toBool());
    }

    SECTION("Ctrl+Tab and Ctrl+Shift+Tab go through the documents")
    {
      REQUIRE(window->nextDocument);
      CHECK(window->nextDocument->shortcut() == QKeySequence(QKeySequence::NextChild));
      CHECK(
          window->previousDocument->shortcut()
          == QKeySequence(QKeySequence::PreviousChild));
      tabs.setCurrentIndex(ia);
      score::test::settle();
      window->nextDocument->trigger();
      score::test::settle();
      CHECK(tabs.currentIndex() == ib);
      CHECK(ctx.docManager.currentDocument() == b);
      window->previousDocument->trigger();
      score::test::settle();
      CHECK(tabs.currentIndex() == ia);
      CHECK(ctx.docManager.currentDocument() == a);
    }

    SECTION("The + button makes a new document")
    {
      auto plus = window->findChild<QToolButton*>("NewDocumentButton");
      REQUIRE(plus);
      CHECK(plus->isVisible());
      // Right after the last tab
      auto bar = tabs.tabBar();
      const int lastRight
          = bar->mapTo(&tabs, bar->tabRect(bar->count() - 1).topRight()).x();
      CHECK(plus->mapTo(&tabs, QPoint{}).x() - lastRight >= 0);
      CHECK(plus->mapTo(&tabs, QPoint{}).x() - lastRight < plus->width());
      const auto before = ctx.docManager.documents().size();
      score::test::mouseClick(*plus, plus->rect().center());
      score::test::settle();
      CHECK(ctx.docManager.documents().size() == before + 1);
      CHECK(tabs.count() == int(before) + 1);
    }

    SECTION("The + stays in a narrow window with many documents")
    {
      for(int i = 0; i < 4; i++)
        REQUIRE(score::test::new_document(ctx));
      window->resize(1024, 700);
      score::test::settle();
      auto plus = window->findChild<QToolButton*>("NewDocumentButton");
      REQUIRE(plus);
      CHECK(plus->isVisible());
      CHECK(plus->mapTo(&tabs, QPoint{}).x() + plus->width() <= tabs.width());
    }

    SECTION("No row of tabs for a single document")
    {
      CHECK(tabs.tabBar()->isVisible());
      score::test::close_all_documents(ctx);
      auto only = score::test::new_document(ctx);
      REQUIRE(only);
      score::test::settle();
      CHECK(tabs.count() == 1);
      CHECK(!tabs.tabBar()->isVisible());
    }

        SECTION("The current document's name is underlined in the accent")
    {
      // As the shown mode: under the name, not an edge on top of the tab
      auto bar = tabs.tabBar();
      tabs.setCurrentIndex(ia);
      score::test::settle();
      const QImage img = bar->grab().toImage();
      const qreal dpr = img.devicePixelRatio();
      const QRect r = bar->tabRect(ia);
      const QColor acc = score::accent(bar->palette());
      const auto accentRows = [&](int y0, int y1) {
        int n = 0;
        for(int y = y0; y < y1; y++)
          for(int x = r.left(); x < r.right(); x++)
            if(img.pixelColor(int(x * dpr), int(y * dpr)) == acc)
            {
              n++;
              break;
            }
        return n;
      };
      CHECK(accentRows(r.top(), r.top() + r.height() / 3) == 0);
      CHECK(accentRows(r.center().y(), r.bottom()) == 2);
    }
  });
}
