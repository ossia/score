// The notifications in the corner of the main window, in place of message boxes.
#include <Audio/AudioApplicationPlugin.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/widgets/MessageBox.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/document/Document.hpp>
#include <core/view/NotificationStack.hpp>
#include <core/view/Window.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/detail/algorithms.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QThread>

#include <memory>
#include <set>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>

namespace
{
QAbstractButton* button(QWidget& card, const QString& text)
{
  for(auto b : card.findChildren<QAbstractButton*>())
    if(b->text() == text && !b->isHidden())
      return b;
  return nullptr;
}

QString title(QWidget& card)
{
  auto l = card.findChild<QLabel*>();
  return l ? l->text() : QString{};
}

void click(QWidget& w)
{
  score::test::mouseClick(w, w.rect().center());
  score::test::settle();
}
}

TEST_CASE("Notifications", "[integration][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    window->resize(1200, 900);
    window->show();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::settle();

    auto& all = score::Notifications::instance();
    all.clear();
    auto& corner = *window->centralDocumentWidget;
    score::NotificationStack stack{*window, corner};
    using Kind = score::NotificationKind;

    SECTION("A warning is a card in the corner, that takes nothing")
    {
      QLineEdit field{window};
      field.show();
      field.setFocus();
      const auto focus = QApplication::focusWidget();

      score::warning(window, "Something", "went wrong in /a/folder/with a file");
      score::test::settle();
      CHECK(!QApplication::activeModalWidget());
      CHECK(QApplication::focusWidget() == focus);

      const auto cards = stack.cards();
      REQUIRE(cards.size() == 1);
      CHECK(title(*cards[0]) == "Something");
      const QRect area{corner.mapTo(window, QPoint{}), corner.size()};
      CHECK(area.contains(cards[0]->geometry()));
      CHECK(area.right() - cards[0]->geometry().right() < 20);
      CHECK(area.bottom() - cards[0]->geometry().bottom() < 20);
      for(auto l : cards[0]->findChildren<QLabel*>())
        CHECK((l->isHidden() || l->height() >= l->heightForWidth(l->width())));

      // It follows the window
      window->resize(1000, 700);
      score::test::settle();
      const QRect smaller{corner.mapTo(window, QPoint{}), corner.size()};
      CHECK(smaller.contains(stack.cards()[0]->geometry()));

      auto close = button(*cards[0], "Close");
      REQUIRE(close);
      click(*close);
      CHECK(stack.cards().empty());
      REQUIRE(!all.history().empty());
      CHECK(all.history().back().title == "Something");
    }

    SECTION("Repeats are counted, an end replaces what was under way")
    {
      for(int i = 0; i < 3; i++)
        score::notify({.id = "a", .title = "Again", .kind = Kind::Error});
      REQUIRE(stack.cards().size() == 1);
      CHECK(title(*stack.cards()[0]).contains("3"));
      const auto same = ossia::count_if(
          all.history(), [](const auto& r) { return r.title == "Again"; });
      CHECK(same == 1);

      const auto records = all.history().size();
      score::notify({.id = "b", .title = "Working", .progress = 0.2, .kind = Kind::Progress});
      score::notify({.id = "b", .title = "Working", .progress = 0.7, .kind = Kind::Progress});
      CHECK(all.history().size() == records);
      score::notify({.id = "b", .title = "Done", .kind = Kind::Information});
      REQUIRE(stack.cards().size() == 2);
      CHECK(title(*stack.cards()[0]) == "Done");
      CHECK(all.history().size() == records + 1);

      score::dismissNotification("a");
      REQUIRE(stack.cards().size() == 1);
      CHECK(title(*stack.cards()[0]) == "Done");
    }

    SECTION("Links")
    {
      int runs = 0;
      score::notify(
          {.id = "e", .title = "Error", .actions = {{"Fix it", [&] { runs++; }}},
           .kind = Kind::Error});
      score::notify(
          {.id = "w", .title = "Warning", .actions = {{"Look", [&] { runs++; }}},
           .kind = Kind::Warning});
      score::test::settle();
      REQUIRE(stack.cards().size() == 2);
      auto look = button(*stack.cards()[0], "Look");
      auto fix = button(*stack.cards()[1], "Fix it");
      REQUIRE(look);
      REQUIRE(fix);
      click(*look);
      CHECK(runs == 1);
      click(*fix);
      CHECK(runs == 2);
      // The error is there until something solves it
      REQUIRE(stack.cards().size() == 1);
      CHECK(title(*stack.cards()[0]) == "Error");
    }

    SECTION("Errors stay, the others go")
    {
      stack.setTimeScale(0.02);
      score::notify({.id = "e", .title = "Error", .kind = Kind::Error});
      score::notify({.id = "p", .title = "Progress", .kind = Kind::Progress});
      score::notify({.id = "w", .title = "Warning", .kind = Kind::Warning});
      score::notify({.id = "i", .title = "Information", .kind = Kind::Information});
      CHECK(score::test::wait_until([&] { return all.active().size() == 2; }, 5000));
      score::test::run_events_for(1000);
      REQUIRE(all.active().size() == 2);
      CHECK(all.active()[0].content.id == "e");
      CHECK(all.active()[1].content.id == "p");
    }

    SECTION("Three at most, the errors first")
    {
      score::notify({.id = "e", .title = "Error", .kind = Kind::Error});
      for(int i = 0; i < 4; i++)
        score::notify(
            {.title = QStringLiteral("Warning %1").arg(i), .kind = Kind::Warning});
      score::test::settle();
      REQUIRE(stack.cards().size() == 3);
      CHECK(title(*stack.cards()[2]) == "Error");
      CHECK(title(*stack.cards()[0]) == "Warning 3");
      for(std::size_t i = 1; i < 3; i++)
        CHECK(!stack.cards()[i]->geometry().intersects(stack.cards()[i - 1]->geometry()));

      auto more = window->findChild<QWidget*>("NotificationMore");
      REQUIRE(more);
      CHECK(more->isVisible());
      REQUIRE(more->findChild<QAbstractButton*>());
      click(*more->findChild<QAbstractButton*>());
      CHECK(stack.cards().size() == 5);
      CHECK(!more->isVisible());
    }

    SECTION("In a low window, those without a place take turns")
    {
      window->resize(1200, 420);
      score::test::settle();
      for(int i = 0; i < 20; i++)
        score::notify(
            {.id = QString::number(i),
             .title = QStringLiteral("Error %1").arg(i),
             .kind = Kind::Error});
      score::test::settle();
      auto more = window->findChild<QWidget*>("NotificationMore");
      REQUIRE(more);
      REQUIRE(more->findChild<QAbstractButton*>());
      std::set<QString> seen;
      for(int i = 0; i < 20 && seen.size() < 20; i++)
      {
        for(auto* c : stack.cards())
          seen.insert(title(*c));
        REQUIRE(more->isVisible());
        click(*more->findChild<QAbstractButton*>());
      }
      CHECK(seen.size() == 20);
      window->resize(1200, 900);
      score::test::settle();
    }

    SECTION("Above what covers the window")
    {
      score::notify({.id = "e", .title = "Error", .kind = Kind::Error});
      QWidget cover{window};
      cover.setGeometry(window->rect());
      cover.show();
      score::test::run_events_for(500);
      REQUIRE(stack.cards().size() == 1);
      auto& card = *stack.cards()[0];
      CHECK(window->childAt(card.geometry().center()) != &cover);
    }

    SECTION("From another thread")
    {
      std::unique_ptr<QThread> t{QThread::create(
          [] { score::notify({.id = "t", .title = "Threaded", .kind = Kind::Error}); })};
      t->start();
      REQUIRE(t->wait());
      CHECK(score::test::wait_until([&] { return stack.cards().size() == 1; }, 5000));
    }

    SECTION("The devices of each document have their own errors")
    {
      auto other = score::test::new_document(ctx);
      REQUIRE(other);
      all.clear();
      Device::DeviceSettings unknown;
      unknown.name = "Synth";
      const Device::Node node{unknown, nullptr};
      for(auto* d : {doc, other})
        d->context().plugin<Explorer::DeviceDocumentPlugin>().loadDeviceFromNode(node);
      score::test::settle();
      CHECK(all.active().size() == 2);

      // Those of a document go with it
      ctx.docManager.forceCloseDocument(ctx, *other);
      score::test::settle();
      CHECK(all.active().size() == 1);
    }

    SECTION("Restarting the sound removes its error")
    {
      auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
      REQUIRE(score::test::wait_until([&] { return bool(audio.audio); }, 10000));
      audio.notifyEngineError("The sound stopped", "For a test");
      score::test::settle();
      REQUIRE(stack.cards().size() == 1);
      CHECK(button(*stack.cards()[0], "Audio settings"));
      auto restart = button(*stack.cards()[0], "Restart audio");
      REQUIRE(restart);
      click(*restart);
      CHECK(score::test::wait_until([&] { return stack.cards().empty(); }, 10000));
      CHECK(audio.audio);
    }

    all.clear();
  });
}
