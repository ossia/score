// Text drawn by hand in a box: what is seen of it is in the middle, on the line of
// its neighbours, whatever the font, the height of the box and the scale.

#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>

#include <QImage>
#include <QPainter>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>

#include <cmath>

namespace
{
//! In pixels, of what is mostly covered
QRectF inkOf(const QImage& img)
{
  int left = img.width(), right = -1, top = img.height(), bottom = -1;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
      if(qRed(img.pixel(x, y)) > 110)
      {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
  return {QPointF(left, top), QPointF(right + 1, bottom + 1)};
}

QRectF draw(
    const QFont& font, const QRectF& box, Qt::Alignment align, const QString& text,
    double scale)
{
  QImage img{QSize(int(140 * scale), int(60 * scale)), QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  {
    QPainter p{&img};
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(scale, scale);
    p.setFont(font);
    p.setPen(Qt::white);
    score::drawTextIn(p, box, align, text);
  }
  return inkOf(img);
}
}

TEST_CASE("Text is in the middle of its box", "[text]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const auto& skin = score::Skin::instance();
    const double scale = GENERATE(1., 2.);
    const auto font
        = GENERATE_REF(as<const QFont*>{}, &skin.Medium7Pt, &skin.Medium8Pt, &skin.Medium10Pt);
    const double height = GENERATE(15., 16., 17., 20.);
    const QRectF box{10., 8., 110., height};
    CAPTURE(scale, font->pixelSize(), height);
    // Those that are as high as an H
    for(const auto text : {"H", "MIDI", "FILE", "15"})
    {
      CAPTURE(text);
      const auto ink = draw(*font, box, Qt::AlignHCenter, text, scale);
      const auto over = ink.top() - box.top() * scale;
      const auto under = box.bottom() * scale - ink.bottom();
      CHECK(std::abs(over - under) <= 1.);
      const auto before = ink.left() - box.left() * scale;
      const auto after = box.right() * scale - ink.right();
      CHECK(std::abs(before - after) <= 2.);

      // The same margin at both sides
      const auto left = draw(*font, box, Qt::AlignLeft, text, scale);
      const auto right = draw(*font, box, Qt::AlignRight, text, scale);
      const auto first = left.left() - box.left() * scale;
      const auto last = box.right() * scale - right.right();
      CHECK(first >= 0.);
      CHECK(last >= 0.);
      CHECK(std::abs(first - last) <= 2.);
    }
    // On one line, whatever goes above or under it
    const auto line = draw(*font, box, Qt::AlignLeft, "H", scale);
    CHECK(draw(*font, box, Qt::AlignLeft, "Dry", scale).top() == line.top());
    CHECK(draw(*font, box, Qt::AlignRight, "100 %", scale).bottom() == line.bottom());
  });
}
