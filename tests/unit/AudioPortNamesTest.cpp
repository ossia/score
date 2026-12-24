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
    const auto [in, out] = upgradePortNames({"in_0", "in_1", "in_2"}, {"out_0", "out_1"});
    CHECK(in == QStringList{"in 1", "in 2", "in 3"});
    CHECK(out == QStringList{"out 1", "out 2"});
  }

  SECTION("names chosen by the user are kept")
  {
    const auto [in, out] = upgradePortNames({"in_0", "mic", "in_2"}, {"left", "right"});
    CHECK(in == QStringList{"in 1", "mic", "in 3"});
    CHECK(out == QStringList{"left", "right"});
  }

  SECTION("an old name away from its position is kept")
  {
    const auto [in, out] = upgradePortNames({"in_1", "in_0", "out_0"}, {"in_0"});
    CHECK(in == QStringList{"in_1", "in_0", "out_0"});
    CHECK(out == QStringList{"in_0"});
  }

  SECTION("new names are left as they are")
  {
    const auto [in, out] = upgradePortNames({"in 1", "in 2"}, {"out 1"});
    CHECK(in == QStringList{"in 1", "in 2"});
    CHECK(out == QStringList{"out 1"});
  }

  SECTION("a new name that the user gave to a port of the same list gets _")
  {
    const auto [in, out] = upgradePortNames({}, {"out_0", "out 1"});
    CHECK(out == QStringList{"out 1_", "out 1"});
  }

  SECTION("a new name that the user gave to a port of the other list gets _")
  {
    const auto [in, out] = upgradePortNames({"out 1", "in_1"}, {"out_0", "in 2"});
    CHECK(in == QStringList{"out 1", "in 2_"});
    CHECK(out == QStringList{"out 1_", "in 2"});
  }

  SECTION("_ is added until the name is free")
  {
    const auto [in, out] = upgradePortNames({"in_0", "in 1"}, {"in 1_"});
    CHECK(in == QStringList{"in 1__", "in 1"});
    CHECK(out == QStringList{"in 1_"});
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
      set.setValue("Audio/InputNames", QStringList{"in_0", "in_1", "out 1"});
      set.setValue("Audio/OutputNames", QStringList{"out_0", "sub", "out_2"});
    }
    QSettings set{path, QSettings::IniFormat};
    Model m{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(m.getInputNames() == QStringList{"in 1", "in 2", "out 1"});
    CHECK(m.getOutputNames() == QStringList{"out 1_", "sub", "out 3"});

    // The input that took "out 1" gets another name: the output keeps its own.
    set.setValue("Audio/InputNames", QStringList{"in 1", "in 2", "mic"});
    Model next{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(next.getInputNames() == QStringList{"in 1", "in 2", "mic"});
    CHECK(next.getOutputNames() == QStringList{"out 1_", "sub", "out 3"});

    // An old name typed since then is the user's.
    set.setValue("Audio/InputNames", QStringList{"in_0"});
    Model last{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(last.getInputNames() == QStringList{"in_0"});
  });
}
