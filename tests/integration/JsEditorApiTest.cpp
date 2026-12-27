// The foundations of the script API, driven the way scripts use them: handles
// that survive undo and redo, ports addressed by name across a port rebuild,
// observation, tags, errors that throw, the thread guard of Editor, the
// origin of state updates and the stop promise.
//
// Subprocess tests: the behaviour lives in a real ossia-score with its
// console engine, the engine of process UIs and the execution thread.
//
// The first case is the console (--script --no-gui). The second is a ScriptUI: the
// --script only creates a Javascript process from a .qml with a .ui.qml
// sibling and opens its UI; the UI then drives the whole flow step by step
// from a Timer, so that observers get their event-loop turns, and logs what it
// sees. Nothing in it ever calls Qt.exit: the harness stops the process once
// the UI has printed its last line.

#include <ossia/detail/algorithms.hpp>

#include <ctre.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#include <cmath>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
QString appBinary()
{
#if defined(SCORE_APP_BINARY)
  return QStringLiteral(SCORE_APP_BINARY);
#else
  return {};
#endif
}

QProcessEnvironment testEnvironment(const QTemporaryDir& dir)
{
  auto env = QProcessEnvironment::systemEnvironment();
  env.remove("DISPLAY");
  env.remove("WAYLAND_DISPLAY");
  env.insert("QT_QPA_PLATFORM", "offscreen");
  env.insert("QT_QUICK_BACKEND", "software");
  env.insert("SCORE_AUDIO_BACKEND", "dummy");
  env.insert("SCORE_DISABLE_AUDIOPLUGINS", "1");
  env.insert("QT_ASSUME_STDERR_HAS_CONSOLE", "1");
  env.insert("QT_FORCE_STDERR_LOGGING", "1");
  env.insert("XDG_CONFIG_HOME", dir.filePath("config"));
  return env;
}

void writeFile(const QString& path, const QByteArray& content)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(content);
}

struct Run
{
  QString log;
  bool crashed{true};
  bool finished{};
};

//! Runs until `marker` is printed (then stops the process) or the process
//! exits by itself.
//! A process UI needs the GUI: the layers, and with them the external UIs, are
//! only there with it. The offscreen platform stands in for a display.
Run run(
    const QTemporaryDir& dir, const QString& script, const QString& marker, bool gui)
{
  QProcess p;
  p.setProcessEnvironment(testEnvironment(dir));
  p.setProcessChannelMode(QProcess::MergedChannels);
  QStringList args{"--no-restore", "--wait", "0", "--script", script};
  if(!gui)
    args.prepend("--no-gui");
  p.start(appBinary(), args);

  Run r;
  if(!p.waitForStarted(30000))
    return r;

  QElapsedTimer t;
  t.start();
  while(t.elapsed() < 180000)
  {
    if(p.waitForReadyRead(200))
      r.log += QString::fromUtf8(p.readAll());
    if(!marker.isEmpty() && r.log.contains(marker))
    {
      r.finished = true;
      r.crashed = false;
      p.kill();
      p.waitForFinished(5000);
      r.log += QString::fromUtf8(p.readAll());
      return r;
    }
    if(p.state() == QProcess::NotRunning)
      break;
  }
  if(p.state() != QProcess::NotRunning)
  {
    p.kill();
    p.waitForFinished(5000);
    r.log += QString::fromUtf8(p.readAll());
    return r;
  }
  r.log += QString::fromUtf8(p.readAll());
  r.crashed = p.exitStatus() != QProcess::NormalExit;
  r.finished = marker.isEmpty() ? p.exitCode() == 0 : r.log.contains(marker);
  return r;
}

//! The lines of the log carrying `prefix`, without it, nor the "(file:line)"
//! the GUI's message pattern appends.
QStringList lines(const QString& log, const QString& prefix)
{
  QStringList res;
  for(const auto& line : log.split('\n'))
    if(auto i = line.indexOf(prefix); i >= 0)
    {
      auto text = line.mid(i + prefix.size());
      const std::u16string_view view{
          reinterpret_cast<const char16_t*>(text.utf16()), std::size_t(text.size())};
      if(const auto location = ctre::search<u"\\s*\\([^()]*:[0-9]+\\)$">(view))
        text.truncate(location.begin() - view.begin());
      res.push_back(text.trimmed());
    }
  return res;
}

const char* console_script = R"JS(
function out(s) { console.log("API " + s); }
function attempt(name, f) {
  try { f(); out(name + " ok"); } catch(e) { out(name + " threw: " + e.message); }
}

const root = Score.handle(Score.rootInterval());
const scen = root.processes.find(p => p.type === "Scenario");
out("scenario " + (scen !== undefined) + " " + scen.processType);

// A handle survives the undo and redo of what it refers to
const box = Score.handle(Score.createBox(scen, "0s", "2s", 0.3));
Score.setName(box, "clip");
out("box " + box.alive + " " + box.type + " " + box.name);
Score.undo();
Score.undo();
out("undone " + box.alive);
Score.redo();
Score.redo();
out("redone " + box.alive + " " + box.name + " " + box.equals(Score.handle(box.path)));

// Ports by name follow a rebuild of the ports
const js = Score.handle(Score.createProcess(box,
  "Javascript", "import Score\nScript {\n ValueInlet { objectName: \"Gain\" }\n}\n"));
const gain = js.inlet("Gain");
out("gain " + gain.alive + " " + gain.type + " " + gain.name + " " + js.inlets.length);
const preset = JSON.parse(Score.savePreset(js));
preset.Preset.Script = "import Score\nScript {\n ValueInlet { objectName: \"Pan\" }\n"
  + " FloatSlider { objectName: \"Gain\"; min: 0; max: 2; init: 1 }\n}\n";
Score.loadPreset(js, JSON.stringify(preset));
out("rebuilt " + js.inlets.map(p => p.name).join(",") + " " + gain.alive + " "
  + gain.type + " " + gain.value);
Score.setValue(gain, 1.5);
out("set " + gain.value);
Score.undo();
Score.undo();
out("before rebuild " + js.inlets.map(p => p.name).join(",") + " " + gain.alive);

// Tags: undoable, found, saved
Score.setTag(box, "track", 2);
Score.setTags(js, {scene: "B", follow: ["next", 1]});
out("tags " + JSON.stringify(box.tags) + " " + JSON.stringify(Score.tags(js)));
out("found " + Score.findByTag("track", 2).length + " " + Score.findByTag("scene").length
  + " " + Score.findByTag("track", 3).length);
Score.undo();
out("tag undone " + JSON.stringify(Score.tags(js)) + " " + JSON.stringify(box.tags));
Score.redo();
Score.removeTag(box, "track");
out("tag removed " + JSON.stringify(box.tags));
Score.undo();
const saved = Score.serializeAsJson();
// A QByteArray arrives as an ArrayBuffer, whose toString() is its text
out("saved " + (String(saved).indexOf("\"Tags\":{\"track\":2}") >= 0));

// Removing the box and undoing it restores its tags and those of its process
Score.remove(box);
out("removed " + box.alive + " " + js.alive);
Score.undo();
out("restored " + box.alive + " " + JSON.stringify(box.tags) + " " + JSON.stringify(js.tags));

// Without strict mode the functions that predate it warn and give back null;
// withMacro rolls back and throws again all the same
out("lenient " + (Score.createProcess(box, "No such process", "") === null));
attempt("lenient macro", () => Score.withMacro(() => {
  Score.createProcess(box, "Automation (float)", "");
  throw new Error("boom");
}));
out("lenient kept " + box.processes.length);
Score.strict = true;

// withMacro rolls back what a throwing function applied
const before = Score.undoCount();
attempt("macro", () => Score.withMacro(() => {
  Score.createProcess(box, "Automation (float)", "");
  throw new Error("boom");
}));
out("rolled back " + (Score.undoCount() === before) + " " + box.processes.length);

// Failures throw
attempt("unknown process", () => Score.createProcess(box, "No such process", ""));
attempt("wrong target", () => Score.createBox(box, "0s", "1s", 0));
attempt("bad duration", () => Score.createBox(scen, "soon", "1s", 0));
attempt("bad expression", () => Score.setExpression(box, "{ ((( }"));
attempt("missing device", () => Score.removeDevice("NoSuchDevice"));
attempt("bad tags", () => Score.setTags(box, 3));
attempt("observe", () => Score.observe(box, "nonsense", () => {}));

// A handle that no longer resolves says so
const gone = Score.handle(Score.createBox(scen, "3s", "1s", 0.6));
Score.undo();
attempt("dead handle", () => Score.setName(gone, "x"));

// Tags are saved with the document and loaded back
Score.saveAs("%SAVEPATH%");
Score.load("%SAVEPATH%");
out("reloaded " + Score.findByTag("track", 2).length + " " + Score.findByTag("scene", "B").length);
// What a script edits is the document it works on
attempt("edit elsewhere", () => Score.setName(box, "renamed"));
out("elsewhere " + box.name + " " + Score.undoIndex());

// The stop promise resolves right away when nothing plays
Score.stop().then(() => { out("stopped " + Score.isPlaying()); out("END"); });
)JS";

