// What the command line means, for the options that decide whether anything
// modal can appear at startup. A script has nobody to answer a dialog, so the
// flags it implies matter more than most.

#include <core/application/ApplicationSettings.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryFile>

#include <catch2/catch_test_macros.hpp>

#include <vector>

namespace
{
//! parse() takes argc/argv as well as the list, and rewrites them.
score::ApplicationSettings parse(QStringList args)
{
  std::vector<QByteArray> storage;
  storage.reserve(args.size());
  for(const auto& a : args)
    storage.push_back(a.toUtf8());

  std::vector<char*> argv;
  argv.reserve(storage.size() + 1);
  for(auto& s : storage)
    argv.push_back(s.data());
  argv.push_back(nullptr);

  int argc = int(storage.size());
  score::ApplicationSettings set;
  set.parse(args, argc, argv.data());
  return set;
}
}

TEST_CASE("a plain start restores the previous session", "[app][settings]")
{
  const auto set = parse({"score"});
  CHECK(set.tryToRestore);
  CHECK(!set.hasScript);
}

TEST_CASE("--no-restore stops the restore", "[app][settings]")
{
  const auto set = parse({"score", "--no-restore"});
  CHECK(!set.tryToRestore);
}

// A script expects the document it was given. Restoring hands it a different
// one, and the start screen that offers to do so has nobody to click it.
TEST_CASE("--script implies no restore", "[app][settings]")
{
  const auto set = parse({"score", "--script", "/tmp/nothing.js"});
  CHECK(set.hasScript);
  CHECK(!set.tryToRestore);
}

TEST_CASE("--script and a file still means no restore", "[app][settings]")
{
  const auto set = parse({"score", "--script", "/tmp/nothing.js", "/tmp/doc.score"});
  CHECK(set.hasScript);
  CHECK(!set.tryToRestore);
}

// --wait delays what follows the load (autoplay, --script); --wait-autoplay is
// its explicit name, and --wait has to keep working for existing setups.
TEST_CASE("no wait unless asked", "[app][settings]")
{
  const auto set = parse({"score"});
  CHECK(set.waitAfterLoad == 0);
  CHECK(set.waitBeforeLoad == 0);
}

TEST_CASE("--wait-autoplay sets the wait after loading", "[app][settings]")
{
  const auto set = parse({"score", "--wait-autoplay", "3", "--autoplay"});
  CHECK(set.waitAfterLoad == 3);
  CHECK(set.waitBeforeLoad == 0);
  CHECK(set.autoplay);
}

TEST_CASE("--wait is still accepted as --wait-autoplay", "[app][settings]")
{
  const auto set = parse({"score", "--wait", "3", "--autoplay"});
  CHECK(set.waitAfterLoad == 3);
  CHECK(set.waitBeforeLoad == 0);
}

TEST_CASE("--wait-load waits before loading, independently", "[app][settings]")
{
  // The document is still taken; it has to exist, since parse() drops any
  // positional argument that is not a file.
  QTemporaryFile doc{QDir::tempPath() + "/wait-load-XXXXXX.score"};
  REQUIRE(doc.open());

  const auto set = parse({"score", "--wait-load", "5", doc.fileName()});
  CHECK(set.waitBeforeLoad == 5);
  CHECK(set.waitAfterLoad == 0);
  REQUIRE(set.loadList.size() == 1);
  CHECK(set.loadList.front() == QFileInfo{doc.fileName()}.canonicalFilePath());
}

TEST_CASE("both waits together", "[app][settings]")
{
  const auto set = parse({"score", "--wait-load", "5", "--wait-autoplay", "2"});
  CHECK(set.waitBeforeLoad == 5);
  CHECK(set.waitAfterLoad == 2);
}

TEST_CASE("a negative wait is no wait", "[app][settings]")
{
  const auto set = parse({"score", "--wait-load", "-4", "--wait", "-1"});
  CHECK(set.waitBeforeLoad == 0);
  CHECK(set.waitAfterLoad == 0);
}
