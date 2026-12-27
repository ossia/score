// The border of what is selected: a pixel of the screen, inside its rectangle, at any
// zoom and wherever it is.

#include <Process/Style/GridStyle.hpp>

#include <QImage>
#include <QPainter>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>

#include <cmath>

TEST_CASE("The border of what is selected is a pixel at any zoom", "[selection][paint]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const double scale = GENERATE(0.4, 0.83, 1., 1.37, 2., 3.3);
    const double shift = GENERATE(0., 0.3, 7.6);
    const double radius = GENERATE(0., 3.);
    CAPTURE(scale, shift, radius);
    const QRectF box{12., 9., 60., 33.};
    QImage img{300, 200, QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    QPainter p{&img};
    p.translate(shift, shift);
    p.scale(scale, scale);
    const auto at = p.deviceTransform().mapRect(box);
    Process::GridStyle::selected(p, box, radius);
    p.end();

    const auto blue = Process::GridStyle::instance().selection.rgb();
    const int left = int(std::round(at.left())), right = int(std::round(at.right())) - 1;
    const int top = int(std::round(at.top())), bottom = int(std::round(at.bottom())) - 1;
    const int x = (left + right) / 2, y = (top + bottom) / 2;
    for(int i = 0; i < img.width(); i++)
    {
      INFO(i << " " << left << " " << right);
      CHECK((img.pixel(i, y) == blue) == (i == left || i == right));
    }
    for(int j = 0; j < img.height(); j++)
    {
      INFO(j << " " << top << " " << bottom);
      CHECK((img.pixel(x, j) == blue) == (j == top || j == bottom));
    }
    // At the smallest scales, there is no room for round corners
    if(scale >= 1.)
      CHECK((img.pixel(left, top) == blue) == (radius == 0.));
  });
}
