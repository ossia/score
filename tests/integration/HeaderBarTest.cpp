// The window's own header: the documents' tabs in it, the menus and the
// window's buttons.
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/HeaderBar.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPixmap>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QWindow>

#include "StartScreen.hpp"

#include <cmath>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::StartScreen)
W_OBJECT_IMPL(score::InteractiveLabel)

Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(
    QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
    const QString& text = QString(), bool autorep = false, ushort count = 1);

TEST_CASE("The documents in the window's header", "[integration][gui][documents]")
{
  qputenv("SCORE_WINDOW_FRAME", "integrated");
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(score::windowFrame() != score::WindowFrame::Integrated)
      SKIP("The system's frame on this platform");

    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    REQUIRE(window->headerBar);
    window->resize(1400, 900);
    window->show();

    auto a = score::test::new_document(ctx);
    auto b = score::test::new_document(ctx);
    REQUIRE(a);
    REQUIRE(b);
    score::test::settle();
    auto& documents = *window->centralTabs;
    auto& header = *window->headerBar;
    auto& tabs = header.tabs();
    const int ia = documents.indexOf(a->view()->widget());
    const int ib = documents.indexOf(b->view()->widget());
    REQUIRE(ia != -1);
    REQUIRE(ib != -1);

    SECTION("One row, at the top of the window")
    {
      // Up to the outline
      const int edge = window->contentsMargins().top();
      CHECK(edge <= 1);
      CHECK(header.mapTo(window, QPoint{}) == QPoint{edge, edge});
      CHECK(header.width() == window->width() - 2 * edge);
      CHECK(!documents.tabBar()->isVisible());
      for(int i : {ia, ib})
        CHECK(tabs.rect().contains(tabs.tabRect(i)));
      CHECK(!tabs.tabRect(ia).intersects(tabs.tabRect(ib)));
    }

    SECTION("A click shows the document")
    {
      for(int i : {ia, ib, ia})
      {
        score::test::mouseClick(tabs, tabs.tabRect(i).center());
        score::test::settle();
        CHECK(documents.currentIndex() == i);
        CHECK(ctx.docManager.currentDocument() == (i == ia ? a : b));
      }
    }

    SECTION("The cross closes its document, not the current one")
    {
      documents.setCurrentIndex(ib);
      score::test::settle();
      const auto before = ctx.docManager.documents().size();
      score::test::mouseClick(tabs, tabs.closeRect(ia).center());
      score::test::settle();
      CHECK(ctx.docManager.documents().size() == before - 1);
      CHECK(ctx.docManager.currentDocument() == b);
    }

    SECTION("The middle button closes a document from anywhere on its tab")
    {
      const auto before = ctx.docManager.documents().size();
      score::test::mouseClick(
          tabs, tabs.tabRect(ia).center(), Qt::MiddleButton);
      score::test::settle();
      CHECK(ctx.docManager.documents().size() == before - 1);
      CHECK(documents.indexOf(b->view()->widget()) != -1);
    }

    SECTION("The start screen covers the header too")
    {
      score::StartScreen screen{{}, window};
      screen.show();
      score::test::settle();
      const auto covered = [&] {
        const auto at = window->childAt(header.mapTo(window, header.rect().center()));
        return screen.geometry() == window->contentsRect() && at
               && (at == &screen || screen.isAncestorOf(at));
      };
      CHECK(covered());
      window->resize(1200, 800);
      score::test::settle();
      CHECK(covered());
      window->setWindowState(Qt::WindowMaximized);
      score::test::settle();
      CHECK(covered());
      window->setWindowState(Qt::WindowNoState);
      score::test::settle();
      CHECK(covered());
    }

    SECTION("The setting is what the next start reads")
    {
      auto& settings = ctx.settings<Scenario::Settings::Model>();
      const bool before = settings.getSystemTitleBar();
      for(bool system : {!before, before})
      {
        settings.setSystemTitleBar(system);
        CHECK(QSettings{}.value(score::systemTitleBarKey).toBool() == system);
      }
    }

    SECTION("A document with changes keeps the width of its tab")
    {
      const QRect clean = tabs.tabRect(ia);
      auto& scenar = score::test::base_scenario(*a);
      CommandDispatcher<>{a->context().commandStack}.submit(
          new Scenario::Command::CreateInterval_State_Event_TimeSync{
              scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3,
              false});
      score::test::settle();
      CHECK(documents.tabBar()->tabData(ia).toBool());
      CHECK(tabs.tabRect(ia) == clean);
      a->commandStack().undo();
    }

    SECTION("The + is after the last tab, and makes a document")
    {
      auto plus = window->findChild<QToolButton*>("NewDocumentButton");
      REQUIRE(plus);
      CHECK(plus->isVisible());
      const int n = documents.count();
      const int last = tabs.mapTo(&header, tabs.tabRect(n - 1).topRight()).x();
      CHECK(plus->x() > last);
      CHECK(plus->x() - last < plus->width());
      // As high as the tabs, and level with them
      const QRect tab{
          tabs.mapTo(&header, tabs.tabRect(0).topLeft()), tabs.tabRect(0).size()};
      CHECK(plus->y() == tab.y());
      CHECK(plus->height() == tab.height());
      // Its drawing too: as much of it above the middle as below
      const QImage img = plus->grab().toImage().convertToFormat(QImage::Format_RGB32);
      const auto ink = [&](int y) {
        int n = 0;
        for(int x = 0; x < img.width(); x++)
          n += img.pixel(x, y) != img.pixel(0, 0);
        return n;
      };
      for(int y = 0; y < img.height() / 2; y++)
        CHECK(ink(y) == ink(img.height() - 1 - y));
      score::test::mouseClick(*plus, plus->rect().center());
      score::test::settle();
      CHECK(documents.count() == n + 1);
    }

    SECTION("Many documents: the current one in view, room to move the window")
    {
      for(int i = 0; i < 12; i++)
        REQUIRE(score::test::new_document(ctx));
      window->resize(1024, 700);
      score::test::settle();
      for(int i : {0, documents.count() - 1})
      {
        documents.setCurrentIndex(i);
        score::test::settle();
        CHECK(tabs.rect().contains(tabs.tabRect(i)));
      }

      // Less narrow: all of them, smaller, and nothing to scroll
      window->resize(1800, 700);
      score::test::settle();
      if(window->width() == 1800)
      {
        for(int i = 0; i < documents.count(); i++)
          CHECK(tabs.rect().contains(tabs.tabRect(i)));
      }
      auto plus = window->findChild<QToolButton*>("NewDocumentButton");
      REQUIRE(plus);
      CHECK(!header.childAt(plus->geometry().right() + 12, header.height() / 2));
    }

    SECTION("A single document keeps its tab: it names the window")
    {
      score::test::close_all_documents(ctx);
      REQUIRE(score::test::new_document(ctx));
      score::test::settle();
      REQUIRE(documents.count() == 1);
      CHECK(tabs.isVisible());
      CHECK(tabs.tabRect(0).width() > 0);
      CHECK(!documents.tabBar()->isVisible());
    }

#if !defined(__APPLE__)
    SECTION("The outline and the window's buttons follow its state")
    {
      const auto buttons = [&] {
        return ossia::count_if(
            header.findChildren<QToolButton*>("WindowButton"),
            [](auto b) { return b->isVisible(); });
      };
      const int normal = buttons();
      CHECK(normal >= 1);
      window->setWindowState(Qt::WindowMaximized);
      score::test::settle();
      CHECK(window->contentsMargins().isNull());
      CHECK(buttons() == normal);
      window->setWindowState(Qt::WindowFullScreen);
      score::test::settle();
      CHECK(window->contentsMargins().isNull());
      CHECK(buttons() == 0);
      window->setWindowState(Qt::WindowNoState);
      score::test::settle();
      CHECK(buttons() == normal);
      // An outline, unless the window manager tiles
      CHECK(window->contentsMargins().top() == (normal == 3 ? 1 : 0));
    }

    SECTION("The edges of the window resize it")
    {
      auto handle = window->windowHandle();
      REQUIRE(handle);
      const auto move = [&](QPoint pos) {
        score::test::mouseEvent(
            *window, QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton, {});
        // The cursor theme has its own drawings of the system's shapes
        const auto cursor = QGuiApplication::overrideCursor();
        return cursor ? std::pair{cursor->shape(), cursor->pixmap().toImage()}
                      : std::pair{Qt::ArrowCursor, QImage{}};
      };
      const int w = window->width(), h = window->height();
      const auto none = move({w / 2, h / 2});
      CHECK(!QGuiApplication::overrideCursor());
      const auto left = move({1, h / 2});
      CHECK(QGuiApplication::overrideCursor());
      const auto bottom = move({w / 2, h - 2});
      const auto topLeft = move({1, 1});
      const auto topRight = move({w - 2, 1});
      CHECK((left != none && bottom != none && topLeft != none && topRight != none));
      CHECK((left != bottom && left != topLeft && bottom != topLeft));
      CHECK((topLeft != topRight));
      CHECK((move({w - 2, h / 2}) == left));
      CHECK((move({w - 2, h - 2}) == topLeft));
      CHECK((move({1, h - 2}) == topRight));
      CHECK((move({w / 2, h / 2}) == none));
      CHECK(!QGuiApplication::overrideCursor());

      // Not under an open menu
      QMenu menu;
      menu.addAction("Entry");
      menu.popup(window->mapToGlobal(QPoint{100, 100}));
      CHECK((move({1, h / 2}) == none));
      menu.close();
    }

    SECTION("Each menu has its own letter")
    {
      QStringList letters;
      for(const auto* shortcut : header.findChildren<QShortcut*>())
        letters.push_back(shortcut->key().toString());
      REQUIRE(letters.size() >= 8);
      CHECK(letters.removeDuplicates() == 0);
    }

#if QT_CONFIG(accessibility)
    SECTION("Screen readers see the tabs, and are told of their changes")
    {
      static std::vector<std::pair<QAccessible::Event, QString>> told;
      static std::vector<QAccessible::Id> gone;
      struct Listen
      {
        QAccessible::UpdateHandler before = QAccessible::installUpdateHandler(
            [](QAccessibleEvent* e) {
          // What is on its way out cannot be asked anything
          if(e->type() == QAccessible::ObjectDestroyed)
          {
            gone.push_back(e->uniqueId());
            return;
          }
          auto* i = e->accessibleInterface();
          if(i && i->role() == QAccessible::PageTab)
            told.emplace_back(e->type(), i->text(QAccessible::Name));
        });
        bool active = QAccessible::isActive();
        Listen() { QAccessible::setActive(true); }
        ~Listen()
        {
          QAccessible::setActive(active);
          QAccessible::installUpdateHandler(before);
        }
      } listen;
      const auto heard = [](QAccessible::Event type, const QString& name) {
        return ossia::contains(told, std::pair{type, name});
      };

      auto* list = QAccessible::queryAccessibleInterface(&tabs);
      REQUIRE(list);
      CHECK(list->role() == QAccessible::PageTabList);
      REQUIRE(list->childCount() == documents.count());
      auto* ta = list->child(ia);
      auto* tb = list->child(ib);
      REQUIRE(ta);
      REQUIRE(tb);
      CHECK(list->child(documents.count()) == nullptr);
      CHECK(list->indexOfChild(tb) == ib);
      CHECK(ta->parent() == list);
      CHECK(ta->role() == QAccessible::PageTab);
      CHECK(ta->text(QAccessible::Name) == documents.tabText(ia));
      const QRect rb = tb->rect();
      CHECK(rb == QRect{tabs.mapToGlobal(tabs.tabRect(ib).topLeft()), tabs.tabRect(ib).size()});
      CHECK(list->childAt(rb.center().x(), rb.center().y()) == tb);

      // Shown by its action
      documents.setCurrentIndex(ib);
      CHECK(!ta->state().selected);
      CHECK(tb->state().selected);
      REQUIRE(ta->actionInterface());
      told.clear();
      ta->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
      CHECK(documents.currentIndex() == ia);
      CHECK(ta->state().selected);
      CHECK(heard(QAccessible::Selection, documents.tabText(ia)));

      // With changes to save
      auto& scenario = score::test::base_scenario(*a);
      CommandDispatcher<>{a->context().commandStack}.submit(
          new Scenario::Command::CreateInterval_State_Event_TimeSync{
              scenario, scenario.states.begin()->id(), TimeVal::fromMsecs(1000),
              0.5, false});
      score::test::settle();
      CHECK(ta->text(QAccessible::Name) == documents.tabText(ia) + '*');
      CHECK(heard(QAccessible::NameChanged, documents.tabText(ia) + '*'));
      a->commandStack().undo();
      score::test::settle();
      CHECK(ta->text(QAccessible::Name) == documents.tabText(ia));

      // Another one, then closed by its action: the others stay the same
      told.clear();
      auto c = score::test::new_document(ctx);
      REQUIRE(c);
      score::test::settle();
      const int ic = documents.indexOf(c->view()->widget());
      REQUIRE(list->childCount() == documents.count());
      // Its name can come after it
      CHECK(ossia::any_of(told, [](const auto& e) {
        return e.first == QAccessible::ObjectCreated;
      }));
      const QString name = documents.tabText(ic);
      CHECK(ossia::any_of(told, [&](const auto& e) { return e.second == name; }));
      auto* tc = list->child(ic);
      REQUIRE(tc->actionInterface()->actionNames().size() == 2);
      const auto id = QAccessible::uniqueId(tc);
      tc->actionInterface()->doAction(tc->actionInterface()->actionNames().back());
      score::test::settle();
      CHECK(list->childCount() == documents.count());
      CHECK(documents.indexOf(b->view()->widget()) == list->indexOfChild(tb));
      CHECK(tb->isValid());
      CHECK(ossia::contains(gone, id));
    }
#endif

    SECTION("The menus are in the header, their shortcuts still in the window")
    {
      REQUIRE(header.menuBar());
      CHECK(window->applicationMenuBar() == header.menuBar());
      REQUIRE(!header.menuBar()->actions().empty());
      {
        // Written in the bar or not, and not those of a widget that has not the focus
        auto menu = header.menuBar()->actions().front()->menu();
        REQUIRE(menu);
        QAction everywhere, inWidget;
        everywhere.setShortcut(QKeySequence{Qt::CTRL | Qt::ALT | Qt::Key_F11});
        inWidget.setShortcut(QKeySequence{Qt::CTRL | Qt::ALT | Qt::Key_F12});
        inWidget.setShortcutContext(Qt::WidgetWithChildrenShortcut);
        menu->addAction(&everywhere);
        menu->addAction(&inWidget);
        int pressed = 0, elsewhere = 0;
        QObject::connect(&everywhere, &QAction::triggered, [&] { pressed++; });
        QObject::connect(&inWidget, &QAction::triggered, [&] { elsewhere++; });
        const auto size = window->size();
        QLineEdit other{window};
        other.show();
        for(const int width : {1400, 700})
        {
          window->resize(width, 900);
          score::test::settle();
          window->activateWindow();
          other.setFocus();
          REQUIRE(score::test::wait_until([&] { return other.hasFocus(); }));
          for(const int k : {Qt::Key_F11, Qt::Key_F12})
            qt_sendShortcutOverrideEvent(
                &other, 0, k, Qt::ControlModifier | Qt::AltModifier);
          CHECK(pressed == (width == 1400 ? 1 : 2));
          CHECK(elsewhere == 0);
        }
        window->resize(size);
        score::test::settle();
      }
      auto button = window->findChild<QToolButton*>("ApplicationMenuButton");
      REQUIRE(button);
      CHECK(button->isVisible());

      // Closes what the button shows, and tells its entries
      const auto shown = [&] {
        QStringList names;
        QTimer::singleShot(0, button, [&names] {
          auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
          if(!menu)
            return;
          for(auto act : menu->actions())
            if(!act->isSeparator())
              names.push_back(act->text().remove('&'));
          menu->close();
        });
        score::test::mouseClick(*button, button->rect().center());
        score::test::settle();
        return names;
      };
      const QString file = header.menuBar()->actions().front()->text().remove('&');

      // Room for all: written in the bar, the help under the logo
      window->resize(1400, 900);
      score::test::settle();
      CHECK(!header.menusFolded());
      CHECK(header.menuBar()->isVisible());
      CHECK(header.menuBar()->geometry().right() < tabs.x());
      {
        // A line between them
        const QImage img = header.grab().toImage();
        const double dpr = img.devicePixelRatio();
        const int y = int(img.height() / 2);
        int lines = 0;
        for(int x = int((header.menuBar()->geometry().right() + 1) * dpr);
            x < int(tabs.x() * dpr); x++)
          lines += img.pixel(x, y) != img.pixel(x, int(3 * dpr));
        CHECK(lines >= 1);
        CHECK(lines <= int(std::ceil(dpr)));

        // In the middle: what is written before it is as far as the tabs. The
        // menu bar's own bottom line is a shade off the background: not writing
        const auto blank = [&](int x) {
          const int background = qGray(img.pixel(x, int(3 * dpr)));
          for(int y = int(8 * dpr); y < img.height() - int(8 * dpr); y++)
            if(std::abs(qGray(img.pixel(x, y)) - background) > 8)
              return false;
          return true;
        };
        const int tab = int(tabs.x() * dpr);
        int line = tab - 1;
        while(line > 0 && blank(line))
          line--;
        int name = line - int(std::ceil(dpr));
        while(name > 0 && blank(name))
          name--;
        CHECK(std::abs((tab - line) - (line - name)) <= int(std::ceil(2 * dpr)));
      }
      // The letters of the menus: the bar has its own
      const auto letters = [&] {
        return ossia::count_if(
            header.findChildren<QShortcut*>(Qt::FindDirectChildrenOnly),
            [](auto s) { return s->isEnabled(); });
      };
      const auto written = letters();
      const auto help = shown();
      CHECK(!help.empty());
      CHECK(!help.contains(file));

      // Many documents, a small window: all of them under the logo
      for(int i = 0; i < 4; i++)
        REQUIRE(score::test::new_document(ctx));
      window->resize(window->minimumSizeHint().width(), 700);
      score::test::settle();
      if(window->width() > 900)
        SKIP("The window does not get narrow enough here");
      CHECK(header.menusFolded());
      CHECK(!header.menuBar()->isVisible());
      const auto all = shown();
      CHECK(all.contains(file));
      CHECK(letters() > written);
      const auto key
          = QKeySequence::mnemonic(header.menuBar()->actions().front()->text());
      for(auto s : header.findChildren<QShortcut*>(Qt::FindDirectChildrenOnly))
        if(s->key() == key)
          s->activated();
      auto popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      CHECK(popup);
      CHECK((popup && popup->menuAction() == header.menuBar()->actions().front()));
      if(popup)
        popup->close();
      CHECK(all.size() == header.menuBar()->actions().size() + 1);
    }
#endif
  });
}
