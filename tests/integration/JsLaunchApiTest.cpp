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
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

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
  auto withoutLocation = [](QStringView line) {
    line = line.trimmed();
    const auto open = line.lastIndexOf('(');
    const auto colon = line.lastIndexOf(':');
    if(open < 0 || colon < open || !line.endsWith(')'))
      return line;
    const auto number = line.sliced(colon + 1).chopped(1);
    const bool digits = !number.isEmpty()
                        && std::all_of(number.begin(), number.end(), [](QChar c) {
                             return c >= '0' && c <= '9';
                           });
    return digits ? line.first(open).trimmed() : line;
  };
  QStringList res;
  for(const auto& line : log.split('\n'))
    if(auto i = line.indexOf(prefix); i >= 0)
      res.push_back(
          withoutLocation(QStringView{line}.sliced(i + prefix.size())).toString());
  return res;
}

QStringList startingWith(const QStringList& all, QLatin1String prefix)
{
  QStringList res;
  for(const auto& line : all)
    if(line.startsWith(prefix))
      res.push_back(line);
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
  () => { Score.setName(Score.createBox(scen, "6s", "2s", 0.6), "Three"); },
  () => { Score.setTag(scen.children.find(h => h.name === "Three"), "cue", 3); },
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
  // A box that was there before becomes a cue, with no other edit
  CHECK(l.indexOf("1:One,2:Two", l.indexOf("2:Two", renamed) + 1) > renamed);
  CHECK(l.back() == "1:One,2:Two,3:Three");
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
// Without a trigger on its start, for which it would wait
const part = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.2), "5s", 0.2);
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
    out("part alone running " + Device.read("score:/intervals/part/running") + " runs "
        + Device.read("score:/intervals/part/runs"));
    out("part went on " + (Device.read("score:/intervals/part/progress") > 0.15));
    Score.stop().then(function() {
      Device.write(root + "/play", true);
      after(400, function() {
        out("root play " + Score.isPlaying());
        out("root running " + Device.read(root + "/running") + " runs "
            + Device.read(root + "/runs") + " progress " + (Device.read(root + "/progress") > 0));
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
  CHECK(l.contains("part alone running true runs 1"));
  CHECK(l.contains("root running true runs 1 progress true"));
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
let running;
Score.observe(box, "executing", e => { running = e; });
later(4500, () => { console.log("B11 running " + running); console.log("B11 END"); });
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
  CHECK(l.contains("running false"));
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
for(const q of ["1/0", "0/4", "0 bars", "x bars", "nan", "inf", NaN, Infinity, -1])
  attempt("quantize " + q, () => Score.setQuantization(a, q));
attempt("launch quantize", () => Score.launch(a, {quantize: "1/0"}));
for(const q of ["2 Bars", " 3 / 4 ", "bar", "now", "2.5", 4]) {
  Score.setQuantization(a, q);
  out("rate " + q + " = " + a.object.quantizationRate.toFixed(3));
}
Score.setQuantization(a, null);
attempt("group 1000", () => Score.setExclusiveGroup(a, 1000));
Score.setExclusiveGroup(a, 999);
out("group " + a.object.exclusiveGroup);
Score.undo();
attempt("tempo NaN", () => Score.setTempo(Score.rootInterval(), NaN));
attempt("after itself", () => Score.launch(a, {after: a}));
attempt("after root", () => Score.launch(a, {after: Score.rootInterval()}));
attempt("after text", () => Score.launch(a, {after: "b"}));
attempt("after and at", () => Score.launch(a, {after: b, at: 500}));
attempt("after and quantize", () => Score.launch(a, {after: b, quantize: "now"}));
attempt("after and legato", () => Score.launch(a, {after: b, legatoFrom: b}));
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
  for(const char* q :
      {"1/0", "0/4", "0 bars", "x bars", "nan", "inf", "NaN", "Infinity", "-1"})
  {
    CAPTURE(q);
    CHECK(starts(QStringLiteral("quantize %1 threw: Editor.setQuantization").arg(q)));
  }
  CHECK(starts("launch quantize threw: Editor.launch"));
  CHECK(l.contains("rate 2 Bars = 0.500"));
  CHECK(l.contains("rate  3 / 4  = 1.333"));
  CHECK(l.contains("rate bar = 1.000"));
  CHECK(l.contains("rate now = 0.000"));
  CHECK(l.contains("rate 2.5 = 2.500"));
  CHECK(l.contains("rate 4 = 4.000"));
  CHECK(starts("group 1000 threw: Editor.setExclusiveGroup"));
  CHECK(l.contains("group 999"));
  CHECK(starts("tempo NaN threw: Editor.setTempo"));
  for(const char* what :
      {"itself", "root", "text", "and at", "and quantize", "and legato"})
  {
    CAPTURE(what);
    CHECK(starts(QStringLiteral("after %1 threw: Editor.launch: after").arg(what)));
  }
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
const char* pending_launch_script = R"JS(
Score.handles = true;
const out = (s) => console.log("PEND " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const running = {};
const box = (name, y) => {
  const b = Score.createBox(sc, "1s", "8s", y, {startPoint: true, trigger: true});
  Score.setName(b, name);
  Score.observe(b, "executing", e => { running[name] = e; });
  return b;
};
const a = box("a", 0.1), b = box("b", 0.3), c = box("c", 0.5), d = box("d", 0.7);
const e = box("e", 0.8), f = box("f", 0.9);
Score.setScriptable(f, true);
// The last launch of an interval counts, and a stop or a cancel forgets it
Score.launch(a, {at: 60000});
Score.launch(a, {quantize: "now"});
Score.launch(b, {quantize: "now"});
Score.cancel(b);
Score.launch(c, {quantize: "now"});
Score.stop(c, {quantize: "now"});
Score.launch(d, {quantize: "now"});
Score.launch(d, {at: 60000});
Score.launch(e, {quantize: "now"});
Score.stop(e);
Score.launch(f, {quantize: "now"});
Device.write("score:/intervals/f/stop", true);
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 900 }", Score);
t.triggered.connect(() => {
  out("playing " + ["a", "b", "c", "d", "e", "f"].filter(n => running[n]).join(","));
  out("END");
  Score.stop().then(() => Qt.exit(0));
});
t.start();
)JS";

const char* waiting_play_script = R"JS(
Score.handles = true;
const out = (s) => console.log("WAIT " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const lead = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.5), "1s", 0.5);
const outer = Score.createIntervalAfter(lead.endState, "20s", 0.5);
const inner = Score.createProcess(outer, "Scenario", "");
const late = Score.createBox(inner, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
Score.setName(late, "late");
Score.setScriptable(late, true);
let running = false;
let ended = false;
const end = () => {
  if(ended)
    return;
  ended = true;
  out("after " + running);
  out("END");
  Score.stop().then(() => Qt.exit(0));
};
Score.observe(late, "executing", e => {
  if(ended)
    return;
  running = e;
  if(e)
    end();
});
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Device.write("score:/intervals/late/play", true);
// The document plays, the scenario of the box does not yet.
after(500, () => {
  out("before " + Score.isPlaying() + " " + running);
  %STOP%;
});
after(%LIMIT%, end);
)JS";

const char* nested_runs_script = R"JS(
Score.handles = true;
const out = (s) => console.log("RUNS " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const outer = Score.createBox(sc, "1s", "20s", 0.5, {startPoint: true, trigger: true});
const inner = Score.createProcess(outer, "Scenario", "");
const clip = Score.createIntervalAfter(Score.createState(Score.startEvent(inner), 0.2), "10s", 0.2);
const seen = [];
Score.observe(clip, "runs", r => { seen.push(r); });
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Score.launch(outer, {quantize: "now"});
after(700, () => { Score.stop(outer, {quantize: "now"}); });
after(1100, () => { Score.launch(outer, {quantize: "now"}); });
after(1800, () => { Score.stop(outer, {quantize: "now"}); });
after(2200, () => { Score.launch(outer, {quantize: "now"}); });
after(2900, () => {
  out("seen " + seen.join(","));
  out("END");
  Score.stop().then(() => Qt.exit(0));
});
)JS";

Run runNamed(const QString& script, const QString& marker)
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("script.js");
  writeFile(path, script.toUtf8());
  return run(dir, path, marker, false);
}
}

