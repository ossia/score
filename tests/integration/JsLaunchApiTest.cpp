// Launching intervals from scripts, driven the way scripts use them: the
// launcher settings (execution modes, exclusive groups, quantization, loops,
// tempo), Editor.launch / stop / cancel with their options, fades, legato,
// launches asked while the document is stopped, what shows as playing, the
// score:/intervals namespace that plays and stops scriptable intervals, and
// the cue list example built on them.
//
// Subprocess tests: the behaviour lives in a real ossia-score with its
// console engine, the engine of process UIs and the execution thread.

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#include <cmath>
#include <QProcessEnvironment>
#include <QRegularExpression>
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
  static const QRegularExpression location{QStringLiteral(R"(\s*\([^()]*:\d+\)$)")};
  QStringList res;
  for(const auto& line : log.split('\n'))
    if(auto i = line.indexOf(prefix); i >= 0)
      res.push_back(line.mid(i + prefix.size()).remove(location).trimmed());
  return res;
}

const char* audio_tone = R"QML(import Score
Script {
  AudioOutlet { id: out; objectName: "out" }
  tick: function(token, state) {
    const t = state.timings(token);
    out.setChannel(0, new Array(t.length).fill(0.5));
  }
}
)QML";

const char* audio_probe = R"QML(import Score
Script {
  AudioInlet { id: ain; objectName: "in" }
  property double peak: 0
  property int n: 0
  tick: function(token, state) {
    const ch = ain.channel(0);
    for(let i = 0; i < ch.length; i++)
      peak = Math.max(peak, Math.abs(ch[i]));
    if(++n % 20 === 0) {
      console.log("B11 peak " + peak.toFixed(2));
      peak = 0;
    }
  }
}
)QML";
}

#if defined(SCORE_SOURCE_DIR)
namespace
{
//! A copy of the cue list example in `dir`, whose UI also holds `driver`:
//! members of its root item that log what it shows, or do what its buttons
//! do. Gives the path of the copied script.
QString cueListExample(const QTemporaryDir& dir, const char* driver)
{
  const QString folder = QStringLiteral(SCORE_SOURCE_DIR "/docs/examples/scripting/cue-list/");
  REQUIRE(QFile::copy(folder + "cue-list.qml", dir.filePath("cue-list.qml")));
  QFile ui{folder + "cue-list.ui.qml"};
  REQUIRE(ui.open(QIODevice::ReadOnly));
  auto text = ui.readAll();
  const auto end = text.lastIndexOf('}');
  REQUIRE(end > 0);
  text.insert(end, driver);
  writeFile(dir.filePath("cue-list.ui.qml"), text);
  return dir.filePath("cue-list.qml");
}

const char* cue_list_logger = R"QML(
  onCuesChanged: console.log("CUES " + cues.map(c => c.number + ":" + c.name).join(","))
)QML";

// Add cue twice, Go, Go, Stop, as the buttons do them, from a stopped score.
const char* cue_list_player = R"QML(
  property var cueRunning: ({})
  property int driverStep: 0
  function report(what) {
    console.log("GO " + what + " playing=" + playing + " selected=" + selected
      + " running=" + Object.keys(cueRunning).filter(k => cueRunning[k]).sort().join(",")
      + " app=" + Editor.isPlaying() + " undo=" + Editor.undoIndex());
  }
  Timer {
    interval: 700; running: true; repeat: true
    onTriggered: {
      switch(root.driverStep++) {
        case 0:
          root.addCue();
          break;
        case 1:
          root.addCue();
          break;
        case 2:
          for(const c of root.cues) {
            const name = c.name;
            Editor.observe(c.handle, "executing", e => { root.cueRunning[name] = e; });
          }
          root.report("ready");
          root.go(root.selected + 1);
          break;
        case 3:
          root.report("first");
          root.go(root.selected + 1);
          break;
        case 4:
          root.report("second");
          Editor.stop();
          break;
        case 5:
          root.report("stopped");
          console.log("GO END");
          break;
      }
    }
  }
)QML";
}
#endif