const char* flow_exec = R"QML(import Score
import QtQuick
Script {
  ValueInlet { id: gain; objectName: "Gain" }
  ValueOutlet { id: out; objectName: "Out" }
  property bool reported: false
  stateUpdated: function(k, v, origin) {
    uiSend({kind: "execState", key: k, origin: origin});
  }
  tick: function(token, state) {
    if(reported)
      return;
    reported = true;
    const forwarded = Editor.setDocumentName("renamed by exec") === undefined;
    Editor.strict = true;
    let guard = "none";
    try { Editor.createBox(null, 0, 1, 0); } catch(e) { guard = e.message; }
    Editor.strict = false;
    let located = "";
    try { located = Editor.locateFilePath("relative.txt"); } catch(e) { located = "threw"; }
    uiSend({kind: "exec", guard: guard, located: located, forwarded: forwarded,
            controls: typeof Score.Controls, dir: scriptDirectory});
    commitState("fromExec", 42);
  }
}
)QML";

const char* flow_ui = R"QML(import Score
import QtQuick
ScriptUI {
  id: root
  function out(s) { console.log("FLOW " + s); }

  property var itv: null
  property var js2: null
  property var gain2: null
  property var stopObserving: null
  property int step: 0
  property int positions: 0

  stateUpdated: function(k, v, origin) {
    out("uiState " + k + "=" + JSON.stringify(v) + " " + origin);
  }
  executionEvent: function(m) {
    if(m.kind === "exec")
      out("exec forwarded=" + m.forwarded + " guard=" + (m.guard.indexOf("GUI thread") >= 0) + " located="
          + (m.located.length > 0) + " controls=" + m.controls
          + " dir=" + (m.dir === root.scriptDirectory));
    else
      out("execState " + m.key + " " + m.origin);
  }

  property var steps: [
    function() {
      out("process " + root.process.alive + " " + root.process.processType
          + " " + root.process.inlet("Gain").name);
      out("dir " + root.scriptDirectory);
      out("namespaces " + (typeof Editor.Triggers.names) + " " + (typeof Triggers.names));
      const top = Editor.handle(Editor.rootInterval());
      const scen = top.processes.find(p => p.type === "Scenario");
      itv = Editor.handle(Editor.createBox(scen, "0s", "2s", 0.5));
      Editor.observe(itv, "processes", ps => out("processes " + ps.length));
      Editor.observe(itv, "alive", a => out("alive " + a));
      Editor.observe(itv, "tags", t => out("tags " + JSON.stringify(t)));
      stopObserving = Editor.observe(itv, "name", n => out("name " + n));
    },
    function() { Editor.createProcess(itv, "Automation (float)", ""); },
    function() { Editor.undo(); },
    function() { Editor.redo(); },
    function() { Editor.setName(itv, "first"); },
    function() { stopObserving(); Editor.setName(itv, "second"); },
    function() { Editor.undo(); Editor.undo(); Editor.undo(); Editor.undo(); },
    function() { Editor.redo(); Editor.redo(); Editor.redo(); Editor.redo(); },
    function() {
      out("after redo " + itv.processes.length + " " + itv.name);
      Editor.setTag(itv, "track", 2);
    },
    function() { Editor.undo(); },
    function() { Editor.redo(); },
    function() {
      js2 = Editor.handle(Editor.createProcess(itv, "Javascript",
        "import Score\nScript {\n ValueInlet { objectName: \"Gain\" }\n}\n"));
      gain2 = js2.inlet("Gain");
      Editor.observe(js2, "ports", p => out("ports " + p.inlets.map(i => i.name).join(",")));
    },
    function() {
      const preset = JSON.parse(Editor.savePreset(js2));
      preset.Preset.Script = "import Score\nScript {\n ValueInlet { objectName: \"Pan\" }\n"
        + " ValueInlet { objectName: \"Gain\" }\n}\n";
      Editor.loadPreset(js2, JSON.stringify(preset));
    },
    function() {
      out("gain2 " + gain2.alive + " " + gain2.name + " " + js2.inlets.length);
      root.updateState("k", 1);
    },
    function() { Editor.undo(); },
    function() {
      Editor.observe(Editor.rootInterval(), "position", p => { root.positions++; });
      Editor.play();
    },
    function() { }, function() { }, function() { }, function() { }, function() { },
    function() { }, function() { }, function() { }, function() { }, function() { },
    function() {
      out("docname " + Editor.documentName());
      out("positions " + (root.positions >= 3));
      out("playing " + Editor.isPlaying());
      try { Editor.removeDevice("NoSuchDevice"); out("removeDevice ok"); }
      catch(e) { out("removeDevice threw"); }
      Editor.strict = true;
      try { Editor.removeDevice("NoSuchDevice"); out("strict removeDevice ok"); }
      catch(e) { out("strict removeDevice threw " + (e.message.indexOf("executing") >= 0)); }
      Editor.strict = false;
      Editor.stop().then(() => out("stopped " + Editor.isPlaying()));
    },
    function() { }, function() { }, function() { }, function() { }, function() { },
    function() { }, function() { }, function() { }, function() { }, function() { }
  ]

  Timer {
    interval: 100
    repeat: true
    running: true
    onTriggered: {
      if(root.step < root.steps.length) {
        const f = root.steps[root.step];
        root.step++;
        try { f(); } catch(e) { root.out("step " + (root.step - 1) + " threw " + e.message); }
      } else {
        running = false;
        root.out("DONE");
      }
    }
  }
}
)QML";
}

TEST_CASE("Script API foundations from the console", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("api.js");
  writeFile(
      script, QString::fromUtf8(console_script)
                  .replace("%SAVEPATH%", dir.filePath("tagged.score"))
                  .toUtf8());

  const auto r = run(dir, script, "API END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "API ");
  auto has = [&](const QString& s) { return l.contains(s); };
  auto starts = [&](const QString& s) {
    return std::any_of(l.begin(), l.end(), [&](const QString& x) { return x.startsWith(s); });
  };

  CHECK(has("scenario true Scenario"));
  CHECK(has("box true Interval clip"));
  CHECK(has("undone false"));
  CHECK(has("redone true clip true"));

  CHECK(has("gain true Inlet Gain 1"));
  CHECK(has("rebuilt Pan,Gain true Inlet 1"));
  CHECK(has("set 1.5"));
  CHECK(has("before rebuild Gain true"));

  CHECK(has(R"(tags {"track":2} {"follow":["next",1],"scene":"B"})"));
  CHECK(has("found 1 1 0"));
  CHECK(has(R"(tag undone {} {"track":2})"));
  CHECK(has("tag removed {}"));
  CHECK(has("saved true"));
  CHECK(has("removed false false"));
  CHECK(has(R"(restored true {"track":2} {"follow":["next",1],"scene":"B"})"));
  CHECK(has("reloaded 1 1"));

  CHECK(has("lenient true"));
  CHECK(has("lenient macro threw: boom"));
  CHECK(has("lenient kept 1"));
  CHECK(has("macro threw: boom"));
  CHECK(has("rolled back true 1"));

  CHECK(starts("unknown process threw: Editor.createProcess: there is no process named"));
  CHECK(has("wrong target threw: Editor.createBox: interval \"clip\" holds no scenario"));
  CHECK(starts("bad duration threw: Editor.createBox: cannot read the duration"));
  CHECK(starts("bad expression threw: Editor.setExpression: cannot parse"));
  CHECK(starts("missing device threw: Editor.removeDevice: there is no device"));
  CHECK(starts("bad tags threw: Editor.setTags"));
  CHECK(starts("observe threw: Editor.observe: unknown"));
  CHECK(starts("dead handle threw: Editor: the handle"));
  CHECK(starts("edit elsewhere threw: Editor: interval \"clip\" belongs to another document"));
  CHECK(has("elsewhere clip 0"));
  CHECK(has("stopped false"));
}

TEST_CASE("A ScriptUI edits, undoes and observes through handles", "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto exec = dir.filePath("flow.qml");
  writeFile(exec, flow_exec);
  writeFile(dir.filePath("flow.ui.qml"), flow_ui);
  const auto script = dir.filePath("open.js");
  writeFile(
      script, QStringLiteral(R"JS(
const proc = Score.createProcess(Score.rootInterval(), "Javascript", "%1");
console.log("FLOW opened " + (proc !== null) + " " + Score.hasProcessUI(proc));
Score.showProcessUI(proc, true);
)JS")
                  .arg(exec)
                  .toUtf8());

  const auto r = run(dir, script, "FLOW DONE", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "FLOW ");
  auto has = [&](const QString& s) { return l.contains(s); };
  auto index = [&](const QString& s) { return l.indexOf(s); };

  CHECK(has("opened true true"));
  CHECK(has("process true Javascript Gain"));
  CHECK(has("namespaces function function"));
  CHECK((has("dir " + QDir{dir.path()}.canonicalPath()) || has("dir " + dir.path())));

  // processes observed through create, undo, redo
  const auto p1 = index("processes 1");
  const auto p0 = index("processes 0");
  REQUIRE(p1 >= 0);
  REQUIRE(p0 > p1);
  CHECK(l.indexOf("processes 1", p0) > p0);

  // names: observed until the disposer is called
  CHECK(has("name first"));
  CHECK_FALSE(has("name second"));

  // the box goes away and comes back: the same handle follows it
  const auto dead = index("alive false");
  REQUIRE(dead >= 0);
  CHECK(l.indexOf("alive true", dead) > dead);
  CHECK(has("after redo 1 second"));

  // tags, undone and redone
  const auto t2 = index(R"(tags {"track":2})");
  REQUIRE(t2 >= 0);
  const auto t0 = l.indexOf("tags {}", t2);
  CHECK(t0 > t2);
  CHECK(l.indexOf(R"(tags {"track":2})", t0) > t0);

  // ports rebuilt by a preset: the handle follows the name
  CHECK(has("ports Pan,Gain"));
  CHECK(has("gain2 true Gain 2"));

  // the UI hears its own change as "self", the undo as "undo"
  CHECK(has("uiState k=1 self"));
  CHECK(has("uiState k=undefined undo"));

  // the execution script: Editor queues edits for the GUI thread, or refuses
  // them in strict mode, still resolves paths, has the scriptable namespaces;
  // its committed state is "self" for it and "other" for the UI
  CHECK(has("exec forwarded=true guard=true located=true controls=object dir=true"));
  CHECK(has("docname renamed by exec"));
  // the root interval reports its progress while playing
  CHECK(has("positions true"));
  CHECK(has("execState fromExec self"));
  CHECK(has("uiState fromExec=42 other"));

  CHECK(has("playing true"));
  CHECK(has("removeDevice ok"));
  CHECK(has("strict removeDevice threw true"));
  CHECK(has("stopped false"));

  for(const auto& line : l)
    CHECK_FALSE((line.startsWith("step ") && line.contains(" threw ")));
}

namespace
{
const char* bang_exec = R"QML(import Score
Script {
  Impulse { objectName: "Bang"; onImpulse: console.log("API bang") }
}
)QML";

const char* bang_script = R"JS(
function out(s) { console.log("API " + s); }
function after(ms, f) {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
}

const p = Score.createProcess(Score.rootInterval(), "Javascript", "%EXEC%");
out("name " + Score.metadata(p).name);
const bang = Score.inlet(p, "Bang");
Score.setScriptable(bang, true);

// A link drawn backwards in time is a jump
const scen = Score.handle(Score.rootInterval()).processes.find(x => x.type === "Scenario");
const a = Score.createBox(scen, "2s", "1s", 0.2);
const b = Score.createBox(scen, "0s", "1s", 0.6);
const jump = Score.createIntervalBetween(Score.endState(a), Score.startState(b));
out("jump " + (jump !== null) + " " + (jump !== null && jump.graphal));

Score.play();
after(800, () => {
  out("MARK idle");
  out("pushed " + Score.pushExecutionValue(bang));
  after(500, () => {
    out("MARK one");
    out("pushed " + Score.pushExecutionValue(bang, null));
    after(500, () => { out("MARK two"); out("END"); });
  });
});
)JS";

