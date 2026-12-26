// What scripts edit and save while a macro is open: the history has the edits
// in the order in which they started, and a document is only said to be saved
// when the file has what its history has.

#include <Process/Dataflow/Port.hpp>

#include <JS/JSProcessModel.hpp>
#include <JS/Qml/EditContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QDir>
#include <QFile>
#include <QJSEngine>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
struct Fixture
{
  const score::GUIApplicationContext& app;
  score::Document& doc{*score::test::new_document(app)};
  score::CommandStack& stack{doc.commandStack()};
  QTemporaryDir dir;
  QString path{dir.filePath("macro.score")};
  QJSEngine engine;
  Process::ProcessModel* js{};
  Process::ControlInlet* slider{};
  Process::ControlInlet* other{};

  explicit Fixture(const score::GUIApplicationContext& a)
      : app{a}
  {
    engine.globalObject().setProperty(
        "Score", engine.newQObject(new JS::EditJsContext));
    js = score::test::add_process(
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
    engine.globalObject().setProperty("js", engine.newQObject(js));
    engine.globalObject().setProperty("s", engine.newQObject(slider));
    engine.globalObject().setProperty("o", engine.newQObject(other));
    for(QObject* obj : {(QObject*)js, (QObject*)slider, (QObject*)other})
      QJSEngine::setObjectOwnership(obj, QJSEngine::CppOwnership);
  }

  QString eval(const QString& code)
  {
    const auto v = engine.evaluate(code);
    INFO(code.toStdString() << " -> " << v.toString().toStdString());
    CHECK(!v.isError());
    return v.toString();
  }

  static float value(const Process::ControlInlet& c)
  {
    return ossia::convert<float>(c.value());
  }

  QByteArray file() const
  {
    QFile f{path};
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
  }
};

template <typename F>
void inApp(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    Fixture fix{ctx};
    f(fix);
  });
}
}

TEST_CASE("An edit made by another one comes after it in a macro", "[integration][js][macro]")
{
  inApp([](Fixture& f) {
    const int before = f.stack.currentIndex();
    const QString once = QStringLiteral(
        "var once = true;"
        "s.valueChanged.connect(() => { if(once) { once = false; "
        "Score.editValue(%1, 0.25); } });");

    SECTION("rolled back")
    {
      f.eval(once.arg("s"));
      f.eval("try { Score.withMacro(() => { Score.editValue(s, 0.5); throw 'abort'; }); }"
             "catch(e) { }");
      CHECK(f.value(*f.slider) == 1.f);
      CHECK(f.stack.currentIndex() == before);
    }

    SECTION("undone and redone")
    {
      f.eval(once.arg("s"));
      f.eval("Score.withMacro(() => { Score.editValue(s, 0.5); });");
      CHECK(f.value(*f.slider) == 0.25f);
      REQUIRE(f.stack.currentIndex() == before + 1);
      for(int i = 0; i < 2; i++)
      {
        f.stack.undo();
        CHECK(f.value(*f.slider) == 1.f);
        f.stack.redo();
        CHECK(f.value(*f.slider) == 0.25f);
      }
    }

    SECTION("followed by an edit of the same control")
    {
      f.eval(once.arg("s"));
      f.eval("Score.withMacro(() => { Score.editValue(s, 0.5); Score.editValue(s, 0.75); });");
      CHECK(f.value(*f.slider) == 0.75f);
      REQUIRE(f.stack.currentIndex() == before + 1);
      f.stack.undo();
      CHECK(f.value(*f.slider) == 1.f);
      f.stack.redo();
      CHECK(f.value(*f.slider) == 0.75f);
    }

    SECTION("on another control, without withMacro")
    {
      f.eval(once.arg("o"));
      f.eval("Score.startMacro(); Score.editValue(s, 0.5); Score.editValue(s, 0.75);"
             "Score.endMacro();");
      REQUIRE(f.stack.currentIndex() == before + 1);
      f.stack.undo();
      CHECK(f.value(*f.slider) == 1.f);
      CHECK(f.value(*f.other) == 1.f);
      f.stack.redo();
      CHECK(f.value(*f.slider) == 0.75f);
      CHECK(f.value(*f.other) == 0.25f);
    }
  });
}

