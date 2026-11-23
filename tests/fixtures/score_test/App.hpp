#pragma once

// Application bootstrap for score tests.
//
// Two entry points:
//  * run_in_app(fn)      — headless (MinimalApplication, no window, offscreen
//                          platform). Use for model / command-data /
//                          serialization tests.
//  * run_in_gui_app(fn)  — GUI stack (MinimalGUIApplication) but with the main
//                          window NOT shown, on the real windowing platform.
//                          Use for tests that need valid document presenters,
//                          e.g. undo/redo of scenario commands (selection
//                          pruning routes through the document presenter).
//                          Requires a display (a real X server locally, or
//                          Xvfb in CI).
//
// Both run fn synchronously on the main stack so Catch2 assertions propagate,
// and both close any documents fn left open before tearing the app down (the
// GUI presenter teardown must happen while the factory families are alive).

#include <score/application/GUIApplicationContext.hpp>
#include <score/gfx/OpenGL.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/application/MinimalApplication.hpp>
#include <core/document/Document.hpp>
#include <score_test/DocumentIds.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/context.hpp>
#include <ossia/detail/thread.hpp>

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QTemporaryDir>

#include <clocale>
#include <utility>

/// Register the Qt resources score::Application registers in loadResources().
/// With static plug-ins, score_lib_base is a static archive and the resource
/// initialisers qt_add_resources generates are dropped unless something
/// references them: :/skin and :/fonts then do not exist in the test binary.
/// Outside any namespace, as Q_INIT_RESOURCE requires.
inline void score_test_init_resources()
{
#if defined(SCORE_STATIC_PLUGINS)
  Q_INIT_RESOURCE(score);
#if defined(__APPLE__)
  Q_INIT_RESOURCE(fonts_macos);
#else
  Q_INIT_RESOURCE(fonts);
#endif
#endif
}