const char* once_exec = R"QML(import Score
Script { }
)QML";

const char* once_ui = R"QML(import Score
import Score.UI as UI
import QtQuick
ScriptUI {
  id: root
  function out(s) { console.log("ONCE " + s); }
  Component.onCompleted: out("completed")

  property var box: null
  // A binding on a handle property: notified after edits, undo and redo.
  Text {
    text: root.box ? root.box.name : ""
    onTextChanged: if(text.length) root.out("bound " + text)
  }
  UI.Observer {
    target: root.box
    what: "name"
    onValueChanged: root.out("observed " + value)
  }

  property int step: 0
  Timer {
    interval: 150
    repeat: true
    running: true
    onTriggered: {
      root.step++;
      if(root.step === 1) {
        const scen = Editor.handle(Editor.rootInterval()).processes
                       .find(p => p.type === "Scenario");
        root.box = Editor.handle(Editor.createBox(scen, "0s", "1s", 0.5));
      } else if(root.step === 2) {
        Editor.setName(root.box, "renamed");
      } else if(root.step === 3) {
        Editor.undo();
      } else if(root.step === 5) {
        running = false;
        root.out("DONE");
      }
    }
  }
}
)QML";
}

TEST_CASE("Script processes: impulses, names and jumps", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto exec = dir.filePath("bang.qml");
  writeFile(exec, bang_exec);
  const auto script = dir.filePath("bang.js");
  writeFile(script, QString::fromUtf8(bang_script).replace("%EXEC%", exec).toUtf8());

  const auto r = run(dir, script, "API END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "API ");
  CHECK(l.contains("name bang"));
  CHECK_FALSE(r.log.contains("Unknown typeid"));
  CHECK(l.contains("jump true true"));
  CHECK(l.count("pushed true") == 2);

  // An idle published impulse does not fire; each push fires it once
  const auto idle = l.indexOf("MARK idle");
  const auto one = l.indexOf("MARK one");
  const auto two = l.indexOf("MARK two");
  REQUIRE(idle >= 0);
  REQUIRE(one > idle);
  REQUIRE(two > one);
  auto bangs = [&](int from, int to) {
    int n = 0;
    for(int i = from; i < to; i++)
      n += l[i] == "bang";
    return n;
  };
  CHECK(bangs(0, idle) == 0);
  CHECK(bangs(idle, one) == 1);
  CHECK(bangs(one, two) == 1);
}

TEST_CASE(
    "A ScriptUI is created once it is shown, and Score.UI.Observer follows a name",
    "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto exec = dir.filePath("once.qml");
  writeFile(exec, once_exec);
  writeFile(dir.filePath("once.ui.qml"), once_ui);
  const auto script = dir.filePath("open.js");
  writeFile(
      script, QStringLiteral(R"JS(
const proc = Score.createProcess(Score.rootInterval(), "Javascript", "%1");
console.log("ONCE created " + Score.hasProcessUI(proc));
Score.showProcessUI(proc, true);
)JS")
                  .arg(exec)
                  .toUtf8());

  const auto r = run(dir, script, "ONCE DONE", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "ONCE ");
  CHECK(l.contains("created true"));
  CHECK(l.count("completed") == 1);
  CHECK(l.indexOf("completed") > l.indexOf("created true"));

  CHECK(l.contains("bound renamed"));
  CHECK_FALSE(r.log.contains("non-bindable"));
  const auto renamed = l.indexOf("observed renamed");
  REQUIRE(renamed >= 0);
  CHECK(ossia::any_of(l.sliced(renamed + 1), [](const QString& line) {
    return line.startsWith("observed ") && !line.startsWith("observed renamed");
  }));
}

namespace
{
const char* graph_script = R"JS(
function out(s) { console.log("B1 " + s); }
Score.handles = true;

const root = Score.rootInterval();
out("handles " + (String(root).indexOf("Handle(") === 0));
const scen = root.processes.find(p => p.type === "Scenario");

// Navigation and times, in milliseconds
const a = Score.createBox(scen, "1s", "1s", 0.2);
const b = Score.createIntervalAfter(a.endState, "2s", 0.2);
out("a " + a.date + " " + a.duration + " " + a.graphal);
out("b " + b.date + " " + b.duration + " " + b.startSync.equals(a.endSync));
out("next " + a.endState.nextInterval.equals(b) + " " + a.endSync.nextIntervals.length
    + " " + b.endSync.previousIntervals.length + " " + b.startState.previousInterval.equals(a));
out("parts " + a.endState.event.equals(a.endEvent) + " " + a.endEvent.sync.equals(a.endSync)
    + " " + a.endSync.events.length + " " + a.endEvent.states.length);
out("scenario " + scen.intervals.length + " " + scen.syncs.length);

// Rewiring
Score.setDuration(a, 1500);
out("duration " + a.duration + " " + b.date);
Score.moveSync(b.endSync, 6000);
out("moved " + b.endSync.date + " " + b.duration);
const link = Score.createIntervalAfter(b.endState, "1s", 0.4);
const jump = Score.relink(link, b.endState, a.startState);
out("jump " + jump.graphal + " " + jump.endState.equals(a.startState));
try { Score.relink(a, a.startState, b.endState); }
catch(e) { out("relink busy " + e.message.startsWith("Editor.relink: ")); }
const c = Score.createBox(scen, "9s", "1s", 0.7);
const merged = Score.mergeSyncs(c.startSync, b.endSync);
out("merged " + merged.equals(b.endSync) + " " + c.date);
Score.undo();
out("unmerged " + c.date);

// Undo steps named by the script
Score.withMacro("Add two boxes", () => {
  Score.createBox(scen, "20s", "1s", 0.1);
  Score.createBox(scen, "22s", "1s", 0.1);
});
out("undo text " + Score.undoText());

// Trigger latch and box options
Score.setTriggerLatch(c.startSync, true);
out("latched " + c.startSync.triggerLatched);
Score.undo();
out("latch undone " + c.startSync.triggerLatched);
const d = Score.createBox(scen, "30s", "1s", 0.9, {startPoint: true, trigger: true, latch: true});
out("options " + d.startSync.startPoint + " " + d.startSync.trigger + " "
    + d.startSync.triggerLatched);

// Published names are flat: a prefix scopes the triggers of one list
Score.setName(d.startSync, "list1_cue3");
Score.setScriptable(d.startSync, true);
out("scoped " + Score.Triggers.names().filter(n => n.startsWith("list1_")).join(","));

// Files of functions
Util.writeFile("%DIR%/lib.js", "var included = 41 + 1;\nfunction twice(x) { return 2 * x; }\n");
Util.include("%DIR%/lib.js");
out("include " + included + " " + twice(3));
out("END");
)JS";

}

