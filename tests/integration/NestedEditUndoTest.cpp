// An edit made while another one is applied, e.g. by a script that follows a
// control, is a part of it: one undo step, in the order in which they started.

#include <Control/DefaultEffectItem.hpp>
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MultiOngoingCommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/command/Dispatchers/SingleOngoingCommandDispatcher.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateStateMacro.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <JS/JSProcessModel.hpp>
#include <JS/Qml/EditContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QGraphicsScene>
#include <QJSEngine>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Undo.hpp>

#include <memory>
#include <optional>

namespace
{
struct NestedEditFixture
{
  score::Document& doc;
  score::CommandStack& stack{doc.commandStack()};
  QJSEngine engine;
  Process::ProcessModel* js{};
  Process::ControlInlet* slider{};
  Process::ControlInlet* other{};
  int before{};

  explicit NestedEditFixture(const score::GUIApplicationContext& app)
      : doc{*score::test::new_document(app)}
  {
    js = addSliders();
    REQUIRE(js->inlets().size() == 2);
    slider = qobject_cast<Process::ControlInlet*>(js->inlets()[0]);
    other = qobject_cast<Process::ControlInlet*>(js->inlets()[1]);
    REQUIRE(slider);
    REQUIRE(other);
    slider->setValue(1.f);
    other->setValue(1.f);

    auto global = engine.globalObject();
    global.setProperty("Score", engine.newQObject(new JS::EditJsContext));
    for(auto [name, port] : {std::pair{"s", slider}, std::pair{"o", other}})
    {
      global.setProperty(name, engine.newQObject(port));
      QJSEngine::setObjectOwnership(port, QJSEngine::CppOwnership);
    }
    before = stack.currentIndex();
  }

  Process::ProcessModel* addSliders()
  {
    auto res = score::test::add_process(
        doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, JS::ProcessModel>::get().impl())),
        "import Score\nScript {\n"
        "FloatSlider { objectName: \"A\"; min: 0; max: 1; init: 1 }\n"
        "FloatSlider { objectName: \"B\"; min: 0; max: 1; init: 1 } }\n");
    REQUIRE(res);
    return res;
  }

  //! "o" and "p" of the scripts: the second slider of another process, and it
  Process::ProcessModel* followOtherProcess()
  {
    auto p = addSliders();
    other = qobject_cast<Process::ControlInlet*>(p->inlets()[1]);
    REQUIRE(other);
    other->setValue(1.f);
    QJSEngine::setObjectOwnership(other, QJSEngine::CppOwnership);
    QJSEngine::setObjectOwnership(p, QJSEngine::CppOwnership);
    engine.globalObject().setProperty("o", engine.newQObject(other));
    engine.globalObject().setProperty("p", engine.newQObject(p));
    before = stack.currentIndex();
    return p;
  }

  void remove(Process::ProcessModel* p)
  {
    score::test::submit(
        doc, new Scenario::Command::RemoveProcessFromInterval{
                 score::test::base_interval(doc), p->id()});
  }

  QByteArray saved() { return score::test::saved_in_order(doc); }

  //! Everything can be undone and redone, twice
  void checkHistory(const QByteArray& initial)
  {
    const auto edited = saved();
    const int last = stack.currentIndex();
    REQUIRE(last > before);
    for(int i = 0; i < 2; i++)
    {
      while(stack.currentIndex() > before)
      {
        const int at = stack.currentIndex();
        stack.undo();
        REQUIRE(stack.currentIndex() == at - 1);
      }
      CHECK(score::test::difference(initial, saved()) == "");
      while(stack.currentIndex() < last)
      {
        const int at = stack.currentIndex();
        stack.redo();
        REQUIRE(stack.currentIndex() == at + 1);
      }
      CHECK(score::test::difference(edited, saved()) == "");
    }
  }

  void eval(const QString& code)
  {
    const auto v = engine.evaluate(code);
    INFO(v.toString().toStdString());
    REQUIRE(!v.isError());
  }

  float a() const { return ossia::convert<float>(slider->value()); }
  float b() const { return ossia::convert<float>(other->value()); }

  void set(float v)
  {
    CommandDispatcher<>{doc.context().commandStack}.submit<Process::SetControlValue>(
        *slider, v);
  }
  void drag(float v)
  {
    doc.context().dispatcher.submit<Process::SetControlValue>(*slider, v);
  }
};

