// Process::Pixmaps used to build every pixmap once, from the skin and the
// device pixel ratio in force at first use, and never again. The cyan of the
// processes' header buttons is the default skin's: other skins make it
// readable on their nodes, a grey skin replaces it with its own emphasis.

#include <score_test/App.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/SetIcons.hpp>

#include <Process/LiveTake.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>


#include <QApplication>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("The skin-drawn pixmaps follow the skin", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto read = [](const char* path) {
      QFile f{QString::fromUtf8(path)};
      REQUIRE(f.open(QFile::ReadOnly));
      return QJsonDocument::fromJson(f.readAll()).object();
    };
    auto& skin = score::Skin::instance();

    skin.load(read(":/skin/DefaultSkin.json"));
    const QImage dark = Process::Pixmaps::instance().metricHandle.toImage();
    REQUIRE(!dark.isNull());

    // Solarized Light's Gray is (96,112,114) against Default's (127,127,127).
    skin.load(read(":/skin/SolarizedLightSkin.json"));
    const QImage light = Process::Pixmaps::instance().metricHandle.toImage();

    CHECK(dark != light);

    skin.load(read(":/skin/DefaultSkin.json"));
    CHECK(Process::Pixmaps::instance().metricHandle.toImage() == dark);
  });
}

TEST_CASE("The header buttons' cyan follows the skin", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto read = [](const char* path) {
      QFile f{QString::fromUtf8(path)};
      REQUIRE(f.open(QFile::ReadOnly));
      return QJsonDocument::fromJson(f.readAll()).object();
    };
    auto& skin = score::Skin::instance();
    // The opaque pixels of the preset button, the folder of a node's header
    const auto inks = [] {
      const QImage img = Process::Pixmaps::instance().preset.toImage().convertToFormat(
          QImage::Format_ARGB32);
      std::vector<QColor> res;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(qAlpha(img.pixel(x, y)) == 255)
            res.push_back(QColor::fromRgb(img.pixel(x, y)));
      REQUIRE(!res.empty());
      return res;
    };

    skin.load(read(":/skin/DefaultSkin.json"));
    for(const QColor& c : inks())
      CHECK(c == QColor{"#03c3dd"});

    // A grey skin: no cyan left
    skin.load(read(":/skin/IEEESkin.json"));
    for(const QColor& c : inks())
      CHECK(c.hslSaturationF() < 0.2);

    // A light one: still cyan, readable on its nodes
    skin.load(read(":/skin/CatppuccinLatteSkin.json"));
    for(const QColor& c : inks())
    {
      CHECK(c.hslSaturationF() > 0.3);
      CHECK(score::contrast(c, skin.Emphasis5.color()) >= 2.95);
    }

    // Its colours edited, as the skin editor does, without loading a skin
    skin.load(read(":/skin/DefaultSkin.json"));
    // (made grey: no cyan left)
    skin.Emphasis1.reload(QColor{"#9a9a9a"});
    skin.changed();
    for(const QColor& c : inks())
      CHECK(c.hslSaturationF() < 0.2);

    skin.load(read(":/skin/DefaultSkin.json"));
  });
}
