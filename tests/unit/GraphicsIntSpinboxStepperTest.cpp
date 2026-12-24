// The +/- strip of the int spinbox (and the combo box's, which shares it):
// a click on a half steps the value by one within the range, and a held half
// flashes in the text's orange.

#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/graphics/widgets/QGraphicsSpinbox.hpp>
#include <score/graphics/widgets/Stepper.hpp>
#include <score/model/Skin.hpp>

#include <score_test/App.hpp>

#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <catch2/catch_all.hpp>

namespace
{
struct Scene final : public QGraphicsScene
{
  using QGraphicsScene::sendEvent;
};

QPointF onHalf(const QRectF& box, int dir)
{
  const QRectF strip = score::Stepper::rect(box);
  return {
      strip.center().x(), dir > 0 ? strip.top() + strip.height() / 4.
                                  : strip.bottom() - strip.height() / 4.};
}

void send(Scene& scene, QGraphicsItem& item, QEvent::Type type, QPointF at)
{
  QGraphicsSceneMouseEvent ev{type};
  ev.setButton(Qt::LeftButton);
  ev.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
  ev.setScreenPos({500, 500});
  ev.setLastScreenPos({500, 500});
  ev.setButtonDownScreenPos(Qt::LeftButton, {500, 500});
  ev.setScenePos(at);
  ev.setPos(at);
  scene.sendEvent(&item, &ev);
}

void click(Scene& scene, QGraphicsItem& item, int dir)
{
  const auto at = onHalf(item.boundingRect(), dir);
  send(scene, item, QEvent::GraphicsSceneMousePress, at);
  send(scene, item, QEvent::GraphicsSceneMouseRelease, at);
}

QImage render(QGraphicsItem& item)
{
  const QRectF r = item.boundingRect();
  QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::transparent);
  QPainter p{&img};
  QStyleOptionGraphicsItem opt;
  item.paint(&p, &opt, nullptr);
  return img;
}

// A point of the upper half away from the + glyph.
QColor upperHalfBackground(QGraphicsItem& item)
{
  const QRectF strip = score::Stepper::rect(item.boundingRect());
  const auto img = render(item);
  return img.pixelColor(QPoint(int(strip.left()) + 1, int(strip.top()) + 2));
}
}

namespace
{
// Whether something is drawn in the text's colour in these columns
bool drawnBetween(const QImage& img, int left, int right)
{
  const QColor text = score::Skin::instance().Base4.main.brush.color();
  for(int y = 0; y < img.height(); y++)
    for(int x = left; x < right; x++)
      if(const QColor c = img.pixelColor(x, y);
         std::abs(c.red() - text.red()) + std::abs(c.green() - text.green())
             + std::abs(c.blue() - text.blue())
         < 60)
        return true;
  return false;
}

// The value stays as it was, the unit is in the width the box takes for it
template <typename Box>
void checkSuffix(double value, double strip)
{
  Box plain{nullptr}, box{nullptr};
  for(auto* b : {&plain, &box})
  {
    b->setRange(0., 1000., 0.);
    b->setValue(value);
  }
  const QGraphicsItem& item = box;
  const QRectF before = item.boundingRect();
  box.setSuffix(" Hz");
  const QRectF with = item.boundingRect();
  CHECK(with.width() > before.width());
  CHECK(with.height() == before.height());

  const QFontMetricsF metrics{score::Skin::instance().Medium8Pt};
  const int number = 2 + int(metrics.horizontalAdvance("100"));
  const auto a = render(plain), b = render(box);
  CHECK(a.copy(3, 3, number - 3, a.height() - 6) == b.copy(3, 3, number - 3, b.height() - 6));
  const int end = int(with.width() - strip) - 1;
  const int unit = 2 + int(metrics.horizontalAdvance("100 "));
  CHECK(drawnBetween(b, unit, end));

  box.setSuffix("");
  CHECK(item.boundingRect() == before);
  CHECK(render(box) == a);
}
}

TEST_CASE("a spin box shows the unit of its value", "[widgets][suffix]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    checkSuffix<score::QGraphicsIntSpinbox>(
        100., score::Stepper::stripWidth(QRectF{0., 0., 40., 20.}));
    checkSuffix<score::QGraphicsSpinbox>(0.1, 0.);
  });
}

