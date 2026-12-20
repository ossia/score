// The mouse wheel over the fields of the inspector scrolls it: a combo box, a
// spin box or a slider takes the wheel only once it has the focus, and the
// wheel does not give it to them.

#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/widgets/WheelNeedsFocus.hpp>

#include <QApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Mouse.hpp>

namespace
{
//! A notch of the wheel, down, over @p w: what a mouse sends through the
//! platform, so that QApplication gives the focus and propagates the event.
void wheelOver(QWidget& w)
{
  QWidget* window = w.window();
  const QPoint local = w.rect().center();
  const QPointF inWindow = w.mapTo(window, local);
  QWindowSystemInterface::handleWheelEvent(
      window->windowHandle(), inWindow, w.mapToGlobal(QPointF(local)), QPoint{},
      QPoint{0, -120});
  QWindowSystemInterface::flushWindowSystemEvents();
  QApplication::processEvents();
}

//! A column taller than its scroll area, as the inspector of a process
struct Panel
{
  QScrollArea area;
  QWidget* content = new QWidget;
  QComboBox* combo = new QComboBox;
  QSpinBox* spin = new QSpinBox;
  QSlider* slider = new QSlider{Qt::Horizontal};
  //! Where the focus is: an activated window gives it to its first field
  QLineEdit* name = new QLineEdit;

  explicit Panel(bool wheelNeedsFocus)
  {
    auto lay = new QVBoxLayout{content};
    lay->addWidget(name);
    for(int i = 0; i < 3; i++)
      lay->addSpacing(30);
    combo->addItems({"a", "b", "c", "d"});
    combo->setCurrentIndex(1);
    lay->addWidget(combo);
    spin->setRange(0, 100);
    spin->setValue(50);
    lay->addWidget(spin);
    slider->setRange(0, 100);
    slider->setValue(50);
    lay->addWidget(slider);
    for(int i = 0; i < 30; i++)
      lay->addSpacing(30);

    area.setWidgetResizable(true);
    area.setWidget(content);
    area.resize(200, 300);
    if(wheelNeedsFocus)
      score::setWheelNeedsFocus(area);
  }

  int scrolled() const { return area.verticalScrollBar()->value(); }
};
}

TEST_CASE(
    "Inspector fields: the wheel edits a field only once it has the focus",
    "[widgets][inspector][wheel]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Panel p{true};
    if(!score::test::showAndActivate(p.area))
      SKIP("The platform does not activate windows");
    p.name->setFocus();
    QApplication::processEvents();
    REQUIRE(p.name->hasFocus());

    // Over each unfocused field: its value stays, it does not take the focus,
    // the column scrolls instead.
    int scroll = p.scrolled();
    wheelOver(*p.combo);
    CHECK(p.combo->currentIndex() == 1);
    CHECK(!p.combo->hasFocus());
    CHECK(p.scrolled() > scroll);

    scroll = p.scrolled();
    wheelOver(*p.spin);
    CHECK(p.spin->value() == 50);
    CHECK(!p.spin->hasFocus());
    CHECK(p.scrolled() > scroll);

    scroll = p.scrolled();
    wheelOver(*p.slider);
    CHECK(p.slider->value() == 50);
    CHECK(!p.slider->hasFocus());
    CHECK(p.scrolled() > scroll);

    // Focused: the wheel edits it, and the column stays.
    p.area.verticalScrollBar()->setValue(0);
    p.combo->setFocus();
    QApplication::processEvents();
    REQUIRE(p.combo->hasFocus());
    scroll = p.scrolled();
    wheelOver(*p.combo);
    CHECK(p.combo->currentIndex() == 2);
    CHECK(p.scrolled() == scroll);

    p.area.verticalScrollBar()->setValue(0);
    p.spin->setFocus();
    QApplication::processEvents();
    wheelOver(*p.spin);
    CHECK(p.spin->value() != 50);

    p.area.verticalScrollBar()->setValue(0);
    p.slider->setFocus();
    QApplication::processEvents();
    wheelOver(*p.slider);
    CHECK(p.slider->value() != 50);

    // A field added later, as the inspector rebuilds its rows
    auto late = new QComboBox;
    late->addItems({"x", "y", "z"});
    p.content->layout()->addWidget(late);
    late->show();
    QApplication::processEvents();
    p.area.ensureWidgetVisible(late);
    QApplication::processEvents();
    p.spin->setFocus();
    QApplication::processEvents();
    wheelOver(*late);
    CHECK(late->currentIndex() == 0);
    CHECK(!late->hasFocus());
  });
}

TEST_CASE(
    "Inspector fields: elsewhere, the wheel keeps Qt's behaviour",
    "[widgets][inspector][wheel]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Panel p{false};
    if(!score::test::showAndActivate(p.area))
      SKIP("The platform does not activate windows");

    wheelOver(*p.combo);
    CHECK(p.combo->currentIndex() == 2);
    CHECK(p.combo->hasFocus());
  });
}

TEST_CASE(
    "Inspector fields: the inspector panel is where the wheel needs the focus",
    "[widgets][inspector][wheel]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    bool found = false;
    for(auto& panel : ctx.panels())
    {
      if(panel.defaultPanelStatus().prettyName != QObject::tr("Inspector"))
        continue;
      found = true;
      auto inside = new QComboBox{panel.widget()};
      CHECK(score::wheelNeedsFocus(*inside));
      delete inside;
    }
    CHECK(found);
  });
}
