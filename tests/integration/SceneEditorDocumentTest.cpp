// The Scene Editor in a document, as the application has it: the process made
// by its factory, its editor opened the way the process header opens it, and
// what the two do to the document (its undo stack, its saved file, its files).
//
// The plug-in is the one the application loads, so this only goes through
// what the application itself sees: the process, its editor's widgets, and
// the document as it is saved.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/DocumentPlugin.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProjectConsolidation.hpp>

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Effect/EffectLayer.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QAbstractItemView>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneWheelEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMatrix4x4>
#include <QMenu>
#include <QCursor>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QQuaternion>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QWheelEvent>
#include <QWidget>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

using namespace score::test;

namespace
{
const auto scene_editor_uuid = QStringLiteral("5c1b2f0e-7a44-4d0b-9e3a-2f6d81c47b9a");

//! The editor of a process, opened as its button in the process header does.
QWidget* openEditor(Process::ProcessModel& proc, const score::DocumentContext& ctx)
{
  Process::setupExternalUI(proc, ctx, true);
  QApplication::processEvents();
  return proc.externalUI;
}

bool waitFor(const std::function<bool()>& done, int ms = 10000)
{
  QElapsedTimer t;
  t.start();
  while(!done() && t.elapsed() < ms)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  return done();
}

//! The scene of the (one) Scene Editor of a document, as the document saves it.
QJsonObject savedScene(score::Document& doc)
{
  QJsonObject found;
  std::function<void(const QJsonValue&)> look = [&](const QJsonValue& v) {
    if(v.isArray())
      for(const auto& e : v.toArray())
        look(e);
    else if(v.isObject())
    {
      const auto o = v.toObject();
      if(o["Scene"].isString())
        found = QJsonDocument::fromJson(o["Scene"].toString().toUtf8()).object();
      for(const auto& e : o)
        look(e);
    }
  };
  const auto json = QJsonDocument::fromJson(save_as_json(doc));
  look(json.object());
  return found;
}

//! The scene of one process, as its preset holds it.
QJsonObject sceneOf(const Process::ProcessModel& proc)
{
  return QJsonDocument::fromJson(proc.savePreset().data).object();
}

//! The nodes of that scene that show a file.
std::vector<QJsonObject> assetNodes(score::Document& doc)
{
  std::vector<QJsonObject> res;
  for(const auto& n : savedScene(doc)["Nodes"].toArray())
    if(n.toObject().contains("Asset"))
      res.push_back(n.toObject());
  return res;
}

//! The 3D view of an editor: the one widget of it that takes dropped files
//! and paints all of itself.
QWidget* viewOf(QWidget& editor)
{
  for(auto* w : editor.findChildren<QWidget*>())
    if(w->acceptDrops() && w->testAttribute(Qt::WA_OpaquePaintEvent)
       && !qobject_cast<QAbstractItemView*>(w)
       && !qobject_cast<QAbstractItemView*>(w->parentWidget()))
      return w;
  return nullptr;
}

void dropFiles(QWidget& view, const QStringList& files)
{
  QMimeData mime;
  QList<QUrl> urls;
  for(const auto& f : files)
    urls.push_back(QUrl::fromLocalFile(f));
  mime.setUrls(urls);
  // Entering first: a drop goes to the widget that took the drag.
  const QPoint at = view.rect().center();
  QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
  QCoreApplication::sendEvent(&view, &enter);
  QDropEvent ev{QPointF{at}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier};
  QCoreApplication::sendEvent(&view, &ev);
}

//! The number boxes of a row of the properties, found by the row's label.
QList<QDoubleSpinBox*> numberBoxes(QWidget& editor, const QString& label)
{
  for(auto* l : editor.findChildren<QLabel*>())
    if(l->text() == label && l->buddy())
    {
      if(auto* box = qobject_cast<QDoubleSpinBox*>(l->buddy()))
        return {box};
      return l->buddy()->findChildren<QDoubleSpinBox*>();
    }
  return {};
}

//! The field of a row of the properties, found by the row's label.
template <typename T>
T* field(QWidget& editor, const QString& label)
{
  for(auto* l : editor.findChildren<QLabel*>())
    if(l->text() == label)
      if(auto* w = qobject_cast<T*>(l->buddy()))
        return w;
  return nullptr;
}

//! Selects a node in the list of an editor, by its name.
bool selectNode(QWidget& editor, const QString& name)
{
  auto* tree = editor.findChild<QTreeWidget*>();
  if(!tree)
    return false;
  const auto items = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
  if(items.isEmpty())
    return false;
  tree->setCurrentItem(items.front());
  return true;
}

QJsonObject nodeNamed(score::Document& doc, const QString& name)
{
  for(const auto& n : savedScene(doc)["Nodes"].toArray())
    if(n.toObject()["Name"].toString() == name)
      return n.toObject();
  return {};
}

QVector3D vec3(const QJsonValue& v)
{
  const auto a = v.toArray();
  return {float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble())};
}

//! Where a node of the saved scene is in the world, through its parents.
QMatrix4x4 worldOf(score::Document& doc, const QString& name)
{
  const auto nodes = savedScene(doc)["Nodes"].toArray();
  QMatrix4x4 m;
  QJsonObject n = nodeNamed(doc, name);
  for(int guard = 0; !n.isEmpty() && guard < 64; guard++)
  {
    QMatrix4x4 local;
    local.translate(vec3(n["Position"]));
    local.rotate(QQuaternion::fromEulerAngles(vec3(n["Rotation"])));
    local.scale(vec3(n["Scale"]));
    m = local * m;
    QJsonObject parent;
    for(const auto& o : nodes)
      if(o.toObject()["Id"].toInt() == n["Parent"].toInt(-1))
        parent = o.toObject();
    n = parent;
  }
  return m;
}

//! Adds a node with the entry of that name of the editor's Add menu.
bool addNode(QWidget& editor, const QString& kind)
{
  for(auto* b : editor.findChildren<QToolButton*>())
    if(b->menu())
      for(auto* a : b->menu()->actions())
        if(a->text() == kind)
        {
          a->trigger();
          return true;
        }
  return false;
}

//! The Scene Editors of a document, in the order of its root interval.
std::vector<Process::ProcessModel*> sceneEditors(score::Document& doc)
{
  std::vector<Process::ProcessModel*> res;
  const auto key = UuidKey<Process::ProcessModel>::fromString(scene_editor_uuid);
  for(auto& p : base_interval(doc).processes)
    if(p.concreteKey() == key)
      res.push_back(&p);
  return res;
}

//! A triangle standing well away from its file's origin, so that resting it
//! on the point it is dropped at moves its node.
const QByteArray triangle_obj = "v 10 5 0\nv 12 5 0\nv 10 8 0\nf 1 2 3\n";
}

TEST_CASE("Scene Editor: its window goes with the process", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);

    // Closed by the user: gone, and the process knows it.
    {
      const QPointer<QWidget> editor = openEditor(*proc, doc->context());
      REQUIRE(editor);
      editor->close();
      flush_deferred_deletes();
      CHECK(editor.isNull());
      CHECK(proc->externalUI == nullptr);
    }

    // The process removed while its editor is open (here by undoing its
    // creation): the editor does not outlive what it edits.
    {
      const QPointer<QWidget> editor = openEditor(*proc, doc->context());
      REQUIRE(editor);
      doc->commandStack().undo();
      CHECK(editor.isNull());
    }
  });
}

TEST_CASE("Scene Editor: a dropped file is one undo step", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/tri.obj";
    write_file(file, triangle_obj);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();
    const int before = stack.size();
    REQUIRE(assetNodes(*doc).empty());

    dropFiles(*view, {file});
    // Loaded, and resting on the point it was dropped at (on the ground or
    // on the cube of a new scene): its base is the triangle's lowest corner,
    // 5 above the file's origin.
    REQUIRE(waitFor([&] {
      const auto nodes = assetNodes(*doc);
      return nodes.size() == 1 && nodes[0]["Position"].toArray()[1].toDouble() < -3.;
    }));
    const auto placed = assetNodes(*doc)[0]["Position"].toArray();
    // Nothing more comes later.
    waitFor([] { return false; }, 300);
    CHECK(stack.size() == before + 1);

    // One step back: no node. One step forward: the node, where it rests.
    stack.undo();
    CHECK(assetNodes(*doc).empty());
    stack.redo();
    REQUIRE(assetNodes(*doc).size() == 1);
    CHECK(assetNodes(*doc)[0]["Position"].toArray() == placed);
  });
}

