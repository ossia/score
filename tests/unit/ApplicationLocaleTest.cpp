#include <core/plugin/PluginManager.hpp>

#include <QCoreApplication>
#include <QLocale>
#include <QProcess>

#include <catch2/catch_test_macros.hpp>

#include <langinfo.h>
#include <latch>

#include <array>
#include <clocale>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
std::string decimal()
{
  char text[16];
  std::snprintf(text, sizeof(text), "%.1f", 1.5);
  return text;
}
}

TEST_CASE("Standalone score starts with UTF-8 and a decimal point", "[locale]")
{
  // Qt initializes the locale once per process. Exercise each override in a
  // fresh process, including the LANG-only desktop with no explicit LC_*.
  int argc = 1;
  char name[] = "locale_test";
  char* argv[]{name, nullptr};
  QCoreApplication app{argc, argv};
  for(const auto* override : {"LANG", "LC_NUMERIC", "LC_ALL"})
  {
    CAPTURE(override);
    auto env = QProcessEnvironment::systemEnvironment();
    for(const auto& key : env.keys())
      if(key.startsWith("LC_"))
        env.remove(key);
    env.insert("LANG", "fr_FR.UTF-8");
    env.insert(override, "fr_FR.UTF-8");
    env.insert("QT_FATAL_WARNINGS", "1");
    QProcess child;
    child.setProcessEnvironment(env);
    child.start(app.applicationFilePath(), {"[.locale-child]"});
    REQUIRE(child.waitForFinished());
    INFO(child.readAll().toStdString());
    INFO(child.readAllStandardError().toStdString());
    CHECK(child.exitStatus() == QProcess::NormalExit);
    CHECK(child.exitCode() == 0);
  }
}

TEST_CASE("Standalone startup and plug-in boundaries", "[.locale-child]")
{
  const score::ApplicationLocale locale;
  int argc = 1;
  char name[] = "locale_test";
  char* argv[]{name, nullptr};
  QCoreApplication app{argc, argv};
  locale.afterQt();
  CHECK(qgetenv("LANG") == "C");
  CHECK(QLocale() == QLocale::c());
  CHECK(QLocale::system().territory() == QLocale::France);
  CHECK(std::string{nl_langinfo(CODESET)} == "UTF-8");
  CHECK(std::string{std::setlocale(LC_NUMERIC, nullptr)} == "C");
  CHECK(decimal() == "1.5");

  // Simulate a third-party global change *before* starting the worker. Never
  // write either process default while it is doing numeric work.
  const QLocale french{QLocale::French};
  QLocale::setDefault(french);
  const bool hasFrench = std::setlocale(LC_NUMERIC, "fr_FR.UTF-8") != nullptr;
  const std::string global = std::setlocale(LC_NUMERIC, nullptr);
  const auto pinned = uselocale(nullptr);
  REQUIRE(pinned != LC_GLOBAL_LOCALE);
  const auto [plugin, error] = score::PluginLoader::loadPlugin(
      QString::fromUtf8(SCORE_REJECTED_LOCALE_PLUGIN), {});
  CHECK(plugin == nullptr);
  CHECK(error == score::PluginLoader::PluginLoadingError::NotAPlugin);
  CHECK(uselocale(nullptr) == pinned);
  CHECK(decimal() == "1.5");

  // The JIT factory can fail before reaching registerPlugin().
  CHECK(score::invokePlugin([] {
    uselocale(LC_GLOBAL_LOCALE);
    return nullptr;
  }) == nullptr);
  CHECK(uselocale(nullptr) == pinned);
  CHECK_THROWS(score::invokePlugin([] {
    uselocale(LC_GLOBAL_LOCALE);
    throw std::runtime_error{"failed factory"};
  }));
  CHECK(uselocale(nullptr) == pinned);

  struct Plugin
  {
    void initialize()
    {
      CHECK(decimal() == "1.5");
      uselocale(LC_GLOBAL_LOCALE);
    }
  } first, second;

  bool unchanged = true;
  std::latch ready{1};
  std::jthread worker{[&](std::stop_token stop) {
    score::ApplicationLocale::restore(); // Not the standalone thread.
    ready.count_down();
    do
    {
      unchanged &= decimal() == (hasFrench ? "1,5" : "1.5");
    } while(!stop.stop_requested());
  }};
  ready.wait();
  score::PluginLoader::initializePlugins(std::array{&first, &second});
  worker.request_stop();
  worker.join();
  CHECK(unchanged);
  CHECK(QLocale() == french);
  CHECK(uselocale(nullptr) == pinned);
  CHECK(decimal() == "1.5");
  CHECK(std::string{std::setlocale(LC_NUMERIC, nullptr)} == global);
  if(!hasFrench)
    WARN("fr_FR.UTF-8 unavailable: only thread locale identity checked for isolation");
}
