// A Javascript process with texture ports runs its Script on the render
// thread, or on the GUI thread when the graphics are not threaded. Either way
// it gets the same Score namespaces as a CPU script, and the restricted
// Editor of execution scripts: it queues document edits for the GUI thread, or
// refuses them in strict mode, and still resolves file paths.

#include <score_test/AppProcess.hpp>

#include <QDir>

#include <catch2/catch_test_macros.hpp>

namespace app = score::test::app;

TEST_CASE("A GPU script has the scriptable namespaces and the execution Editor",
          "[integration][js][gfx]")
{
  if(!app::binary_available())
    SKIP("the score application binary was not built");
  if(!app::has_display())
    SKIP("needs a display");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());

  const auto qml = app::write_file(dir, "gpu.qml", R"QML(import Score
import QtQuick
Script {
  FloatSlider { objectName: "amt"; min: 0; max: 1; init: 0.25 }
  TextureOutlet {
    objectName: "out"
    item: Rectangle { width: 32; height: 32; color: "red" }
  }
  property int count: 0
  tick: function() {
    count++;
    if(count !== 3)
      return;
    let guard = "none";
    Editor.strict = true;
try { Editor.createBox(null, 0, 1, 0); } catch(e) { guard = e.message; }
Editor.strict = false;
    let self = "none";
    try { self = "children " + Self.children.length; } catch(e) { self = e.message; }
    console.log("[T] self=" + self);
    const names = Score.Controls.names();
    console.log("[T] gpu guard=" + (guard.indexOf("GUI thread") >= 0)
                + " located=" + (Editor.locateFilePath("x.png").length > 0)
                + " dir=" + scriptDirectory
                + " amt=" + (names.length ? Score.Controls[names[0]].amt : "none"));
  }
}
)QML");

  const auto script = app::write_file(
      dir, "run.js",
      ("var QML = " + app::js_string(qml) + ";\n" + R"JS(
Score.createDevice("Window", "5a181207-7d40-4ad8-814e-879fcdf8cc31",
  {"Mode": 1, "Outputs": [], "InputWidth": 32, "InputHeight": 32});
var s = Score.find("Scenario.1"); if (s) Score.remove(s);
var proc = Score.createProcess(Score.rootInterval(), "Javascript", QML);
Score.setScriptable(Score.port(proc, "amt"), true);
Score.setAddress(Score.outlet(proc, 0), "Window:/");
var dev = Score.device("Window");
Score.play();
dev.setStepRate(60);
// The GPU node is registered from the event loop: render once it has run.
var steps = 0;
var timer = Qt.createQmlObject("import QtQuick; Timer { interval: 200; repeat: true }", Score);
timer.triggered.connect(() => {
  dev.renderFrames(10);
  if(++steps < 5)
    return;
  timer.stop();
  Score.stop();
  console.log("RENDERED");
  Qt.exit(0);
});
timer.start();
)JS")
          .toUtf8());

  app::options opts;
  opts.offscreen_windows = QStringLiteral("Window");
  const auto r = app::run_script(script, opts);
  INFO(r.output.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.output.contains("RENDERED"));
  const bool reported
      = r.output.contains("[T] gpu guard=true located=true dir=" + dir.path() + " amt=0.25")
        || r.output.contains(
            "[T] gpu guard=true located=true dir=" + QDir{dir.path()}.canonicalPath()
            + " amt=0.25");
  CHECK(reported);
  // The document's tree belongs to the execution thread: a script that renders
  // is told so.
  CHECK(r.output.contains("[T] self=Self is not available in scripts with texture ports"));
}

// Each output that shows a script runs its own copy of it, for one process: an
// edit it asks for is made once. Both copies follow the published names while
// these change.
TEST_CASE("A GPU script shown by two outputs edits the document once",
          "[integration][js][gfx]")
{
  if(!app::binary_available())
    SKIP("the score application binary was not built");
  if(!app::has_display())
    SKIP("needs a display");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());

  const auto qml = app::write_file(dir, "edits.qml", R"QML(import Score
import QtQuick
Script {
  TextureOutlet {
    objectName: "out"
    item: Rectangle { width: 32; height: 32; color: "red" }
  }
  property int count: 0
  property string last
  loadState: function(state) { console.log("[T] load"); Editor.undo(); }
  tick: function() {
    if(++count === 3) {
      console.log("[T] tick");
      Editor.undo();
    }
    const names = Score.Controls.names().join();
    if(names !== last) {
      last = names;
      console.log("[T] names " + names + ";");
    }
  }
}
)QML");
  const auto pass = app::write_file(
      dir, "pass.fs",
      R"ISF(/*{ "ISFVSN": "2", "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ] }*/
void main() { gl_FragColor = IMG_THIS_PIXEL(inputImage); }
)ISF");

  const auto script = app::write_file(
      dir, "run.js",
      ("var QML = " + app::js_string(qml) + ";\nvar PASS = " + app::js_string(pass) + ";\n"
       + R"JS(
var s = Score.find("Scenario.1"); if (s) Score.remove(s);
var root = Score.rootInterval();
var proc = Score.createProcess(root, "Javascript", QML);
var devices = ["WindowA", "WindowB"].map(name => {
  Score.createDevice(name, "5a181207-7d40-4ad8-814e-879fcdf8cc31",
    {"Mode": 1, "Outputs": [], "InputWidth": 32, "InputHeight": 32});
  var isf = Score.createProcess(root, "74ca45ff-92c9-44a0-8f1a-754dea05ee1b", PASS);
  Score.createCable(Score.outlet(proc, 0), Score.inlet(isf, 0));
  Score.setAddress(Score.outlet(isf, 0), name + ":/");
  return Score.device(name);
});
var knob = Score.createProcess(root, "Javascript",
  "import Score\nScript { FloatSlider { objectName: \"amt\" } }");
Score.setScriptable(Score.port(knob, "amt"), true);
for(var i = 0; i < 8; i++) Score.setComment(knob, "c" + i);
var before = Score.undoIndex();
Score.play();
devices.forEach(d => d.setStepRate(60));
var steps = 0;
var timer = Qt.createQmlObject("import QtQuick; Timer { interval: 200; repeat: true }", Score);
timer.triggered.connect(() => {
  devices.forEach(d => d.renderFrames(10));
  if(++steps < 5)
    return;
  if(steps === 5)
    console.log("UNDONE " + (before - Score.undoIndex()) + ";");
  if(steps < 15) {
    Score.setName(knob, "knob" + steps);
    return;
  }
  timer.stop();
  Score.stop();
  console.log("RENDERED");
  Qt.exit(0);
});
timer.start();
)JS")
          .toUtf8());

  app::options opts;
  opts.offscreen_windows = QStringLiteral("WindowA,WindowB");
  const auto r = app::run_script(script, opts);
  INFO(r.output.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.output.contains("RENDERED"));
  REQUIRE(r.output.count("[T] load") == 2);
  REQUIRE(r.output.count("[T] tick") == 2);
  CHECK(r.output.contains("UNDONE 2;"));
  CHECK(r.output.count("[T] names knob14;") == 2);
}