TEST_CASE("Scene Editor: a file that still loads is in the document", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString folder = canonical(dir.path());
    write_file(folder + "/tri.obj", triangle_obj);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, folder + "/scene.score"));
    REQUIRE(stack.isAtSavedIndex());
    const int before = stack.size();

    // That it is loaded is said through the event loop, which does not run
    // here: nothing is loaded yet for the editor.
    dropFiles(*view, {folder + "/tri.obj"});
    REQUIRE(assetNodes(*doc).size() == 1);
    CHECK(assetNodes(*doc)[0]["Name"].toString() == "tri");
    const double at = assetNodes(*doc)[0]["Position"].toArray()[1].toDouble();
    CHECK(at > -1.);
    CHECK(!stack.isAtSavedIndex());

    REQUIRE(ctx.docManager.saveDocument(*doc));
    CHECK(stack.isAtSavedIndex());
    CHECK(stack.size() == before + 1);
    auto* again = ctx.docManager.loadFile(ctx, folder + "/scene.score");
    REQUIRE(again);
    CHECK(assetNodes(*again).size() == 1);
    if(again != doc)
      ctx.docManager.forceCloseDocument(ctx, *again);

    // Loaded: on its base, and that is not in the file that was saved.
    REQUIRE(waitFor([&] {
      return assetNodes(*doc)[0]["Position"].toArray()[1].toDouble() < at - 4.;
    }));
    CHECK(!stack.isAtSavedIndex());
    CHECK(stack.size() == before + 2);

    // One that was moved before it is loaded stays where it was put, and one
    // whose adding was undone does not come back.
    write_file(folder + "/moved.obj", triangle_obj);
    dropFiles(*view, {folder + "/moved.obj"});
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[1]->setValue(7.);
    QMetaObject::invokeMethod(position[1], "editingFinished");
    write_file(folder + "/undone.obj", triangle_obj);
    dropFiles(*view, {folder + "/undone.obj"});
    stack.undo();
    const int size = stack.size();
    waitFor([] { return false; }, 1000);
    CHECK(nodeNamed(*doc, "moved")["Position"].toArray()[1].toDouble() == 7.);
    CHECK(nodeNamed(*doc, "undone").isEmpty());
    CHECK(stack.size() == size);
  });
}

TEST_CASE(
    "Scene Editor: a file that finishes loading during another edit waits for it",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/tri.obj";
    write_file(file, triangle_obj);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();
    const int before = stack.size();

    // The file is dropped, and while it loads the cube is moved with its
    // number box: an edit that goes on until the box is left.
    dropFiles(*view, {file});
    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[0]->setValue(3.);
    REQUIRE(nodeNamed(*doc, "Cube")["Position"].toArray()[0].toDouble() == 3.);

    // Loaded meanwhile: the move is still the edit in progress.
    const auto height = [&] {
      return assetNodes(*doc)[0]["Position"].toArray()[1].toDouble();
    };
    waitFor([] { return false; }, 1000);
    REQUIRE(assetNodes(*doc).size() == 1);
    const double at = height();
    CHECK(at > -1.);
    CHECK(stack.size() == before + 1);

    // The box is left: the move, then the file put on its base, each an undo
    // step of its own.
    QMetaObject::invokeMethod(position[0], "editingFinished");
    REQUIRE(waitFor([&] { return height() < at - 4.; }));
    CHECK(stack.size() == before + 3);
    CHECK(nodeNamed(*doc, "Cube")["Position"].toArray()[0].toDouble() == 3.);
    stack.undo();
    CHECK(height() == at);
    CHECK(nodeNamed(*doc, "Cube")["Position"].toArray()[0].toDouble() == 3.);
    stack.undo();
    CHECK(nodeNamed(*doc, "Cube")["Position"].toArray()[0].toDouble() == 0.);
    stack.undo();
    CHECK(assetNodes(*doc).empty());
  });
}

TEST_CASE("Scene Editor: an edit that changes nothing is not an undo step", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto& stack = doc->commandStack();
    REQUIRE(selectNode(*editor, "Cube"));
    const int before = stack.size();

    // The name left as it is (Enter, or the field losing the focus).
    auto* name = field<QLineEdit>(*editor, "Name");
    REQUIRE(name);
    REQUIRE(name->text() == "Cube");
    QMetaObject::invokeMethod(name, "editingFinished");
    CHECK(stack.size() == before);

    // The parent it already has, picked again.
    auto* parent = field<QComboBox>(*editor, "Parent");
    REQUIRE(parent);
    QMetaObject::invokeMethod(parent, "activated", Q_ARG(int, parent->currentIndex()));
    CHECK(stack.size() == before);

    // An edit that does change something still is one.
    name->setText("Box");
    QMetaObject::invokeMethod(name, "editingFinished");
    CHECK(stack.size() == before + 1);
    CHECK(!nodeNamed(*doc, "Box").isEmpty());
  });
}

TEST_CASE("Scene Editor: what is typed is for the node it is typed for", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/tri.obj";
    write_file(file, triangle_obj);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();
    // As the keyboard does it: the text changes, and is not entered yet.
    auto type = [](QLineEdit* line, const QString& text) {
      line->setText(text);
      line->setModified(true);
    };

    // A name, then another node is selected.
    REQUIRE(selectNode(*editor, "Cube"));
    const int cube = nodeNamed(*doc, "Cube")["Id"].toInt();
    auto* name = field<QLineEdit>(*editor, "Name");
    REQUIRE(name);
    int before = stack.size();
    type(name, "Box");
    REQUIRE(selectNode(*editor, "Light"));
    CHECK(stack.size() == before + 1);
    CHECK(nodeNamed(*doc, "Box")["Id"].toInt() == cube);
    CHECK(!nodeNamed(*doc, "Light").isEmpty());
    CHECK(name->text() == "Light");
    // Leaving the field afterwards changes nothing.
    QMetaObject::invokeMethod(name, "editingFinished");
    CHECK(stack.size() == before + 1);

    // A number.
    REQUIRE(selectNode(*editor, "Box"));
    // By value: operator[] refers into the object, which is a temporary here.
    const QJsonValue light = nodeNamed(*doc, "Light")["Position"];
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    before = stack.size();
    type(position[0]->findChild<QLineEdit*>(), position[0]->locale().toString(4.));
    REQUIRE(selectNode(*editor, "Light"));
    CHECK(stack.size() == before + 1);
    CHECK(vec3(nodeNamed(*doc, "Box")["Position"]).x() == 4.f);
    CHECK(nodeNamed(*doc, "Light")["Position"] == light);
    CHECK(position[0]->value() == vec3(light).x());

    // An empty name is refused, and the field shows the one there is.
    type(name, "");
    QMetaObject::invokeMethod(name, "editingFinished");
    CHECK(name->text() == "Light");

    // A file is dropped, and finishes loading: the field stays on the node
    // whose name is being typed.
    type(name, "La");
    dropFiles(*view, {file});
    CHECK(name->text() == "La");
    type(name, "Lam");
    REQUIRE(waitFor([&] {
      return assetNodes(*doc).size() == 1
             && assetNodes(*doc)[0]["Position"].toArray()[1].toDouble() < -3.;
    }));
    CHECK(name->text() == "Lam");
    type(name, "Lamp");
    QMetaObject::invokeMethod(name, "editingFinished");
    CHECK(nodeNamed(*doc, "Lamp")["Position"] == light);
    CHECK(!nodeNamed(*doc, "tri").isEmpty());
  });
}