TEST_CASE("Scenario graph, times, rewiring and latches from the console", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("graph.js");
  writeFile(script, QString::fromUtf8(graph_script).replace("%DIR%", dir.path()).toUtf8());

  const auto r = run(dir, script, "B1 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "B1 ");
  auto has = [&](const QString& s) { return l.contains(s); };
  CHECK(has("handles true"));
  CHECK(has("a 1000 1000 false"));
  CHECK(has("b 2000 2000 true"));
  CHECK(has("next true 1 1 true"));
  CHECK(has("parts true true 1 1"));
  CHECK(has("duration 1500 2500"));
  CHECK(has("moved 6000 3500"));
  CHECK(has("jump true true"));
  CHECK(has("relink busy true"));
  CHECK(has("merged true 6000"));
  CHECK(has("unmerged 9000"));
  CHECK(has("undo text Add two boxes"));
  CHECK(has("latched true"));
  CHECK(has("latch undone false"));
  CHECK(has("options true true true"));
  CHECK(has("include 42 6"));
  CHECK(has("scoped list1_cue3"));
}

namespace
{
const char* latch_script = R"JS(
function out(s) { console.log("B2 " + s); }
function after(ms, f) {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
}
Score.handles = true;
const scen = Score.rootInterval().processes.find(p => p.type === "Scenario");

// Two branches from the start, each waiting on a trigger at 3 s at the earliest
function branch(state, name, latch) {
  const first = Score.createIntervalAfter(state, "4s", 0.3);
  Score.enableTrigger(first.endSync);
  Score.setMinDuration(first, 3000);
  Score.setMaxDuration(first, -1);
  out(name + " " + first.minDuration + " " + first.maxDuration);
  Score.setTriggerLatch(first.endSync, latch);
  const then = Score.createIntervalAfter(first.endState, "1s", 0.3);
  Score.setName(then, name);
  Score.observe(then, "executing", e => { if(e) { out(name + " started"); reached(name); } });
  return first;
}
// Over once both syncs were reached: the latched one fires, the other waits.
const seen = new Set();
function reached(name) {
  seen.add(name);
  if(seen.has("latched") && seen.has("dropped waiting"))
    after(300, () => out("END"));
}
const start = Score.startState(scen);
const early = branch(start, "latched", true);
const latched = early.endSync;
const dropped = branch(Score.createState(Score.startEvent(scen.intervals[0]), 0.8), "dropped", false).endSync;

Score.observe(latched, "triggered", n => out("triggered " + n));
Score.observe(latched, "waiting", w => out("waiting " + w));
Score.observe(dropped, "waiting", w => { if(w) reached("dropped waiting"); });
Score.observe(scen.intervals[0], "duration", ms => out("duration " + ms), {initial: true});

let sent = false;
Score.observe(early, "executing", e => {
  if(!e || sent)
    return;
  sent = true;
  out("GO early");
  out("sent " + Score.trigger(latched) + " " + Score.trigger(dropped));
});
Score.play();
after(20000, () => { out("END"); });
)JS";
}

TEST_CASE("A latched sync keeps a trigger received before it waits", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("latch.js");
  writeFile(script, latch_script);

  const auto r = run(dir, script, "B2 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "B2 ");
  auto has = [&](const QString& s) { return l.contains(s); };
  CHECK(has("latched 3000 -1"));
  CHECK(has("dropped 3000 -1"));
  CHECK(has("duration 4000"));
  CHECK(has("sent latched dropped"));
  CHECK(has("GO early"));
  CHECK(has("latched started"));
  CHECK_FALSE(has("dropped started"));
  CHECK(has("triggered 1"));
  CHECK(l.indexOf("latched started") > l.indexOf("GO early"));
}

namespace
{
// A sync the execution has reached waits for its trigger: a trigger then
// fires it, and says so.
const char* waiting_sync_script = R"JS(
function out(s) { console.log("B9 " + s); }
function after(ms, f) {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
}
// Triggers fire when they come, not on the next bar.
Score.rootInterval().quantizationRate = 0;
Score.handles = true;
const scen = Score.rootInterval().processes.find(p => p.type === "Scenario");
const first = Score.createIntervalAfter(Score.startState(scen), "1s", 0.3);
Score.enableTrigger(first.endSync);
Score.setMinDuration(first, 200);
Score.setMaxDuration(first, -1);
const then = Score.createIntervalAfter(first.endState, "1s", 0.3);
const left = new Set(["then started", "waiting false", "triggered 1"]);
function told(what) {
  out(what);
  if(left.delete(what) && left.size === 0)
    out("END");
}
let sent = false;
Score.observe(then, "executing", e => { if(e) told("then started"); });
Score.observe(first.endSync, "waiting", w => {
  told("waiting " + w);
  if(w && !sent) {
    sent = true;
    out("trigger " + Score.trigger(first.endSync));
  }
});
Score.observe(first.endSync, "triggered", n => told("triggered " + n));
Score.play();
after(20000, () => { out("END"); });
)JS";
}

TEST_CASE("A trigger sent to a sync waiting for it fires it", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("waiting.js");
  writeFile(script, waiting_sync_script);
  const auto r = run(dir, script, "B9 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B9 ");
  CHECK(l.contains("waiting true"));
  CHECK(l.contains("trigger fired"));
  CHECK(l.contains("waiting false"));
  CHECK(l.contains("then started"));
  CHECK(l.contains("triggered 1"));
  CHECK(l.indexOf("waiting true") < l.indexOf("trigger fired"));
}

namespace
{
// Score.play(box) from the callback telling that the document started: the
// start is still in progress then, and the request runs once it is over. The
// heap corruption a nested start caused needs a real audio device to show;
// with the dummy backend this only checks that the box plays.
const char* play_on_start_script = R"JS(
Score.handles = true;
var scen = Score.rootInterval().processes.find(function(p) { return p.type === "Scenario"; });
var box = Score.createBox(scen, "100ms", "10s", 0.2, { startPoint: true, trigger: true });
Score.createProcess(box, "Javascript", "");
Score.createProcess(Score.rootInterval(), "Metronome", "");
var done = false;
Score.observe(box, "executing", function(e) {
  if (e) {
    console.log("B3 box executing");
    console.log("B3 END");
  }
});
Score.observe("playing", function(p) {
  if (p && !done) {
    done = true;
    console.log("B3 playing");
    Score.play(box);
  }
});
Score.play();
// The box starts on the next bar, 2 s in at the default tempo.
var t = Qt.createQmlObject("import QtQuick; Timer { interval: 5000 }", Score);
t.triggered.connect(function() { console.log("B3 END"); });
t.start();
)JS";
}

TEST_CASE("Playing an interval from the playing callback starts it", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("play-on-start.js");
  writeFile(script, play_on_start_script);
  const auto r = run(dir, script, "B3 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B3 ");
  CHECK(l.contains("playing"));
  CHECK(l.contains("box executing"));
}

namespace
{
// relink keeping the interval's own end state, mergeSyncs refusing a loop, a
// start point without trigger, and a handle that does not follow its place.
const char* api_fixes_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B4 " + s);
const scen = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createIntervalAfter(Score.createState(Score.startEvent(scen), 0.2), "1s", 0.2);
const link = Score.createIntervalAfter(Score.createState(Score.startEvent(scen), 0.5), "3s", 0.5);
const relinked = Score.relink(link, Score.createState(a.endEvent, 0.5), link.endState);
out("relink " + (relinked !== null) + " " + (relinked && relinked.date) + "+"
    + (relinked && relinked.duration));

const box = Score.createBox(scen, "1s", "1s", 0.7);
Score.strict = true;
try { Score.mergeSyncs(box.endSync, box.startSync); out("merged"); }
catch(e) { out("merge refused " + (e.message.indexOf("loop") >= 0)); }

// An interval cannot end before it starts
const late = Score.createBox(scen, "5s", "1s", 0.7);
const early = Score.createBox(scen, "0s", "1s", 0.75);
const at = Score.undoIndex();
try { Score.mergeSyncs(late.endSync, early.endSync); out("merged before its start"); }
catch(e) { out("merge before start refused " + e.message.startsWith("Editor.mergeSyncs")); }
try { Score.moveSync(late.endSync, 3000); out("moved before its start"); }
catch(e) { out("move before start refused " + e.message.startsWith("Editor.moveSync")); }
out("refusals " + (Score.undoIndex() - at) + " " + late.endSync.date);
Score.moveSync(late.endSync, 5500);
out("moved earlier " + late.duration);

try { Score.createBox(scen, "1s", "soon", 0.6); out("strict duration read"); }
catch(e) { out("strict duration refused"); }
Score.strict = false;
const vague = Score.createBox(scen, "1s", "soon", 0.6);
out("unreadable box " + vague.date + "+" + vague.duration);
out("unreadable after " + Score.createIntervalAfter(vague.endState, "soon", 0.6).duration);
const empty = Score.createBox(scen, "1s", "0s", 0.65);
out("empty box " + (empty !== null) + " " + empty.duration);
out("empty after " + Score.createIntervalAfter(empty.endState, "0s", 0.65).duration);
out("negative box " + Score.createBox(scen, 0, -5, 0.65));

const sp = Score.createBox(scen, "1s", "1s", 0.8, {startPoint: true});
out("start point " + sp.startSync.startPoint + " " + sp.startSync.trigger);

const removed = Score.createBox(scen, "5s", "1s", 0.9);
Score.remove(removed);
const other = Score.createIntervalAfter(Score.createState(Score.startEvent(scen), 0.95), "1s", 0.95);
out("dead " + removed.alive + " " + removed.equals(other));
// The state, the interval after it, then the removal.
Score.undo(); Score.undo(); Score.undo();
out("undone " + removed.alive);
out("END");
Qt.exit(0);
)JS";
}

