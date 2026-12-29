// Process::Pixmaps used to build every pixmap once, from the skin and the
// device pixel ratio in force at first use, and never again. The cyan of the
// processes' header buttons is the default skin's: other skins make it
// readable on their nodes, a grey skin replaces it with its own emphasis.

#include <score_test/App.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/FormColumns.hpp>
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

TEST_CASE("The buttons of the score have one color for on, one for off", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto& skin = score::Skin::instance();
    const auto load = [&](const QString& name) {
      QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
      REQUIRE(f.open(QFile::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object());
    };
    const auto ink = [](const QPixmap& pix) {
      const QImage img = pix.toImage().convertToFormat(QImage::Format_ARGB32);
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(qAlpha(img.pixel(x, y)) == 255)
            return QColor::fromRgb(img.pixel(x, y));
      return QColor{};
    };
    using enum Process::IconState;
    for(const char* name :
        {"Default", "Dracula", "SolarizedLight", "CatppuccinLatte", "IEEE"})
    {
      CAPTURE(name);
      load(name);
      const auto& pix = Process::Pixmaps::instance();
      const auto& grid = Process::GridStyle::instance();
      const auto node = skin.Emphasis5.color();
      for(const auto* icon :
          {&pix.node_on, &pix.unmuted,
           &pix.interval_play, &pix.interval_stop, &pix.preset,
           &pix.full_view, &pix.grip, &pix.roll, &pix.unroll})
        CHECK(ink(*icon) == Process::iconColor(On, node));
      for(const auto* icon :
          {&pix.node_muted, &pix.node_bypassed, &pix.muted,
           &pix.record_off})
        CHECK(ink(*icon) == Process::iconColor(Off, node));
      // What is armed or records
      for(const auto* icon : {&pix.record_on, &pix.recording})
        CHECK(ink(*icon) == score::readable(Process::recordRed(), node, 3.));
      CHECK(grid.on == Process::iconColor(On, grid.background));
      CHECK(grid.playing(grid.header) == Process::iconColor(On, grid.header));
      CHECK(score::contrast(grid.on, grid.buttonText(true)) >= 3.);

      // What is on in the sequencers, and what is pointed at
      const auto drawn = [&](auto draw) {
        QImage img{60, 16, QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::black);
        QPainter p{&img};
        draw(p, QRectF{0., 0., 60., 16.});
        p.end();
        return img.pixelColor(4, 8);
      };
      const auto toggle = [&](bool on, bool hovered) {
        return drawn([&](QPainter& p, const QRectF& r) { grid.toggle(p, r, {}, on, hovered); });
      };
      const auto value = [&](bool hovered) {
        return drawn([&](QPainter& p, const QRectF& r) { grid.value(p, r, {}, hovered); });
      };
      CHECK(toggle(true, false).rgb() == grid.on.rgb());
      CHECK(toggle(false, false) == value(false));
      CHECK(toggle(false, true) == value(true));
      CHECK(value(true) != value(false));
    }
    load("Default");
  });
}

TEST_CASE("A button that is not available is grey", "[integration][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    // At rest an auto-raised button has no tile. Check both the window and
    // the raised interval inspector header that carries Full view.
    const int window = qGray(QApplication::palette().color(QPalette::Window).rgb());
    const int header = qGray(Inspector::raised(QWidget{}, 0.06).rgb());
    const auto off = QStringLiteral(":/icons/fullview_off.png");
    const auto on = QStringLiteral(":/icons/fullview_on.png");
    for(const auto& icon : {makeIcons(on, on, off, off), makeIcons(on, off, off)})
    {
      const auto image = [&](QIcon::Mode mode, QIcon::State state = QIcon::Off) {
        return icon.pixmap(QSize{28, 28}, 1., mode, state).toImage().convertToFormat(
            QImage::Format_ARGB32);
      };
      const auto normal = image(QIcon::Normal), disabled = image(QIcon::Disabled);
      const auto checked = image(QIcon::Normal, QIcon::On);
      REQUIRE(disabled.size() == normal.size());
      REQUIRE(!checked.isNull());
      REQUIRE(checked != normal);
      CHECK(disabled != normal);
      CHECK(disabled != checked);
      // Also when it is on
      CHECK(image(QIcon::Disabled, QIcon::On) == disabled);
      int seen = 0;
      for(int y = 0; y < normal.height(); y++)
        for(int x = 0; x < normal.width(); x++)
          if(qAlpha(normal.pixel(x, y)) == 255)
          {
            seen++;
            CHECK(qAlpha(disabled.pixel(x, y)) == 255);
            const int ink = qGray(normal.pixel(x, y));
            const int grey = qGray(disabled.pixel(x, y));
            for(const int ground : {window, header})
            {
              const int direction = ink > ground ? 1 : -1;
              CHECK(direction * (grey - ground) > 0);
              CHECK(direction * (ink - grey) > 60);
            }
          }
      CHECK(seen > 0);
    }
  });
}

TEST_CASE("What is written with a light skin can be read", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto read = [](const QString& name) {
      QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
      REQUIRE(f.open(QFile::ReadOnly));
      return QJsonDocument::fromJson(f.readAll()).object();
    };
    auto& skin = score::Skin::instance();
    const auto& style = Process::Style::instance();
    for(const char* name : {"CatppuccinLatte", "SolarizedLight", "IEEE"})
    {
      CAPTURE(name);
      skin.load(read(name));
      REQUIRE(skin.isLight());
      const auto view = skin.Background1.color(), node = skin.Emphasis5.color();
      for(const QColor& ground : {view, node})
      {
        // The names of notes, the entries of a list, and the chosen one
        CHECK(score::contrast(skin.Gray.color(), ground) >= 3.);
        CHECK(score::contrast(skin.Base4.color(), ground) >= 4.);
        CHECK(score::contrast(skin.Base1.color(), ground) >= 3.4);
        CHECK(score::contrast(skin.Warn1.color(), ground) >= 3.);
        CHECK(score::contrast(skin.Port2.color(), ground) >= 3.);
      }
      // The chosen entry stands out, also without colours
      CHECK(
          score::contrast(skin.Base4.color(), node)
          > score::contrast(skin.Gray.color(), node));
      // The numbers of the time ruler
      CHECK(
          score::contrast(
              style.TimeRulerSmallPen().color(), style.MinimapBackground().color())
          >= 3.);
      // The arrow that unfolds an interval, and the "+" of the grids
      for(const auto* icon :
          {&Process::Pixmaps::instance().roll, &Process::Pixmaps::instance().add})
      {
        const QImage img = icon->toImage().convertToFormat(QImage::Format_ARGB32);
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
            if(qAlpha(img.pixel(x, y)) == 255)
              CHECK(score::contrast(QColor::fromRgb(img.pixel(x, y)), node) >= 2.95);
      }
    }
    skin.load(read(QStringLiteral("Default")));
  });
}