template <typename F>
void withNestedEdits(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    NestedEditFixture fix{ctx};
    f(fix);
  });
}

const QString followed
    = QStringLiteral("s.valueChanged.connect(() => { Score.setValue(o, 0.25); });");
const QString corrected
    = QStringLiteral("var once = true;"
                     "s.valueChanged.connect(() => {"
                     "  if(once) { once = false; Score.setValue(s, 0.25); } });");
}

TEST_CASE("The edit a script makes when a control changes is undone with it",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    SECTION("on another control")
    {
      f.eval(followed);
      f.set(0.5f);
      CHECK(f.a() == 0.5f);
      CHECK(f.b() == 0.25f);
      REQUIRE(f.stack.currentIndex() == f.before + 1);
      for(int i = 0; i < 2; i++)
      {
        f.stack.undo();
        CHECK(f.a() == 1.f);
        CHECK(f.b() == 1.f);
        CHECK(f.stack.currentIndex() == f.before);
        REQUIRE(f.stack.canRedo());
        f.stack.redo();
        CHECK(f.a() == 0.5f);
        CHECK(f.b() == 0.25f);
        CHECK(f.stack.currentIndex() == f.before + 1);
      }
    }

    SECTION("on the same control")
    {
      f.eval(corrected);
      f.set(0.5f);
      CHECK(f.a() == 0.25f);
      while(f.stack.currentIndex() > f.before)
        f.stack.undo();
      CHECK(f.a() == 1.f);
      while(f.stack.canRedo())
        f.stack.redo();
      CHECK(f.a() == 0.25f);
      CHECK(f.stack.currentIndex() == f.before + 1);
    }
  });
}

TEST_CASE("A drag goes on after what a script corrected", "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval(corrected);
    f.drag(0.75f);
    CHECK(f.a() == 0.25f);
    f.drag(0.5f);
    CHECK(f.a() == 0.5f);

    SECTION("once it is over")
    {
      f.doc.context().dispatcher.commit();
      REQUIRE(f.stack.currentIndex() == f.before + 1);
      f.stack.undo();
      CHECK(f.a() == 1.f);
      f.stack.redo();
      CHECK(f.a() == 0.5f);
    }
    SECTION("when it is given up")
    {
      f.doc.context().dispatcher.rollback();
      CHECK(f.a() == 1.f);
      CHECK(f.stack.currentIndex() == f.before);
    }
  });
}

TEST_CASE("The edits a script makes with the dispatcher of a drag do not end it",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval("s.valueChanged.connect(() => {"
           "  Score.editValue(o, s.value / 2); Score.commitEdit(); });");
    f.drag(0.75f);
    f.drag(0.5f);
    CHECK(f.b() == 0.25f);
    f.doc.context().dispatcher.commit();
    REQUIRE(f.stack.currentIndex() == f.before + 1);
    f.stack.undo();
    CHECK(f.a() == 1.f);
    CHECK(f.b() == 1.f);
    f.stack.redo();
    CHECK(f.a() == 0.5f);
    CHECK(f.b() == 0.25f);
  });
}

