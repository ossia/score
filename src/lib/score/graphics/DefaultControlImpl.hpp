#pragma once
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QPointer>
#include <QTimer>

#include <cmath>

namespace score
{
struct DefaultControlImpl
{
  //! Beyond what mapping a value to its range and back rounds
  static bool differs(double a, double b) noexcept { return std::abs(a - b) > 1e-12; }

  //! Whether the control was elsewhere
  static bool setToInit(auto& self) noexcept
  {
    const auto before = self.m_value;
    self.m_value = self.unmap(self.init);
    return differs(before, self.m_value);
  }

  static void editWidgetInContextMenu(
      auto& self, QGraphicsScene* scene, QGraphicsItem* obj, double v)
  {
    self.m_value = self.unmap(v);

    QPointer p{&self};
    if constexpr(requires { self.m_noValueChangeOnMove; })
    {
      if(!self.m_noValueChangeOnMove)
        self.sliderMoved();
    }
    else
    {
      self.sliderMoved();
    }

    if(p)
    {
      self.update();
    }
    else
    {
      QTimer::singleShot(0, &self, [scene, obj] {
        scene->removeItem(obj);
        delete obj;
      });
    }
  }
};
}