TEST_CASE(
    "The last request for an interval counts while the document starts",
    "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  const auto r = runNamed(pending_launch_script, "PEND END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  CHECK(lines(r.log, "PEND ").contains("playing a"));
}

TEST_CASE(
    "A stop of an interval drops a play waiting for its scenario",
    "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  const std::string stop = GENERATE(
      as<std::string>{}, "", "Device.write('score:/intervals/late/stop', true)",
      "Score.stop(late)", "Score.stop(late, {quantize: 'now'})", "Score.cancel(late)");
  CAPTURE(stop);
  const auto r = runNamed(
      QString{waiting_play_script}
          .replace("%STOP%", QString::fromStdString(stop))
          .replace("%LIMIT%", stop.empty() ? "10000" : "2000"),
      "WAIT END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "WAIT ");
  CHECK(l.contains("before true false"));
  CHECK(l.contains(stop.empty() ? "after true" : "after false"));
}

TEST_CASE(
    "The runs of an interval add up when its scenario starts again", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  const auto r = runNamed(nested_runs_script, "RUNS END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "RUNS ");
  REQUIRE(l.size() >= 1);
  CHECK(l.value(0).endsWith("1,2,3"));
}

namespace
{
// The document is stopped while a play waits for the scenario of its interval,
// then plays again at once, within the time a play waits.
const char* restart_waiting_script = R"JS(
Score.handles = true;
const out = (s) => console.log("RST " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const lead = Score.createIntervalAfter(Score.createState(Score.startEvent(sc), 0.5), "1500ms", 0.5);
const outer = Score.createIntervalAfter(lead.endState, "20s", 0.5);
const inner = Score.createProcess(outer, "Scenario", "");
const late = Score.createBox(inner, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
Score.setName(late, "late");
Score.setScriptable(late, true);
const state = () => "outer " + Device.read("score:/intervals/outer/running")
                    + " late " + Device.read("score:/intervals/late/running");
Score.setName(outer, "outer");
Score.setScriptable(outer, true);
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};

Device.write("score:/intervals/late/play", true);
after(600, () => {
  out("waits " + Score.isPlaying() + " " + state());
  Score.stop().then(() => {
    Score.play();
    after(2300, () => {
      out("restarted " + state());
      Score.stop().then(() => {
        Device.write("score:/intervals/late/play", true);
        after(2300, () => {
          out("asked again " + state());
          out("END");
          Score.stop().then(() => Qt.exit(0));
        });
      });
    });
  });
});
)JS";

const char* restart_pending_script = R"JS(
Score.handles = true;
const out = (s) => console.log("RSP " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const a = Score.createBox(sc, "5s", "8s", 0.2, {startPoint: true, trigger: true});
let running = false;
Score.observe(a, "executing", e => { running = e; });
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};

Score.launch(a, {quantize: "now"});
Score.stop();
Score.play();
after(900, () => {
  out("restarted " + Score.isPlaying() + " " + running);
  Score.stop().then(() => {
    Score.launch(a, {quantize: "now"});
    after(700, () => {
      out("asked again " + running);
      Score.stop().then(() => {
        Score.saveAs("%SAVEPATH%");
        // The document is left before its launch is carried out.
        Score.launch(a, {quantize: "now"});
        Score.load("%SAVEPATH%");
        after(700, () => {
          out("other document " + Score.isPlaying());
          out("END");
          Qt.exit(0);
        });
      });
    });
  });
});
)JS";

const char* launch_after_script = R"JS(
Score.handles = true;
const out = (s) => console.log("AFT " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const running = {};
const box = (name, duration, y) => {
  const b = Score.createBox(sc, "20s", duration, y, {startPoint: true, trigger: true});
  Score.setName(b, name);
  Score.observe(b, "executing", e => { running[name] = e; });
  return b;
};
const a = box("a", "1s", 0.1), b = box("b", "10s", 0.3);
const c = box("c", "1s", 0.5), d = box("d", "10s", 0.7);
const after = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};

const playing = () => ["a", "b", "c", "d"].filter(n => running[n]).join(",");
Score.launch(a, {quantize: "now"});
Score.launch(b, {after: a});
Score.launch(c, {quantize: "now"});
Score.launch(d, {after: c});
after(500, () => { out("first " + playing()); Score.stop(c, {quantize: "now"}); });
after(2000, () => {
  out("then " + playing());
  out("END");
  Score.stop().then(() => Qt.exit(0));
});
)JS";
}

