// The VST 2 scan puppet on a shell, several plug-ins in one file as
// lsp-plugins.so: the shell asks the host which plug-in to create before there
// is an effect. The puppet dereferenced that null effect and crashed (SIGSEGV)
// at every scan; it now says it cannot scan a shell.

#include <Media/PluginScanner.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

namespace
{
QCoreApplication& app()
{
  static int argc = 1;
  static char arg0[] = "vst_puppet_shell_test";
  static char* argv[] = {arg0, nullptr};
  // Leaked, as in PluginScannerTest: a static application destroyed from the
  // atexit chain faults on Windows.
  static auto* app = new QCoreApplication{argc, argv};
  return *app;
}

bool spinUntil(const std::function<bool()>& pred, int timeout_ms = 30000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred())
  {
    if(timer.elapsed() > timeout_ms)
      return false;
    app().processEvents(QEventLoop::AllEvents, 20);
  }
  return true;
}

struct Scan
{
  std::vector<QJsonObject> replies;
  std::vector<QString> reasons;
  bool done{};

  explicit Scan(const QString& plugin)
  {
    app();
    Media::PluginScanner scanner{"vst-puppet-shell-test"};
    scanner.setPuppet(QStringLiteral(SCORE_VST_PUPPET));
    QObject::connect(
        &scanner, &Media::PluginScanner::scanned, &app(),
        [this](const QString&, const QJsonObject& obj) { replies.push_back(obj); });
    QObject::connect(
        &scanner, &Media::PluginScanner::scanFailed, &app(),
        [this](const QString&, const QString& reason) { reasons.push_back(reason); });
    QObject::connect(&scanner, &Media::PluginScanner::done, &app(), [this] { done = true; });
    scanner.scan({plugin});
    REQUIRE(spinUntil([&] { return done; }));
  }
};
}

TEST_CASE("The VST 2 puppet says it cannot scan a shell", "[pluginscan][vst]")
{
  Scan scan{QStringLiteral(SCORE_VST_SHELL)};
  CHECK(scan.replies.empty());
  REQUIRE(scan.reasons.size() == 1);
  // Its own reason: a crash or a timeout would give the scanner's
  CHECK(scan.reasons[0].contains("shell"));
}

// It asks for its ID before there is an effect too: the puppet crashed on it.
TEST_CASE("The VST 2 puppet still scans a plain plug-in", "[pluginscan][vst]")
{
  Scan scan{QStringLiteral(SCORE_VST_PLAIN)};
  CHECK(scan.reasons.empty());
  REQUIRE(scan.replies.size() == 1);
  CHECK(scan.replies[0]["UniqueID"].toInt() != 0);
}
