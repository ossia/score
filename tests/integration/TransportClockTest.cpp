// The transport's clock shows its whole time, in every skin and after
// switching skins
#include <Scenario/Application/Menus/TransportDisplay.hpp>

#include <score/model/Skin.hpp>

#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>

namespace
{
//! The first and last columns of the clock with ink, -1 when there is none
std::pair<int, int> inkColumns(QWidget& clock)
{
  const QImage img = clock.grab().toImage();
  const QRgb bg = img.pixel(0, 0);
  int first = -1, last = -1;
  for(int x = 0; x < img.width(); x++)
    for(int y = 0; y < img.height(); y++)
      if(qGray(img.pixel(x, y)) > qGray(bg) + 40)
      {
        if(first < 0)
          first = x;
        last = x;
        break;
      }
  return {first, last};
}

//! The clock's time drawn whole: as wide as in a clock with room to spare.
//! It is right-aligned: what does not fit is cut on the left.
void checkWhole(Scenario::TransportDisplay& clock)
{
  Scenario::TransportDisplay roomy;
  roomy.setMusical(false);
  roomy.setFixedSize(clock.width() + 200, clock.height());
  roomy.show();
  score::test::settle();
  const auto [first, last] = inkColumns(clock);
  const auto [rfirst, rlast] = inkColumns(roomy);
  INFO("clock " << first << ".." << last << " of " << clock.width() << ", with room "
                << rfirst << ".." << rlast);
  REQUIRE(rfirst >= 0);
  CHECK(first > 0);
  CHECK(last - first == rlast - rfirst);
}
}

TEST_CASE("The clock's time is whole in seconds, before and after a skin switch", "[integration][gui][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    score::registerApplicationFonts();
    auto& skin = score::Skin::instance();
    Scenario::TransportDisplay clock;
    clock.setMusical(false);
    clock.show();
    score::test::settle();
    checkWhole(clock);

    QFile f{QStringLiteral(":/skin/Default11pxSkin.json")};
    REQUIRE(f.open(QIODevice::ReadOnly));
    skin.load(QJsonDocument::fromJson(f.readAll()).object(), score::Skin::Fonts);
    score::test::settle();
    checkWhole(clock);

    skin.load(QJsonObject{}, score::Skin::Fonts);
  });
}
