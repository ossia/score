// The skin editor is a sub-tab of "User interface", inlined rather than a
// dialog. Also pins the style combo: it used to show whichever style sorted
// first, misreporting a Regular font as Bold and writing that back.

#include <score_test/App.hpp>

#include <Scenario/Settings/ScenarioSettingsView.hpp>
#include <Scenario/Settings/SkinEditorWidget.hpp>

#include <score/model/Skin.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <QComboBox>
#include <QFile>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QTabWidget>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("The skin editor is a sub-tab of the interface settings", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::registerApplicationFonts();

    Scenario::Settings::View v;
    // getWidget() is private on the override; go through the base.
    score::GlobalSettingsView& base = v;
    auto* w = base.getWidget();
    REQUIRE(w != nullptr);

    auto* tabs = qobject_cast<QTabWidget*>(w);
    REQUIRE(tabs != nullptr);
    REQUIRE(tabs->count() == 2);

    QStringList names;
    for(int i = 0; i < tabs->count(); i++)
      names << tabs->tabText(i);
    INFO("tabs: " << names.join(", ").toStdString());
    CHECK(names.contains("Interface"));
    CHECK(names.contains("Skin"));

    // Inlined, not a dialog.
    const int skinTab = names.indexOf("Skin");
    CHECK(
        qobject_cast<Scenario::Settings::SkinEditorWidget*>(tabs->widget(skinTab))
        != nullptr);
  });
}

TEST_CASE("The skin combo shows the loaded skin", "[integration][skin]")
{
  // The presenter pushes the current skin at construction, but the editor is
  // built lazily when the page is first shown, so the value used to be
  // dropped and the combo stayed on the first entry whatever was loaded.
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::registerApplicationFonts();

    Scenario::Settings::View v;
    // Before the widget exists, exactly as the presenter does it.
    v.setSkin(QStringLiteral(":/skin/GalmuriMicroSkin.json"));

    score::GlobalSettingsView& base = v;
    auto* tabs = qobject_cast<QTabWidget*>(base.getWidget());
    REQUIRE(tabs != nullptr);

    Scenario::Settings::SkinEditorWidget* ed = nullptr;
    for(int i = 0; i < tabs->count(); i++)
      if(auto* e = qobject_cast<Scenario::Settings::SkinEditorWidget*>(tabs->widget(i)))
        ed = e;
    REQUIRE(ed != nullptr);

    // The skin combo is the one holding skin paths.
    QComboBox* skinCombo = nullptr;
    for(auto* c : ed->findChildren<QComboBox*>())
      if(c->findData(QStringLiteral(":/skin/DefaultSkin.json")) != -1)
        skinCombo = c;
    REQUIRE(skinCombo != nullptr);

    INFO("combo shows: " << skinCombo->currentText().toStdString());
    CHECK(skinCombo->currentData().toString() == ":/skin/GalmuriMicroSkin.json");

    // The setting's default is the bare word "Default", not a path.
    ed->setSkin(QStringLiteral("Default"));
    CHECK(skinCombo->currentData().toString() == ":/skin/DefaultSkin.json");
  });
}

TEST_CASE("The skin editor reports the font's real style", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::registerApplicationFonts();

    // Galmuri11 ships Regular, Bold and Condensed, and "Bold" sorts before
    // "Regular", so a Regular font is exactly the case that used to be shown
    // wrong.
    const QStringList styles = QFontDatabase::styles(QStringLiteral("Galmuri11"));
    REQUIRE(styles.contains("Bold"));
    REQUIRE(styles.contains("Regular"));
    INFO("Galmuri11 styles in order: " << styles.join(", ").toStdString());

    auto& skin = score::Skin::instance();
    auto roles = skin.fonts();
    REQUIRE(!roles.empty());

    // Put a plain Regular Galmuri11 on the first role.
    QFont* f = roles.front().second;
    *f = QFont{QStringLiteral("Galmuri11")};
    f->setPixelSize(12);
    f->setStyleName(QString{});

    Scenario::Settings::SkinEditorWidget ed;
    const auto combos = ed.findChildren<QComboBox*>();
    REQUIRE(combos.size() >= 3); // skin, family, style

    // The style combo is the one populated with this family's styles.
    QComboBox* styleCombo = nullptr;
    for(auto* c : combos)
      if(c->count() == styles.size() && c->findText(QStringLiteral("Regular")) != -1)
        styleCombo = c;
    REQUIRE(styleCombo != nullptr);

    INFO("style combo shows: " << styleCombo->currentText().toStdString());
    CHECK(styleCombo->currentText() == "Regular");
  });
}

