// The document toolbars show their actions with the views they apply to: the
// timeline's edition tools in a column beside it, the view toggles in the
// document's header, nothing of them in the window's top-left corner. Record
// playback goes with the transport.

#include <Scenario/Application/Menus/TransportDisplay.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/actions/Toolbar.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ControlWidgets.hpp>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAction>
#include <QFontMetrics>
#include <QApplication>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QTabBar>
#include <QToolBar>
#include <QTimer>
#include <QRegularExpression>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>

namespace
{
//! The header's button for the action of that text, or nullptr
QToolButton* headerButton(score::CentralViewStack& views, const QString& text)
{
  if(!views.toolsWidget())
    return nullptr;
  for(auto btn : views.toolsWidget()->findChildren<QToolButton*>())
    if(btn->defaultAction() && btn->defaultAction()->text() == text)
      return btn;
  return nullptr;
}

bool shown(QToolButton* btn)
{
  return btn && btn->isVisible();
}

QAction* columnAction(QToolBar& column, const QString& text)
{
  for(auto act : column.actions())
    if(act->text() == text)
      return act;
  return nullptr;
}
}

TEST_CASE(
    "The document's tools show with the views they apply to",
    "[integration][gui][views]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    window->resize(1400, 900);
    window->show();
    score::test::settle();

    auto& p
        = *score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    auto& views = doc->view()->centralViews();
    auto& column = p.view().timelineTools();

    // The window's corner holds no score tool any more
    CHECK(window->topleftToolbar->isHidden());

    const QString cables = "&Show cables";
    const QString musical = "Enable musical mode";
    const QString probes = "Show port previews on hover";
    const QString previews = "Show shader previews";

    SECTION("Timeline")
    {
      REQUIRE(!p.isNodal());
      CHECK(column.isVisible());
      for(auto tool :
          {"Tool &Select", "Tool &Create", "Tool &Play", "&Lock", "&Scale mode"})
      {
        auto act = columnAction(column, tool);
        INFO(tool);
        REQUIRE(act);
        CHECK(column.widgetForAction(act)->isVisible());
      }
      CHECK(shown(headerButton(views, cables)));
      CHECK(shown(headerButton(views, musical)));
      CHECK(shown(headerButton(views, probes)));
      // The library's and the inspector's: not a button of their own, in the
      // menu of the port previews'
      CHECK(!headerButton(views, previews));
      {
        auto probe = headerButton(views, probes);
        CHECK(probe->popupMode() == QToolButton::MenuButtonPopup);
        auto menu = probe->defaultAction()->menu();
        REQUIRE(menu);
        CHECK(ossia::any_of(menu->actions(), [&](QAction* a) {
          return a->text() == previews;
        }));
      }

      // A tool that does not apply to what is focused is greyed, in place
      auto create = columnAction(column, "Tool &Create");
      const QPoint before = column.widgetForAction(create)->pos();
      create->setEnabled(false);
      score::test::settle();
      CHECK(column.widgetForAction(create)->isVisible());
      CHECK(column.widgetForAction(create)->pos() == before);
      create->setEnabled(true);
    }

    SECTION("Nodes")
    {
      auto& bar = *views.findChild<QTabBar*>("CentralViewTabs");
      auto& canvas = p.view().view();
      const QPoint selector = bar.mapTo(window, QPoint{});
      const QPoint probe = headerButton(views, probes)->mapTo(window, QPoint{});
      const QPoint origin = canvas.mapTo(window, QPoint{});
      CHECK(p.view().zoomTools().isVisible());
      p.setNodalMode(true);
      score::test::settle();
      CHECK(!column.isVisible());
      // The zoom stays in the same column: the canvas starts at the same x
      // (the rulers above it are the timeline's)
      CHECK(p.view().zoomTools().isVisible());
      CHECK(canvas.mapTo(window, QPoint{}).x() == origin.x());
      CHECK(shown(headerButton(views, cables)));
      // Some nodes follow the tempo too
      CHECK(shown(headerButton(views, musical)));
      // Nothing in the header moves when switching
      CHECK(bar.mapTo(window, QPoint{}) == selector);
      CHECK(headerButton(views, probes)->mapTo(window, QPoint{}) == probe);
      CHECK(shown(headerButton(views, probes)));

      p.setNodalMode(false);
      score::test::settle();
      CHECK(column.isVisible());
      CHECK(shown(headerButton(views, musical)));
    }

    SECTION("Another view")
    {
      QPointer<QWidget> code = new QWidget;
      code->setAttribute(Qt::WA_DeleteOnClose);
      const QPoint probe = headerButton(views, probes)->mapTo(window, QPoint{});
      views.addView(code, "Code");
      views.showView(code);
      score::test::settle();
      CHECK(headerButton(views, probes)->mapTo(window, QPoint{}) == probe);
      CHECK(!column.isVisible());
      CHECK(!shown(headerButton(views, cables)));
      CHECK(!shown(headerButton(views, musical)));
      CHECK(!shown(headerButton(views, probes)));

      views.showView(views.mainView());
      score::test::settle();
      CHECK(column.isVisible());
      CHECK(shown(headerButton(views, cables)));
      code->close();
    }

    SECTION("The playing controls are flush left, the tempo keeps its digits")
    {
      window->resize(1280, 800);
      score::test::settle();
      QWidget* speed{};
      QToolBar* transport{};
      for(auto bar : window->transportBar->findChildren<QToolBar*>())
        for(auto act : bar->actions())
          if(act->text() == "&Stop")
            transport = bar;
      REQUIRE(transport);
      for(auto w : window->transportBar->findChildren<QWidget*>("SpeedSlider"))
        speed = w;
      REQUIRE(speed);
      CHECK(transport->mapTo(window->transportBar, QPoint{}).x() < transport->height());
      // Room for "999.9" in the slider, whatever the window's width
      const QFontMetrics fm{score::Skin::instance().SliderFont};
      CHECK(speed->width() > fm.horizontalAdvance("999.9"));
    }

    SECTION("Their shortcuts work in the whole window")
    {
      for(auto act : column.actions())
        if(!act->isSeparator())
          CHECK(window->actions().contains(act));
    }

    SECTION("Record playback is with the transport, by the other recording buttons")
    {
      QToolBar* transport{};
      QToolBar* recording{};
      for(auto bar : window->transportBar->findChildren<QToolBar*>())
        for(auto act : bar->actions())
        {
          if(act->text() == "Record playback")
            recording = bar;
          if(act->text() == "&Stop")
            transport = bar;
        }
      REQUIRE(recording);
      REQUIRE(transport);
      CHECK(!columnAction(column, "Record playback"));
      // In the group of the playing controls, not across the strip: the
      // toolbar on its left is a gap away
      int left = -1;
      for(auto bar : window->transportBar->findChildren<QToolBar*>())
        if(bar->isVisible() && bar->geometry().right() < recording->geometry().left())
          left = std::max(left, bar->geometry().right());
      REQUIRE(left >= transport->geometry().right());
      CHECK(recording->geometry().left() - left < recording->height());
    }

    SECTION("No transport toolbar hides buttons behind a >>, even narrow")
    {
      window->resize(1280, 800);
      score::test::settle();
      for(auto bar : window->transportBar->findChildren<QToolBar*>())
      {
        INFO(bar->windowTitle().toStdString());
        auto ext = bar->findChild<QToolButton*>("qt_toolbar_ext_button");
        CHECK((!ext || !ext->isVisible()));
      }
    }

    SECTION("The panel buttons that do not fit are listed behind the edge's ⋮")
    {
      // Named, in a short window: the left edge's column runs out of room
      REQUIRE(window->showPanelNames);
      window->showPanelNames->setChecked(true);
      window->resize(1280, 360);
      score::test::settle();
      QToolButton* more{};
      for(auto b : window->findChildren<QToolButton*>("qt_toolbar_ext_button"))
        if(b->isVisible() && b->mapTo(window, QPoint{}).x() < 60)
          more = b;
      REQUIRE(more);
      // Not shown as unavailable: something is behind it
      CHECK(more->isEnabled());

      QStringList listed;
      QToolButton* picked{};
      QTimer poll;
      poll.setInterval(20);
      QObject::connect(&poll, &QTimer::timeout, [&] {
        auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if(!menu)
          return;
        poll.stop();
        for(auto act : menu->actions())
          listed.push_back(act->text());
        // The last one: the panel the edge has least room for
        auto act = menu->actions().last();
        for(auto b : more->parentWidget()->findChildren<QToolButton*>())
          if(b != more && b->toolTip() == act->text())
            picked = b;
        menu->close();
        act->trigger();
      });
      poll.start();
      const QPoint at = more->rect().center();
      QMouseEvent press{
          QEvent::MouseButtonPress, QPointF(at), more->mapToGlobal(QPointF(at)),
          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(more, &press);
      score::test::settle();
      INFO(listed.join(" | ").toStdString());
      REQUIRE(!listed.isEmpty());
      // Only the ones out of sight
      REQUIRE(picked);
      CHECK(!more->parentWidget()->rect().contains(picked->geometry()));
      // Picked: its panel shows
      CHECK(picked->isChecked());

      window->showPanelNames->setChecked(false);
    }

    SECTION("The engine button opens a menu with the engine's state and the restart")
    {
      QAction* engine{};
      QToolButton* button{};
      for(auto bar : window->transportBar->findChildren<QToolBar*>())
        for(auto act : bar->actions())
          if(act->objectName() == "AudioEngine")
          {
            engine = act;
            button = qobject_cast<QToolButton*>(bar->widgetForAction(act));
          }
      REQUIRE(engine);
      REQUIRE(button);
      REQUIRE(engine->menu());
      CHECK(button->popupMode() == QToolButton::InstantPopup);

      // Opened as a click does; what it lists, taken while it is shown
      const auto open = [&](const QString& pick = {}) {
        QStringList shown;
        bool status = false;
        QTimer poll;
        poll.setInterval(20);
        QObject::connect(&poll, &QTimer::timeout, [&] {
          auto menu = engine->menu();
          if(!menu->isVisible())
            return;
          poll.stop();
          const auto acts = menu->actions();
          // The engine's state first, to read, not to click
          status = !acts.isEmpty() && !acts.front()->isEnabled();
          for(auto act : acts)
          {
            shown.push_back(act->text());
            if(!pick.isEmpty() && act->text() == pick)
            {
              menu->close();
              act->trigger();
              return;
            }
          }
          menu->close();
        });
        poll.start();
        // What a click on it does; returns when the menu closes
        button->showMenu();
        score::test::settle();
        CHECK(status);
        return shown;
      };
      static const QRegularExpression running{QStringLiteral(R"(^\d+ Hz, \d+ frames$)")};
      const auto runs = [](const QStringList& shown) {
        return !shown.isEmpty() && running.match(shown.front()).hasMatch();
      };

      const auto first = open();
      INFO(first.join(" | ").toStdString());
      REQUIRE(!first.isEmpty());
      CHECK((runs(first) || first.front() == "Stopped"));
      CHECK(first.contains("Restart Audio"));

      // The restart from there: the engine runs after it
      open("Restart Audio");
      CHECK(score::test::wait_until([&] { return runs(open()); }, 10000));
      // Nothing written beside the volume any more: it is in the menu
      for(auto label : window->transportBar->findChildren<QLabel*>())
        CHECK(!label->isVisible());
    }

    SECTION("A pixel skin's clock has its second line in its own small font")
    {
      Scenario::TransportDisplay* display{};
      for(auto w : window->findChildren<QWidget*>())
        if((display = dynamic_cast<Scenario::TransportDisplay*>(w)))
          break;
      REQUIRE(display);
      auto& skin = score::Skin::instance();
      const auto load = [&](const char* path) {
        QFile f{QString::fromUtf8(path)};
        REQUIRE(f.open(QFile::ReadOnly));
        skin.load(QJsonDocument::fromJson(f.readAll()).object());
        score::test::settle();
      };
      // Not the clock's font at half its size, which a pixel font draws
      // as a blur of its own pixels
      load(":/skin/GalmuriMonoSkin.json");
      REQUIRE(skin.TimecodeFont.styleStrategy() & QFont::NoAntialias);
      CHECK(display->smallFont().family() == skin.MonoFontSmall.family());
      CHECK(display->smallFont().pixelSize() == skin.MonoFontSmall.pixelSize());
      load(":/skin/DefaultSkin.json");
      CHECK(display->smallFont().family() == skin.TimecodeFont.family());
    }

    SECTION("Musical mode is also in the time display's menu")
    {
      // The first entry; the others (the metronome's) need the display
      auto& entries = Scenario::TransportDisplay::menuEntries();
      REQUIRE(!entries.empty());
      QMenu menu;
      entries.front()(menu);
      REQUIRE(!menu.actions().empty());
      CHECK(menu.actions().front()->text() == musical);
      CHECK(menu.actions().front()->isCheckable());
    }

    SECTION("The transport's tempo sets the score's speed")
    {
      // Found by its name: the recording buttons come after it in the strip
      Scenario::SpeedWidget* tempo{};
      for(auto w : window->transportBar->findChildren<QWidget*>("SpeedSlider"))
        if((tempo = dynamic_cast<Scenario::SpeedWidget*>(w)))
          break;
      REQUIRE(tempo);
      score::SpeedSlider* slider{};
      for(auto w : tempo->findChildren<QWidget*>())
        if((slider = dynamic_cast<score::SpeedSlider*>(w)))
          break;
      REQUIRE(slider);
      auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
      slider->setSpeed(2.);
      score::test::settle();
      CHECK(root.duration.speed() == 2.);
      slider->setSpeed(1.);
      score::test::settle();
      CHECK(root.duration.speed() == 1.);
      slider->sliderReleased();

      // One undo step a gesture
      auto& stack = doc->commandStack();
      const int index = stack.currentIndex();
      const auto mouse = [&](QEvent::Type type, double at, Qt::MouseButton button) {
        const QPointF pos{slider->width() * at, slider->height() / 2.};
        QMouseEvent e{
            type, pos, slider->mapToGlobal(pos), button,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier};
        QApplication::sendEvent(slider, &e);
      };
      mouse(QEvent::MouseButtonPress, 0.5, Qt::LeftButton);
      for(double at : {0.55, 0.6, 0.65, 0.7})
        mouse(QEvent::MouseMove, at, Qt::LeftButton);
      mouse(QEvent::MouseButtonRelease, 0.7, Qt::LeftButton);
      const double dragged = root.duration.speed();
      CHECK(dragged > 1.5);
      CHECK(stack.currentIndex() == index + 1);
      stack.undo();
      CHECK(root.duration.speed() == 1.);
      CHECK(slider->speed() == 1.);
      stack.redo();
      CHECK(root.duration.speed() == dragged);

      mouse(QEvent::MouseButtonDblClick, 0.7, Qt::LeftButton);
      CHECK(root.duration.speed() == 1.);
      CHECK(stack.currentIndex() == index + 2);
      stack.undo();
      CHECK(root.duration.speed() == dragged);
      stack.undo();
    }
  });
}