TEST_CASE(
    "A stop of the document drops a play waiting for its scenario", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  const auto r = runNamed(restart_waiting_script, "RST END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "RST ");
  CHECK(l.contains("waits true outer false late false"));
  CHECK(l.contains("restarted outer true late false"));
  CHECK(l.contains("asked again outer true late true"));
}

TEST_CASE(
    "A stop of the document drops a launch waiting for its start", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto r = runNamed(
      QString{restart_pending_script}.replace("%SAVEPATH%", dir.filePath("a.score")),
      "RSP END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "RSP ");
  CHECK(l.contains("restarted true false"));
  CHECK(l.contains("asked again true"));
  CHECK(l.contains("other document false"));
}

TEST_CASE("A launch after an interval starts when it ends", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  const auto r = runNamed(launch_after_script, "AFT END");
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "AFT ");
  CHECK(l.contains("first a,c"));
  // Stopped before its end, c starts nothing
  CHECK(l.contains("then b"));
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
  const auto after = l.filter("after root ");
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
    const auto after = l.filter("after A ");
    REQUIRE(after.size() == 1);
    // In milliseconds, from the fourth second.
    const double aPosition = after[0].mid(QStringLiteral("after A ").size()).toDouble();
    CHECK(aPosition > 4000.);
    CHECK(aPosition < 6000.);
  }
}