TEST_CASE("The edits a script makes during a drag are undone with it",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval(followed);
    f.drag(0.75f);
    f.drag(0.5f);
    CHECK(f.b() == 0.25f);

    SECTION("once it is over")
    {
      f.doc.context().dispatcher.commit();
      REQUIRE(f.stack.currentIndex() == f.before + 1);
      f.stack.undo();
      CHECK(f.a() == 1.f);
      CHECK(f.b() == 1.f);
      f.stack.redo();
      CHECK(f.a() == 0.5f);
      CHECK(f.b() == 0.25f);
    }

    SECTION("when it is given up")
    {
      f.doc.context().dispatcher.rollback();
      CHECK(f.a() == 1.f);
      CHECK(f.b() == 1.f);
      CHECK(f.stack.currentIndex() == f.before);
    }
  });
}
TEST_CASE("The edits another script makes are in the macro that caused them",
          "[integration][undo][js][macro]")
{
  withNestedEdits([](NestedEditFixture& f) {
    // Its Score does not know of the macros of the other one
    QJSEngine follower;
    follower.globalObject().setProperty(
        "Score", follower.newQObject(new JS::EditJsContext));
    follower.globalObject().setProperty("s", follower.newQObject(f.slider));
    follower.globalObject().setProperty("o", follower.newQObject(f.other));
    QJSEngine::setObjectOwnership(f.slider, QJSEngine::CppOwnership);
    QJSEngine::setObjectOwnership(f.other, QJSEngine::CppOwnership);
    REQUIRE(!follower
                 .evaluate("s.valueChanged.connect(() => { if(s.value < 0.7)"
                           "  Score.setValue(o, s.value / 2); });")
                 .isError());

    // The second one updates the command of the first
    f.eval("Score.startMacro('Both');"
           "Score.editValue(s, 0.75); Score.editValue(s, 0.5);");
    CHECK(f.a() == 0.5f);
    CHECK(f.b() == 0.25f);
    CHECK(f.stack.currentIndex() == f.before);

    SECTION("ended")
    {
      f.eval("Score.endMacro();");
      REQUIRE(f.stack.currentIndex() == f.before + 1);
      for(int i = 0; i < 2; i++)
      {
        f.stack.undo();
        CHECK(f.a() == 1.f);
        CHECK(f.b() == 1.f);
        REQUIRE(f.stack.canRedo());
        f.stack.redo();
        CHECK(f.a() == 0.5f);
        CHECK(f.b() == 0.25f);
      }
    }

    SECTION("cancelled")
    {
      f.eval("Score.cancelMacro();");
      CHECK(f.a() == 1.f);
      CHECK(f.b() == 1.f);
      CHECK(f.stack.currentIndex() == f.before);
    }
  });
}

TEST_CASE("The process of a drag that a script answers to is removed before its end",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval(followed);
    const auto initial = f.saved();
    auto& drag = f.doc.context().dispatcher;
    f.drag(0.75f);
    f.drag(0.5f);
    f.remove(f.js);

    SECTION("released") { drag.commit(); }
    SECTION("cancelled") { drag.rollback(); }
    SECTION("neither") { }
    CHECK(f.stack.currentIndex() == f.before + 2);
    f.checkHistory(initial);
  });
}

TEST_CASE("What a script edits during a drag is removed before its end",
          "[integration][undo][js]")
{
  enum Dispatch
  {
    Ongoing,
    Single,
    Multi
  };
  const auto dispatch = GENERATE(Ongoing, Single, Multi);
  const bool byScript = GENERATE(true, false);
  CAPTURE(dispatch, byScript);
  withNestedEdits([&](NestedEditFixture& f) {
    auto process = f.followOtherProcess();
    f.eval(followed);
    const auto initial = f.saved();

    auto& stack = f.doc.context().commandStack;
    SingleOngoingCommandDispatcher<Process::SetControlValue> single{stack};
    MultiOngoingCommandDispatcher multi{stack};
    const auto drag = [&](float v) {
      if(dispatch == Ongoing)
        f.drag(v);
      else if(dispatch == Single)
        single.submit(*f.slider, v);
      else
        multi.submit<Process::SetControlValue>(*f.slider, v);
    };
    drag(0.75f);
    drag(0.5f);
    if(byScript)
      f.eval("Score.remove(p);");
    else
      f.remove(process);
    f.doc.context().dispatcher.commit();
    single.commit();
    multi.commit<score::NestedEdits>();
    CHECK(f.stack.currentIndex() == f.before + 2);
    f.checkHistory(initial);
  });
}

TEST_CASE("A gesture whose owner goes away with its object can be undone",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    const auto initial = f.saved();
    std::optional<SingleOngoingCommandDispatcher<Process::SetControlValue>> view;
    view.emplace(f.doc.context().commandStack);
    QObject::connect(f.js, &QObject::destroyed, &f.stack, [&] { view.reset(); });
    view->submit(*f.slider, 0.5f);
    f.remove(f.js);
    CHECK(!view);
    CHECK(f.stack.currentIndex() == f.before + 2);
    f.checkHistory(initial);
  });
}