TEST_CASE("Relink, merge, start points and dead handles", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("fixes.js");
  writeFile(script, api_fixes_script);
  const auto r = run(dir, script, "B4 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B4 ");
  CHECK(l.contains("relink true 1000+2000"));
  CHECK(l.contains("merge refused true"));
  CHECK(l.contains("merge before start refused true"));
  CHECK(l.contains("move before start refused true"));
  CHECK(l.contains("refusals 0 6000"));
  CHECK(l.contains("moved earlier 500"));
  CHECK(l.contains("strict duration refused"));
  CHECK(l.contains("unreadable box 1000+2000"));
  CHECK(l.contains("unreadable after 2000"));
  CHECK(l.contains("empty box true 0"));
  CHECK(l.contains("empty after 0"));
  CHECK(l.contains("negative box null"));
  CHECK(l.contains("start point true true"));
  CHECK(l.contains("dead false false"));
  CHECK(l.contains("undone true"));
}

namespace
{
// splitSync, detachState, freeY, trigger outcomes, and Score.UI.ObjectList
// following edits and undo.
const char* script_gaps_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B8 " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.2), "1s", 0.2);
const b = Score.createIntervalAfter(Score.createState(a.endEvent, 0.5), "1s", 0.5);
// a's end sync now holds a's end event, whose second state starts b.
const sync = a.endSync;
out("states on the event " + a.endEvent.states.length);
const detached = Score.detachState(b.startState);
out("detached " + (detached !== null) + " " + (b.startSync.equals(detached)) + " "
    + (a.endSync.equals(detached)) + " " + detached.date);
Score.undo();
out("undone same sync " + b.startSync.equals(a.endSync));

// From 0.18 down: the box at 0.2 takes until 0.26.
out("freeY " + Math.round(Score.freeY(sc, 0, 2000, 0.18) * 100));

const list = Qt.createQmlObject(
  "import Score.UI 1.0 as UI; UI.ObjectList { type: \"Interval\"; sortBy: \"date\" }", Score);
list.target = sc;
list.refresh();
out("list " + list.count);
const c = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.8), "500ms", 0.8);
list.refresh();
out("list after create " + list.count);
Score.undo();
list.refresh();
out("list after undo " + list.count);
list.type = "Intervals";

const gated = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.9), "3s", 0.9);
Score.enableTrigger(gated.endSync);
Score.setMinDuration(gated, "2s");
Score.setTriggerLatch(gated.endSync, true);
out("trigger stopped " + Score.trigger(gated.endSync));
Score.observe(gated.endSync, "pending", p => out("pending " + p));
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 400 }", Score);
t.triggered.connect(function() {
  out("trigger playing " + Score.trigger(gated.endSync));
  const t2 = Qt.createQmlObject("import QtQuick; Timer { interval: 300 }", Score);
  t2.triggered.connect(function() { Score.stop().then(() => out("END")); });
  t2.start();
});
t.start();
)JS";
}

TEST_CASE("Splitting syncs, layout, trigger outcomes and object lists", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("gaps.js");
  writeFile(script, script_gaps_script);
  const auto r = run(dir, script, "B8 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B8 ");
  CHECK(l.contains("states on the event 2"));
  CHECK(l.contains("detached true true false 1000"));
  CHECK(l.contains("undone same sync true"));
  CHECK(l.contains("freeY 26"));
  CHECK(l.contains("list 2"));
  CHECK(l.contains("list after create 3"));
  CHECK(l.contains("list after undo 2"));
  CHECK(r.log.contains("unknown type \"Intervals\""));
  CHECK(l.contains("trigger stopped dropped"));
  CHECK(l.contains("trigger playing latched"));
  CHECK(l.contains("pending true"));
}

namespace
{
// Undoing a resize or a move takes the processes of the boxes concerned away
// and loads them again in the same step.
const char* reloaded_script = R"JS(
const out = (s) => console.log("RELOAD " + s);
const root = Score.handle(Score.rootInterval());
const scen = root.processes.find(p => p.type === "Scenario");
const box = Score.handle(Score.createBox(scen, "1s", "2s", 0.3));
const proc = Score.handle(Score.createProcess(box, "Automation (float)", ""));
Score.setName(proc, "curve");
const raw = proc.object;
let seen = [];
Score.observe(proc, "name", (n) => { seen.push(n); });

Score.setDuration(box, 4000);
out("resized " + proc.alive + " " + box.duration);
Score.undo();
out("undone " + proc.alive + " " + box.duration + " " + (proc.object !== raw));
try { Score.setName(proc, "bend"); out("edit " + proc.name); }
catch(e) { out("edit threw: " + e.message); }
Score.redo();
out("redone " + proc.alive);

Score.moveSync(box.startSync, 3000);
Score.undo();
out("move undone " + proc.alive + " " + box.date);

const steps = [
  () => { out("observed " + seen.join(",")); seen = []; Score.setName(proc, "line"); },
  () => { out("observed again " + seen.join(",")); },
  () => { out("END"); }
];
let i = 0;
const timer = Qt.createQmlObject("import QtQuick; Timer { interval: 100; repeat: true }", Score);
timer.triggered.connect(() => { if(i < steps.length) steps[i++](); });
timer.start();
)JS";
}

