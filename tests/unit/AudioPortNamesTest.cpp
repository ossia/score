#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/PortNames.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

using namespace Audio::Settings;

TEST_CASE("Audio ports are named from 1", "[audio][settings]")
{
  CHECK(inputPortName(0) == "in 1");
  CHECK(inputPortName(1) == "in 2");
  CHECK(outputPortName(0) == "out 1");
  CHECK(outputPortName(15) == "out 16");
}

TEST_CASE("Port names saved from 0 are renamed", "[audio][settings]")
{
  SECTION("the old default list")
  {
    CHECK(
        upgradePortNames({"in_0", "in_1", "in_2"}, "in")
        == QStringList{"in 1", "in 2", "in 3"});
    CHECK(upgradePortNames({"out_0", "out_1"}, "out") == QStringList{"out 1", "out 2"});
  }

  SECTION("names chosen by the user are kept")
  {
    CHECK(
        upgradePortNames({"in_0", "mic", "in_2"}, "in")
        == QStringList{"in 1", "mic", "in 3"});
    CHECK(upgradePortNames({"left", "right"}, "out") == QStringList{"left", "right"});
  }

  SECTION("an old name away from its position is kept")
  {
    CHECK(upgradePortNames({"in_1", "in_0"}, "in") == QStringList{"in_1", "in_0"});
    CHECK(upgradePortNames({"out_0"}, "in") == QStringList{"out_0"});
  }

  SECTION("new names are left as they are")
  {
    CHECK(upgradePortNames({"in 1", "in 2"}, "in") == QStringList{"in 1", "in 2"});
  }
}

TEST_CASE("The audio settings rename the ports saved from 0", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("settings.ini");
    {
      QSettings set{path, QSettings::IniFormat};
      set.setValue("Audio/InputNames", QStringList{"in_0", "in_1"});
      set.setValue("Audio/OutputNames", QStringList{"out_0", "sub", "out_2"});
    }
    QSettings set{path, QSettings::IniFormat};
    Model m{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(m.getInputNames() == QStringList{"in 1", "in 2"});
    CHECK(m.getOutputNames() == QStringList{"out 1", "sub", "out 3"});
  });
}
