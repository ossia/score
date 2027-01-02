#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <score/model/Skin.hpp>

#include <score_test/ExposedPaint.hpp>

namespace score::test
{
//! How many pixels of a part of an item have the exact color of a type of port:
//! those of the circles which say what goes in and out of it. Zero for less than
//! a circle.
inline int
port_pixels(QGraphicsItem& item, const QRectF& part, Process::PortType type)
{
  const auto all = item.boundingRect().toAlignedRect();
  const auto img = paint_part(item, all);
  const auto color = Process::portBrush(type).main.brush.color().rgb();
  const auto r = part.toRect().translated(-all.topLeft()) & img.rect();
  int res = 0;
  for(int y = r.top(); y <= r.bottom(); y++)
    for(int x = r.left(); x <= r.right(); x++)
      res += img.pixel(x, y) == color;
  return res >= 12 ? res : 0;
}
}
