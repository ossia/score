#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/PortLists.hpp>
#include <Audio/Settings/PortNames.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/SettingsCommandDispatcher.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/widgets/AddRemoveList.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

using namespace Audio::Settings;

TEST_CASE("Audio ports are named from 1", "[audio][settings]")
{
  CHECK(inputPortName(0) == "input 1");
  CHECK(inputPortName(1) == "input 2");
  CHECK(outputPortName(0) == "output 1");
  CHECK(outputPortName(15) == "output 16");
}

TEST_CASE("No port name filtered to _ is the old name of a port", "[audio][settings]")
{
  // What the "filter-char" setting of pipewire-jack does.
  const auto filtered = [](QString name) {
    for(const QChar c : QStringLiteral(" ()[].*$"))
      name.replace(c, QLatin1Char('_'));
    return name;
  };

  QStringList in, out, old;
  completePortNames(in, out, 64, 64);
  REQUIRE(in.size() == 64);
  REQUIRE(out.size() == 64);
  for(int i = 0; i <= 64; i++)
    old << QStringLiteral("in_%1").arg(i) << QStringLiteral("out_%1").arg(i);

  for(const auto& name : in + out)
  {
    CAPTURE(name.toStdString());
    CHECK(!old.contains(filtered(name)));
  }
}

TEST_CASE("Port names saved from 0 are renamed", "[audio][settings]")
{
  SECTION("the old default list")
  {
    const auto [in, out] = upgradePortNames({"in_0", "in_1", "in_2"}, {"out_0", "out_1"});
    CHECK(in == QStringList{"input 1", "input 2", "input 3"});
    CHECK(out == QStringList{"output 1", "output 2"});
  }

  SECTION("names chosen by the user are kept")
  {
    const auto [in, out] = upgradePortNames({"in_0", "mic", "in_2"}, {"left", "right"});
    CHECK(in == QStringList{"input 1", "mic", "input 3"});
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
    const auto [in, out] = upgradePortNames({"input 1", "input 2"}, {"output 1"});
    CHECK(in == QStringList{"input 1", "input 2"});
    CHECK(out == QStringList{"output 1"});
  }

  SECTION("a new name that the user gave to a port of the same list gets _")
  {
    const auto [in, out] = upgradePortNames({}, {"out_0", "output 1"});
    CHECK(out == QStringList{"output 1_", "output 1"});
  }

  SECTION("a new name that the user gave to a port of the other list gets _")
  {
    const auto [in, out] = upgradePortNames({"output 1", "in_1"}, {"out_0", "input 2"});
    CHECK(in == QStringList{"output 1", "input 2_"});
    CHECK(out == QStringList{"output 1_", "input 2"});
  }

  SECTION("_ is added until the name is free")
  {
    const auto [in, out] = upgradePortNames({"in_0", "input 1"}, {"input 1_"});
    CHECK(in == QStringList{"input 1__", "input 1"});
    CHECK(out == QStringList{"input 1_"});
  }
}

TEST_CASE("The ports the settings do not name get free names", "[audio][settings]")
{
  QStringList in{"output 1"}, out;
  completePortNames(in, out, 2, 2);
  CHECK(in == QStringList{"output 1", "input 2"});
  CHECK(out == QStringList{"output 1_", "output 2"});

  completePortNames(in, out, 1, 1);
  CHECK(in.size() == 2);
  CHECK(out.size() == 2);

  // "output 1" and "output_1" are the same with the filter of pipewire-jack.
  QStringList filtered{"output_1"}, others;
  completePortNames(filtered, others, 1, 2);
  CHECK(others == QStringList{"output 1_", "output 2"});
  const auto [_, upgraded] = upgradePortNames({}, {"out_0", "output_1"});
  CHECK(upgraded == QStringList{"output 1_", "output_1"});
}

TEST_CASE("The ports opened have the names and counts of the settings", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QSettings set{dir.filePath("settings.ini"), QSettings::IniFormat};
    set.setValue("Audio/InputNames", QStringList{"output 2", "b", "c"});
    set.setValue("Audio/OutputNames", QStringList{"left"});
    set.setValue("Audio/DefaultIn", 1);
    set.setValue("Audio/DefaultOut", 3);
    Model m{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    const auto [in, out] = openedPortNames(m);
    CHECK(in == QStringList{"output 2", "b", "c"});
    CHECK(out == QStringList{"left", "output 2_", "output 3"});
  });
}

TEST_CASE("An edit of a port list keeps the ports of the other one", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QSettings set{dir.filePath("settings.ini"), QSettings::IniFormat};
    set.setValue("Audio/InputNames", QStringList{"output 1"});
    set.setValue("Audio/OutputNames", QStringList{});
    set.setValue("Audio/DefaultIn", 1);
    set.setValue("Audio/DefaultOut", 1);
    Model m{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};

    score::SettingsCommandDispatcher disp;
    score::AddRemoveList in{"input ", {}, nullptr}, out{"output ", {}, nullptr};
    editPortLists(m, in, out, disp);
    loadPortLists(m, in, out);
    REQUIRE(out.content() == QStringList{"output 1_"});

    in.item(0)->setText("mic");
    disp.commit();
    CHECK(openedPortNames(m).first == QStringList{"mic"});
    CHECK(openedPortNames(m).second == QStringList{"output 1_"});

    // With the filter of pipewire-jack, "input_2" is "input 2".
    in.item(0)->setText("input_2");
    in.setCount(2);
    CHECK(in.content() == QStringList{"input_2", "input 2_"});
    out.item(0)->setText("input 2");
    CHECK(out.content() == QStringList{"input 2__"});
  });
}

TEST_CASE("The audio settings rename the ports saved from 0", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("settings.ini");
    {
      QSettings set{path, QSettings::IniFormat};
      set.setValue("Audio/InputNames", QStringList{"in_0", "in_1", "output 1"});
      set.setValue("Audio/OutputNames", QStringList{"out_0", "sub", "out_2"});
    }
    QSettings set{path, QSettings::IniFormat};
    Model m{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(m.getInputNames() == QStringList{"input 1", "input 2", "output 1"});
    CHECK(m.getOutputNames() == QStringList{"output 1_", "sub", "output 3"});

    // The input that took "output 1" gets another name: the output keeps its own.
    set.setValue("Audio/InputNames", QStringList{"input 1", "input 2", "mic"});
    Model next{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(next.getInputNames() == QStringList{"input 1", "input 2", "mic"});
    CHECK(next.getOutputNames() == QStringList{"output 1_", "sub", "output 3"});

    // An old name typed since then is the user's.
    set.setValue("Audio/InputNames", QStringList{"in_0"});
    Model last{UuidKey<score::SettingsDelegateFactory>{}, set, ctx};
    CHECK(last.getInputNames() == QStringList{"in_0"});
  });
}
