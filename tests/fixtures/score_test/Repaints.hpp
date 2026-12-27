#pragma once
#include <QEvent>
#include <QObject>
#include <QPaintEvent>
#include <QRegion>
#include <QWidget>

#include <catch2/catch_message.hpp>

namespace score::test
{
//! What of a widget is painted
struct Repaints final : QObject
{
  explicit Repaints(QWidget& w) { w.installEventFilter(this); }
  bool eventFilter(QObject*, QEvent* e) override
  {
    if(e->type() == QEvent::Paint)
    {
      const auto& region = static_cast<QPaintEvent*>(e)->region();
      m_region += region;
      m_total += areaOf(region);
    }
    return false;
  }
  double area() const
  {
    for(const auto& r : m_region)
      UNSCOPED_INFO(r.x() << " " << r.y() << " " << r.width() << "x" << r.height());
    return areaOf(m_region);
  }
  bool contains(QPoint p) const { return m_region.contains(p); }
  //! With what is painted several times
  double total() const { return m_total; }

private:
  static double areaOf(const QRegion& region)
  {
    double sum = 0.;
    for(const auto& r : region)
      sum += double(r.width()) * r.height();
    return sum;
  }
  QRegion m_region;
  double m_total{};
};
}