namespace score::test
{

/// Set up a hermetic, audio-free environment. Idempotent; only sets variables
/// that aren't already set so callers can override. When `headless` is true and
/// no platform is set, forces the offscreen QPA platform.
inline void prepare_test_environment(bool headless)
{
#if defined(SCORE_TEST_BINARY_DIR)
  // score::PluginLoader::pluginsDir() probes "<cwd>/plugins", and the test
  // executables do not live next to <build>/plugins the way the application
  // binary does. ctest gets this right through WORKING_DIRECTORY; a hand-run
  // executable did not, and booted an application with zero plug-ins whose
  // first ctx.settings<SomePluginModel>() then hit SCORE_ABORT. Anchor
  // ourselves so both invocations load the same plug-ins.
  if(!QDir{QStringLiteral("plugins")}.exists())
    QDir::setCurrent(QStringLiteral(SCORE_TEST_BINARY_DIR));
#endif

  // WebAssembly only ever has the "wasm" platform: asking for another one
  // is a fatal error, and the page is headless anyway.
#if !defined(__EMSCRIPTEN__)
  if(headless && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");

  // The application requests its OpenGL profile in main.cpp's setup_opengl(),
  // a static in the app that no test can reach. Without this, on macOS every
  // test touching the OpenGL backend runs on Apple's LEGACY profile -- GL 2.1 /
  // GLSL 1.20 -- instead of the 4.1 core the app itself runs on. There QRhi has
  // no texture arrays and no 3D textures, RenderList creation throws, and no
  // window ever presents a frame.
  //
  // Before the QApplication and before any window, because it is the DEFAULT
  // format that decides which profile Apple hands out.
  if(const auto plat = qEnvironmentVariable("QT_QPA_PLATFORM");
     plat != QLatin1String("offscreen") && plat != QLatin1String("minimal")
     && plat != QLatin1String("vnc"))
    score::setupDefaultOpenGLFormat();
#endif

  // Nothing interactive: the package manager asks "Download the user library?"
  // one second after its first refresh, and score::question() is a modal
  // QDialog::exec(). A test that runs the event loop for any length of time
  // otherwise wedges in that nested loop with nobody to answer it -- which is
  // the same escape hatch the model itself documents for tests and CI.
  if(!qEnvironmentVariableIsSet("SCORE_SANITIZE_SKIP_CHECKS"))
    qputenv("SCORE_SANITIZE_SKIP_CHECKS", "1");

  // No real audio device: force the dummy backend (honored at startup by
  // Audio::Settings::Model). Avoids connecting to a live PipeWire/JACK server.
  if(!qEnvironmentVariableIsSet("SCORE_AUDIO_BACKEND"))
    qputenv("SCORE_AUDIO_BACKEND", "dummy");

  // The audio plug-in locks the memory of the process by default
  // (Audio/LockMemory): with an unlimited memlock limit, a test whose memory
  // runs away would lock all of it and stall the machine.
  if(!qEnvironmentVariableIsSet("SCORE_AUDIO_LOCK_MEMORY"))
    qputenv("SCORE_AUDIO_LOCK_MEMORY", "0");

  // Window and readback sizes in the tests are device pixels: a HiDPI
  // desktop would otherwise double them.
  if(!qEnvironmentVariableIsSet("QT_ENABLE_HIGHDPI_SCALING"))
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");

  // Every document opens the local OSC / WebSocket device, on 6666 / 9999 by
  // default: the ports of the developer's own session. Port 0 has the system
  // pick free ones, also for the score processes a test spawns.
  if(!qEnvironmentVariableIsSet("SCORE_LOCAL_OSC_PORT"))
    qputenv("SCORE_LOCAL_OSC_PORT", "0");
  if(!qEnvironmentVariableIsSet("SCORE_LOCAL_WS_PORT"))
    qputenv("SCORE_LOCAL_WS_PORT", "0");

  // Hermetic settings, per process: neither the developer's configuration nor
  // that of a test running concurrently. ctest hands every test the same
  // directory; a test that picked its own keeps it.
  {
    const QString current = QDir::cleanPath(qEnvironmentVariable("XDG_CONFIG_HOME"));
    QString shared = QDir::tempPath() + "/score-tests/config";
    if(current.endsWith(QStringLiteral("/test-home/config")))
      shared = current;
    if(qEnvironmentVariableIsEmpty("XDG_CONFIG_HOME") || current == shared)
    {
      QDir{}.mkpath(shared);
      static const QTemporaryDir cfg{shared + "-XXXXXX"};
      if(cfg.isValid())
        qputenv("XDG_CONFIG_HOME", cfg.path().toUtf8());
    }
  }
  // The same for data: the takes of unsaved documents are written there
  if(!qEnvironmentVariableIsSet("XDG_DATA_HOME"))
  {
    const QString data = QDir::tempPath() + "/score-tests/data";
    QDir{}.mkpath(data);
    qputenv("XDG_DATA_HOME", data.toUtf8());
  }

  // The native settings of macOS and Windows are a preferences domain and the
  // registry, which no directory moves: ini files under the same folder.
#if defined(__APPLE__) || defined(_WIN32)
  if(!qEnvironmentVariableIsSet("SCORE_CUSTOM_APP_SETTINGS_PATH"))
    qputenv("SCORE_CUSTOM_APP_SETTINGS_PATH", qgetenv("XDG_CONFIG_HOME"));
#endif
  static const bool settings_path_set = (score::setSettingsPathFromEnvironment(), true);
  (void)settings_path_set;

  // Run under a name of our own: it decides the QSettings file, the standard
  // paths, and the crash-recovery document list the start screen offers to
  // restore, so a test that leaves a document open does not put it in front of
  // the developer the next time they start score.
  //
  // Through the environment rather than straight to QCoreApplication, because a
  // test that spawns the real score binary has to get the same name -- that is
  // what SCORE_CUSTOM_APP_APPLICATION_NAME is for. See setQApplicationMetadata().
  if(!qEnvironmentVariableIsSet("SCORE_CUSTOM_APP_APPLICATION_NAME"))
    qputenv("SCORE_CUSTOM_APP_APPLICATION_NAME", "score-test");

  QCoreApplication::setOrganizationName("ossia");
  QCoreApplication::setOrganizationDomain("ossia.io");
  QCoreApplication::setApplicationName(
      qEnvironmentVariable("SCORE_CUSTOM_APP_APPLICATION_NAME"));
}

/// Run the deleteLater()s nothing else will: posted outside any event loop,
/// DeferredDelete is not dispatched by processEvents(), only when asked for
/// explicitly.
inline void flush_deferred_deletes()
{
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

/// Close every open document while the application is still alive.
inline void close_all_documents(const score::GUIApplicationContext& ctx)
{
  // First while the documents are still there, as the application would have.
  flush_deferred_deletes();
  auto& dm = ctx.docManager;
  while(!dm.documents().empty())
    dm.forceCloseDocument(ctx, *dm.documents().front());
  QApplication::processEvents();
  flush_deferred_deletes();
}

/// Closes the documents on the way out however fn left the stack: a failed
/// REQUIRE unwinds, and a document still open when the application is destroyed
/// tears its presenter down after the factory families are gone.
struct document_closer
{
  const score::GUIApplicationContext& ctx;
  ~document_closer()
  {
    close_all_documents(ctx);
    QApplication::processEvents();
    flush_deferred_deletes();
    delete_stray_dialogs();
    remove_created_takes();
  }

  // A dialog without a parent (the local device's "port taken" warning, which
  // fires for the port 0 the tests ask for) is only destroy()ed by
  // ~QApplication, not deleted. Under xcb the next application of this process
  // then repaints it through the dead connection and crashes.
  static void delete_stray_dialogs()
  {
    for(QWidget* w : QApplication::topLevelWidgets())
      if(!w->parent() && qobject_cast<QDialog*>(w))
        delete w;
  }
};

/// Boot a headless score app and invoke fn(const GUIApplicationContext&).
template <typename F>
void run_in_app(F&& fn)
{
  prepare_test_environment(/*headless=*/true);
  score_test_init_resources();

  QLocale::setDefault(QLocale::C);
  std::setlocale(LC_ALL, "C");

  // The same bootstrap score::Application does (Application.cpp): this pins
  // the current thread as the UI one *and* registers the Ossia QML types.
  // Pinning by hand instead, as this used to, left `Ossia.Type` &co undefined,
  // so any QML a test loads would throw the moment it referenced one - which a
  // Mapper device's createTree() does on its first line.
  ossia::context ossia_ctx;

  score::MinimalApplication app;

  QApplication::processEvents();
  QApplication::processEvents();

  document_closer closer{app.context()};
  std::forward<F>(fn)(app.context());
}

/// Boot the GUI stack (window hidden) and invoke fn(const GUIApplicationContext&).
template <typename F>
void run_in_gui_app(F&& fn)
{
  prepare_test_environment(/*headless=*/false);
  score_test_init_resources();

  QLocale::setDefault(QLocale::C);
  std::setlocale(LC_ALL, "C");

  // Same bootstrap as run_in_app(); see the comment there.
  ossia::context ossia_ctx;

  static int argc = 1;
  static char arg0[] = "score-test";
  static char* argv[] = {arg0, nullptr};
  score::MinimalGUIApplication app{argc, argv, /*show=*/false};

  QApplication::processEvents();
  QApplication::processEvents();

  document_closer closer{app.context()};
  std::forward<F>(fn)(app.context());
}

}