TEST_CASE("A script that deletes what it edited in answer to a control",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.followOtherProcess();
    const auto initial = f.saved();
    f.eval("var once = true;"
           "s.valueChanged.connect(() => { if(once) { once = false;"
           "  Score.setValue(o, 0.25); Score.remove(p); } });");
    SECTION("in a command") { f.set(0.5f); }
    SECTION("in a drag")
    {
      f.drag(0.75f);
      f.drag(0.5f);
      f.doc.context().dispatcher.commit();
    }
    REQUIRE(f.stack.currentIndex() == f.before + 1);
    f.checkHistory(initial);
  });
}

TEST_CASE("A command that deletes what a script edited in answer to it",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    auto process = f.followOtherProcess();
    f.eval(followed);
    const auto initial = f.saved();
    auto cmd = new Scenario::Command::RemoveMultipleProcessesFromInterval;
    cmd->addCommand(new Process::SetControlValue{*f.slider, 0.5f});
    cmd->addCommand(new Scenario::Command::RemoveProcessFromInterval{
        score::test::base_interval(f.doc), process->id()});
    score::test::submit(f.doc, cmd);
    REQUIRE(f.stack.currentIndex() == f.before + 1);
    f.checkHistory(initial);
  });
}

TEST_CASE("Other edits that delete nothing do not cut a drag",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    const bool answers = GENERATE(true, false);
    f.followOtherProcess();
    if(answers)
      f.eval(followed);
    const auto later = qobject_cast<Process::ControlInlet*>(f.js->inlets()[1]);
    REQUIRE(later);
    const auto initial = f.saved();

    // As a remote control does, between two moves of the mouse
    for(int i = 1; i <= 5; i++)
    {
      f.drag(0.5f + i / 20.f);
      score::test::submit(f.doc, new Process::SetControlValue{*later, i / 10.f});
    }

    SECTION("released")
    {
      f.doc.context().dispatcher.commit();
      CHECK(f.stack.currentIndex() == f.before + 5 + 1);
      f.stack.undo();
      CHECK(f.a() == 1.f);
      CHECK(f.b() == 1.f);
      f.stack.redo();
      f.checkHistory(initial);
    }
    SECTION("cancelled")
    {
      f.doc.context().dispatcher.rollback();
      CHECK(f.a() == 1.f);
      CHECK(f.b() == 1.f);
      CHECK(f.stack.currentIndex() == f.before + 5);
      f.checkHistory(initial);
    }
  });
}

TEST_CASE("Undo during a drag undoes the drag", "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval(followed);
    f.drag(0.75f);
    f.stack.undo();
    CHECK(f.a() == 1.f);
    CHECK(f.b() == 1.f);
    CHECK(f.stack.currentIndex() == f.before);

    SECTION("redone")
    {
      f.stack.redo();
      CHECK(f.a() == 0.75f);
      CHECK(f.b() == 0.25f);
      CHECK(f.stack.currentIndex() == f.before + 1);
    }
    SECTION("up to before its process was there")
    {
      f.drag(0.75f);
      f.stack.setIndex(f.before - 1);
      CHECK(f.stack.currentIndex() == f.before - 1);
      f.doc.context().dispatcher.commit();
      CHECK(f.stack.currentIndex() == f.before - 1);
      while(f.stack.canRedo())
        f.stack.redo();
      CHECK(f.stack.currentIndex() == f.before + 1);
    }
  });
}

TEST_CASE("A script cannot undo from what an edit causes", "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    const auto initial = f.saved();
    f.eval("s.valueChanged.connect(() => { Score.undo(); });");
    f.set(0.5f);
    CHECK(f.a() == 0.5f);
    REQUIRE(f.stack.currentIndex() == f.before + 1);
    f.checkHistory(initial);
  });
}

TEST_CASE("A document can be closed during a drag", "[integration][undo][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto f = std::make_unique<NestedEditFixture>(ctx);
    f->eval(followed);
    MultiOngoingCommandDispatcher multi{f->doc.context().commandStack};
    multi.submit<Process::SetControlValue>(*f->other, 0.6f);
    f->drag(0.75f);
    ctx.docManager.forceCloseDocument(ctx, f->doc);
    SUCCEED();
  });
}