TEST_CASE("Scene Editor: what the keys do in a field", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    editor->show();
    auto* view = viewOf(*editor);
    REQUIRE(view);
    // The first to have the keyboard, not a number box.
    CHECK(editor->focusWidget() == view);
    auto& stack = doc->commandStack();

    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    auto* box = position[0];
    auto* line = box->findChild<QLineEdit*>();
    REQUIRE(line);
    auto* name = field<QLineEdit>(*editor, "Name");
    REQUIRE(name);
    auto key = [](QWidget& w, int k, const QString& text = {},
                  Qt::KeyboardModifiers mods = Qt::NoModifier) {
      QKeyEvent ev{QEvent::KeyPress, k, mods, text};
      QCoreApplication::sendEvent(&w, &ev);
    };
    // The keyboard is the box's, which hands it to its line.
    auto type = [&](QWidget& w, QLineEdit& l, const QString& text) {
      w.setFocus();
      l.selectAll();
      for(QChar c : text)
        key(w, c.toUpper().unicode(), c);
    };
    auto x = [&] { return vec3(nodeNamed(*doc, "Cube")["Position"]).x(); };
    const float start = x();
    const int before = stack.currentIndex();

    // Entered: one step, and undo is the document's at once.
    type(*box, *line, "2");
    CHECK(x() == start);
    key(*box, Qt::Key_Return);
    CHECK(x() == 2.f);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(editor->focusWidget() == view);
    key(*editor->focusWidget(), Qt::Key_Z, {}, Qt::ControlModifier);
    CHECK(x() == start);
    CHECK(stack.currentIndex() == before);

    // A comma is a decimal point.
    type(*box, *line, "0,75");
    key(*box, Qt::Key_Return);
    CHECK(x() == 0.75f);
    type(*box, *line, "0.25");
    key(*box, Qt::Key_Return);
    CHECK(x() == 0.25f);
    const int entered = stack.currentIndex();

    // Given up: nothing changes, then or later.
    type(*box, *line, "3");
    key(*box, Qt::Key_Escape);
    CHECK(editor->focusWidget() == view);
    CHECK(box->value() == 0.25);
    CHECK(!line->text().startsWith('3'));
    type(*name, *name, "Box");
    key(*name, Qt::Key_Escape);
    CHECK(editor->focusWidget() == view);
    CHECK(name->text() == "Cube");
    REQUIRE(selectNode(*editor, "Light"));
    REQUIRE(selectNode(*editor, "Cube"));
    CHECK(x() == 0.25f);
    CHECK(stack.currentIndex() == entered);

    // A name, entered: the keyboard goes back to the view.
    type(*name, *name, "Box");
    key(*name, Qt::Key_Return);
    QCoreApplication::processEvents();
    CHECK(!nodeNamed(*doc, "Box").isEmpty());
    CHECK(stack.currentIndex() == entered + 1);
    CHECK(editor->focusWidget() == view);

    // Typed, not entered, and a node is added: the value is the one of the
    // node it was typed for, the box shows the new one's.
    type(*box, *line, "4");
    REQUIRE(addNode(*editor, "Sphere"));
    CHECK(vec3(nodeNamed(*doc, "Box")["Position"]).x() == 4.f);
    CHECK(std::abs(box->value() - vec3(nodeNamed(*doc, "Sphere")["Position"]).x()) < 0.001);
    // Another one is not in it.
    REQUIRE(addNode(*editor, "Sphere"));
    CHECK(nodeNamed(*doc, "Sphere 2")["Position"] != nodeNamed(*doc, "Sphere")["Position"]);
  });
}

TEST_CASE("Scene Editor: the wheel over a field is for the panel", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto& stack = doc->commandStack();
    const int before = stack.size();
    // Whether the wheel over this widget is left to what it is in. An event
    // that is sent, unlike one of the mouse, goes to this widget alone.
    auto passed = [](QWidget& w) {
      const QPointF at = QRectF{w.rect()}.center();
      QWheelEvent ev{at, w.mapToGlobal(at), {}, {0, 120}, Qt::NoButton, Qt::NoModifier,
                     Qt::NoScrollPhase, false};
      QCoreApplication::sendEvent(&w, &ev);
      return !ev.isAccepted();
    };
    REQUIRE(selectNode(*editor, "Light"));
    const auto light = nodeNamed(*doc, "Light");
    for(auto* box : numberBoxes(*editor, "Position"))
      CHECK(passed(*box));
    for(const char* row : {"Parent", "Mode", "Falloff"})
    {
      INFO(row);
      auto* combo = field<QComboBox>(*editor, row);
      REQUIRE(combo);
      CHECK(passed(*combo));
    }
    CHECK(nodeNamed(*doc, "Light") == light);
    CHECK(stack.size() == before);
  });
}

TEST_CASE("Scene Editor: what is shown with nothing selected", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* tree = editor->findChild<QTreeWidget*>();
    REQUIRE(tree);
    auto shown = [&](QWidget* w) { return w->isVisibleTo(editor); };
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);

    // No values: neither at first, nor those of the last node.
    CHECK(!shown(position[0]));
    REQUIRE(selectNode(*editor, "Cube"));
    CHECK(shown(position[0]));

    // The menu of a right click on the empty part of the list.
    QStringList entries;
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, &look, [&] {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if(!menu)
        return;
      look.stop();
      for(auto* a : menu->actions())
        entries.push_back(a->text().section('\t', 0, 0));
      menu->close();
    });
    look.start(20);
    tree->customContextMenuRequested(QPoint{5, 100000});
    look.stop();
    CHECK(entries.contains("Add"));
    CHECK(entries.contains("Paste"));
    for(const char* node : {"Rename", "Cut", "Hide", "Delete"})
      CHECK(!entries.contains(node));
    CHECK(!shown(position[0]));

    // The main window is never shown here, and its splitters may give the
    // documents no width.
    for(QWidget* w = editor; w; w = w->parentWidget())
      if(auto* splitter = qobject_cast<QSplitter*>(w))
        splitter->setSizes(QList<int>(splitter->count(), 1000));
    // The tool in use looks in use.
    for(auto* b : editor->findChildren<QPushButton*>())
      if(b->text() == "Rotate")
      {
        const QImage off = b->grab().toImage();
        REQUIRE(!off.isNull());
        b->setChecked(true);
        CHECK(b->grab().toImage() != off);
      }
  });
}

TEST_CASE("Scene Editor: an edit in progress is part of the document's history", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto& stack = doc->commandStack();
    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    const auto x = [&] {
      for(const auto& n : sceneOf(*proc)["Nodes"].toArray())
        if(n.toObject()["Name"].toString() == "Cube")
          return vec3(n.toObject()["Position"]).x();
      return -1.f;
    };
    stack.markCurrentIndexAsSaved();
    REQUIRE(stack.isAtSavedIndex());

    // A box stepped and not left yet: there is something to save.
    position[0]->setValue(3.);
    CHECK(!stack.isAtSavedIndex());
    REQUIRE(x() == 3.f);
    CHECK(!stack.isAtSavedIndex());

    // Undo from the main window: that edit, not the one before it.
    stack.undo();
    CHECK(x() == 0.f);
    CHECK(sceneEditors(*doc).size() == 1);
    CHECK(stack.isAtSavedIndex());
    CHECK(position[0]->value() == 0.);
    stack.redo();
    CHECK(x() == 3.f);

    // An edit made elsewhere meanwhile: each is its own step, in the order
    // they were made.
    const int before = stack.size();
    position[0]->setValue(5.);
    REQUIRE(add_process(*doc, scene_editor_uuid, {}));
    CHECK(stack.size() == before + 2);
    stack.undo();
    CHECK(sceneEditors(*doc).size() == 1);
    CHECK(x() == 5.f);
    stack.undo();
    CHECK(x() == 3.f);
  });
}

TEST_CASE(
    "Scene Editor: an Input deleted during an edit comes back with its cable",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* source = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(source);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(proc->inlets().size() == 1);
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *proc->inlets()[0]);
    REQUIRE(source->outlets()[0]->cables().size() == 1);

    // Being moved, and deleted before that is over.
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    const int before = stack.size();
    position[1]->setValue(2.);
    QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
    QCoreApplication::sendEvent(view, &del);
    REQUIRE(proc->inlets().empty());
    CHECK(source->outlets()[0]->cables().empty());
    CHECK(stack.size() == before + 2);

    stack.undo();
    REQUIRE(proc->inlets().size() == 1);
    CHECK(proc->inlets()[0]->cables().size() == 1);
    CHECK(source->outlets()[0]->cables().size() == 1);
    CHECK(vec3(nodeNamed(*doc, "Input")["Position"]).y() == 2.f);
    stack.undo();
    CHECK(vec3(nodeNamed(*doc, "Input")["Position"]).y() == 0.f);
    CHECK(source->outlets()[0]->cables().size() == 1);
  });
}

