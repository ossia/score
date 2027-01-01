// The speed of an interval is played with during a performance: it is not an
// edit, and a stop sets it back to 1.

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/Cohesion/InterpolateMacro.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorWidget.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Inspector/InspectorWidgetList.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/TimeMode.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <limits>

namespace
{
Scenario::IntervalModel& add_interval(score::Document& doc)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddMultipleProcessesToIntervalMacro, doc.context()};
  auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(100), 0.2});
  auto& itv = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000), 0.2});
  m.commit();
  return itv;
}

struct Widget
{
  explicit Widget(const Scenario::IntervalModel& itv)
  {
    w.setInterval(itv);
    w.resize(300, 60);
    static_cast<QWidget&>(w).show();
    score::test::settle();
    for(auto c : w.findChildren<QWidget*>())
      if(auto s = dynamic_cast<score::SpeedSlider*>(c))
        slider = s;
    REQUIRE(slider);
  }

  void mouse(
      QEvent::Type type, double x, Qt::MouseButton button = Qt::LeftButton,
      Qt::KeyboardModifiers mods = {})
  {
    const QPointF pos{x * slider->width(), slider->height() / 2.};
    QMouseEvent ev{
        type, pos, slider->mapToGlobal(pos),
        type == QEvent::MouseMove ? Qt::NoButton : button,
        type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons{button},
        mods};
    QApplication::sendEvent(slider, &ev);
  }

  QDoubleSpinBox* editor()
  {
    mouse(QEvent::MouseButtonPress, 0.5, Qt::RightButton);
    score::test::run_events_for(50);
    for(auto top : QApplication::topLevelWidgets())
      if(auto s = qobject_cast<QDoubleSpinBox*>(top); s && s->isVisible())
        return s;
    return nullptr;
  }

  Scenario::SpeedWidget w{true, true, nullptr};
  score::SpeedSlider* slider{};
};
}

TEST_CASE("The speed can be typed wherever the slider goes", "[integration][speed]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    Widget w{itv};

    // What a button says is what it sets
    for(auto b : w.w.findChildren<QAbstractButton*>())
    {
      INFO(b->text().toStdString());
      b->click();
      CHECK(itv.duration.speed() == b->text().mid(2).toDouble());
      CHECK(b->isChecked());
      CHECK(b->fontMetrics().horizontalAdvance(b->text()) <= b->width());
    }

    for(auto [m, unit] :
        {std::pair{score::TimeMode::Seconds, 1.},
         std::pair{score::TimeMode::Bars, 120.}})
    {
      score::setGlobalTimeMode(m);
      w.slider->setSpeed(0.);
      const double low = w.slider->speed();
      w.slider->setSpeed(100.);
      const double high = w.slider->speed();
      for(double typed : {low, 0.1, 1.25, high})
      {
        INFO(unit << " " << typed);
        auto e = w.editor();
        REQUIRE(e);
        CHECK(e->minimum() == Catch::Approx(low * unit));
        CHECK(e->maximum() == Catch::Approx(high * unit));
        CHECK(e->suffix() == (m == score::TimeMode::Bars ? " BPM" : ""));
        e->setValue(typed * unit);
        CHECK(itv.duration.speed() == Catch::Approx(typed));
        delete e;
      }
    }
    score::setGlobalTimeMode(score::TimeMode::Bars);
  });
}

TEST_CASE("The speed is beside its name with exclusive groups", "[integration][speed][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalInspectorWidget w{
        ctx.interfaces<Inspector::InspectorWidgetList>(), itv, doc->context()};
    const auto labelled = [&](const QString& text) {
      const QLabel* res{};
      for(const auto* l : w.findChildren<QLabel*>())
        if(l->text() == text)
          res = l;
      REQUIRE(res);
      return QRect{res->mapTo(&w, QPoint{}), res->size()};
    };
    const auto speed = [&] {
      const auto s = w.findChild<QWidget*>("SpeedSlider");
      REQUIRE(s);
      return QRect{s->mapTo(&w, QPoint{}), s->size()};
    };
    w.show();
    const auto beside = [&] {
      score::test::settle();
      return labelled("Speed").right() < speed().left();
    };
    // The narrowest where the name fits beside, with the scroll bar of the panel
    w.setMinimumWidth(1);
    int width = 150;
    do
      w.resize(++width, 350);
    while(width < 400 && !beside());
    REQUIRE(width < 400);

    scenar.setExclusiveGroups(true);
    INFO(width << " " << w.width() << " " << speed().width());
    CHECK(beside());
    const auto box = w.findChild<QSpinBox*>("ExclusiveGroup");
    REQUIRE(box);
    CHECK(box->isVisibleTo(&w));
    CHECK(box->width() >= box->minimumSizeHint().width());
    CHECK(labelled("Exclusive group").right() < box->mapTo(&w, QPoint{}).x());
    const auto index = doc->commandStack().currentIndex();
    for(int i = 0; i < 3; i++)
      box->stepUp();
    CHECK(score::test::wait_until([&] { return itv.exclusiveGroup() == 2; }));
    CHECK(doc->commandStack().currentIndex() == index + 1);
    box->stepUp();
    CHECK(doc->commandStack().canUndo());
    doc->commandStack().undo();
    CHECK(itv.exclusiveGroup() == 2);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    scenar.setExclusiveGroups(false);
    CHECK(beside());
    CHECK(!box->isVisibleTo(&w));
  });
}