TEST_CASE("A drag with what a script did in it can be read from a backup",
          "[integration][undo][js]")
{
  withNestedEdits([](NestedEditFixture& f) {
    f.eval("var on = true;");
    SECTION("edits of another control")
    {
      f.eval("s.valueChanged.connect(() => { if(on) Score.setValue(o, 0.25); });");
    }
    SECTION("corrections before the last move") { f.eval(corrected); }
    score::test::check_undo(f.doc, [&] {
      f.drag(0.75f);
      f.drag(0.5f);
      f.doc.context().dispatcher.commit();
      f.eval("on = false;");
    });
    CHECK(f.stack.currentIndex() == f.before + 1);
    CHECK(f.a() == 0.5f);
  });
}

namespace
{
//! Edits a control when a box appears, or when one that appeared is resized
struct BoxFollower : Nano::Observer
{
  NestedEditFixture& f;
  bool moves{};
  int edits{};

  BoxFollower(NestedEditFixture& fix, Scenario::ProcessModel& scenario, bool onMove)
      : f{fix}
      , moves{onMove}
  {
    scenario.intervals.mutable_added.connect<&BoxFollower::added>(*this);
  }

  void added(Scenario::IntervalModel& itv)
  {
    if(!moves)
      return edit();
    QObject::connect(
        &itv.duration, &Scenario::IntervalDurations::defaultDurationChanged, &f.doc,
        [this] { edit(); });
  }

  void edit()
  {
    edits++;
    CommandDispatcher<>{f.doc.context().commandStack}.submit<Process::SetControlValue>(
        *f.other, 1.f / (1 + edits));
  }
};
}

TEST_CASE("What a script edits while a box is drawn is undone with it",
          "[integration][undo][scenario][gui]")
{
  const bool onMove = GENERATE(false, true);
  const bool cancelled = GENERATE(false, true);
  CAPTURE(onMove, cancelled);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    NestedEditFixture f{ctx};
    auto& scenario = score::test::base_scenario(f.doc);
    auto& plug = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
    auto presenter = plug.focusedPresenter();
    REQUIRE(presenter);
    REQUIRE(&presenter->model() == &scenario);
    auto& view = presenter->view();

    // The box is drawn from a state in the void
    Id<Scenario::StateModel> dot;
    {
      Scenario::Command::Macro m{
          new Scenario::Command::CreateStateMacro, f.doc.context()};
      dot = std::get<2>(m.createDot(
                            scenario,
                            presenter->toScenarioPoint(QPointF{300., 0.3 * view.height()})))
                .id();
      m.commit();
    }
    QApplication::processEvents();
    const auto before = f.stack.currentIndex();

    // The node publishes its size asynchronously after laying out the sliders.
    // Take the undo snapshot only once the saved size reflects that layout.
    REQUIRE(score::test::wait_until([&] {
      for(auto* item : view.scene()->items())
      {
        auto* body = dynamic_cast<Process::DefaultEffectItem*>(item);
        if(!body)
          continue;
        auto* node = dynamic_cast<Process::NodeItem*>(body->parentItem());
        if(node && &node->model() == f.js)
        {
          const auto layout = body->boundingRect().size();
          const auto size = f.js->size();
          return !layout.isEmpty() && size.height() == layout.height()
                 && size.width() >= layout.width()
                 && node->contentRect().bottomRight() == QPointF(size.width(), size.height());
        }
      }
      return false;
    }));
    REQUIRE(f.stack.currentIndex() == before);

    const auto draw = [&] {
      BoxFollower follower{f, scenario, onMove};
      plug.editionSettings().setTool(Scenario::Tool::Create);
      const auto from = presenter->state(dot).view()->scenePos();
      // The state machine of the tool gets its events from the event loop
      view.pressed(from);
      QApplication::processEvents();
      for(const auto x : {100., 200., 300.})
      {
        view.moved(from + QPointF{x, 0.});
        QApplication::processEvents();
      }
      if(cancelled)
        view.escPressed();
      else
        view.released(from + QPointF{300., 0.});
      QApplication::processEvents();
      CHECK(follower.edits > 0);
    };

    if(cancelled)
    {
      const auto initial = f.saved();
      draw();
      CHECK(f.stack.currentIndex() == before);
      CHECK(score::test::difference(initial, f.saved()) == "");
      return;
    }
    const auto count = scenario.intervals.size();
    score::test::check_undo(f.doc, [&] {
      draw();
      CHECK(f.stack.currentIndex() == before + 1);
      CHECK(scenario.intervals.size() == count + 1);
      CHECK(f.b() != 1.f);
    });
  });
}