TEST_CASE("Scene Editor: a preset is the whole scene", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* source = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(source);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto& stack = doc->commandStack();
    const auto apply = [&](const Process::Preset& preset) {
      auto& factories = ctx.interfaces<Process::LoadPresetCommandFactoryList>();
      auto cmd = factories.make(
          &Process::LoadPresetCommandFactory::make, *proc, preset, doc->context());
      REQUIRE(cmd);
      CommandDispatcher<>{doc->context().commandStack}.submit(cmd);
    };
    const auto scene = [&] { return sceneOf(*proc); };

    // The scene of a new process, and one with an input and another place for
    // the cube.
    const Process::Preset fresh = proc->savePreset();
    const QJsonObject freshScene = scene();
    REQUIRE(freshScene["Nodes"].toArray().size() == 4);
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[0]->setValue(3.);
    QMetaObject::invokeMethod(position[0], "editingFinished");
    const Process::Preset edited = proc->savePreset();
    const QJsonObject editedScene = scene();
    REQUIRE(editedScene != freshScene);
    REQUIRE(proc->inlets().size() == 1);
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *proc->inlets()[0]);
    CHECK(proc->presetChangesPorts(fresh));
    CHECK(!proc->presetChangesPorts(edited));

    // Without the input: its inlet and its cable go, and come back undone.
    apply(fresh);
    CHECK(scene() == freshScene);
    CHECK(proc->inlets().empty());
    stack.undo();
    CHECK(scene() == editedScene);
    REQUIRE(proc->inlets().size() == 1);
    CHECK(proc->inlets()[0]->cables().size() == 1);
    stack.redo();
    CHECK(scene() == freshScene);
    apply(edited);
    CHECK(scene() == editedScene);
    CHECK(proc->inlets().size() == 1);

    // Something else than a scene changes nothing.
    Process::Preset other = edited;
    other.data = "[]";
    proc->loadPreset(other);
    CHECK(scene() == editedScene);
  });
}

TEST_CASE(
    "Scene Editor: a node pasted in another project still shows its file",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString root = canonical(dir.path());
    const QString file = root + "/one/models/tri.obj";
    write_file(file, triangle_obj);
    // Another file has that place in the other project.
    write_file(root + "/two/models/tri.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

    const auto press = [](QWidget& editor, Qt::Key key) {
      QKeyEvent ev{QEvent::KeyPress, key, Qt::ControlModifier};
      QCoreApplication::sendEvent(viewOf(editor), &ev);
    };
    auto* one = project_document(ctx, root + "/one");
    auto* first = add_process(*one, scene_editor_uuid, {});
    REQUIRE(first);
    auto* from = openEditor(*first, one->context());
    REQUIRE(from);
    dropFiles(*viewOf(*from), {file});
    REQUIRE(waitFor([&] { return assetNodes(*one).size() == 1; }));
    REQUIRE(QFileInfo{nodeNamed(*one, "tri")["Asset"].toString()}.isRelative());
    REQUIRE(selectNode(*from, "tri"));
    press(*from, Qt::Key_C);

    auto* two = project_document(ctx, root + "/two");
    auto* second = add_process(*two, scene_editor_uuid, {});
    REQUIRE(second);
    auto* to = openEditor(*second, two->context());
    REQUIRE(to);
    press(*to, Qt::Key_V);
    REQUIRE(assetNodes(*two).size() == 1);
    CHECK(
        score::locateFilePath(nodeNamed(*two, "tri")["Asset"].toString(), two->context())
        == file);

    // In its own project the path stays one of the project.
    press(*from, Qt::Key_V);
    REQUIRE(assetNodes(*one).size() == 2);
    CHECK(nodeNamed(*one, "tri 2")["Asset"] == nodeNamed(*one, "tri")["Asset"]);
  });
}

TEST_CASE("Scene Editor: closing it loses nothing", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/tri.obj";
    write_file(file, triangle_obj);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto& stack = doc->commandStack();
    // Closed from its window, and from the button of the process.
    for(const bool button : {false, true})
    {
      INFO((button ? "button" : "window"));
      auto* editor = openEditor(*proc, doc->context());
      REQUIRE(editor);
      auto* view = viewOf(*editor);
      REQUIRE(view);
      const std::size_t files = assetNodes(*doc).size();
      const int before = stack.size();
      REQUIRE(selectNode(*editor, "Cube"));
      const auto position = numberBoxes(*editor, "Position");
      REQUIRE(position.size() == 3);
      const double to = button ? 7. : 3.;
      dropFiles(*view, {file});
      REQUIRE(selectNode(*editor, "Cube"));
      position[0]->setValue(to);
      if(button)
        Process::setupExternalUI(*proc, doc->context(), false);
      else
        editor->close();
      flush_deferred_deletes();
      REQUIRE(proc->externalUI == nullptr);

      CHECK(assetNodes(*doc).size() == files + 1);
      CHECK(vec3(nodeNamed(*doc, "Cube")["Position"]).x() == float(to));
      CHECK(stack.size() == before + 2);
    }
  });
}

TEST_CASE(
    "Scene Editor: zooming the preview of an empty scene in and back out changes nothing",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);

    // Everything deleted: a scene with nothing to frame.
    {
      auto* editor = openEditor(*proc, doc->context());
      REQUIRE(editor);
      auto* view = viewOf(*editor);
      REQUIRE(view);
      for(const char* name : {"Cube", "Floor", "Light", "Camera"})
      {
        REQUIRE(selectNode(*editor, name));
        QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
        QCoreApplication::sendEvent(view, &del);
      }
      REQUIRE(savedScene(*doc)["Nodes"].toArray().isEmpty());
      editor->close();
      flush_deferred_deletes();
    }

    // The preview the process shows in the score, as the score builds it.
    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QGraphicsScene scene;
    QGraphicsRectItem root{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(&root);
    auto* factory = ctx.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    REQUIRE(factory);
    auto* layer = factory->makeLayerView(*proc, pctx, &root);
    REQUIRE(layer);
    auto* presenter = factory->makeLayerPresenter(*proc, layer, pctx, nullptr);
    REQUIRE(presenter);
    presenter->setWidth(400., 400.);
    presenter->setHeight(300.);
    auto picture = [&] {
      QImage img{400, 300, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      scene.render(&p, QRectF{}, layer->sceneBoundingRect());
      return img;
    };
    auto differing = [](const QImage& a, const QImage& b) {
      int n = 0;
      for(int y = 0; y < a.height(); y++)
        for(int x = 0; x < a.width(); x++)
        {
          const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
          if(std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q))
                 + std::abs(qBlue(p) - qBlue(q))
             > 24)
            n++;
        }
      return n;
    };

    // The handle in the corner takes the wheel: three notches in, the same
    // three back out.
    REQUIRE(layer->childItems().size() == 1);
    auto* handle = layer->childItems().front();
    auto wheel = [&](int delta) {
      QGraphicsSceneWheelEvent ev{QEvent::GraphicsSceneWheel};
      ev.setDelta(delta);
      scene.sendEvent(handle, &ev);
    };
    const QImage before = picture();
    for(int i = 0; i < 3; i++)
      wheel(120);
    const QImage zoomed = picture();
    for(int i = 0; i < 3; i++)
      wheel(-120);
    const QImage after = picture();

    // The wheel does zoom, and the way back is the way it came.
    CHECK(differing(before, zoomed) > 200);
    CHECK(differing(before, after) < 50);

    delete presenter;
    delete layer;
    scene.removeItem(&root);
  });
}