TEST_CASE("A handle follows a process an undo takes away and loads again", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("reload.js");
  writeFile(script, reloaded_script);
  const auto r = run(dir, script, "RELOAD END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "RELOAD ");
  CHECK(l.contains("resized true 4000"));
  CHECK(l.contains("undone true 2000 true"));
  CHECK(l.contains("edit bend"));
  CHECK(l.contains("redone true"));
  CHECK(l.contains("move undone true 1000"));
  CHECK(l.contains("observed bend"));
  CHECK(l.contains("observed again line"));
}

namespace
{
// A macro that is rolled back undoes edits without the undo stack moving:
// what follows the document has to hear of it another way.
const char* rollback_script = R"JS(
const out = (s) => console.log("ROLLBACK " + s);
Score.strict = true;
const root = Score.handle(Score.rootInterval());
const scen = root.processes.find(p => p.type === "Scenario");
const box = Score.handle(Score.createBox(scen, "1s", "2s", 0.3));
Score.setName(box, "kept");
const list = Qt.createQmlObject(
  "import Score.UI 1.0 as UI; UI.ObjectList { type: \"Interval\" }", Score);
list.target = scen;
list.refresh();
const rowName = () => list.data(list.index(0, 0), 258);
let seen = [];
Score.observe(box, "name", (n) => { seen.push(n); });
let alive = [];
Score.observe(box, "alive", (a) => { alive.push(a); });

// An object made where another one was removed is not that one
let other = null;
Score.withMacro(() => {
  other = Score.handle(Score.createBox(scen, "6s", "1s", 0.9));
});
let taker = null;
Score.startMacro();
Score.remove(other);
taker = Score.handle(Score.createBox(scen, "7s", "1s", 0.9));
out("same place " + (taker.path === other.path) + " " + other.alive + " " + taker.alive);
Score.endMacro();
out("same place committed " + other.alive + " " + taker.alive);
Score.undo();
out("same place undone " + other.alive);
Score.undo();

let made = null;
const steps = [
  () => {
    try {
      Score.withMacro(() => {
        made = Score.handle(Score.createBox(scen, "4s", "1s", 0.5));
        Score.remove(box);
        out("in macro " + box.alive + " " + made.alive);
        throw new Error("boom");
      });
    } catch(e) { out("threw " + e.message); }
    out("rolled back " + box.alive + " " + made.alive + " " + box.name);
  },
  () => {
    out("list " + list.count + " " + rowName() + " " + list.get(0).alive);
    Score.createBox(scen, "8s", "1s", 0.7);
    out("after a command " + box.alive + " " + made.alive);
    Score.undo();
    out("after its undo " + box.alive + " " + made.alive);
    Score.setName(box, "renamed");
  },
  () => { out("observed " + seen.join(",") + " alive " + alive.join(",")); },
  () => { out("END"); }
];
let i = 0;
const timer = Qt.createQmlObject("import QtQuick; Timer { interval: 100; repeat: true }", Score);
timer.triggered.connect(() => { if(i < steps.length) steps[i++](); });
timer.start();
)JS";

const char* macro_script = R"JS(
const out = (s) => console.log("MACRO " + s);
const root = Score.handle(Score.rootInterval());
const scen = root.processes.find(p => p.type === "Scenario");
const count = () => scen.intervals.length;
const base = Score.handle(Score.createBox(scen, "0s", "500ms", 0.05));
let n0 = Score.undoIndex();
const steps = () => Score.undoIndex() - n0;

// A function that throws takes its macro with it, strict or not
try {
  Score.withMacro(() => { Score.createBox(scen, "1s", "1s", 0.1); throw new Error("boom"); });
  out("thrown swallowed");
} catch(e) { out("thrown " + e.message); }
out("thrown rolled back " + count() + " " + steps());

// A box and its options are one step
const gated = Score.handle(
  Score.createBox(scen, "1s", "1s", 0.2, {startPoint: true, trigger: true, latch: true}));
out("box with options " + steps() + " " + gated.startSync.trigger);
Score.undo();
out("box with options undone " + gated.alive + " " + count());

// What an event, a reference or a control edit do in a macro is part of it
n0 = Score.undoIndex();
Score.withMacro(() => {
  const b = Score.handle(Score.createBox(scen, "3s", "1s", 0.3));
  Score.setScriptable(b.endEvent, true);
});
out("event in a macro " + steps());
Score.undo();
out("event macro undone " + count() + " " + steps());
Score.undo();
Score.redo();
out("base back " + base.alive);

n0 = Score.undoIndex();
const holder = Score.handle(Score.createBox(scen, "5s", "1s", 0.4));
let slider = null;
Score.withMacro(() => {
  const js = Score.handle(Score.createProcess(holder, "Javascript",
    "import Score\nScript {\n FloatSlider { objectName: \"Gain\"; min: 0; max: 2; init: 1 }\n}\n"));
  slider = js.inlet("Gain");
  Score.editValue(slider, 0.5);
});
out("edit in a macro " + steps() + " " + slider.value);
try { Score.commitEdit(); } catch(e) { }
out("edit committed " + steps());

// An edit in progress goes on the stack before what is done after it
n0 = Score.undoIndex();
Score.editValue(slider, 1.5);
Score.setName(holder, "holder");
out("edit then command " + steps() + " " + Score.undoText());

// What is thrown is thrown again, whatever it is; what is returned is not
for(const what of ["text", 0, null, undefined]) {
  try { Score.withMacro(() => { Score.createBox(scen, "7s", "1s", 0.5); throw what; }); out("swallowed " + what); }
  catch(e) { out("rethrown " + (e === what) + " " + what + " " + count()); }
}
n0 = Score.undoIndex();
try { Score.withMacro(() => new Error("returned")); out("returned error ignored"); }
catch(e) { out("returned error thrown"); }

// Nested macros are one step, named by the outermost
n0 = Score.undoIndex();
Score.startMacro("Outer");
Score.createBox(scen, "7s", "1s", 0.5);
Score.startMacro("Inner");
Score.createBox(scen, "8s", "1s", 0.5);
Score.endMacro();
out("inner ended " + steps() + " " + Score.canUndo() + " " + Score.undoText());
Score.withMacro("With", () => {
  Score.createBox(scen, "9s", "1s", 0.5);
  Score.endMacro();
  Score.endMacro();
  Score.createBox(scen, "10s", "1s", 0.5);
});
out("nested open " + steps() + " " + count());
Score.endMacro();
out("nested ended " + steps() + " " + count() + " " + Score.undoText());
Score.endMacro();
Score.undo();
out("nested undone " + steps() + " " + count());

// A withMacro that throws in an open macro only takes its own edits with it
Score.startMacro("Around");
const mine = Score.handle(Score.createBox(scen, "7s", "1s", 0.5));
Score.editValue(slider, 0.75);
try { Score.withMacro(() => { Score.editValue(slider, 1.0); Score.remove(mine); throw 1; }); } catch(e) { }
out("inner reverted " + mine.alive + " " + slider.value + " " + count());
Score.endMacro();
out("around ended " + steps() + " " + count());
Score.undo();
out("around undone " + mine.alive + " " + slider.value + " " + count());

// A macro that is cancelled leaves nothing, nor its endMacro
Score.startMacro("Cancelled");
Score.startMacro();
Score.createBox(scen, "7s", "1s", 0.5);
Score.setName(holder, "cancelled");
Score.cancelMacro();
Score.endMacro();
out("cancelled " + steps() + " " + count() + " " + holder.name);
Score.cancelMacro();
try { Score.withMacro(() => { Score.createBox(scen, "7s", "1s", 0.5); Score.cancelMacro(); }); }
catch(e) { out("cancel in withMacro threw " + e.message.startsWith("Editor.cancelMacro") + " " + count()); }

// Undo ends an open macro, and undoes it
Score.startMacro("Undone");
Score.createBox(scen, "7s", "1s", 0.5);
Score.undo();
out("undo of an open macro " + steps() + " " + count());
Score.createBox(scen, "7s", "1s", 0.5);
out("closed by the undo " + steps());
Score.undo();

// A drag in a macro is one edit of the control
Score.startMacro("Drag");
for(let i = 0; i <= 10; i++) Score.editValue(slider, i / 10);
Score.commitEdit();
Score.endMacro();
Score.undo();
out("drag undone " + slider.value);

n0 = Score.undoIndex();
try {
  Score.withMacro(() => { Score.createBox(scen, "7s", "1s", 0.5); Score.undo(); });
  out("undo in a macro ran");
} catch(e) { out("undo in a macro threw " + e.message.startsWith("Editor.undo")); }
out("after the refused undo " + count() + " " + steps() + " " + holder.name);

const turns = [
  () => {
    n0 = Score.undoIndex();
    Score.startMacro();
    Score.createBox(scen, "9s", "1s", 0.6);
    out("left open " + count());
  },
  () => {
    out("next turn " + count() + " " + steps());
    Score.setName(base, "same step");
    Score.endMacro();
    out("one step " + steps() + " " + base.name);
    Score.undo();
    out("both undone " + count() + " " + (base.name !== "same step"));
  },
  () => {
    n0 = Score.undoIndex();
    Score.startMacro("Forgotten");
    Score.startMacro("Forgotten too");
    Score.createBox(scen, "9s", "1s", 0.6);
  },
  () => {
    Score.endMacro();
    out("forgotten level " + steps() + " " + Score.undoText());
    Score.undo();
  },
  () => {
    n0 = Score.undoIndex();
    Score.startMacro("Failed");
    Score.createBox(scen, "9s", "1s", 0.6);
    throw new Error("handler failed");
  },
  () => {
    out("after a failure " + steps() + " " + count() + " " + Score.undoText());
    Score.createBox(scen, "9.5s", "1s", 0.6);
    out("then " + steps());
    Score.undo();
    Score.undo();
  },
  () => {
    n0 = Score.undoIndex();
    Score.startMacro("Gesture");
    Score.createBox(scen, "9s", "1s", 0.6);
  },
  () => {
    Score.createBox(scen, "10s", "1s", 0.7);
    Score.endMacro();
    out("kept " + count() + " " + steps() + " " + Score.undoText());
  },
  () => {
    // An edit of another document is a step of that document
    Score.saveAs("%SAVEPATH%");
    n0 = Score.undoIndex();
    Score.startMacro("Here");
    Score.createBox(scen, "12s", "1s", 0.8);
    Score.load("%SAVEPATH%");
    const there = Score.handle(Score.rootInterval()).processes.find(p => p.type === "Scenario");
    const before = Score.undoIndex();
    out("there " + (Score.document() !== scen.object.parent) + " " + there.intervals.length + " " + before);
    Score.createBox(there, "0s", "1s", 0.9);
    out("step there " + (Score.undoIndex() - before) + " " + there.intervals.length);
    Score.endMacro();
    out("step here " + count());
  },
  () => { out("END"); }
];
let i = 0;
const timer = Qt.createQmlObject("import QtQuick; Timer { interval: 100; repeat: true }", Score);
timer.triggered.connect(() => { if(i < turns.length) turns[i++](); });
timer.start();
)JS";
}

