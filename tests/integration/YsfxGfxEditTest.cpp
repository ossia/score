// A slider a JSFX's @gfx changes moves its control. With a ysfx that tells
// which section flagged a slider, that is whatever input made the change: a
// wheel, a key, or the @gfx code by itself, with no mouse button held; with
// one that does not, it is what @gfx flags while a mouse button is held. What
// @block flags, even while @gfx runs, is not an edit.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Effect/EffectLayer.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QWidget>

#include <atomic>
#include <thread>
#include <vector>

#include <YSFX/ProcessModel.hpp>
#include <catch2/catch_test_macros.hpp>

Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(
    QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
    const QString& text = QString(), bool autorep = false, ushort count = 1);

namespace
{
const QString ysfx_uuid = QStringLiteral("cb6b50d3-82c0-4356-a282-317da8b8022f");

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents();
}

//! Slider n of the script is the control with id 3 + n
double control(YSFX::ProcessModel& p, int n)
{
  auto* c = qobject_cast<Process::ControlInlet*>(p.inlet(Id<Process::Port>(3 + n)));
  REQUIRE(c);
  return ossia::convert<float>(c->value());
}
}

#if defined(YSFX_HAS_FETCH_SLIDER_GFX_EDITS)
namespace
{
// slider1 steps with the wheel, slider2 is set by the key 'u', slider3 by the
// script on its third frame, slider4 is flagged by @block for the display.
constexpr auto script = R"(desc:gfx edits test
slider1:10<0,100,1>Wheel
slider2:0<0,100,1>Key
slider3:0<0,100,1>Timer
slider4:0<0,100,1>Meter
@block
slider4 = 42;
sliderchange(slider4);
@gfx 200 100
mouse_wheel != 0 ? (
  slider1 += mouse_wheel > 0 ? 1 : -1;
  mouse_wheel = 0;
  slider_automate(slider1);
);
c = gfx_getchar();
c == 'u' ? (
  slider2 = 50;
  sliderchange(slider2);
);
c == 26 ? (
  slider2 = 60;
  sliderchange(slider2);
);
frames += 1;
frames == 3 ? (
  slider3 = 70;
  slider_automate(slider3);
);
)";
}

TEST_CASE(
    "JSFX: a slider changed by @gfx moves its control with no button held",
    "[integration][ysfx][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("gfx-edits.jsfx");
    score::test::write_file(path, script);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = static_cast<YSFX::ProcessModel*>(
        score::test::add_process(*doc, ysfx_uuid, path));
    if(!proc || !proc->fx)
      SKIP("YSFX not built");

    Process::setupExternalUI(*proc, doc->context(), true);
    spin(100);
    QWidget* win = proc->externalUI;
    REQUIRE(win);
    win->repaint();
    win->repaint();
    win->repaint();
    spin(50);
    CHECK(control(*proc, 3) == 70.);

    {
      const QPointF pos{50, 50};
      QWheelEvent wheel{
          pos,           win->mapToGlobal(pos), QPoint{}, QPoint{0, 120}, Qt::NoButton,
          Qt::NoModifier, Qt::NoScrollPhase,     false};
      QApplication::sendEvent(win, &wheel);
      win->repaint();
      spin(50);
    }
    CHECK(control(*proc, 1) == 11.);

    {
      QKeyEvent press{QEvent::KeyPress, Qt::Key_U, Qt::NoModifier, QStringLiteral("u")};
      QApplication::sendEvent(win, &press);
      QKeyEvent release{
          QEvent::KeyRelease, Qt::Key_U, Qt::NoModifier, QStringLiteral("u")};
      QApplication::sendEvent(win, &release);
      win->repaint();
      spin(50);
    }
    CHECK(control(*proc, 2) == 50.);

    // Its undo, not the one of the score
    {
      const auto steps = doc->commandStack().currentIndex();
      for(const int key : {Qt::Key_Z, Qt::Key_Y})
        CHECK_FALSE(qt_sendShortcutOverrideEvent(
            win, 0, key, Qt::ControlModifier, key == Qt::Key_Z ? "\x1a" : "\x19"));
      CHECK_FALSE(qt_sendShortcutOverrideEvent(
          win, 0, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier, "\x1a"));
      spin(50);
      CHECK(doc->commandStack().currentIndex() == steps);
      QKeyEvent press{
          QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier, QStringLiteral("\x1a")};
      QApplication::sendEvent(win, &press);
      win->repaint();
      spin(50);
    }
    CHECK(control(*proc, 2) == 60.);

    {
      auto* y = proc->fx.get();
      ysfx_set_block_size(y, 64);
      ysfx_set_sample_rate(y, 48000);
      ysfx_init(y);
      std::vector<double> l(64), r(64);
      double* chans[2]{l.data(), r.data()};
      ysfx_process_double(y, chans, chans, 2, 2, 64);
      REQUIRE(ysfx_slider_get_value(y, 3) == 42.);

      auto* meter
          = qobject_cast<Process::ControlInlet*>(proc->inlet(Id<Process::Port>(3 + 4)));
      REQUIRE(meter);
      int shown = 0;
      const auto counter = QObject::connect(
          meter, &Process::ControlInlet::executionValueChanged, meter,
          [&] { shown++; });
      win->repaint();
      spin(50);
      CHECK(shown > 0);

      // Not with the updates of the views by the execution off, where an edit
      // still is one
      auto& settings = ctx.settings<Scenario::Settings::Model>();
      const bool saved = settings.getExecutionUpdate();
      settings.setExecutionUpdate(false);
      shown = 0;
      ysfx_process_double(y, chans, chans, 2, 2, 64);
      const double before = ysfx_slider_get_value(y, 0);
      const QPointF pos{50, 50};
      QWheelEvent wheel{
          pos,           win->mapToGlobal(pos), QPoint{}, QPoint{0, 120}, Qt::NoButton,
          Qt::NoModifier, Qt::NoScrollPhase,     false};
      QApplication::sendEvent(win, &wheel);
      win->repaint();
      spin(50);
      CHECK(shown == 0);
      CHECK(control(*proc, 1) == before + 1.);
      settings.setExecutionUpdate(saved);
      QObject::disconnect(counter);
    }
    CHECK(control(*proc, 4) == 0.);

    Process::setupExternalUI(*proc, doc->context(), false);
    spin(50);
  });
}
#endif