namespace
{
const char* scenes_script = R"JS(
Score.handles = true;
const out = (s) => console.log("B8 " + s);
const root = Score.rootInterval();
const proc = Score.createProcess(root, "Smooth", "");
const inlet = proc.inlets.find(p => p.name === "Amount");
Score.addScene(root, "Verse");
out("index " + Score.addScene(root, "Chorus"));
Score.addScene(root, "Bridge");
Score.setScene(root, "Bridge", {name: "Outro"});
Score.moveScene(root, "Outro", 0);
out("order " + Score.scenes(root).map(s => s.name).join(","));
Score.removeScene(root, 0);
out("left " + Score.scenes(root).map(s => s.name).join(","));
Score.undo();
out("undone " + Score.scenes(root).map(s => s.name).join(","));
Score.redo();
Score.addSceneMarker(root, "Chorus", 4000);
Score.addSceneMarker(root, "Verse", 1000);
out("markers " + JSON.stringify(Score.sceneMarkers(root)));
Score.removeSceneMarker(root, 1000);
Score.removeSceneMarker(root, 4000);
out("no marker " + JSON.stringify(Score.sceneMarkers(root)));
try { Score.removeSceneMarker(root, 4000); } catch(e) { out("missing " + e.message); }
Score.setScene(root, "Chorus", {messages: [{address: "dev:/foo", value: 3}]});
out("messages " + JSON.stringify(Score.scenes(root)[1].messages));
Score.setScene(root, "Chorus", {trigger: "{ %dev:/foo% > 0.5 }"});
out("trigger " + Score.scenes(root).map(s => s.trigger).join("|"));
Score.undo();
out("trigger undone " + Score.scenes(root).map(s => s.trigger).join("|"));
Score.redo();
try { Score.setScene(root, "Chorus", {trigger: "{ nothing"}); } catch(e) { out("wrong " + e.message); }
Score.setScene(root, "Chorus", {trigger: null});
out("trigger removed " + Score.scenes(root).map(s => s.trigger).join("|"));
Score.followScene(inlet, {Verse: 0.25, Chorus: 0.75});
out("follow " + JSON.stringify(Score.sceneValues(inlet)));
Score.unfollowScene(inlet);
out("unfollow " + JSON.stringify(Score.sceneValues(inlet)));
Score.followScene(inlet, [0.25, 0.75]);
out("follow " + JSON.stringify(Score.sceneValues(inlet)));
try { Score.launchScene(root, "Nowhere"); } catch(e) { out("refused " + e.message); }
let undo = -1;
const stop = Score.onSceneChanged(root, (scene, previous) => out("scene " + scene + " after " + previous));
const moveTo = (to) => {
  try { Score.launchScene(root, "Verse", {quantization: "now", moveTo: to}); out("went " + to); }
  catch(e) { out("stays: " + e.message); }
};
const steps = [
  () => { undo = Score.undoIndex ? Score.undoIndex() : 0; Score.play(); },
  () => { Score.launchScene(root, "Verse", {quantization: "now"}); },
  () => { out("current " + Score.currentScene(root)); Score.nextScene(root, {quantization: "now"}); },
  () => { out("current " + Score.currentScene(root)); Score.launchScene(root, 1, {quantization: "8 bars"}); },
  () => { out("pending " + Score.pendingScene(root)); Score.previousScene(root, {quantization: "now"}); },
  () => { stop(); Score.launchScene(root, 1, {quantization: "now"}); },
  () => { out("free " + Score.scenesHeld(root)); Score.holdScenes(root, true); },
  () => { out("held " + Score.scenesHeld(root)); Score.backToTimeline(root); },
  () => { out("back " + Score.scenesHeld(root)); },
  () => { out("last " + Score.currentScene(root)); Score.undo(); out("undo " + JSON.stringify(Score.sceneValues(inlet))); },
  () => { Score.addSceneMarker(root, "Verse", 20000); moveTo("previous"); moveTo("elsewhere"); moveTo("next"); },
  () => { out("moved " + Score.currentScene(root)); moveTo("next"); moveTo("previous"); out("END"); }
];
let i = 0;
const timer = Qt.createQmlObject("import QtQuick; Timer { interval: 500; repeat: true }", Score);
timer.triggered.connect(() => { if(i < steps.length) steps[i++](); });
timer.start();
)JS";
}

