// A widget that copies qApp's palette to tint itself pins every role it
// copied and stops following later skins. Only the tinted roles may resolve.

#include <score_test/App.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QWidget>

#include <catch2/catch_test_macros.hpp>

namespace
{
int setRoles(const QPalette& p)
{
  int n = 0;
  for(int r = 0; r < QPalette::NColorRoles; r++)
    if(p.isBrushSet(QPalette::Active, QPalette::ColorRole(r)))
      n++;
  return n;
}
}

TEST_CASE("The values and the addresses can be read on light skins", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    for(const char* name : {"SolarizedLight", "CatppuccinLatte", "IEEE", "Default"})
    {
      CAPTURE(name);
      QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
      REQUIRE(f.open(QFile::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object());

      if(!skin.isLight())
      {
        CHECK(skin.Base4.lighter180.brush.color() == skin.Base4.color().lighter(180));
        CHECK(skin.Base1.lighter180.brush.color() == skin.Base1.color().lighter(180));
        continue;
      }
      for(auto brush : {&skin.Base1, &skin.Base4})
        CHECK(score::contrast(brush->lighter180.brush.color(), skin.Background1.color()) > 4.);
      for(auto v : {score::InputValidity::Unknown, score::InputValidity::Invalid})
      {
        QWidget w;
        score::setInputValidity(w, v);
        const auto base = w.palette().color(QPalette::Base);
        CHECK(score::contrast(w.palette().color(QPalette::Text), base) > 4.5);
        CHECK(base != skin.Background1.color());
      }
    }
  });
}

TEST_CASE("A field is tinted for its own background, not for that of the canvas", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    const auto check = [] {
      for(auto v : {score::InputValidity::Unknown, score::InputValidity::Invalid})
      {
        QWidget w;
        const auto text = w.palette().color(QPalette::Text);
        const auto base = w.palette().color(QPalette::Base);
        score::setInputValidity(w, v);
        CHECK(w.palette().color(QPalette::Base) != base);
        CHECK(score::contrast(text, w.palette().color(QPalette::Base)) > 4.5);
      }
    };
    // Dark widgets around a light canvas, then the opposite
    skin.load(QJsonObject{{"Background1", QJsonArray{255, 255, 255}}});
    check();
    skin.load(QJsonObject{
        {"Background1", QJsonArray{20, 20, 20}},
        {"palette", QJsonObject{{"Base", "#ffffff"}, {"Text", "#101010"}}}});
    check();
    skin.load({});
  });
}

TEST_CASE("A validity tint pins only the roles it sets", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QWidget w;

    score::setInputValidity(w, score::InputValidity::Invalid);
    CHECK(setRoles(w.palette()) == 3);
    CHECK(w.palette().isBrushSet(QPalette::Active, QPalette::Base));

    // Back to valid: nothing pinned, so the widget inherits again.
    score::setInputValidity(w, score::InputValidity::Valid);
    CHECK(setRoles(w.palette()) == 0);
  });
}

TEST_CASE("A tinted widget follows the skin", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    auto read = [](const char* path) {
      QFile f{QString::fromUtf8(path)};
      REQUIRE(f.open(QFile::ReadOnly));
      return QJsonDocument::fromJson(f.readAll()).object();
    };
    skin.load(read(":/skin/DefaultSkin.json"));

    QWidget w;
    score::setInputValidity(w, score::InputValidity::Invalid);
    const QColor before = w.palette().color(QPalette::Base);
    REQUIRE(before == skin.Warn3.darker.brush.color());

    skin.load(read(":/skin/NordSkin.json"));

    CHECK(w.palette().color(QPalette::Base) != before);
    CHECK(w.palette().color(QPalette::Base) == skin.Warn3.darker.brush.color());
  });
}

TEST_CASE("An address fragment field tints on bad input", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    State::AddressFragmentLineEdit e{nullptr};

    e.setText(QStringLiteral("valid_name"));
    CHECK(setRoles(e.palette()) == 0);

    e.setText(QStringLiteral("bad/name"));
    CHECK(setRoles(e.palette()) == 3);
  });
}