TEST_CASE("Nothing is saved while a macro can be rolled back", "[integration][js][macro][save]")
{
  inApp([](Fixture& f) {
    REQUIRE(f.app.docManager.saveDocumentAs(f.doc, f.path));
    REQUIRE(f.stack.isAtSavedIndex());
    const auto saved = f.file();
    REQUIRE(!saved.isEmpty());
    f.engine.globalObject().setProperty("path", f.path);
    f.engine.globalObject().setProperty("zip", f.dir.filePath("macro.zip"));

    for(const QString save :
        {"Score.save()", "Score.saveAs(path)", "Score.consolidate(false)",
         "Score.archive(zip, false)"})
    {
      INFO(save.toStdString());
      const int before = f.stack.currentIndex();
      const auto error
          = f.eval("(function() { try { Score.withMacro(() => { Score.editValue(s, 0.5); "
                   + save + "; }); return 'saved'; } catch(e) { return e.message; } })()");
      CHECK(error.contains("withMacro"));
      CHECK(f.value(*f.slider) == 1.f);
      CHECK(f.file() == saved);
      CHECK(!QFile::exists(f.dir.filePath("macro.zip")));
      CHECK(f.stack.currentIndex() == before);
      CHECK(f.stack.isAtSavedIndex());
    }
  });
}

TEST_CASE("A save from elsewhere in withMacro leaves the document modified", "[integration][js][macro][save]")
{
  inApp([](Fixture& f) {
    REQUIRE(f.app.docManager.saveDocumentAs(f.doc, f.path));
    auto save = f.engine.newQObject(new QObject);
    QObject::connect(
        qobject_cast<QObject*>(save.toQObject()), &QObject::objectNameChanged, &f.doc,
        [&] { CHECK(f.app.docManager.saveDocument(f.doc)); });
    f.engine.globalObject().setProperty("menu", save);

    f.eval("try { Score.withMacro(() => { Score.editValue(s, 0.5); "
           "menu.objectName = 'save'; throw 'abort'; }); } catch(e) { }");
    CHECK(f.value(*f.slider) == 1.f);
    CHECK(!f.stack.isAtSavedIndex());

    REQUIRE(f.app.docManager.saveDocument(f.doc));
    CHECK(f.stack.isAtSavedIndex());
  });
}

TEST_CASE("A save in startMacro has what was done and marks it as saved", "[integration][js][macro][save]")
{
  inApp([](Fixture& f) {
    REQUIRE(f.app.docManager.saveDocumentAs(f.doc, f.path));
    const int before = f.stack.currentIndex();
    f.eval("Score.startMacro('Two'); Score.editValue(s, 0.5); Score.save();");
    CHECK(f.stack.currentIndex() == before + 1);
    CHECK(f.stack.isAtSavedIndex());
    CHECK(f.file().contains("0.5"));

    f.eval("Score.editValue(s, 0.75);");
    CHECK(!f.stack.isAtSavedIndex());
    f.eval("Score.endMacro();");
    CHECK(f.stack.currentIndex() == before + 2);
    CHECK(!f.stack.isAtSavedIndex());

    f.stack.undo();
    CHECK(f.value(*f.slider) == 0.5f);
    CHECK(f.stack.isAtSavedIndex());

    f.eval("Score.editValue(s, 0.25); Score.save();");
    CHECK(f.stack.isAtSavedIndex());
    f.eval("Score.commitEdit();");
    CHECK(f.stack.isAtSavedIndex());
  });
}

TEST_CASE("Only a written file makes a document saved", "[integration][js][save]")
{
  inApp([](Fixture& f) {
    REQUIRE(f.app.docManager.saveDocumentAs(f.doc, f.path));
    f.eval("Score.editValue(s, 0.5); Score.commitEdit();");
    REQUIRE(!f.stack.isAtSavedIndex());

    CHECK(f.eval("String(Score.serializeAsJson().byteLength > 0)") == "true");
    CHECK(!f.stack.isAtSavedIndex());

    const auto folder = f.dir.filePath("gone");
    REQUIRE(QDir{}.mkpath(folder));
    const auto gone = QObject::connect(
        &f.doc.metadata(), &score::DocumentMetadata::fileNameChanged, &f.doc,
        [&] { QDir{folder}.removeRecursively(); });
    CHECK(!f.app.docManager.saveDocumentAs(f.doc, folder + "/macro.score"));
    QObject::disconnect(gone);
    CHECK(!f.stack.isAtSavedIndex());
  });
}
