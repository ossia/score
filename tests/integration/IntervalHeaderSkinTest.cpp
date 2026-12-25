// The interval name is rasterised into a pixmap by on_textChanged(), which
// only ever ran on name, label, hover and selection changes. A skin switch
// changes the font and the pen and moves none of those.

#include <score_test/App.hpp>

#include <score/model/Skin.hpp>

#include <Scenario/Document/Interval/FullView/Timebar.hpp>
#include <Scenario/Document/Interval/IntervalHeader.hpp>

#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

namespace
{
struct CountingHeader final : Scenario::IntervalHeader
{
  int redraws{};

  QRectF boundingRect() const override { return {}; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }
  void setState(State s) override { m_state = s; }
  void on_textChanged() override { redraws++; }
};
}

TEST_CASE("An interval header re-renders its name on a skin change", "[integration][skin]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto read = [](const char* path) {
      QFile f{QString::fromUtf8(path)};
      REQUIRE(f.open(QFile::ReadOnly));
      return QJsonDocument::fromJson(f.readAll()).object();
    };

    auto& skin = score::Skin::instance();
    CountingHeader h;
    REQUIRE(h.redraws == 0);

    skin.load(read(":/skin/GalmuriMicroSkin.json"));
    CHECK(h.redraws == 1);

    skin.load(read(":/skin/DefaultSkin.json"));
    CHECK(h.redraws == 2);
  });
}

TEST_CASE("The lines of the beats are lighter than those of the bars", "[integration][skin][grid]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto load = [](const QString& name) {
      QFile f{":/skin/" + name + "Skin.json"};
      REQUIRE(f.open(QFile::ReadOnly));
      score::Skin::instance().load(QJsonDocument::fromJson(f.readAll()).object());
    };
    const auto contrast = [](auto&& bars) {
      const QColor background = score::Skin::instance().Background1.color();
      QImage img{20, 20, QImage::Format_ARGB32_Premultiplied};
      img.fill(background);
      bars.positions = {QLineF{10.5, 0., 10.5, 20.}};
      QStyleOptionGraphicsItem opt;
      opt.exposedRect = QRectF{0., 0., 20., 20.};
      QPainter p{&img};
      bars.paint(&p, &opt, nullptr);
      p.end();
      return std::abs(qGray(img.pixel(10, 10)) - qGray(background.rgb()));
    };
    for(const char* name :
        {"Default", "SolarizedLight", "CatppuccinLatte", "IEEE", "Dracula"})
    {
      CAPTURE(name);
      load(name);
      const int bar = contrast(Scenario::LightBars{});
      const int beat = contrast(Scenario::LighterBars{});
      CHECK(beat > 0);
      CHECK(beat < bar);
      // As it always was on a dark skin
      const auto& skin = score::Skin::instance();
      const auto background = skin.Background1.color();
      if(background.lightness() < 128)
        CHECK(
            beat
            == std::abs(
                qGray(skin.DarkGray.darker300.brush.color().rgb())
                - qGray(background.rgb())));
    }
    // Half of the opacity of the bars, whatever it is
    score::Skin::instance().load(QJsonObject{
        {"Background1", QJsonArray{255, 255, 255}},
        {"DarkGray", QJsonArray{0, 0, 0, 100}}});
    const int beat = contrast(Scenario::LighterBars{});
    CHECK(beat > 0);
    CHECK(beat < contrast(Scenario::LightBars{}));
    load("Default");
  });
}
