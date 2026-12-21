// The canvas zooms: its text must keep its spacing when it does
#include <score/model/Skin.hpp>

#include <QFile>
#include <QFontMetricsF>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <cmath>

namespace
{
//! Laid out at the font's size then zoomed, against laid out at the zoomed
//! size: the difference is what opens gaps inside words when the canvas zooms
double zoomDrift(QFont font, const QString& text, int zoom)
{
  const double small = QFontMetricsF{font}.horizontalAdvance(text);
  font.setPixelSize(font.pixelSize() * zoom);
  const double large = QFontMetricsF{font}.horizontalAdvance(text);
  return std::abs(small * zoom - large);
}

void checkCanvasFonts(const score::Skin& skin)
{
  const QString text = QStringLiteral("Clock source Enabled Disabled MTC offset Texture Out");
  for(const QFont* font :
      {&skin.SansFontSmall, &skin.Bold10Pt, &skin.Medium8Pt, &skin.Medium10Pt,
       &skin.TitleFont, &skin.SectionTitleFont, &skin.SliderFont})
  {
    INFO(font->toString().toStdString());
    // A pixel at most over the whole sentence
    CHECK(zoomDrift(*font, text, 2) <= 1.);
  }
}
}

TEST_CASE("The canvas' text keeps its spacing when zoomed", "[integration][gui][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    score::registerApplicationFonts();
    auto& skin = score::Skin::instance();
    SECTION("Default")
    {
      checkCanvasFonts(skin);
    }
    SECTION("Default 11 px")
    {
      QFile f{QStringLiteral(":/skin/Default11pxSkin.json")};
      REQUIRE(f.open(QIODevice::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object(), score::Skin::Fonts);
      checkCanvasFonts(skin);
      skin.load(QJsonObject{}, score::Skin::Fonts);
    }
  });
}
