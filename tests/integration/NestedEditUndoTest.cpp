// An edit made while another one is applied, e.g. by a script that follows a
// control, is a part of it: one undo step, in the order in which they started.

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <JS/JSProcessModel.hpp>
#include <JS/Qml/EditContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QJSEngine>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
struct NestedEditFixture
{
  score::Document& doc;
  score::CommandStack& stack{doc.commandStack()};
  QJSEngine engine;
  Process::ControlInlet* slider{};
  Process::ControlInlet* other{};
  int before{};

  explicit NestedEditFixture(const score::GUIApplicationContext& app)
      : doc{*score::test::new_document(app)}
  {
    auto js = score::test::add_process(
        doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, JS::ProcessModel>::get().impl())),
        "import Score\nScript {\n"
        "FloatSlider { objectName: \"A\"; min: 0; max: 1; init: 1 }\n"
        "FloatSlider { objectName: \"B\"; min: 0; max: 1; init: 1 } }\n");
    REQUIRE(js);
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