TEST_CASE(
    "Scene Editor: a camera placed where the view is looks the way the view does, under a turned group too",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);

    // Where a camera looks from, and along what: -Z, with +Y up.
    struct Pose
    {
      QVector3D eye, forward, up;
    };
    auto pose = [&](const QString& name) {
      const QMatrix4x4 w = worldOf(*doc, name);
      return Pose{
          w.map(QVector3D{}), w.mapVector(QVector3D{0.f, 0.f, -1.f}).normalized(),
          w.mapVector(QVector3D{0.f, 1.f, 0.f}).normalized()};
    };
    auto same = [](const Pose& a, const Pose& b) {
      INFO("eye " << a.eye.x() << " " << a.eye.y() << " " << a.eye.z() << " / " << b.eye.x()
                  << " " << b.eye.y() << " " << b.eye.z());
      INFO("forward " << a.forward.x() << " " << a.forward.y() << " " << a.forward.z() << " / "
                      << b.forward.x() << " " << b.forward.y() << " " << b.forward.z());
      CHECK((a.eye - b.eye).length() < 1e-2f);
      CHECK((a.forward - b.forward).length() < 1e-2f);
      CHECK((a.up - b.up).length() < 1e-2f);
    };

    // A camera at the root: the view itself.
    REQUIRE(addNode(*editor, "Camera"));
    REQUIRE(!nodeNamed(*doc, "Camera 2").isEmpty());
    const Pose view = pose("Camera 2");

    // A group moved, turned and scaled, and a camera added in it.
    REQUIRE(addNode(*editor, "Group"));
    REQUIRE(selectNode(*editor, "Group"));
    const auto position = numberBoxes(*editor, "Position");
    const auto rotation = numberBoxes(*editor, "Rotation");
    const auto scale = numberBoxes(*editor, "Scale");
    REQUIRE(position.size() == 3);
    REQUIRE(rotation.size() == 3);
    REQUIRE(scale.size() == 3);
    position[0]->setValue(2.);
    position[1]->setValue(1.);
    rotation[0]->setValue(30.);
    rotation[1]->setValue(40.);
    scale[0]->setValue(2.);
    QMetaObject::invokeMethod(scale[0], "editingFinished");
    REQUIRE(vec3(nodeNamed(*doc, "Group")["Rotation"]) == QVector3D{30.f, 40.f, 0.f});

    REQUIRE(addNode(*editor, "Camera"));
    const QJsonObject inGroup = nodeNamed(*doc, "Camera 3");
    REQUIRE(inGroup["Parent"].toInt(-1) == nodeNamed(*doc, "Group")["Id"].toInt());
    same(pose("Camera 3"), view);

    // Turned away, then put back with the button of its properties.
    REQUIRE(selectNode(*editor, "Camera 3"));
    const auto camRotation = numberBoxes(*editor, "Rotation");
    const auto camPosition = numberBoxes(*editor, "Position");
    camRotation[1]->setValue(75.);
    camPosition[2]->setValue(-3.);
    QMetaObject::invokeMethod(camPosition[2], "editingFinished");
    REQUIRE((pose("Camera 3").eye - view.eye).length() > 0.1f);
    QPushButton* place{};
    for(auto* b : editor->findChildren<QPushButton*>())
      if(b->text() == "Place where the view is")
        place = b;
    REQUIRE(place);
    place->click();
    same(pose("Camera 3"), view);
  });
}

TEST_CASE(
    "Scene Editor: a number box dragged gives the pointer back when the drag is taken from it",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    auto* box = position[1];
    auto* line = box->findChild<QLineEdit*>();
    REQUIRE(line);
    auto& stack = doc->commandStack();
    const int before = stack.size();

    auto mouse = [&](QEvent::Type t, QPointF pos, Qt::MouseButton b, Qt::MouseButtons bs) {
      QMouseEvent ev{t, pos, line->mapToGlobal(pos), b, bs, Qt::NoModifier};
      QCoreApplication::sendEvent(line, &ev);
    };
    // What takes a drag away before the button comes up: the window loses the
    // keyboard (another window, a popup), or Escape.
    enum Way
    {
      FocusLost,
      Escape
    };
    for(Way way : {FocusLost, Escape})
    {
      INFO("way " << int(way));
      const QPointF at{10., 10.};
      REQUIRE(QGuiApplication::overrideCursor() == nullptr);
      const double start = box->value();
      mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
      mouse(QEvent::MouseMove, at - QPointF{0., 6.}, Qt::NoButton, Qt::LeftButton);
      mouse(QEvent::MouseMove, at - QPointF{0., 12.}, Qt::NoButton, Qt::LeftButton);
      // Dragging: the pointer is hidden, the value follows.
      REQUIRE(QGuiApplication::overrideCursor() != nullptr);
      REQUIRE(QGuiApplication::overrideCursor()->shape() == Qt::BlankCursor);
      REQUIRE(box->value() > start);

      if(way == FocusLost)
      {
        QFocusEvent out{QEvent::FocusOut, Qt::ActiveWindowFocusReason};
        QCoreApplication::sendEvent(line, &out);
      }
      else
      {
        QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
        QCoreApplication::sendEvent(line, &esc);
      }
      CHECK(QGuiApplication::overrideCursor() == nullptr);
      while(QGuiApplication::overrideCursor())
        QGuiApplication::restoreOverrideCursor();

      // The drag is over: the mouse no longer changes the value, and the
      // button coming up later is nothing.
      const double left = box->value();
      mouse(QEvent::MouseMove, at - QPointF{0., 40.}, Qt::NoButton, Qt::LeftButton);
      CHECK(box->value() == left);
      mouse(QEvent::MouseButtonRelease, at - QPointF{0., 40.}, Qt::LeftButton, Qt::NoButton);
      CHECK(QGuiApplication::overrideCursor() == nullptr);
      QFocusEvent out{QEvent::FocusOut, Qt::OtherFocusReason};
      QCoreApplication::sendEvent(line, &out);
    }
    // Each drag was one undo step.
    CHECK(stack.size() == before + 2);
  });
}

TEST_CASE(
    "Scene Editor: the editor's keys are its own, where the application has shortcuts on them too",
    "[scene_editor][integration]")
{
  // Undo, redo, copy, cut and paste are shortcuts of the application's main
  // window as well. With the editor in a tab or a panel of that window, a
  // shortcut of the editor on the same key makes two for one key: Qt then
  // runs neither. Qt asks the widgets first (ShortcutOverride, from the one
  // with the keyboard up through its parents); a key claimed there is not
  // looked up among the shortcuts at all, and goes to the widgets as a key
  // press. That is what is checked here: the editor claims its keys, and
  // answers their press, once.
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto* tree = editor->findChild<QTreeWidget*>();
    REQUIRE(tree);
    auto& stack = doc->commandStack();

    // Whether a key is claimed from a widget, as Qt asks before its shortcuts.
    auto claimed = [](QWidget& w, Qt::Key key, Qt::KeyboardModifiers mods) {
      QKeyEvent ev{QEvent::ShortcutOverride, key, mods};
      ev.ignore();
      QCoreApplication::sendEvent(&w, &ev);
      return ev.isAccepted();
    };
    auto press = [](QWidget& w, Qt::Key key, Qt::KeyboardModifiers mods) {
      QKeyEvent ev{QEvent::KeyPress, key, mods};
      QCoreApplication::sendEvent(&w, &ev);
    };

    // An edit to undo.
    REQUIRE(selectNode(*editor, "Cube"));
    auto* name = field<QLineEdit>(*editor, "Name");
    REQUIRE(name);
    name->setText("Box");
    QMetaObject::invokeMethod(name, "editingFinished");
    REQUIRE(!nodeNamed(*doc, "Box").isEmpty());
    const int edited = stack.currentIndex();

    for(QWidget* from : {view, static_cast<QWidget*>(tree)})
    {
      // Undo: claimed, and one step back for one press.
      CHECK(claimed(*from, Qt::Key_Z, Qt::ControlModifier));
      press(*from, Qt::Key_Z, Qt::ControlModifier);
      CHECK(stack.currentIndex() == edited - 1);
      CHECK(!nodeNamed(*doc, "Cube").isEmpty());
      // Redo.
      CHECK(claimed(*from, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier));
      press(*from, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
      CHECK(stack.currentIndex() == edited);
      CHECK(!nodeNamed(*doc, "Box").isEmpty());
    }

    // Copy and paste: claimed, and one more node for one paste.
    REQUIRE(selectNode(*editor, "Box"));
    const int nodes = int(savedScene(*doc)["Nodes"].toArray().size());
    CHECK(claimed(*view, Qt::Key_C, Qt::ControlModifier));
    press(*view, Qt::Key_C, Qt::ControlModifier);
    CHECK(claimed(*view, Qt::Key_V, Qt::ControlModifier));
    press(*view, Qt::Key_V, Qt::ControlModifier);
    CHECK(int(savedScene(*doc)["Nodes"].toArray().size()) == nodes + 1);
    CHECK(stack.currentIndex() == edited + 1);

    // A field being typed in keeps these keys for its text: undo there is
    // not an undo of the document.
    CHECK(claimed(*name, Qt::Key_Z, Qt::ControlModifier));
    press(*name, Qt::Key_Z, Qt::ControlModifier);
    CHECK(stack.currentIndex() == edited + 1);

    // A key that is not the editor's is left to whoever wants it.
    CHECK(!claimed(*view, Qt::Key_S, Qt::ControlModifier));
  });
}