namespace
{
// @gfx waits until @block has run at least once while it draws, and tells in
// slider3 whether it saw it; slider2 is set by @gfx while the left button is
// held.
constexpr auto block_script = R"(desc:block automates test
slider1:0<0,100,1>Meter
slider2:0<0,100,1>Drag
slider3:0<0,1,1>Seen
@block
blocks += 1;
slider1 = 42;
slider_automate(slider1);
@gfx 200 100
b = blocks;
loop(64, blocks == b ? loop(100000, n += 1));
slider3 = blocks != b;
mouse_cap & 1 ? (
  slider2 = 60;
  slider_automate(slider2);
);
)";
}

TEST_CASE(
    "JSFX: what @block automates while the editor draws is not an edit",
    "[integration][ysfx][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("block-automates.jsfx");
    score::test::write_file(path, block_script);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = static_cast<YSFX::ProcessModel*>(
        score::test::add_process(*doc, ysfx_uuid, path));
    if(!proc || !proc->fx)
      SKIP("YSFX not built");

    Process::setupExternalUI(*proc, doc->context(), true);
    spin(100);
    QWidget* win = proc->externalUI;
    REQUIRE(win);

    // The audio thread runs @block on the instance the editor draws
    auto* y = proc->fx.get();
    ysfx_set_block_size(y, 64);
    ysfx_set_sample_rate(y, 48000);
    ysfx_init(y);
    std::atomic_int blocks{0};
    std::atomic_bool run{true};
    std::thread audio{[&] {
      std::vector<double> l(64), r(64);
      double* chans[2]{l.data(), r.data()};
      while(run)
      {
        ysfx_process_double(y, chans, chans, 2, 2, 64);
        blocks++;
      }
    }};
    while(blocks == 0)
      std::this_thread::yield();

    win->repaint();
    const bool seen = ysfx_slider_get_value(y, 2) == 1.;
    spin(50);
    CHECK(seen);
    CHECK(ysfx_slider_get_value(y, 0) == 42.);
    CHECK(control(*proc, 1) == 0.);

    {
      const QPointF pos{50, 50};
      QMouseEvent press{
          QEvent::MouseButtonPress, pos, win->mapToGlobal(pos), Qt::LeftButton,
          Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(win, &press);
      win->repaint();
      QMouseEvent release{
          QEvent::MouseButtonRelease, pos, win->mapToGlobal(pos), Qt::LeftButton,
          Qt::NoButton, Qt::NoModifier};
      QApplication::sendEvent(win, &release);
      spin(50);
    }
    CHECK(control(*proc, 2) == 60.);

    run = false;
    audio.join();

    Process::setupExternalUI(*proc, doc->context(), false);
    spin(50);
  });
}
