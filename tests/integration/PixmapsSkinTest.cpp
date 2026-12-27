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

#include <Scenario/Document/Interval/SceneTag.hpp>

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

TEST_CASE("Every plus has the color of what is dropped, and its text when it is pointed at", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    const auto load = [&](const QString& name) {
      QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
      REQUIRE(f.open(QFile::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object());
    };
    QToolButton button;
    button.setAutoRaise(true);
    button.setText("+ Scene");
    Process::showAsAdd(button);
    button.resize(80, 24);
    // How many pixels have this hue, and how many that of what is on
    const auto count = [](const QImage& img, const QColor& c) {
      int n = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
        {
          const auto p = img.pixelColor(x, y);
          n += std::abs(p.red() - c.red()) + std::abs(p.green() - c.green())
                   + std::abs(p.blue() - c.blue())
               < 40;
        }
      return n;
    };
    for(const char* name : {"Default", "Dracula", "SolarizedLight", "CatppuccinLatte"})
    {
      CAPTURE(name);
      load(name);
      const auto& grid = Process::GridStyle::instance();
      const auto drawn = [&](auto draw) {
        QImage img{160, 40, QImage::Format_ARGB32_Premultiplied};
        img.fill(grid.background);
        QPainter p{&img};
        draw(p, QRectF{0., 0., 160., 40.});
        p.end();
        return img;
      };
      const auto check = [&](const QImage& img, const QColor& ground, int least) {
        const auto add = Process::addColor(ground);
        CHECK(score::contrast(add, ground) >= 1.95);
        CHECK(count(img, add) >= least);
        CHECK(count(img, grid.on) == 0);
      };
      using enum Process::Place;
      const auto none = score::ButtonTile::None;
      check(
          drawn([&](QPainter& p, const QRectF& r) { grid.add(p, r, none); }),
          grid.background, 12);
      // Its text as the others, until it is pointed at or something is dragged
      const auto area = [&](Process::Place place) {
        return drawn([&, place](QPainter& p, const QRectF& r) {
          grid.emptyArea(p, r, "Process", place);
        });
      };
      const auto orange = Process::addColor(grid.background);
      check(area(Rest), grid.background, 12);
      CHECK(count(area(Rest), grid.light) >= 30);
      for(const auto place : {Hovered, Fits, Lands})
        CHECK(count(area(place), orange) >= count(area(Rest), orange) + 20);
      check(
          drawn([&](QPainter& p, const QRectF& r) { grid.emptyPlace(p, r, Hovered); }),
          grid.background, 12);
      check(
          drawn([&](QPainter& p, const QRectF& r) {
        Scenario::paintSceneAdd(p, r.center() + QPointF{0.5, 0.5}, grid.background, none);
          }),
          grid.background, 12);
      {
        const auto palette = QApplication::palette();
        const auto window = palette.color(QPalette::Window);
        const auto look = [&](QEvent::Type type) {
          QEvent ev{type};
          QApplication::sendEvent(&button, &ev);
          return button.grab().toImage();
        };
        CHECK(button.text() == "Scene");
        const auto rest = look(QEvent::Leave);
        check(rest, window, 12);
        CHECK(count(rest, palette.color(QPalette::ButtonText)) >= 12);
        CHECK(count(look(QEvent::Enter), Process::addColor(window))
              > count(rest, Process::addColor(window)) + 12);
        look(QEvent::Leave);
      }
    }
    load("Default");
  });
}