TEST_CASE("the int spinbox steps by one within its range", "[widgets][stepper]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Scene scene;
    score::QGraphicsIntSpinbox item{nullptr};
    scene.addItem(&item);
    item.setRange(0, 3, 0);
    item.setValue(1);

    int moved{}, released{};
    QObject::connect(&item, &score::QGraphicsIntSpinbox::sliderMoved, &item, [&] { moved++; });
    QObject::connect(
        &item, &score::QGraphicsIntSpinbox::sliderReleased, &item, [&] { released++; });

    click(scene, item, +1);
    CHECK(item.value() == 2);
    click(scene, item, +1);
    click(scene, item, +1);
    CHECK(item.value() == 3); // stops at the maximum
    click(scene, item, -1);
    CHECK(item.value() == 2);
    // Each step is one edit; the one past the maximum is none.
    CHECK(moved == 3);
    CHECK(released == 3);
    CHECK_FALSE(item.dragging());
  });
}

TEST_CASE("leaving the int spinbox's strip before releasing cancels the step", "[widgets][stepper]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Scene scene;
    score::QGraphicsIntSpinbox item{nullptr};
    scene.addItem(&item);
    item.setRange(0, 10, 0);
    item.setValue(5);
    send(scene, item, QEvent::GraphicsSceneMousePress, onHalf(static_cast<QGraphicsItem&>(item).boundingRect(), +1));
    send(scene, item, QEvent::GraphicsSceneMouseMove, {1., 1.});
    send(scene, item, QEvent::GraphicsSceneMouseRelease, {1., 1.});
    CHECK(item.value() == 5);
  });
}

TEST_CASE("a held half of the strip is orange, not blue", "[widgets][stepper]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const QColor orange = score::Skin::instance().Base4.color();
    Scene scene;

    score::QGraphicsIntSpinbox spin{nullptr};
    scene.addItem(&spin);
    spin.setRange(0, 10, 0);
    CHECK(upperHalfBackground(spin) != orange);
    send(scene, spin, QEvent::GraphicsSceneMousePress, onHalf(static_cast<QGraphicsItem&>(spin).boundingRect(), +1));
    CHECK(upperHalfBackground(spin) == orange);
    send(scene, spin, QEvent::GraphicsSceneMouseRelease, onHalf(static_cast<QGraphicsItem&>(spin).boundingRect(), +1));

    score::QGraphicsCombo combo{QStringList{"a", "b", "c"}, nullptr};
    scene.addItem(&combo);
    const auto at = onHalf(combo.boundingRect().adjusted(1, 1, -1, -1), +1);
    send(scene, combo, QEvent::GraphicsSceneMousePress, at);
    const QRectF strip = combo.stepperRect();
    const auto img = render(combo);
    CHECK(img.pixelColor(QPoint(int(strip.left()) + 1, int(strip.top()) + 2)) == orange);
    send(scene, combo, QEvent::GraphicsSceneMouseRelease, at);
  });
}

// Buffer Queue's "Max length": 0 to 100000. The value is stored normalized;
// truncating it on the way back makes + from 100 give 100.99999 -> 100.
TEST_CASE("the int spinbox steps on a large range", "[widgets][stepper]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Scene scene;
    score::QGraphicsIntSpinbox item{nullptr};
    scene.addItem(&item);
    item.setRange(0, 100000, 100);
    for(int v : {100, 777, 99999})
    {
      CAPTURE(v);
      item.setValue(v);
      CHECK(item.value() == v);
      click(scene, item, +1);
      CHECK(item.value() == v + 1);
      click(scene, item, -1);
      CHECK(item.value() == v);
    }
  });
}

TEST_CASE("a short box puts the halves of the strip side by side", "[widgets][stepper]")
{
  using score::Stepper;
  // As tall as the strips of the inspector: one above the other
  const QRectF tall{0, 0, 80, 23};
  CHECK_FALSE(Stepper::sideBySide(tall));
  CHECK(Stepper::stepAt(tall, {75, 4}) == +1);
  CHECK(Stepper::stepAt(tall, {75, 19}) == -1);

  // Too short for that: - on the left, + on the right, each the full height
  const QRectF shortBox{0, 0, 80, 16};
  CHECK(Stepper::sideBySide(shortBox));
  CHECK(Stepper::rect(shortBox).width() == 2 * Stepper::width);
  CHECK(Stepper::stepAt(shortBox, {60, 8}) == -1);
  CHECK(Stepper::stepAt(shortBox, {75, 8}) == +1);
  CHECK(Stepper::stepAt(shortBox, {75, 2}) == +1);
  CHECK(Stepper::stepAt(shortBox, {30, 8}) == 0);
}