TEST_CASE("The cue list example follows edits made elsewhere", "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
#if !defined(SCORE_SOURCE_DIR)
  SKIP("the source folder is not known");
#else
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString example = cueListExample(dir, cue_list_logger);

  // The console edits the document the way the timeline would, one step per
  // timer tick; the example has to keep up through its observers alone.
  const auto script = dir.filePath("drive.js");
  writeFile(
      script, QStringLiteral(R"JS(
const proc = Score.createProcess(Score.rootInterval(), "Javascript", "%1");
Score.showProcessUI(proc, true);
const scen = Score.handle(Score.rootInterval()).processes.find(p => p.type === "Scenario");
let a = null;
const steps = [
  () => { a = Score.handle(Score.createBox(scen, "0s", "2s", 0.2)); Score.setTag(a, "cue", 2); Score.setName(a, "Two"); },
  () => { Score.withMacro(() => { const b = Score.createBox(scen, "3s", "2s", 0.4); Score.setTag(b, "cue", 1); Score.setName(b, "One"); }); },
  () => { Score.setName(a, "Deux"); },
  () => { Score.undo(); },
  () => { Score.undo(); },
  () => { Score.redo(); },
  () => { console.log("DRIVE DONE"); }
];
let i = 0;
const timer = Qt.createQmlObject("import QtQuick; Timer { interval: 150; repeat: true }", Score);
timer.triggered.connect(() => { if(i < steps.length) steps[i++](); });
timer.start();
)JS")
                  .arg(example)
                  .toUtf8());

  const auto r = run(dir, script, "DRIVE DONE", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "CUES ");
  REQUIRE(l.size() >= 5);
  CHECK(l.front() == "");
  CHECK(l.contains("2:Two"));
  CHECK(l.contains("1:One,2:Two"));
  CHECK(l.contains("1:One,2:Deux"));
  // undoing the rename, then the second cue, then redoing it
  const auto renamed = l.indexOf("1:One,2:Deux");
  CHECK(l.indexOf("1:One,2:Two", renamed) > renamed);
  CHECK(l.back() == "1:One,2:Two");
  CHECK_FALSE(r.log.contains("cue-list.ui.qml:"));
#endif
}

TEST_CASE("The cue list example plays its cues one after the other from a stopped score", "[integration][js][ui]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
#if !defined(SCORE_SOURCE_DIR)
  SKIP("the source folder is not known");
#else
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString example = cueListExample(dir, cue_list_player);
  const auto script = dir.filePath("open.js");
  writeFile(
      script, QStringLiteral(R"JS(
const proc = Score.createProcess(Score.rootInterval(), "Javascript", "%1");
Score.showProcessUI(proc, true);
)JS")
                  .arg(example)
                  .toUtf8());

  const auto r = run(dir, script, "GO END", true);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);

  const auto l = lines(r.log, "GO ");
  auto line = [&](const QString& what) {
    for(const auto& x : l)
      if(x.startsWith(what + " "))
        return x.mid(what.size() + 1);
    return QString{};
  };
  // Playing is not editing: the undo stack stays where the two cues left it.
  const auto undo = line("ready").section("undo=", 1);
  REQUIRE_FALSE(undo.isEmpty());
  CHECK(line("ready") == "playing=false selected=-1 running= app=false undo=" + undo);
  CHECK(line("first") == "playing=true selected=0 running=Cue 1 app=true undo=" + undo);
  CHECK(line("second") == "playing=true selected=1 running=Cue 2 app=true undo=" + undo);
  CHECK(line("stopped") == "playing=false selected=1 running= app=false undo=" + undo);
  CHECK_FALSE(r.log.contains("CUES "));
  CHECK_FALSE(r.log.contains("cue-list.ui.qml:"));
#endif
}

namespace
{
// Launcher settings as undoable edits, and a launch while stopped that starts
// the document.
const char* launcher_settings_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B6 " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "1s", "4s", 0.2, {startPoint: true, trigger: true});
const b = Score.createBox(sc, "1s", "4s", 0.5, {startPoint: true, trigger: true});
Score.setExecutionMode(sc, "groups");
Score.setExclusiveGroup(a, 1);
Score.setExclusiveGroup(b, 1);
Score.setQuantization(a, "bar");
Score.setQuantization(b, "1/4");
out("mode " + Score.executionMode(sc) + " " + a.object.exclusiveGroup + " "
    + a.object.quantizationRate + " " + b.object.quantizationRate);
const proc = Score.createProcess(a, "Javascript", "");
Score.setLoopDuration(proc, 500);
out("loop " + proc.object.loops);
const before = Score.rootInterval().processes.length;
Score.setTempo(Score.rootInterval(), 90);
out("tempo " + (Score.rootInterval().processes.length === before + 1));
Score.undo();
out("tempo undone " + (Score.rootInterval().processes.length === before));
let aRunning = false, bRunning = false;
Score.observe(a, "executing", e => { aRunning = e; if(e) out("a executing"); });
Score.observe(b, "executing", e => { bRunning = e; if(e) out("b executing"); });
Score.launch(a, {quantize: "now"});
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 600 }", Score);
t.triggered.connect(function() {
  out("a runs " + a.object.runCount);
  Score.launch(b, {quantize: "now"});
  const t2 = Qt.createQmlObject("import QtQuick; Timer { interval: 600 }", Score);
  t2.triggered.connect(function() {
    out("after b " + aRunning + " " + bRunning);
    out("END");
  });
  t2.start();
});
t.start();
)JS";
}

