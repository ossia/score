#pragma once
#include <QGraphicsItem>
#include <QImage>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <catch2/catch_test_macros.hpp>

namespace score::test
{
//! A part of an item, as wide and as high as all of it
inline QImage paint_part(QGraphicsItem& item, const QRect& part)
{
  const QRect all = item.boundingRect().toAlignedRect();
  QImage img{all.size(), QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  QPainter p{&img};
  p.translate(-all.topLeft());
  p.setClipRect(part);
  QStyleOptionGraphicsItem opt;
  opt.exposedRect = part;
  item.paint(&p, &opt, nullptr);
  p.end();
  return img;
}

//! Thin parts of an item painted alone, as when a cursor goes over it, are as
//! in the whole item.
//! `rounded`: how many pixels of a part may differ, where a shape ends in the middle of
//! one: Qt rounds it another way once it is clipped.
inline void check_exposed_parts(QGraphicsItem& item, int rounded = 0)
{
  const QRect all = item.boundingRect().toAlignedRect();
  REQUIRE(all.width() > 100);
  REQUIRE(all.height() > 50);
  const auto paint = [&](const QRect& part) {
    return paint_part(item, part).copy(part.translated(-all.topLeft()));
  };
  const QImage whole = paint(all);
  const auto same = [&](const QRect& part) {
    INFO(part.x() << " " << part.y() << " " << part.width() << "x" << part.height());
    int different = 0;
    if(const auto a = paint(part), b = whole.copy(part.translated(-all.topLeft())); a != b)
      for(int y = 0; y < a.height(); y++)
        for(int x = 0; x < a.width(); x++)
          if(a.pixel(x, y) != b.pixel(x, y) && ++different)
            UNSCOPED_INFO(x << " " << y << ": " << std::hex << a.pixel(x, y) << " / " << b.pixel(x, y) << std::dec);
    CHECK(different <= rounded);
  };
  for(int x = all.left() + 7; x < all.right() - 4; x += 41)
    same({x, all.top(), 3, all.height()});
  for(int y = all.top() + 3; y < all.bottom() - 4; y += 17)
    same({all.left(), y, all.width(), 3});
}
}
