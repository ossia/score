// The VST 2 scan puppet on a shell, several plug-ins in one file as
// lsp-plugins.so: the shell asks the host which plug-in to create before there
// is an effect. The puppet dereferenced that null effect and crashed (SIGSEGV)
// at every scan. It now lists the plug-ins of the shell, each one created by
// asking for its ID, as the host does when a process uses one.

#include <Media/PluginScanner.hpp>
#include <Vst/ApplicationPlugin.hpp>
#include <Vst/vst-compat.hpp>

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

TEST_CASE("The VST 2 puppet lists the plug-ins of a shell", "[pluginscan][vst]")
{
  Scan scan{QStringLiteral(SCORE_VST_SHELL)};
  CHECK(scan.reasons.empty());
  REQUIRE(scan.replies.size() == 1);

  const auto infos
      = vst::parseVstReplies(QStringLiteral(SCORE_VST_SHELL), scan.replies[0]);
  REQUIRE(infos.size() == 2);
  // Each one as it is once created: a host creating the shell, or the other
  // one, would not see these
  CHECK(infos[0].uniqueID == "sSh1"_4c);
  CHECK(infos[0].prettyName == "Shell One");
  CHECK(infos[0].displayName == "Shell One");
  CHECK(infos[0].controls == 1);
  CHECK(!infos[0].isSynth);
  CHECK(infos[1].uniqueID == "sSh2"_4c);
  CHECK(infos[1].prettyName == "Shell Two");
  CHECK(infos[1].displayName == "Shell Two");
  CHECK(infos[1].controls == 3);
  CHECK(infos[1].isSynth);
  for(const auto& i : infos)
  {
    CHECK(i.inShell);
    CHECK(i.author == "score tests");
  }
}

// It asks for its ID before there is an effect too: the puppet crashed on it.
TEST_CASE("The VST 2 puppet still scans a plain plug-in", "[pluginscan][vst]")
{
  Scan scan{QStringLiteral(SCORE_VST_PLAIN)};
  CHECK(scan.reasons.empty());
  REQUIRE(scan.replies.size() == 1);
  CHECK(scan.replies[0]["UniqueID"].toInt() == "sSh1"_4c);
  const auto infos
      = vst::parseVstReplies(QStringLiteral(SCORE_VST_PLAIN), scan.replies[0]);
  REQUIRE(infos.size() == 1);
  CHECK(!infos[0].inShell);
}