TEST_CASE(
    "Scene Editor: the files of its Asset nodes belong to the project", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString root = canonical(dir.path());
    const QString project = root + "/project";
    const QString inside = project + "/models/tri.obj";
    const QString outside = root + "/elsewhere/far.obj";
    write_file(inside, triangle_obj);
    write_file(outside, triangle_obj);

    auto* doc = project_document(ctx, project);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);

    // Both files dropped, loaded, and resting on their points.
    dropFiles(*view, {inside, outside});
    REQUIRE(waitFor([&] {
      int resting = 0;
      for(const auto& n : assetNodes(*doc))
        resting += n["Position"].toArray()[1].toDouble() < -3.;
      return resting == 2;
    }));

    auto stored = [&](const QString& name) { return nodeNamed(*doc, name)["Asset"].toString(); };
    // The one in the project folder is stored relative to it, and found from
    // there; the other one keeps its place.
    CHECK(QFileInfo{stored("tri")}.isRelative());
    CHECK(score::locateFilePath(stored("tri"), doc->context()) == inside);
    CHECK(stored("far") == outside);

    // The process lists them for what the score does with the files of a
    // project (collect, relink, archive...).
    auto listed = [&] {
      std::vector<Process::ExternalFileRef> refs;
      Process::ExternalFileMap map{[&](const Process::ExternalFileRef& r) {
        refs.push_back(r);
        return QString{};
      }};
      proc->mapExternalFiles(map);
      return refs;
    };
    {
      const auto refs = listed();
      REQUIRE(refs.size() == 2);
      for(const auto& r : refs)
      {
        CHECK(r.kind == score::FileKind::Model3D);
        CHECK(r.usage == Process::FileUsage::Input);
        CHECK(r.rewritable);
        CHECK((r.path == stored("tri") || r.path == stored("far")));
      }
    }

    // Collected: the file from elsewhere is copied into the project and the
    // node refers to the copy, in one undo step.
    auto& stack = doc->commandStack();
    const int before = stack.size();
    const auto report = Process::consolidateProjectFiles(doc->context(), {});
    CHECK(report.count(Process::FileAction::Collect) == 1);
    CHECK(report.count(Process::FileAction::Failed) == 0);
    CHECK(stack.size() == before + 1);
    const QString collected = score::locateFilePath(stored("far"), doc->context());
    CHECK(QFileInfo{stored("far")}.isRelative());
    CHECK(collected.startsWith(project + '/'));
    CHECK(QFile::exists(collected));
    // And the node still shows its file: where it was put did not change.
    CHECK(nodeNamed(*doc, "far")["Position"].toArray()[1].toDouble() < -3.);

    // The project moved: what is saved names the files from the project.
    REQUIRE(ctx.docManager.saveDocument(*doc));
    const QString moved = root + "/moved";
    REQUIRE(QDir{}.rename(project, moved));
    for(const auto& n : assetNodes(*doc))
    {
      const QString path = n["Asset"].toString();
      const score::PathRoots there{.documentFile = moved + "/project.score", .library = {}};
      CHECK(QFile::exists(score::locateFilePath(path, there)));
    }
    REQUIRE(QDir{}.rename(moved, project));
  });
}

TEST_CASE("Scene Editor: its menu is for the node it was opened on", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/tri.obj";
    write_file(file, triangle_obj);
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto* tree = editor->findChild<QTreeWidget*>();
    REQUIRE(tree);
    const auto cube = tree->findItems("Cube", Qt::MatchExactly | Qt::MatchRecursive);
    REQUIRE(cube.size() == 1);

    // A file is added while the menu is open, and its node selected.
    bool picked = false;
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, &look, [&] {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if(!menu)
        return;
      look.stop();
      dropFiles(*view, {file});
      CHECK(tree->currentItem()->text(0) == "tri");
      for(auto* a : menu->actions())
        if(a->text().section('\t', 0, 0) == "Delete")
        {
          a->trigger();
          picked = true;
        }
      menu->close();
    });
    look.start(20);
    tree->customContextMenuRequested(tree->visualItemRect(cube[0]).center());
    look.stop();
    REQUIRE(picked);
    CHECK(nodeNamed(*doc, "Cube").isEmpty());
    CHECK(!nodeNamed(*doc, "tri").isEmpty());
  });
}

TEST_CASE("Scene Editor: saving ends the edit in progress", "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto& stack = doc->commandStack();
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, canonical(dir.path()) + "/scene.score"));
    REQUIRE(stack.isAtSavedIndex());
    REQUIRE(selectNode(*editor, "Cube"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    const int before = stack.size();

    // Saved before the box is left: the file has the new position, and so
    // the state to come back to is the one after this edit.
    position[0]->setValue(3.);
    REQUIRE(ctx.docManager.saveDocument(*doc));
    CHECK(stack.isAtSavedIndex());
    CHECK(stack.size() == before + 1);
    stack.undo();
    CHECK(vec3(nodeNamed(*doc, "Cube")["Position"]).x() == 0.f);
    CHECK(!stack.isAtSavedIndex());
    stack.redo();
    CHECK(stack.isAtSavedIndex());

    // Leaving the box afterwards is not another edit.
    QMetaObject::invokeMethod(position[0], "editingFinished");
    CHECK(stack.size() == before + 1);
    CHECK(stack.isAtSavedIndex());

    // Typed and not entered.
    auto* text = position[0]->findChild<QLineEdit*>();
    REQUIRE(text);
    text->setText(position[0]->locale().toString(4.));
    text->setModified(true);
    REQUIRE(ctx.docManager.saveDocument(*doc));
    CHECK(vec3(nodeNamed(*doc, "Cube")["Position"]).x() == 4.f);
    CHECK(stack.size() == before + 2);
    CHECK(stack.isAtSavedIndex());
  });
}

namespace
{
//! The inlet of a process that has this name.
Process::Inlet* inletNamed(Process::ProcessModel& proc, const QString& name)
{
  for(auto* p : proc.inlets())
    if(p->name() == name)
      return p;
  return nullptr;
}
}