TEST_CASE("The speed played with is not an edit", "[integration][speed][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    auto& stack = doc->commandStack();
    stack.markCurrentIndexAsSaved();
    const auto index = stack.currentIndex();
    const auto unchanged = [&] {
      CHECK(stack.currentIndex() == index);
      CHECK_FALSE(stack.canRedo());
      CHECK(stack.isAtSavedIndex());
    };
    Widget w{itv};

    itv.setExecuting(true);
    w.mouse(QEvent::MouseButtonPress, 0.3);
    for(double x : {0.4, 0.6, 0.8})
    {
      w.mouse(QEvent::MouseMove, x);
      CHECK(itv.duration.speed() == w.slider->speed());
    }
    w.mouse(QEvent::MouseButtonRelease, 0.8);
    CHECK(itv.duration.speed() > 3.);
    unchanged();

    for(auto b : w.w.findChildren<QAbstractButton*>())
      if(b->text().endsWith(" 2"))
        b->click();
    CHECK(itv.duration.speed() == 2.);
    unchanged();

    itv.setExecuting(false);
    CHECK(itv.duration.speed() == 1.);
    CHECK(w.slider->speed() == 1.);
    unchanged();

    itv.duration.setSpeed(3.);
    itv.reset();
    CHECK(itv.duration.speed() == 1.);
    unchanged();
  });
}

TEST_CASE("A speed that is not a number changes nothing", "[integration][speed]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    itv.duration.setSpeed(0.5);
    for(double speed :
        {std::numeric_limits<double>::quiet_NaN(),
         std::numeric_limits<double>::infinity(),
         -std::numeric_limits<double>::infinity()})
    {
      itv.duration.setSpeed(speed);
      CHECK(itv.duration.speed() == 0.5);
      CHECK(!QJsonDocument::fromJson(score::test::save_as_json(*doc)).isNull());
    }

    // Written before
    auto json = score::test::save_as_json(*doc);
    REQUIRE(json.count("\"Speed\":0.5") == 1);
    json.replace("\"Speed\":0.5", "\"Speed\":NaN");
    json.replace("\"Speed\":1.0", "\"Speed\":NaN");
    auto* loaded = score::test::load_json(ctx, json);
    REQUIRE(loaded);
    auto& root = score::test::base_interval(*loaded);
    CHECK(root.duration.speed() == 1.);
    const auto all = root.findChildren<Scenario::IntervalModel*>();
    REQUIRE(!all.empty());
    for(const auto* i : all)
      CHECK(i->duration.speed() == 1.);
  });
}

TEST_CASE("Stopped and reverse speeds survive a document round trip", "[integration][speed]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    const auto id = itv.id();
    score::test::base_interval(*doc).duration.setSpeed(0.);
    itv.duration.setSpeed(-0.5);

    const auto check = [&](score::Document* loaded) {
      REQUIRE(loaded);
      CHECK(score::test::base_interval(*loaded).duration.speed() == 0.);
      CHECK(score::test::base_scenario(*loaded).intervals.at(id).duration.speed() == -0.5);
    };
    SECTION("JSON") { check(score::test::reload_via_json(ctx, *doc)); }
    SECTION("DataStream") { check(score::test::reload_via_bytes(ctx, *doc)); }
  });
}

TEST_CASE("The inspector of an interval lists what else goes up through it", "[interval][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = add_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddMultipleProcessesToIntervalMacro, doc->context()};
    auto& midi = *m.createProcessInNewSlot(
        itv,
        UuidKey<Process::ProcessModel>::fromString(
            QString{"c189e507-3afa-4a53-9369-e38860e6bb2d"}),
        {});
    m.commit();
    const auto outlet = ossia::find_if(
        midi.outlets(), [](auto* o) { return o->type() == Process::PortType::Midi; });
    REQUIRE(outlet != midi.outlets().end());

    Scenario::IntervalInspectorWidget w{
        ctx.interfaces<Inspector::InspectorWidgetList>(), itv, doc->context()};
    w.show();
    const auto row = w.findChild<QLabel*>("LeavingMIDI");
    REQUIRE(row);
    score::test::settle();
    CHECK(row->isHidden());
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Process::SetPropagate{**outlet, true});
    score::test::settle();
    CHECK_FALSE(row->isHidden());
    CHECK(row->text().contains(midi.metadata().getName()));
    const auto link = row->text().section('"', 1, 1);
    row->linkActivated(link);
    score::test::settle();
    CHECK(midi.selection.get());
    doc->commandStack().undo();
    score::test::settle();
    CHECK(row->isHidden());
    // The inspector goes away after its interval
    while(doc->commandStack().canUndo())
      doc->commandStack().undo();
    score::test::settle();
  });
}
