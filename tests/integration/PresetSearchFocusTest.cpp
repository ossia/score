// A process's preset button: the library shows its presets, ready to search.
// Run through ctest only: it saves a preset in the library ctest gives it.
#include <Process/ApplicationPlugin.hpp>
#include <Process/Process.hpp>

#include <Library/PresetTreeView.hpp>

#include <core/view/Window.hpp>

#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

TEST_CASE("A process's presets open with the focus in their search", "[integration][gui][presets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto window = qobject_cast<score::View*>(app.mainWindow);
    REQUIRE(window);
    window->show();
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    score::test::settle();
    // MIDI Sync Out
    auto proc = score::test::add_process(
        *doc, QStringLiteral("aa7c1ae5-495e-436e-a079-e3f1a19861bb"), {});
    if(!proc)
      SKIP("MIDI Sync Out not built");
    score::test::settle();

    // With a preset of its own, in this test's library
    REQUIRE(!qEnvironmentVariableIsEmpty("SCORE_CUSTOM_APP_LIBRARY_PATH"));
    auto& presets = app.applicationPlugin<Process::ApplicationPlugin>();
    presets.savePreset(proc);

    // As its preset button asks: the window's focus, active or not
    presets.showPresets(proc);
    const auto search = [&] {
      auto focus = qobject_cast<QLineEdit*>(window->focusWidget());
      return focus && focus->placeholderText() == QStringLiteral("Search presets")
                 ? focus
                 : nullptr;
    };
    REQUIRE(score::test::wait_until([&] { return search() != nullptr; }, 5000));

    // Escape, typed there, cancels what the list auditions, as from the list
    Library::PresetTreeView* list{};
    for(auto* v : window->findChildren<Library::PresetTreeView*>())
      if(v->isVisible())
        list = v;
    REQUIRE(list);
    int cancelled = 0;
    QObject::connect(
        list, &Library::PresetTreeView::cancelRequested, list, [&] { cancelled++; });
    QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QApplication::sendEvent(search(), &esc);
    CHECK(cancelled == 1);
  });
}

