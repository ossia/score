// Return in a field that has the focus ends the edit: it no longer reaches the
// transport's shortcut (Stop) of the document the field is in.

#include <Scenario/Application/ScenarioActions.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/graphics/widgets/QGraphicsLineEdit.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>

#include <core/document/DocumentView.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMainWindow>
#include <QSpinBox>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Mouse.hpp>

namespace
{
//! A key as the platform sends it: shortcuts first, then the key press
void key(QWidget& window, Qt::Key k)
{
  auto handle = window.windowHandle();
#if defined(Q_OS_MACOS)
  if(!QWindowSystemInterface::handleShortcutEvent(handle, 0, k, Qt::NoModifier, 0, 0, 0))
#endif
    QWindowSystemInterface::handleKeyEvent(handle, QEvent::KeyPress, k, Qt::NoModifier);
  QWindowSystemInterface::handleKeyEvent(handle, QEvent::KeyRelease, k, Qt::NoModifier);
  QWindowSystemInterface::flushWindowSystemEvents();
  QApplication::processEvents();
}

void focus(QWidget& w)
{
  w.setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
}
}

TEST_CASE(
    "Single-line editors: Return ends the edit instead of stopping the transport",
    "[widgets][shortcuts]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(ctx.mainWindow);
    auto& window = *ctx.mainWindow;
    if(!score::test::showAndActivate(window))
      SKIP("The platform does not activate windows");

    QAction* stop = ctx.actions.action<Actions::Stop>().action();
    REQUIRE(stop);
    REQUIRE(stop->shortcut() == QKeySequence(Qt::Key_Return));
    int stops = 0;
    QObject::connect(stop, &QAction::triggered, [&] { stops++; });

    // In the document, where the transport's shortcuts are
    QWidget* docWidget = doc->view()->viewDelegate().getWidget();
    REQUIRE(docWidget);

    // Unfocused editors: Return stops, as before
    docWidget->setFocusPolicy(Qt::StrongFocus);
    focus(*docWidget);
    REQUIRE(docWidget->hasFocus());
    key(window, Qt::Key_Return);
    CHECK(stops == 1);
    stops = 0;

    SECTION("Line edit")
    {
      auto edit = new QLineEdit{docWidget};
      edit->show();
      int finished = 0;
      QObject::connect(edit, &QLineEdit::editingFinished, [&] { finished++; });
      focus(*edit);
      REQUIRE(edit->hasFocus());
      key(window, Qt::Key_Return);
      CHECK(stops == 0);
      CHECK(finished == 1);
      key(window, Qt::Key_Enter);
      CHECK(stops == 0);
      CHECK(finished == 2);

      // Read-only: not an editor
      edit->setReadOnly(true);
      key(window, Qt::Key_Return);
      CHECK(stops == 1);
      stops = 0;
      delete edit;
    }

    SECTION("Spin box")
    {
      auto spin = new QSpinBox{docWidget};
      spin->show();
      int finished = 0;
      QObject::connect(spin, &QSpinBox::editingFinished, [&] { finished++; });
      focus(*spin);
      REQUIRE(spin->hasFocus());
      key(window, Qt::Key_Return);
      CHECK(stops == 0);
      CHECK(finished == 1);
      delete spin;
    }

    SECTION("Editable combo box")
    {
      auto combo = new QComboBox{docWidget};
      combo->setEditable(true);
      combo->show();
      focus(*combo);
      REQUIRE(combo->hasFocus());
      key(window, Qt::Key_Return);
      CHECK(stops == 0);
      delete combo;
    }

    SECTION("Line edit of the timeline's controls")
    {
      auto view = new QGraphicsView{docWidget};
      QGraphicsScene scene;
      view->setScene(&scene);
      auto edit = new score::QGraphicsLineEdit{nullptr};
      scene.addItem(edit);
      edit->setPlainText(QStringLiteral("abc"));
      view->show();
      int finished = 0;
      QObject::connect(
          edit, &score::QGraphicsLineEdit::editingFinished, [&] { finished++; });
      focus(*view);
      edit->setFocus();
      QApplication::processEvents();
      REQUIRE(edit->hasFocus());
      key(window, Qt::Key_Return);
      CHECK(stops == 0);
      CHECK(finished == 1);
      CHECK(!edit->hasFocus());
      CHECK(edit->toPlainText() == QStringLiteral("abc"));
      delete view;
    }

    // Unfocused again: Return stops
    focus(*docWidget);
    key(window, Qt::Key_Return);
    CHECK(stops == 1);
  });
}
