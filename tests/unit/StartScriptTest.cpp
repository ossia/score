// The start script of the AppImage, run on a temporary AppDir where a small
// program takes the place of score: a library that needs more static TLS than
// glibc has left by default can be loaded, unless the user's own
// GLIBC_TUNABLES says otherwise.

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
constexpr int loaded = 42;
constexpr int refused = 3;

const QString probe = QStringLiteral(SCORE_APPRUN_PROBE);
const QString library = QStringLiteral(SCORE_APPRUN_TLS_LIBRARY);

int run(
    const QString& program, const QStringList& args, QProcessEnvironment env,
    const QString& tunables)
{
  if(tunables.isEmpty())
    env.remove("GLIBC_TUNABLES");
  else
    env.insert("GLIBC_TUNABLES", tunables);

  QProcess p;
  p.setProcessEnvironment(env);
  p.setProcessChannelMode(QProcess::MergedChannels);
  p.start(program, args);
  REQUIRE(p.waitForFinished(30000));
  UNSCOPED_INFO(p.readAll().toStdString());
  REQUIRE(p.exitStatus() == QProcess::NormalExit);
  return p.exitCode();
}
}

TEST_CASE("AppRun leaves room for the static TLS of libraries", "[appimage]")
{
  const auto env = QProcessEnvironment::systemEnvironment();
  const QString bash = QStandardPaths::findExecutable("bash");
  if(bash.isEmpty())
    SKIP("no bash");

  // Another C library, or a glibc without this tunable
  if(run(probe, {library}, env, {}) != refused
     || run(probe, {library}, env, "glibc.rtld.optional_static_tls=65536") != loaded)
    SKIP("the static TLS reserve cannot be observed with this C library");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString bin = dir.filePath("usr/bin");
  REQUIRE(QDir{}.mkpath(bin));
  REQUIRE(QFile::link(probe, bin + "/ossia-score"));
  {
    QFile check{bin + "/linuxcheck"};
    REQUIRE(check.open(QIODevice::WriteOnly));
    check.write("#!/bin/sh\n");
    check.setPermissions(check.permissions() | QFile::ExeOwner);
  }

  auto script_env = env;
  script_env.insert("APPDIR", dir.path());
  script_env.insert("HOME", dir.path());
  const auto apprun = [&](const QString& tunables) {
    return run(bash, {SCORE_APPRUN_SCRIPT, library}, script_env, tunables);
  };

  CHECK(apprun({}) == loaded);
  CHECK(apprun("glibc.malloc.tcache_count=0") == loaded);
  CHECK(apprun("glibc.rtld.optional_static_tls=0") == refused);
}