TEST_CASE("Saving a skin keeps every colour it loaded", "[integration][skin]")
{
  // "Save as..." writes Skin::toJson(). A role it does not enumerate is
  // dropped on save and left on the previous skin's value on reload; the
  // translucent cables make the same point for the alpha component.
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QFile f(QStringLiteral(":/skin/DefaultSkin.json"));
    REQUIRE(f.open(QFile::ReadOnly));
    const QJsonObject src = QJsonDocument::fromJson(f.readAll()).object();
    REQUIRE(!src.isEmpty());

    auto& skin = score::Skin::instance();
    skin.load(src);
    const QJsonObject out = skin.toJson();

    int checked = 0;
    for(auto it = src.begin(); it != src.end(); ++it)
    {
      // "fonts" and "palette" are objects and have their own round-trips.
      if(!it.value().isArray())
        continue;

      INFO("role: " << it.key().toStdString());
      REQUIRE(out.contains(it.key()));
      CHECK(out[it.key()].toArray() == it.value().toArray());
      checked++;
    }
    CHECK(checked == 50);
  });
}

TEST_CASE("A color changed in the editor is as if it was loaded", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    const auto derived = [&] {
      QStringList res;
      for(auto brush : {&skin.Base1, &skin.Base4, &skin.Transparent1, &skin.DarkGray})
        for(auto set :
            {&brush->main, &brush->darker, &brush->darker300, &brush->lighter,
             &brush->lighter180})
          res << set->brush.color().name(QColor::HexArgb)
              << set->pen1.color().name(QColor::HexArgb);
      return res << skin.BeatPen.color().name(QColor::HexArgb);
    };
    for(const char* name : {"SolarizedLight", "Default"})
    {
      CAPTURE(name);
      QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
      REQUIRE(f.open(QFile::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object());

      Scenario::Settings::SkinEditorWidget editor;
      QListWidget* colors{};
      for(auto list : editor.findChildren<QListWidget*>())
        if(!list->findItems("Base4", Qt::MatchExactly).empty())
          colors = list;
      REQUIRE(colors);
      colors->setCurrentItem(colors->findItems("Base4", Qt::MatchExactly).front());
      QLineEdit* hex{};
      for(auto edit : editor.findChildren<QLineEdit*>())
        if(edit->text() == skin.Base4.color().name(QColor::HexRgb))
          hex = edit;
      REQUIRE(hex);

      // The background last: a light one becomes dark, and the opposite
      const bool light = skin.isLight();
      for(auto [key, color] :
          {std::pair{"Base4", "#3070c0"}, std::pair{"Base1", "#a05020"},
           std::pair{"Transparent1", "#404850"}, std::pair{"DarkGray", "#707880"},
           std::pair{"Background1", light ? "#101418" : "#f8f8f0"}})
      {
        CAPTURE(key);
        colors->setCurrentItem(colors->findItems(key, Qt::MatchExactly).front());
        hex->setText(color);
        hex->editingFinished();
        const auto edited = derived();
        skin.load(skin.toJson());
        CHECK(edited == derived());
      }
      CHECK(skin.isLight() != light);
    }
    skin.load({});
  });
}