TEST_CASE("Launcher settings and launches from the console", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("launcher.js");
  writeFile(script, launcher_settings_script);
  const auto r = run(dir, script, "B6 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B6 ");
  CHECK(l.contains("mode groups 1 1 4"));
  CHECK(l.contains("loop true"));
  CHECK(l.contains("tempo true"));
  CHECK(l.contains("tempo undone true"));
  CHECK(l.contains("a executing"));
  CHECK(l.contains("a runs 1"));
  CHECK(l.contains("b executing"));
  CHECK(l.contains("after b false true"));
}

namespace
{
// A scriptable interval is played, stopped and watched through
// score:/intervals/<name>.
const char* interval_namespace_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B7 " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const clip = Score.createBox(sc, "1s", "5s", 0.2, {startPoint: true, trigger: true});
Score.setName(clip, "clipX");
Score.setScriptable(clip, true);
// Played as soon as asked, not on the next bar of the document.
Score.setQuantization(clip, "now");
out("address " + Score.scriptableAddress(clip));
Score.observe(clip, "executing", e => out("executing " + e));
Device.write("score:/intervals/clipX/play", true);
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 800 }", Score);
t.triggered.connect(function() {
  out("running " + Device.read("score:/intervals/clipX/running")
      + " runs " + Device.read("score:/intervals/clipX/runs"));
  Device.write("score:/intervals/clipX/stop", true);
  const t2 = Qt.createQmlObject("import QtQuick; Timer { interval: 500 }", Score);
  t2.triggered.connect(function() { out("END"); });
  t2.start();
});
t.start();
)JS";
}

TEST_CASE("Intervals in score:/intervals play and stop", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("ns.js");
  writeFile(script, interval_namespace_script);
  const auto r = run(dir, script, "B7 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B7 ");
  CHECK(l.contains("address score:/intervals/clipX"));
  CHECK(l.contains("executing true"));
  CHECK(l.contains("running true runs 1"));
  CHECK(l.contains("executing false"));
}

namespace
{
// The root interval plays and stops the document; a play for an interval of
// a scenario outside of what plays leaves what plays where it is.
const char* interval_namespace_transport_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B7T " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const part = Score.createBox(sc, "0s", "5s", 0.2);
Score.setName(part, "part");
Score.setScriptable(part, true);
const other = Score.createBox(sc, "0s", "5s", 0.6);
Score.setName(other, "other");
Score.setScriptable(other, true);
Score.setScriptable(Score.rootInterval(), true);
const root = Score.scriptableAddress(Score.rootInterval());
function after(ms, f) {
  const t = Qt.createQmlObject("import QtQuick; Timer {}", Score);
  t.interval = ms;
  t.triggered.connect(f);
  t.start();
}
// Only "part" plays: the scenario around it does not.
Score.playIntervalFromHere(part, 0);
after(700, function() {
  Device.write("score:/intervals/other/play", true);
  after(300, function() {
    out("part went on " + (Device.read("score:/intervals/part/progress") > 0.15));
    Score.stop().then(function() {
      Device.write(root + "/play", true);
      after(400, function() {
        out("root play " + Score.isPlaying());
        Device.write(root + "/stop", true);
        after(400, function() {
          out("root stop " + Score.isPlaying());
          out("END");
        });
      });
    });
  });
});
)JS";
}

TEST_CASE("score:/intervals plays the document from its root and leaves what plays alone", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("ns.js");
  writeFile(script, interval_namespace_transport_script);
  const auto r = run(dir, script, "B7T END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B7T ");
  CHECK(l.contains("root play true"));
  CHECK(l.contains("root stop false"));
  CHECK(l.contains("part went on true"));
}