TEST_CASE("Scenes edited, followed and launched from the console", "[integration][js][scenes]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto script = dir.filePath("scenes.js");
  writeFile(script, scenes_script);
  const auto r = run(dir, script, "B8 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B8 ");
  CHECK(l.contains("index 1"));
  CHECK(l.contains("free false"));
  CHECK(l.contains("held true"));
  CHECK(l.contains("back false"));
  CHECK(l.contains("order Outro,Verse,Chorus"));
  CHECK(l.contains("left Verse,Chorus"));
  CHECK(l.contains("undone Outro,Verse,Chorus"));
  CHECK(l.contains(
      "markers [{\"scene\":\"Verse\",\"time\":1000},{\"scene\":\"Chorus\",\"time\":4000}]"));
  CHECK(l.contains("no marker []"));
  CHECK(l.contains("missing Editor.removeSceneMarker: no scene marker at 4000"));
  CHECK(l.contains(R"(messages [{"address":"dev:/foo","value":3}])"));
  CHECK(l.filter("trigger | { %dev:/foo% > 0.5 }").size() == 1);
  CHECK(l.contains("trigger undone |"));
  CHECK(l.filter("wrong Editor.setScene: cannot parse").size() == 1);
  CHECK(l.contains("trigger removed |"));
  CHECK(l.count(R"(follow {"Chorus":0.75,"Verse":0.25})") == 2);
  CHECK(l.contains("unfollow undefined"));
  CHECK_FALSE(l.filter("refused ").isEmpty());
  CHECK(
      startingWith(l, QLatin1String{"scene "})
      == QStringList{
          "scene Verse after undefined", "scene Chorus after Verse",
          "scene Verse after Chorus"});
  CHECK(startingWith(l, QLatin1String{"current "}) == QStringList{"current Verse", "current Chorus"});
  CHECK(l.contains("pending Chorus"));
  CHECK(l.contains("last Chorus"));
  // The last step was the table: playing added none
  CHECK(l.contains("undo undefined"));
  // To the marker at 20 s: it is before what plays then
  CHECK(startingWith(l, QLatin1String{"went "}) == QStringList{"went next", "went previous"});
  const auto stays = startingWith(l, QLatin1String{"stays: "});
  REQUIRE(stays.size() == 3);
  CHECK(stays[1].contains("moveTo is first, previous, next or nearest"));
  CHECK(stays[2].contains("no such marker of \"Verse\""));
  CHECK(l.contains("moved Verse"));
}