TEST_CASE(
    "Scene Editor: an Input node has an inlet, which stays with it",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    // Two editors: the first one is what the second receives.
    auto* source = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(source);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    REQUIRE(source->outlets().size() == 1);
    // No input, no inlet.
    REQUIRE(proc->inlets().empty());

    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();

    // An Input node: one inlet, named as the node, and one undo step.
    const int before = stack.size();
    REQUIRE(addNode(*editor, "Input"));
    CHECK(stack.size() == before + 1);
    REQUIRE(proc->inlets().size() == 1);
    Process::Inlet* first = proc->inlets()[0];
    CHECK(first->name() == "Input");
    const auto firstId = first->id();
    CHECK(first->type() == Process::PortType::Geometry);
    // Where it is added: nothing that comes in is moved before the node is.
    CHECK(vec3(nodeNamed(*doc, "Input")["Position"]).length() == 0.f);

    // Something connected to it.
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *first);
    REQUIRE(first->cables().size() == 1);
    REQUIRE(source->outlets()[0]->cables().size() == 1);

    // Moved, renamed, put under a group: the same inlet, with its cable.
    REQUIRE(selectNode(*editor, "Input"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[1]->setValue(2.5);
    QMetaObject::invokeMethod(position[1], "editingFinished");
    CHECK(nodeNamed(*doc, "Input")["Position"].toArray()[1].toDouble() == 2.5);
    auto* name = field<QLineEdit>(*editor, "Name");
    REQUIRE(name);
    name->setText("Depth camera");
    QMetaObject::invokeMethod(name, "editingFinished");
    REQUIRE(proc->inlets().size() == 1);
    CHECK(proc->inlets()[0] == first);
    CHECK(first->name() == "Depth camera");
    CHECK(first->cables().size() == 1);

    // A second one, after the first.
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(proc->inlets().size() == 2);
    CHECK(proc->inlets()[0] == first);
    Process::Inlet* second = proc->inlets()[1];
    CHECK(second->name() == "Input");
    CHECK(second->id() != firstId);
    const auto secondId = second->id();

    // What is set on the inlet itself.
    const auto parsed = State::Address::fromString("device:/camera");
    REQUIRE(parsed);
    const State::AddressAccessor address{*parsed};
    first->setAddress(address);
    first->setExposed("camera_in");
    first->setScriptable(true);

    // The first one deleted: its inlet and its cable go, the other stays.
    REQUIRE(selectNode(*editor, "Depth camera"));
    {
      QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      QCoreApplication::sendEvent(view, &del);
    }
    REQUIRE(nodeNamed(*doc, "Depth camera").isEmpty());
    REQUIRE(proc->inlets().size() == 1);
    CHECK(proc->inlets()[0] == second);
    CHECK(source->outlets()[0]->cables().empty());

    // Undone: the inlet is back under its id, before the other, with its
    // cable.
    stack.undo();
    REQUIRE(proc->inlets().size() == 2);
    CHECK(proc->inlets()[0]->id() == firstId);
    CHECK(proc->inlets()[0]->name() == "Depth camera");
    CHECK(proc->inlets()[1] == second);
    CHECK(proc->inlets()[0]->cables().size() == 1);
    CHECK(source->outlets()[0]->cables().size() == 1);
    CHECK(proc->inlets()[0]->address() == address);
    CHECK(proc->inlets()[0]->exposed() == "camera_in");
    CHECK(proc->inlets()[0]->scriptable());
    // And redone, and undone again.
    stack.redo();
    REQUIRE(proc->inlets().size() == 1);
    CHECK(source->outlets()[0]->cables().empty());
    stack.undo();
    REQUIRE(proc->inlets().size() == 2);
    CHECK(source->outlets()[0]->cables().size() == 1);

    // Saved and loaded, in both formats: the inlets, their cable, and where
    // the node was put.
    for(const bool json : {true, false})
    {
      INFO((json ? "json" : "binary"));
      auto* again = json ? reload_via_json(ctx, *doc) : reload_via_bytes(ctx, *doc);
      REQUIRE(again);
      const auto editors = sceneEditors(*again);
      REQUIRE(editors.size() == 2);
      auto* loaded = editors[1];
      REQUIRE(loaded->inlets().size() == 2);
      CHECK(loaded->inlets()[0]->id() == firstId);
      CHECK(loaded->inlets()[0]->name() == "Depth camera");
      CHECK(loaded->inlets()[1]->id() == secondId);
      CHECK(loaded->inlets()[0]->cables().size() == 1);
      CHECK(loaded->inlets()[1]->cables().empty());
      CHECK(editors[0]->outlets()[0]->cables().size() == 1);
      CHECK(nodeNamed(*again, "Depth camera")["Position"].toArray()[1].toDouble() == 2.5);
      ctx.docManager.forceCloseDocument(ctx, *again);
    }
  });
}

TEST_CASE(
    "Scene Editor: Input nodes added and removed while the score plays",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* source = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(source);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    auto* view = viewOf(*editor);
    REQUIRE(view);
    auto& stack = doc->commandStack();

    REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto& plugin = doc->context().plugin<Execution::DocumentPlugin>();
    exec.request_play_global(true);
    waitFor([] { return false; }, 300);
    REQUIRE(plugin.isPlaying());
    //! The document goes on playing: its time moves.
    const auto playsOn = [&] {
      const auto t0 = exec.execution_time();
      waitFor([] { return false; }, 250);
      CHECK(plugin.isPlaying());
      CHECK(exec.execution_time() > t0);
    };

    // An input appears, and is connected.
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(proc->inlets().size() == 1);
    playsOn();
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *proc->inlets()[0]);
    REQUIRE(proc->inlets()[0]->cables().size() == 1);
    playsOn();

    // A second one, connected too; then the first one goes, with its cable,
    // and the second keeps its own.
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(proc->inlets().size() == 2);
    playsOn();
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *proc->inlets()[1]);
    REQUIRE(proc->inlets()[1]->cables().size() == 1);
    playsOn();
    REQUIRE(selectNode(*editor, "Input"));
    {
      QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      QCoreApplication::sendEvent(view, &del);
    }
    REQUIRE(proc->inlets().size() == 1);
    CHECK(proc->inlets()[0]->name() == "Input 2");
    CHECK(proc->inlets()[0]->cables().size() == 1);
    CHECK(source->outlets()[0]->cables().size() == 1);
    playsOn();

    // Undone and redone while it plays.
    stack.undo();
    REQUIRE(proc->inlets().size() == 2);
    CHECK(source->outlets()[0]->cables().size() == 2);
    playsOn();
    stack.redo();
    REQUIRE(proc->inlets().size() == 1);
    playsOn();
    stack.undo();
    REQUIRE(proc->inlets().size() == 2);
    playsOn();

    // The node moved while it plays: an edit of the scene only.
    REQUIRE(selectNode(*editor, "Input 2"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[0]->setValue(1.5);
    QMetaObject::invokeMethod(position[0], "editingFinished");
    CHECK(proc->inlets().size() == 2);
    playsOn();

    exec.request_stop();
    waitFor([] { return false; }, 300);
    CHECK(!plugin.isPlaying());

    // Stopped and started again: the inlets and cables are those of the
    // document.
    exec.request_play_global(true);
    waitFor([] { return false; }, 300);
    REQUIRE(plugin.isPlaying());
    playsOn();
    CHECK(proc->inlets().size() == 2);
    CHECK(source->outlets()[0]->cables().size() == 2);
    exec.request_stop();
    waitFor([] { return false; }, 300);
  });
}

namespace
{
//! Pixels of two pictures of the view that are not the same.
int differingPixels(const QImage& a, const QImage& b)
{
  if(a.size() != b.size())
    return a.width() * a.height();
  int n = 0;
  for(int y = 0; y < a.height(); y++)
    for(int x = 0; x < a.width(); x++)
    {
      const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
      if(std::abs(qRed(p) - qRed(q)) > 12 || std::abs(qGreen(p) - qGreen(q)) > 12
         || std::abs(qBlue(p) - qBlue(q)) > 12)
        n++;
    }
  return n;
}

//! The picture of a view with nothing selected, once it has the size it keeps.
QImage settledPicture(QWidget& editor, QWidget& view)
{
  if(auto* tree = editor.findChild<QTreeWidget*>())
    tree->setCurrentItem(nullptr);
  waitFor([] { return false; }, 300);
  QImage settled = view.grab().toImage();
  waitFor(
      [&] {
        waitFor([] { return false; }, 150);
        QImage next = view.grab().toImage();
        const bool same = next.size() == settled.size();
        settled = std::move(next);
        return same;
      },
      5000);
  return settled;
}

//! Orbits: the middle button dragged across the view.
void orbit(QWidget& view)
{
  auto mouse = [&](QEvent::Type t, QPointF pos, Qt::MouseButton b, Qt::MouseButtons bs) {
    QMouseEvent ev{t, pos, view.mapToGlobal(pos), b, bs, Qt::NoModifier};
    QCoreApplication::sendEvent(&view, &ev);
  };
  const QPointF at = QRectF{view.rect()}.center();
  mouse(QEvent::MouseButtonPress, at, Qt::MiddleButton, Qt::MiddleButton);
  for(int i = 1; i <= 10; i++)
    mouse(QEvent::MouseMove, at + QPointF{12. * i, 0.}, Qt::NoButton, Qt::MiddleButton);
  mouse(QEvent::MouseButtonRelease, at + QPointF{120., 0.}, Qt::MiddleButton, Qt::NoButton);
}
}