namespace
{
// A play asked of an interval whose scenario has not started is dropped: the
// scenario starting later does not play it. Asked again once it runs, it plays.
const char* launch_before_scenario_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B7L " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
Score.setQuantization(Score.rootInterval(), "now");
const lead = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.2), "1500ms", 0.2);
const later = Score.createIntervalAfter(Score.createState(lead.endEvent, 0.2), "10s", 0.2);
Score.setName(later, "later");
Score.setScriptable(later, true);
const inner = Score.createProcess(later, "Scenario", "");
const clip = Score.createBox(inner, "1s", "5s", 0.2, {startPoint: true, trigger: true});
Score.setName(clip, "inner");
Score.setScriptable(clip, true);
function after(ms, f) {
  const t = Qt.createQmlObject("import QtQuick; Timer {}", Score);
  t.interval = ms;
  t.triggered.connect(f);
  t.start();
}
const state = () => Device.read("score:/intervals/inner/running") + " runs "
                    + Device.read("score:/intervals/inner/runs");
Score.play();
after(400, function() {
  Device.write("score:/intervals/inner/play", true);
  Score.launch(clip);
});
after(2300, function() {
  out("scenario started " + Device.read("score:/intervals/later/running") + ", clip " + state());
  Device.write("score:/intervals/inner/play", true);
});
after(2800, function() {
  out("asked while it runs, clip " + state());
  Score.stop().then(() => out("END"));
});
)JS";
}

TEST_CASE(
    "A play asked before the scenario of an interval starts is dropped",
    "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("launch.js");
  writeFile(script, launch_before_scenario_script);
  const auto r = run(dir, script, "B7L END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B7L ");
  CHECK(l.contains("scenario started true, clip false runs 0"));
  CHECK(l.contains("asked while it runs, clip true runs 1"));
}

namespace
{
// score:/intervals/<name>/play for an interval of a scenario held by a script,
// while the document is stopped: the document starts, then the interval.
const char* hosted_remote_play_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B7H " + s);
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const hosted = Score.createProcess(js, "Scenario", "");
const clip = Score.createBox(hosted, "1s", "5s", 0.2, {startPoint: true, trigger: true});
Score.setName(clip, "hosted");
Score.setScriptable(clip, true);
Score.setQuantization(clip, "now");
Device.write("score:/intervals/hosted/play", true);
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 1000 }", Score);
t.triggered.connect(function() {
  out("playing " + Score.isPlaying() + " clip "
      + Device.read("score:/intervals/hosted/running") + " runs "
      + Device.read("score:/intervals/hosted/runs"));
  Score.stop().then(() => out("END"));
});
t.start();
)JS";
}

TEST_CASE(
    "score:/intervals plays an interval of a hosted scenario from a stopped document",
    "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  for(const char* autoStart : {"true", "false"})
  {
    INFO("autoStartChildren: " << autoStart);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    writeFile(
        dir.filePath("host.qml"),
        QStringLiteral("import Score\nScript {\n  autoStartChildren: %1\n}\n")
            .arg(autoStart)
            .toUtf8());
    const auto script = dir.filePath("hosted.js");
    writeFile(
        script, QByteArray{hosted_remote_play_script}.replace("%DIR%", dir.path().toUtf8()));
    const auto r = run(dir, script, "B7H END", false);
    INFO(r.log.toStdString());
    REQUIRE_FALSE(r.crashed);
    REQUIRE(r.finished);
    CHECK(lines(r.log, "B7H ").contains("playing true clip true runs 1"));
  }
}
namespace
{
const char* fade_script = R"JS(
Score.handles = true;
const root = Score.rootInterval();
const sc = root.processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "60s", 0.2, {startPoint: true, trigger: true});
Score.createProcess(box, "Javascript", "%DIR%/tone.qml");
const probe = Score.createProcess(root, "Javascript", "%DIR%/probe.qml");
console.log("B11 cable " + (Score.createCable(root.outlets[0], probe.inlet("in")) !== null));
Score.play();
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
later(500, () => Score.launch(box, {quantize: "now"}));
later(1500, () => { console.log("B11 fade"); Score.stop(box, {quantize: "now", fadeOut: 2000}); });
later(4500, () => console.log("B11 END"));
)JS";
}