TEST_CASE("Handles and lists and observers follow a macro that is rolled back", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("rollback.js");
  writeFile(script, rollback_script);
  const auto r = run(dir, script, "ROLLBACK END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "ROLLBACK ");
  CHECK(l.contains("same place true false true"));
  CHECK(l.contains("same place committed false true"));
  CHECK(l.contains("same place undone true"));
  CHECK(l.contains("in macro false true"));
  CHECK(l.contains("threw boom"));
  CHECK(l.contains("rolled back true false kept"));
  CHECK(l.contains("list 1 kept true"));
  CHECK(l.contains("after a command true false"));
  CHECK(l.contains("after its undo true false"));
  CHECK(l.contains("observed renamed alive"));
}

TEST_CASE("Everything a script does in a macro is one undo step of its document", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("macro.js");
  writeFile(
      script, QString::fromUtf8(macro_script)
                  .replace("%SAVEPATH%", dir.filePath("macro.score"))
                  .toUtf8());
  const auto r = run(dir, script, "MACRO END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "MACRO ");
  CHECK(l.contains("thrown boom"));
  CHECK(l.contains("thrown rolled back 1 0"));
  CHECK(l.contains("box with options 1 true"));
  CHECK(l.contains("box with options undone false 1"));
  CHECK(l.contains("event in a macro 1"));
  CHECK(l.contains("event macro undone 1 0"));
  CHECK(l.contains("base back true"));
  CHECK(l.contains("edit in a macro 2 0.5"));
  CHECK(l.contains("edit committed 2"));
  CHECK(l.contains("edit then command 2 Script operation"));
  CHECK(l.contains("undo in a macro threw true"));
  CHECK(l.contains("rethrown true text 2"));
  CHECK(l.contains("rethrown true 0 2"));
  CHECK(l.contains("rethrown true null 2"));
  CHECK(l.contains("rethrown true undefined 2"));
  CHECK(l.contains("returned error ignored"));
  CHECK(l.contains("inner ended 0 true Outer"));
  CHECK(l.contains("nested open 0 6"));
  CHECK(l.contains("nested ended 1 6 Outer"));
  CHECK(l.contains("nested undone 0 2"));
  CHECK(l.contains("inner reverted true 0.75 3"));
  CHECK(l.contains("around ended 1 3"));
  CHECK(l.contains("around undone false 1.5 2"));
  CHECK(l.contains("cancelled 0 2 holder"));
  CHECK(l.contains("cancel in withMacro threw true 2"));
  CHECK(l.contains("undo of an open macro 0 2"));
  CHECK(l.contains("closed by the undo 1"));
  CHECK(l.contains("drag undone 1.5"));
  CHECK(l.contains("after the refused undo 2 0 holder"));
  CHECK(l.contains("left open 3"));
  CHECK(l.contains("next turn 3 0"));
  CHECK(l.contains("one step 1 same step"));
  CHECK(l.contains("both undone 2 true"));
  CHECK(l.contains("forgotten level 1 Forgotten"));
  CHECK(l.contains("after a failure 1 3 Failed"));
  CHECK(l.contains("then 2"));
  CHECK(l.contains("kept 4 1 Gesture"));
  CHECK(l.contains("step there 1 5"));
  CHECK(l.contains("step here 5"));
  CHECK(r.log.contains("a script failed while the macro was open"));
}

namespace
{
const char* modes_exec = R"QML(import Score
Script {
  uiEvent: function(m) {
    console.log("MODES exec " + typeof m.target + " " + typeof m.list[0] + " " + m.n + " "
      + (typeof m.target === "string" ? m.target : ""));
  }
  tick: function(token, state) { }
}
)QML";

// Sets both modes for itself, then sends handles and an object to its Script.
const char* modes_ui_a = R"QML(import Score
import QtQuick
ScriptUI {
  id: root
  function out(s) { console.log("MODES " + s); }
  Component.onCompleted: {
    Editor.handles = true;
    Editor.strict = true;
    out("a " + Editor.handles + " " + Editor.strict + " "
      + Editor.rootInterval().toString().startsWith("Handle"));
  }
  Timer {
    interval: 800; running: true
    onTriggered: {
      out("a later " + Editor.handles + " " + Editor.strict);
      const h = Editor.rootInterval();
      try { root.executionSend({ target: h, list: [h], n: 3 }); out("sent handles"); }
      catch(e) { out("sending handles threw " + e.message); }
      try { root.executionSend({ target: root }); out("sent an object"); }
      catch(e) { out("sending an object threw " + e.message.startsWith("executionSend")); }
    }
  }
  Timer { interval: 1600; running: true; onTriggered: root.out("END") }
}
)QML";

const char* modes_ui_b = R"QML(import Score
import QtQuick
ScriptUI {
  id: root
  function out(s) { console.log("MODES " + s); }
  function report(when) {
    let made = "null";
    try { made = String(Editor.createProcess(null, "No such process", "")); }
    catch(e) { made = "threw"; }
    out(when + " " + Editor.handles + " " + Editor.strict + " "
      + Editor.rootInterval().toString().startsWith("Handle") + " " + made);
  }
  Component.onCompleted: report("b")
  Timer { interval: 400; running: true; onTriggered: root.report("b later") }
}
)QML";
}

TEST_CASE("Each ScriptUI has its own Editor modes and only sends plain values to its Script", "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("a.qml"), modes_exec);
  writeFile(dir.filePath("a.ui.qml"), modes_ui_a);
  writeFile(dir.filePath("b.qml"), modes_exec);
  writeFile(dir.filePath("b.ui.qml"), modes_ui_b);
  const auto script = dir.filePath("open.js");
  writeFile(
      script, QStringLiteral(R"JS(
const a = Score.createProcess(Score.rootInterval(), "Javascript", "%1/a.qml");
Score.showProcessUI(a, true);
const b = Score.createProcess(Score.rootInterval(), "Javascript", "%1/b.qml");
Score.showProcessUI(b, true);
console.log("MODES console " + Score.handles + " " + Score.strict);
Score.play();
)JS")
                  .arg(dir.path())
                  .toUtf8());

  const auto r = run(dir, script, "MODES END", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "MODES ");
  CHECK(l.contains("a true true true"));
  CHECK(l.contains("b false false false null"));
  CHECK(l.contains("console false false"));
  CHECK(l.contains("b later false false false null"));
  CHECK(l.contains("a later true true"));
  CHECK(l.contains("sent handles"));
  CHECK(l.contains("sending an object threw true"));
  const auto exec = [&] {
    QStringList res;
    for(const auto& line : l)
      if(line.startsWith("exec "))
        res.push_back(line);
    return res;
  }();
  REQUIRE(exec.size() == 1);
  CHECK(exec[0].startsWith("exec string string 3 Scenario::ScenarioDocumentModel"));
}

namespace
{
const char* relink_roles_script = R"JS(
Score.handles = true;
Score.strict = true;
const out = (s) => console.log("RELINK " + s);
function attempt(name, f) {
  try { f(); out(name + " ok"); } catch(e) { out(name + " threw: " + e.message); }
}
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const x = Score.createBox(sc, "1s", "1s", 0.2);
const y = Score.createBox(sc, "4s", "1s", 0.5);
Score.setName(x, "link");

// The interval's own end state as the start of the new link
let n0 = Score.undoIndex();
let r = null;
attempt("other role", () => { r = Score.relink(x, x.endState, y.startState); });
out("relinked " + (r ? r.name + " " + r.startState.date + "+" + r.endState.date : "null")
    + " " + sc.intervals.length + " " + (Score.undoIndex() - n0));
Score.undo();
out("undone " + x.alive + " " + sc.intervals.length);

attempt("state to itself", () => Score.relink(x, y.startState, y.startState));
attempt("sync to itself", () => Score.relink(x, x.startState, Score.createState(x.startEvent, 0.7)));
out("kept " + x.alive + " " + sc.intervals.length);
const lone = Score.createState(y.endEvent, 0.7);
attempt("between a state and itself", () => Score.createIntervalBetween(lone, lone));
attempt("between a sync and itself",
  () => Score.createIntervalBetween(lone, Score.createState(y.endEvent, 0.9)));
out("END");
)JS";
}

