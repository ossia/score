// A trigger blinks while it waits for its quantization date: each frame of
// the blink is the whole icon, whatever the pixel density of the icons.

#include <score_test/App.hpp>

#include <Scenario/Document/TimeSync/TriggerView.hpp>

#include <QGraphicsScene>
#include <QImage>
#include <QPainter>

#include <catch2/catch_test_macros.hpp>

namespace
{
//! Bounding box of what is not transparent
QRect drawn(const QImage& img)
{
  QRect r;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
      if(qAlpha(img.pixel(x, y)) > 40)
        r |= QRect{x, y, 1, 1};
  return r;
}
}

TEST_CASE("A waiting trigger shows its whole icon", "[integration][scenario][trigger]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    QGraphicsScene scene;
    auto* trigger = new Scenario::TriggerView{nullptr};
    scene.addItem(trigger);

    const auto render = [&] {
      const QSize size = trigger->boundingRect().size().toSize();
      QImage img{size, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QPainter p{&img};
      scene.render(&p, QRectF{QPointF{}, QSizeF{size}}, trigger->sceneBoundingRect());
      return img;
    };

    const QRect idle = drawn(render());
    REQUIRE(idle.width() > 8);

    trigger->onWaitStart();
    // Every frame of the blink covers what the icon covers
    for(int frame = 0; frame < 30; frame++)
    {
      const QRect waiting = drawn(render());
      INFO("frame " << frame);
      CHECK(std::abs(waiting.width() - idle.width()) <= 2);
      CHECK(std::abs(waiting.height() - idle.height()) <= 2);
    }
    trigger->onWaitEnd();
  });
}