TEST_CASE("A stop with a fade out lowers the level to silence, then stops", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("tone.qml"), audio_tone);
  writeFile(dir.filePath("probe.qml"), audio_probe);
  const auto script = dir.filePath("fade.js");
  writeFile(script, QString::fromUtf8(fade_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "B11 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B11 ");
  REQUIRE(l.contains("cable true"));
  const int fade = l.indexOf("fade");
  REQUIRE(fade >= 0);
  bool fullBefore = false, partial = false;
  double last = -1.;
  for(int i = 0; i < l.size(); i++)
  {
    if(!l[i].startsWith("peak "))
      continue;
    const double peak = l[i].mid(5).toDouble();
    if(i < fade && peak > 0.49)
      fullBefore = true;
    if(i > fade && peak > 0.05 && peak < 0.45)
      partial = true;
    last = peak;
  }
  CHECK(fullBefore);
  CHECK(partial);
  CHECK(last == 0.);
}

namespace
{
const char* legato_scope_script = R"JS(
Score.handles = true;
const out = (s) => console.log("LEG " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
const outer = Score.createBox(sc, "0ms", "10s", 0.5, {startPoint: true});
const inner = Score.createProcess(outer, "Scenario", "");
const b = Score.createBox(inner, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
try { Score.launch(a, {legatoFrom: b}); out("launched"); }
catch(e) { out("refused " + e.message); }
out("playing " + Score.isPlaying());
out("END");
Qt.exit(0);
)JS";
}

TEST_CASE("A legato launch only takes its source from the same scenario", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("legato.js");
  writeFile(script, legato_scope_script);
  const auto r = run(dir, script, "LEG END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  const auto l = lines(r.log, "LEG ");
  CHECK(l.filter("refused").size() == 1);
  CHECK(l.filter("refused")
            .value(0)
            .contains("legatoFrom is an interval of the same scenario"));
  CHECK_FALSE(l.contains("launched"));
  CHECK(l.contains("playing false"));
}

namespace
{
const char* group_cascade_script = R"JS(
Score.handles = true;
const out = (s) => console.log("GRP " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
Score.setExecutionMode(sc, "groups");
// a and b start from the same sync, in one group: one of them plays.
const a = Score.createBox(sc, "0ms", "10s", 0.2, {startPoint: true});
const st = Score.createState(a.startEvent, 0.6);
const b = Score.createIntervalAfter(st, "10s", 0.6);
Score.setExclusiveGroup(a, 1);
Score.setExclusiveGroup(b, 1);
// What the GUI shows as playing is their processes.
const pa = Score.createProcess(a, "Javascript", "%DIR%/idle.qml");
const pb = Score.createProcess(b, "Javascript", "%DIR%/idle.qml");
const last = {};
Score.observe(pa, "executing", e => { last.a = e; out("a executing " + e); });
Score.observe(pb, "executing", e => { last.b = e; out("b executing " + e); });
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 1500 }", Score);
t.triggered.connect(() => {
  out("executing " + [last.a, last.b].filter(e => e === true).length);
  out("END");
  Score.stop().then(() => Qt.exit(0));
});
t.start();
)JS";
}

TEST_CASE("Of two group members a sync starts together, only the one that plays shows as playing", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("idle.qml"), "import Score\nScript { }\n");
  const auto script = dir.filePath("group.js");
  writeFile(script, QString::fromUtf8(group_cascade_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "GRP END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  const auto l = lines(r.log, "GRP ");
  CHECK(l.contains("executing 1"));
}

namespace
{
const char* late_play_script = R"JS(
Score.handles = true;
const out = (s) => console.log("A17 " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
// Its scenario only executes 10 s into the document.
const outer = Score.createBox(sc, "10s", "20s", 0.5);
const inner = Score.createProcess(outer, "Scenario", "");
const late = Score.createBox(inner, "0ms", "5s", 0.2, {startPoint: true, trigger: true});
Score.setName(late, "late");
Score.setScriptable(late, true);
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Device.write("score:/intervals/late/play", true);
after(1000, () => Score.stop().then(() => {
  out("stopped " + Score.isPlaying());
  // Past the time a play waits for its scenario: a new one plays again.
  after(6000, () => {
    Device.write("score:/intervals/late/play", true);
    after(1000, () => {
      out("playing " + Score.isPlaying());
      out("END");
      Score.stop().then(() => Qt.exit(0));
    });
  });
}));
)JS";
}

TEST_CASE("A play through score:/intervals that never reached its scenario does not block the next", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("late.js");
  writeFile(script, late_play_script);
  const auto r = run(dir, script, "A17 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "A17 ");
  CHECK(l.contains("stopped false"));
  CHECK(l.contains("playing true"));
}

namespace
{
const char* live_mode_script = R"JS(
Score.handles = true;
const out = (s) => console.log("LM " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "1s", "8s", 0.2, {startPoint: true, trigger: true});
const b = Score.createBox(sc, "1s", "8s", 0.5, {startPoint: true, trigger: true});
let aRunning = false, bRunning = false;
Score.observe(a, "executing", e => { aRunning = e; });
Score.observe(b, "executing", e => { bRunning = e; });
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Score.launch(a, {quantize: "now"});
after(600, () => {
  out("a " + aRunning);
  // Made exclusive while it plays: the next launch stops the others.
  Score.setExecutionMode(sc, "exclusive");
  Score.launch(b, {quantize: "now"});
  after(600, () => {
    out("after b " + aRunning + " " + bRunning);
    out("END");
    Score.stop().then(() => Qt.exit(0));
  });
});
)JS";
}

TEST_CASE("A mode a script gives a playing scenario applies at once", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("mode.js");
  writeFile(script, live_mode_script);
  const auto r = run(dir, script, "LM END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "LM ");
  CHECK(l.contains("a true"));
  CHECK(l.contains("after b false true"));
}

namespace
{
// Two launches asked while stopped start the document once and are carried
// out in the order they were asked: in an exclusive scenario the last one
// plays.
const char* stopped_launch_script = R"JS(
Score.handles = true;
const out = (s) => console.log("LAUNCH " + s);
function attempt(name, f) {
  try { f(); out(name + " ok"); } catch(e) { out(name + " threw: " + e.message); }
}
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "1s", "4s", 0.2, {startPoint: true, trigger: true});
const b = Score.createBox(sc, "1s", "4s", 0.5, {startPoint: true, trigger: true});
const c = Score.createBox(sc, "1s", "4s", 0.8, {startPoint: true, trigger: true});
Score.setName(a, "a"); Score.setName(b, "b"); Score.setName(c, "c");
Score.setExecutionMode(sc, "exclusive");
Score.saveAs("%SAVEPATH%");

attempt("at text", () => Score.launch(a, {at: "soon"}));
attempt("at NaN", () => Score.launch(a, {at: NaN}));
attempt("from negative", () => Score.launch(a, {from: -5}));
attempt("fadeIn object", () => Score.launch(a, {fadeIn: {}}));
attempt("fadeOut infinite", () => Score.stop(a, {fadeOut: Infinity}));
out("still stopped " + !Score.isPlaying());

const running = {};
for(const itv of [a, b, c])
  Score.observe(itv, "executing", e => { running[itv.name] = e; });
Score.launch(a, {quantize: "now"});
Score.launch(b, {quantize: "now", from: "500ms"});
Score.launch(c, {quantize: "now", from: 250});
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 900 }", Score);
t.triggered.connect(function() {
  out("playing " + ["a", "b", "c"].filter(n => running[n]).join(","));
  Score.stop().then(() => {
    // What plays is the document shown
    Score.load("%SAVEPATH%");
    attempt("launch elsewhere", () => Score.launch(a, {quantize: "now"}));
    attempt("play elsewhere", () => Score.play(a));
    // and what a script edits is the document it works on
    attempt("edit elsewhere", () => Score.setName(a, "renamed"));
    out("elsewhere named " + a.name + " " + Score.undoIndex());
    out("elsewhere stopped " + !Score.isPlaying());
    out("END");
  });
});
t.start();
)JS";
}