TEST_CASE("Relinking with the interval's own states in the other role, and links to oneself", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("relink.js");
  writeFile(script, relink_roles_script);
  const auto r = run(dir, script, "RELINK END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "RELINK ");
  auto starts = [&](const QString& s) {
    return std::any_of(l.begin(), l.end(), [&](const QString& x) { return x.startsWith(s); });
  };
  CHECK(l.contains("other role ok"));
  CHECK(l.contains("relinked link 2000+4000 2 1"));
  CHECK(l.contains("undone true 2"));
  CHECK(starts("state to itself threw: Editor.relink"));
  CHECK(starts("sync to itself threw: Editor.relink"));
  CHECK(l.contains("kept true 2"));
  CHECK(starts("between a state and itself threw: Editor.createIntervalBetween"));
  CHECK(starts("between a sync and itself threw: Editor.createIntervalBetween"));
}

namespace
{
const char* ports_and_lists_script = R"JS(
Score.handles = true;
Score.strict = true;
const out = (s) => console.log("PORTS " + s);
function attempt(name, f) {
  try { f(); out(name + " ok"); } catch(e) { out(name + " threw: " + e.message); }
}
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "1s", "1s", 0.2);
const b = Score.createBox(sc, "3s", "1s", 0.4);
const c = Score.createBox(sc, "5s", "1s", 0.6);
Score.setName(a, "a"); Score.setName(b, "b"); Score.setName(c, "c");

// Ports sharing a name, names that are not there, names with a slash
const js = Score.createProcess(a, "Javascript",
  "import Score\nScript {\n ValueInlet { objectName: \"In\" }\n ValueInlet { objectName: \"In\" }\n"
  + " ValueInlet { objectName: \"A/B #1\" }\n FloatSlider { objectName: \"Gain\"; min: 0; max: 2; init: 1 }\n}\n");
const ins = js.inlets;
out("names " + ins.map(p => p.name).join("|"));
out("same name " + ins[0].equals(ins[1]) + " " + (ins[0].object === ins[1].object) + " "
    + ins[0].path.endsWith("inlet:In") + " " + ins[1].path.endsWith("inlet:In#1"));
const second = Score.handle(ins[1].path);
out("second " + (second.object === ins[1].object) + " " + (second.object === ins[0].object));
out("typo " + (js.inlet("Typo") === null) + " " + (js.outlet("Typo") === null) + " "
    + (js.inlet("In") !== null) + " " + (js.inlet("In").object === ins[0].object));
const slash = js.inlet("A/B #1");
const back = Score.handle(slash.path);
out("slash " + (back !== null && back.alive) + " " + (back !== null && back.name) + " "
    + (back !== null && back.equals(slash)));

// Presets of a process given as a handle, and of what is not a process
out("presets " + Score.builtinPresets(js).length);
attempt("presets of a box", () => Score.builtinPresets(a));

// Handles everywhere handles are asked for
Score.select(a);
out("selected " + Score.selectedObjects().every(o => o.toString().startsWith("Handle")));
const curve = Score.automate(a, js.inlet("Gain"));
out("automated " + curve.toString().startsWith("Handle") + " " + curve.type);

// Times as text
Score.setDuration(b, "1500ms");
Score.moveSync(c.startSync, "0:06");
out("text times " + b.duration + " " + c.date);
attempt("no unit", () => Score.setDuration(b, "soon"));
Score.undo(); Score.undo();

// A list only tells of the rows that changed, and keeps its rows
const list = Qt.createQmlObject(
  "import Score.UI 1.0 as UI; UI.ObjectList { type: \"Interval\"; sortBy: \"date\" }", Score);
list.target = sc;
list.refresh();
let told = [];
list.dataChanged.connect((from, to) => told.push(list.data(from, 258) + ">" + list.data(to, 258)));
Score.setName(b, "renamed");
list.refresh();
out("told " + told.join(","));
told = [];
Score.createBox(sc, "0s", "500ms", 0.8);
list.refresh();
out("told after an insert " + told.join(",") + " " + list.count);

const procs = Qt.createQmlObject(
  "import Score.UI 1.0 as UI; UI.ObjectList { type: \"Process\" }", Score);
procs.target = a;
procs.refresh();
const row = procs.get(0);
const rows = procs.count;
let reset = 0;
procs.rowsRemoved.connect(() => reset++);
Score.setDuration(a, 3000);
Score.undo();
procs.refresh();
out("rows follow " + rows + " " + procs.count + " " + reset + " " + (procs.get(0) === row)
    + " " + (row !== null && row.alive));
out("END");
)JS";

const char* observer_exec = R"QML(import Score
Script { tick: function(token, state) { } }
)QML";

// An Observer whose target is a binding on a handle property, and what the
// position observation delivers.
const char* observer_ui = R"QML(import Score
import Score.UI 1.0 as UI
import QtQuick
ScriptUI {
  id: root
  function out(s) { console.log("OBS " + s); }
  property var box: null
  property int fired: 0
  property int firedBefore: 0
  property real furthest: 0
  UI.Observer {
    target: root.box ? root.box.interval : null
    what: "name"
    onValueChanged: root.fired++
  }
  UI.Observer {
    target: root.box
    what: "position"
    initial: false
    onValueChanged: root.furthest = Math.max(root.furthest, value)
  }
  Component.onCompleted: {
    Editor.handles = true;
    const sc = Editor.rootInterval().processes.find(p => p.type === "Scenario");
    box = Editor.createBox(sc, "0s", "2s", 0.3, {startPoint: true});
    Editor.setName(box, "watched");
  }
  property int step: 0
  Timer {
    interval: 300; running: true; repeat: true
    onTriggered: {
      const sc = Editor.rootInterval().processes.find(p => p.type === "Scenario");
      switch(root.step++) {
        case 0:
          root.firedBefore = root.fired;
          Editor.createBox(sc, "4s", "1s", 0.5);
          Editor.createBox(sc, "6s", "1s", 0.6);
          Editor.undo();
          break;
        case 1:
          root.out("observer told again " + (root.fired - root.firedBefore) + " " + (root.fired > 0));
          Editor.play();
          break;
        case 4:
          root.out("position " + (root.furthest > 100) + " " + (root.furthest <= 2000));
          Editor.stop();
          break;
        case 5:
          root.out("END");
          break;
      }
    }
  }
}
)QML";
}

TEST_CASE("Ports sharing a name or holding a slash and lists that tell of what changed", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("ports.js");
  writeFile(script, ports_and_lists_script);
  const auto r = run(dir, script, "PORTS END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "PORTS ");
  auto starts = [&](const QString& s) {
    return std::any_of(l.begin(), l.end(), [&](const QString& x) { return x.startsWith(s); });
  };
  CHECK(l.contains("names In|In|A/B #1|Gain"));
  CHECK(l.contains("same name false false true true"));
  CHECK(l.contains("second true false"));
  CHECK(l.contains("typo true true true true"));
  CHECK(l.contains("slash true A/B #1 true"));
  CHECK(l.contains("presets 0"));
  CHECK(starts("presets of a box threw: Editor.builtinPresets: expected a process"));
  CHECK(l.contains("selected true"));
  CHECK(l.contains("automated true Process"));
  CHECK(l.contains("text times 1500 6000"));
  CHECK(starts("no unit threw: Editor.setDuration: the duration is"));
  CHECK(l.contains("told renamed>renamed"));
  CHECK(l.contains("told after an insert  4"));
  CHECK(l.contains("rows follow 2 2 0 true true"));
}

TEST_CASE("An Observer bound to a handle property keeps its observation and positions are milliseconds", "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("obs.qml"), observer_exec);
  writeFile(dir.filePath("obs.ui.qml"), observer_ui);
  const auto script = dir.filePath("open.js");
  writeFile(
      script, QStringLiteral(R"JS(
const p = Score.createProcess(Score.rootInterval(), "Javascript", "%1/obs.qml");
Score.showProcessUI(p, true);
)JS")
                  .arg(dir.path())
                  .toUtf8());

  const auto r = run(dir, script, "OBS END", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "OBS ");
  CHECK(l.contains("observer told again 0 true"));
  CHECK(l.contains("position true true"));
}

TEST_CASE("Scripts add, read and remove the messages of a process", "[integration][js][messages]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("messages.js");
  writeFile(script, R"JS(
const p = Score.createProcess(Score.rootInterval(), "Messages", "");
function show(what) {
  console.log("API " + what + " " + Score.messages(p)
    .map(m => m.address + "=" + m.value + "@" + m.date + (m.event ? "!" : "")).join(" "));
}
Score.addMessages(p, [
  {address: "dev:/a", value: 1.5, date: 100},
  {address: "dev:/cue", value: "go", date: 33.3, event: true},
  {address: "dev:/a", value: 2.5, date: 200},
  {address: "dev:/a", value: 9, date: -1}, {address: "nothing", date: 3}, 4
]);
show("added");
Score.addMessages(p, [{address: "dev:/a", value: 3.5, date: 200}]);
show("replaced");
Score.removeMessages(p, Score.messages(p).filter(m => m.event));
show("removed");
Score.undo();
show("undone");
Score.setMessages(p, [{address: "dev:/b", value: true, date: 5}]);
show("set");
Score.undo();
show("back");
Score.addMessages(p, [{address: "dev:/bang", value: null, date: 7, event: true}]);
Score.setMessages(p, Score.messages(p));
show("impulse");
console.log("API null " + (Score.messages(p)[0].value === null));
try { Score.addMessages(Score.rootInterval(), []); console.log("API accepted"); }
catch(e) { console.log("API refused " + e.message); }
console.log("API END");
)JS");

  const auto r = run(dir, script, "API END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "API ");
  CHECK(l.contains("added dev:/cue=go@33.3! dev:/a=1.5@100 dev:/a=2.5@200"));
  CHECK(l.contains("replaced dev:/cue=go@33.3! dev:/a=1.5@100 dev:/a=3.5@200"));
  CHECK(l.contains("removed dev:/a=1.5@100 dev:/a=3.5@200"));
  CHECK(l.contains("undone dev:/cue=go@33.3! dev:/a=1.5@100 dev:/a=3.5@200"));
  CHECK(l.contains("set dev:/b=true@5"));
  CHECK(l.contains("back dev:/cue=go@33.3! dev:/a=1.5@100 dev:/a=3.5@200"));
  const auto impulse = lines(r.log, "API impulse ");
  REQUIRE(impulse.size() == 1);
  CHECK(impulse[0] == "dev:/bang=null@7! dev:/cue=go@33.3! dev:/a=1.5@100 dev:/a=3.5@200");
  CHECK(l.contains("null true"));
  CHECK(l.filter("refused Editor.addMessages:").size() == 1);
  CHECK_FALSE(l.contains("accepted"));
}