TEST_CASE(
    "Scene Editor: the view follows while the score plays and its interval does not",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    enum Way
    {
      NeverStarts,
      Paused
    };
    for(Way way : {NeverStarts, Paused})
    {
      INFO("way " << int(way));
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      Process::ProcessModel* proc{};
      if(way == Paused)
      {
        proc = add_process(*doc, scene_editor_uuid, {});
      }
      else
      {
        // A box that nothing leads to.
        auto& processes = base_interval(*doc).processes;
        REQUIRE(!processes.empty());
        auto* scenario = qobject_cast<Scenario::ProcessModel*>(&*processes.begin());
        REQUIRE(scenario);
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        auto& box = m.createBox(
            *scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(60000), 0.4);
        proc = m.createProcessInNewSlot(
            box, UuidKey<Process::ProcessModel>::fromString(scene_editor_uuid), {}, {});
        m.commit();
      }
      REQUIRE(proc);
      auto* editor = openEditor(*proc, doc->context());
      REQUIRE(editor);
      editor->resize(900, 600);
      editor->show();
      auto* view = viewOf(*editor);
      REQUIRE(view);
      const QImage stopped = settledPicture(*editor, *view);
      REQUIRE(!stopped.isNull());
      if(stopped.width() < 100 || stopped.height() < 100)
        SKIP("no view to look at");
      const int few = stopped.width() * stopped.height() / 200;

      REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
      auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
      auto& plugin = doc->context().plugin<Execution::DocumentPlugin>();
      exec.request_play_global(true);
      waitFor([] { return false; }, 1500);
      REQUIRE(plugin.isPlaying());
      if(way == Paused)
      {
        exec.request_play_global(false);
        waitFor([] { return false; }, 1000);
      }
      CHECK(differingPixels(view->grab().toImage(), stopped) < few);

      // Turned: another picture, and the one there is without playing.
      orbit(*view);
      waitFor([] { return false; }, 300);
      const QImage turned = view->grab().toImage();
      CHECK(differingPixels(turned, stopped) > few);
      exec.request_stop();
      waitFor([] { return false; }, 500);
      CHECK(!plugin.isPlaying());
      CHECK(differingPixels(view->grab().toImage(), turned) < few);
      ctx.docManager.forceCloseDocument(ctx, *doc);
    }
  });
}

TEST_CASE(
    "Scene Editor: while the score plays, the view shows what the inputs receive",
    "[scene_editor][integration]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    // The source keeps its default scene: a cube on a floor.
    auto* source = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(source);
    auto* proc = add_process(*doc, scene_editor_uuid, {});
    REQUIRE(proc);
    auto* editor = openEditor(*proc, doc->context());
    REQUIRE(editor);
    editor->resize(900, 600);
    editor->show();
    auto* view = viewOf(*editor);
    REQUIRE(view);
    // What is to be seen, from the same place: the scene of the source, which
    // is still the one of this editor.
    const QImage expected = settledPicture(*editor, *view);

    // The edited scene: nothing but an Input node, which the source goes to.
    for(const char* name : {"Cube", "Floor", "Light", "Camera"})
    {
      REQUIRE(selectNode(*editor, name));
      QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      QCoreApplication::sendEvent(view, &del);
    }
    REQUIRE(addNode(*editor, "Input"));
    REQUIRE(proc->inlets().size() == 1);
    Dataflow::onCreateCable(doc->context(), *source->outlets()[0], *proc->inlets()[0]);
    // Stopped: the view has nothing to show of the input. Nothing selected:
    // no gizmo over the picture.
    const QImage stopped = settledPicture(*editor, *view);
    REQUIRE(!stopped.isNull());
    if(stopped.width() < 100 || stopped.height() < 100)
      SKIP("no view to look at");
    // It is a steady picture.
    CHECK(differingPixels(view->grab().toImage(), stopped) < 50);

    REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto& plugin = doc->context().plugin<Execution::DocumentPlugin>();
    exec.request_play_global(true);
    waitFor([] { return false; }, 300);
    REQUIRE(plugin.isPlaying());

    // Playing: the cube and the floor of the source are in the view.
    int most = 0;
    QImage playing;
    const bool shown = waitFor(
        [&] {
          playing = view->grab().toImage();
          most = std::max(most, differingPixels(playing, stopped));
          return most > stopped.width() * stopped.height() / 50;
        },
        8000);
    CAPTURE(most, stopped.width(), stopped.height());
    CHECK(shown);
    // Those, and not something else: it is far closer to their picture than
    // the empty view is.
    const int empty = differingPixels(stopped, expected);
    int least = differingPixels(playing, expected);
    CHECK(waitFor(
        [&] {
          playing = view->grab().toImage();
          least = std::min(least, differingPixels(playing, expected));
          return least < empty / 2;
        },
        3000));
    CAPTURE(least, empty);
    if(qEnvironmentVariableIsSet("SCORE_TEST_KEEP_IMAGES"))
    {
      stopped.save(qEnvironmentVariable("SCORE_TEST_KEEP_IMAGES") + "/live-stopped.png");
      playing.save(qEnvironmentVariable("SCORE_TEST_KEEP_IMAGES") + "/live-playing.png");
    }

    // The Input node moved while it plays: what it holds moves in the view.
    REQUIRE(selectNode(*editor, "Input"));
    const auto position = numberBoxes(*editor, "Position");
    REQUIRE(position.size() == 3);
    position[0]->setValue(3.);
    QMetaObject::invokeMethod(position[0], "editingFinished");
    if(auto* tree = editor->findChild<QTreeWidget*>())
      tree->setCurrentItem(nullptr);
    int movedMost = 0;
    QImage moved;
    const bool didMove = waitFor(
        [&] {
          moved = view->grab().toImage();
          movedMost = std::max(movedMost, differingPixels(moved, playing));
          return movedMost > stopped.width() * stopped.height() / 100;
        },
        8000);
    CAPTURE(movedMost);
    CHECK(didMove);
    if(qEnvironmentVariableIsSet("SCORE_TEST_KEEP_IMAGES"))
      moved.save(qEnvironmentVariable("SCORE_TEST_KEEP_IMAGES") + "/live-moved.png");

    // A part of what comes in, lifted while it plays: the cube of the source
    // leaves its floor.
    REQUIRE(selectNode(*editor, "Input"));
    REQUIRE(addNode(*editor, "Part of an input"));
    REQUIRE(!nodeNamed(*doc, "Part").isEmpty());
    CHECK(nodeNamed(*doc, "Part")["Parent"].toInt() == nodeNamed(*doc, "Input")["Id"].toInt());
    // A part is not an input: no inlet of its own.
    CHECK(proc->inlets().size() == 1);
    REQUIRE(selectNode(*editor, "Part"));
    auto* nodes = field<QLineEdit>(*editor, "Nodes");
    REQUIRE(nodes);
    nodes->setText("Cube");
    QMetaObject::invokeMethod(nodes, "editingFinished");
    CHECK(nodeNamed(*doc, "Part")["Part"].toString() == "Cube");
    const auto partPosition = numberBoxes(*editor, "Position");
    REQUIRE(partPosition.size() == 3);
    partPosition[1]->setValue(2.);
    QMetaObject::invokeMethod(partPosition[1], "editingFinished");
    if(auto* tree = editor->findChild<QTreeWidget*>())
      tree->setCurrentItem(nullptr);
    int liftedMost = 0;
    QImage lifted;
    const bool didLift = waitFor(
        [&] {
          lifted = view->grab().toImage();
          liftedMost = std::max(liftedMost, differingPixels(lifted, moved));
          return liftedMost > 300;
        },
        8000);
    CAPTURE(liftedMost);
    CHECK(didLift);
    if(qEnvironmentVariableIsSet("SCORE_TEST_KEEP_IMAGES"))
      lifted.save(qEnvironmentVariable("SCORE_TEST_KEEP_IMAGES") + "/live-part.png");
    // Saved with the scene, in both formats.
    for(const bool json : {true, false})
    {
      INFO((json ? "json" : "binary"));
      auto* again = json ? reload_via_json(ctx, *doc) : reload_via_bytes(ctx, *doc);
      REQUIRE(again);
      CHECK(nodeNamed(*again, "Part")["Part"].toString() == "Cube");
      CHECK(nodeNamed(*again, "Part")["Position"].toArray()[1].toDouble() == 2.);
      REQUIRE(sceneEditors(*again).size() == 2);
      CHECK(sceneEditors(*again)[1]->inlets().size() == 1);
      ctx.docManager.forceCloseDocument(ctx, *again);
    }
    {
      // Out of the way for what follows.
      REQUIRE(selectNode(*editor, "Part"));
      QKeyEvent del{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      QCoreApplication::sendEvent(view, &del);
      REQUIRE(nodeNamed(*doc, "Part").isEmpty());
    }

    // Stopped again: the view draws the document's scene on its own again.
    exec.request_stop();
    waitFor([] { return false; }, 500);
    CHECK(!plugin.isPlaying());
    position[0]->setValue(0.);
    QMetaObject::invokeMethod(position[0], "editingFinished");
    if(auto* tree = editor->findChild<QTreeWidget*>())
      tree->setCurrentItem(nullptr);
    waitFor([] { return false; }, 300);
    CHECK(differingPixels(view->grab().toImage(), stopped) < stopped.width() * stopped.height() / 200);
  });
}