TEST_CASE("Launches asked while stopped are validated and carried out in order", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("launch.js");
  writeFile(
      script, QString::fromUtf8(stopped_launch_script)
                  .replace("%SAVEPATH%", dir.filePath("launch.score"))
                  .toUtf8());
  const auto r = run(dir, script, "LAUNCH END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "LAUNCH ");
  auto starts = [&](const QString& s) {
    return std::any_of(l.begin(), l.end(), [&](const QString& x) { return x.startsWith(s); });
  };
  CHECK(starts("at text threw: Editor.launch: at"));
  CHECK(starts("at NaN threw: Editor.launch: at"));
  CHECK(starts("from negative threw: Editor.launch: from"));
  CHECK(starts("fadeIn object threw: Editor.launch: fadeIn"));
  CHECK(starts("fadeOut infinite threw: Editor.stop: fadeOut"));
  CHECK(l.contains("still stopped true"));
  CHECK(l.contains("playing c"));
  CHECK(starts("launch elsewhere threw: Editor"));
  CHECK(starts("play elsewhere threw: Editor"));
  CHECK(starts("edit elsewhere threw: Editor: interval \"a\" belongs to another document"));
  CHECK(l.contains("elsewhere named a 0"));
  CHECK(l.contains("elsewhere stopped true"));
}

namespace
{
const char* hosted_from_here_host = R"QML(import Score
Script {
  autoStartChildren: false
  tick: function(token, state) { }
}
)QML";

// A box of ten seconds in a Scenario hosted by a script that does not start
// it; half a second into the play, the box is played from its fourth second.
const char* hosted_from_here_script = R"JS(
Score.handles = true;
const out = (s) => console.log("FROMHERE " + s);
const root = Score.rootInterval();
const sc = root.processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "30s", 0.2, {startPoint: true});
const host = Score.createProcess(box, "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(host, "Scenario", "");
const a = Score.createBox(clips, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
let rootPosition = 0, aPosition = 0;
Score.observe(root, "position", p => rootPosition = p);
Score.observe(a, "position", p => aPosition = p);
Score.observe(a, "executing", e => out("A executing " + e));
Score.observe(clips, "executing", e => out("clips executing " + e));
Score.play();
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
later(600, () => {
  out("before root " + rootPosition + " A " + aPosition);
  Score.playIntervalFromHere(a, 4000);
});
later(1400, () => {
  out("after root " + rootPosition + " A " + aPosition);
  out("END");
});
)JS";
}

