// The audio plug-in locks the memory of the process when Audio/LockMemory is
// set, the default. A test that ran away (55 GB) with an unlimited memlock
// limit locked all of it and stalled the machine for hours. The tests run
// with SCORE_AUDIO_LOCK_MEMORY=0, which overrides the setting, also one that a
// test profile stored.

#include <Audio/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#if defined(__linux__)
#include <fstream>
#include <string>

//! VmLck of /proc/self/status, in kB; -1 if not found.
static long lockedKiB()
{
  std::ifstream f{"/proc/self/status"};
  std::string line;
  while(std::getline(f, line))
    if(line.rfind("VmLck:", 0) == 0)
      return std::stol(line.substr(6));
  return -1;
}
#endif

TEST_CASE("A test does not lock the memory of its process", "[audio][settings][tests]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    CHECK(!ctx.settings<Audio::Settings::Model>().getLockMemory());
#if defined(__linux__)
    CHECK(lockedKiB() == 0);
#endif
  });
}

TEST_CASE("SCORE_AUDIO_LOCK_MEMORY overrides the stored setting", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QSettings set{dir.filePath("settings.ini"), QSettings::IniFormat};
    set.setValue("Audio/LockMemory", true);
    const UuidKey<score::SettingsDelegateFactory> key{};

    qputenv("SCORE_AUDIO_LOCK_MEMORY", "0");
    CHECK(!Audio::Settings::Model{key, set, ctx}.getLockMemory());
    qputenv("SCORE_AUDIO_LOCK_MEMORY", "1");
    set.setValue("Audio/LockMemory", false);
    CHECK(Audio::Settings::Model{key, set, ctx}.getLockMemory());
    qputenv("SCORE_AUDIO_LOCK_MEMORY", "0");
    // Not stored
    CHECK(!set.value("Audio/LockMemory").toBool());
  });
}
