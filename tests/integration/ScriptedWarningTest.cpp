// A warning while a script drives score: score::warning() was a modal
// QMessageBox::exec() whenever there was a GUI, so a scripted run on a real
// display waited forever for a click. Here the audio engine cannot start (a
// JACK server that does not exist), as WASAPI or ASIO in a Windows service
// session. The warning is logged instead, as it is without a GUI, and the
// Qt.exit() of the script ends the run.
//
// A subprocess test: what decides is the --script option of a real run, on
// the native platform (the private X server of the GUI tests on Linux), not
// the offscreen one.

#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("A scripted run is not stopped by a warning", "[integration][headless]")
{
  const QString app = QStringLiteral(SCORE_APP_BINARY);
  if(!QFile::exists(app))
    SKIP("the score application binary was not built");
#if !defined(_WIN32) && !defined(__APPLE__)
  if(qEnvironmentVariableIsEmpty("DISPLAY"))
    SKIP("needs a display: an offscreen run never shows boxes");
#endif

  QTemporaryDir home;
  REQUIRE(home.isValid());
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert("XDG_CONFIG_HOME", home.filePath("config"));
  env.insert("XDG_DATA_HOME", home.filePath("data"));
  env.insert("SCORE_DISABLE_AUDIOPLUGINS", "1");
  env.insert("SCORE_DISABLE_FAILSAFE", "1");
  env.insert("SCORE_AUDIO_BACKEND", "jack");
  env.insert("JACK_NO_START_SERVER", "1");
  env.insert("JACK_DEFAULT_SERVER", "score-test-no-such-server");
  env.insert("PIPEWIRE_REMOTE", "score-test-no-such-server");
  // The JACK engine, whatever the environment of the tests asks for
  env.remove("SCORE_ONLY_DUMMY_AUDIO");
  // The warning is read from the output: not filtered out by logging rules
  // the tests inherit, nor sent to the system log (a run without a terminal)
  // or, by an MSVC or clang-cl build, to a score.log file other runs append
  // to as well.
  env.insert("QT_LOGGING_RULES", "default.warning=true");
  env.remove("QT_LOGGING_CONF");
  env.insert("QT_FORCE_STDERR_LOGGING", "1");
  // The script is what makes the session non-interactive here
  env.remove("SCORE_SANITIZE_SKIP_CHECKS");
  env.remove("QT_QPA_PLATFORM");

  QProcess p;
  p.setWorkingDirectory(home.path());
  p.setProcessEnvironment(env);
  p.setProcessChannelMode(QProcess::MergedChannels);
  p.start(
      app, {"--no-restore", "--script",
            "Qt.createQmlObject(\"import QtQml; Timer { interval: 1000; running: true; "
            "onTriggered: Qt.exit(0) }\", Score, \"quit\");"});
  REQUIRE(p.waitForStarted(30000));
  const bool finished = p.waitForFinished(90000);
  if(!finished)
  {
    p.kill();
    p.waitForFinished(5000);
  }
  const auto out = QString::fromLocal8Bit(p.readAll());
  INFO(out.toStdString());
  REQUIRE(finished);
  CHECK(p.exitStatus() == QProcess::NormalExit);
  CHECK(p.exitCode() == 0);
  // The engine did refuse: the run went through the warning
  CHECK(out.contains("Audio error: "));
}