TEST_CASE("Play from here in a hosted scenario that does not play starts it and leaves the score where it is", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), hosted_from_here_host);
  const auto script = dir.filePath("fromhere.js");
  writeFile(
      script, QString::fromUtf8(hosted_from_here_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "FROMHERE END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "FROMHERE ");
  INFO(l.join("\n").toStdString());

  // The hosted scenario starts, and the box plays from where it was asked.
  CHECK(l.contains("clips executing true"));
  CHECK(l.contains("A executing true"));
  const auto after = l.filter(QRegularExpression{"^after root "});
  REQUIRE(after.size() == 1);
  const auto parts = after[0].split(' ');
  REQUIRE(parts.size() == 5);
  const double rootPosition = parts[2].toDouble();
  const double aPosition = parts[4].toDouble();
  // Positions are in milliseconds. The box plays from its fourth second. The
  // score has played for a second and a half: it was not moved to that date.
  CHECK(aPosition > 4000.);
  CHECK(aPosition < 6000.);
  CHECK(rootPosition < 3000.);
}

namespace
{
const char* hosted_from_stopped_script = R"JS(
Score.handles = true;
const out = (s) => console.log("FROMSTOP " + s);
const root = Score.rootInterval();
const sc = root.processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "30s", 0.2, {startPoint: true});
const host = Score.createProcess(box, "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(host, "Scenario", "");
const a = Score.createBox(clips, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
let aPosition = 0;
Score.observe(a, "position", p => aPosition = p);
Score.observe(a, "executing", e => out("A executing " + e));
Score.playIntervalFromHere(a, 4000);
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 1000 }", Score);
t.triggered.connect(() => {
  out("after A " + aPosition);
  out("END");
});
t.start();
)JS";
}

TEST_CASE("Play from here in a hosted scenario while the score is stopped plays the interval", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  for(const char* host : {hosted_from_here_host, "import Score\nScript { }\n"})
  {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    writeFile(dir.filePath("host.qml"), host);
    const auto script = dir.filePath("fromstop.js");
    writeFile(
        script,
        QString::fromUtf8(hosted_from_stopped_script).replace("%DIR%", dir.path()).toUtf8());
    const auto r = run(dir, script, "FROMSTOP END", false);
    INFO(r.log.toStdString());
    REQUIRE_FALSE(r.crashed);
    REQUIRE(r.finished);
    const auto l = lines(r.log, "FROMSTOP ");
    INFO(l.join("\n").toStdString());

    CHECK(l.contains("A executing true"));
    const auto after = l.filter(QRegularExpression{"^after A "});
    REQUIRE(after.size() == 1);
    // In milliseconds, from the fourth second.
    const double aPosition = after[0].mid(QStringLiteral("after A ").size()).toDouble();
    CHECK(aPosition > 4000.);
    CHECK(aPosition < 6000.);
  }
}
