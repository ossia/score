// Self, the document as an execution script reads it: the tree of what
// plays, walked from the script's own process, its values and events, and
// what the script asks of it (launches, stops, triggers, speeds, controls).
// The tree follows the edits made while the document plays.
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

//! Without the "(file:line)" the GUI's message pattern appends
QString withoutLocation(QString s)
{
  const auto open = s.lastIndexOf('(');
  if(open < 0 || !s.endsWith(')'))
    return s.trimmed();
  const auto inside = QStringView{s}.sliced(open + 1).chopped(1);
  const auto colon = inside.lastIndexOf(':');
  bool line{};
  if(colon >= 0)
    inside.sliced(colon + 1).toInt(&line);
  if(line)
    s.truncate(open);
  return s.trimmed();
}

//! The lines of the log carrying `prefix`, without it
QStringList lines(const QString& log, const QString& prefix)
{
  QStringList res;
  for(const auto& line : log.split('\n'))
    if(auto i = line.indexOf(prefix); i >= 0)
      res.push_back(withoutLocation(line.mid(i + prefix.size())));
  return res;
}

QStringList startingWith(const QStringList& l, const QString& prefix)
{
  QStringList res;
  for(const auto& line : l)
    if(line.startsWith(prefix))
      res.push_back(line);
  return res;
}
}

namespace
{
// A Javascript process hosting a Scenario drives it from tick: launch, events,
// state, stop with finish.
const char* host_exec = R"QML(import Score
Script {
  property bool launched: false
  property bool finished: false
  property double last: 0
  tick: function(token, state) {
    if(!Self.exists)
      return;
    const sc = Self.child("clips");
    if(!launched) {
      launched = true;
      console.log("B5 scenario " + sc.intervals.length + " "
        + sc.intervals.map(i => i.name).sort().join(","));
      sc.launch("clip", { quantize: "now" });
    }
    const clip = sc.child("clip");
    for(const ev of sc.events) {
      console.log("B5 event " + ev.interval + " " + ev.kind + " " + ev.runs);
      if(ev.interval === "after" && ev.kind === "started")
        console.log("B5 clip left at " + (last > 300 && last < 1000) + " " + last);
    }
    if(clip.running)
      last = clip.position;
    if(clip.running && clip.position > 300 && !finished) {
      finished = true;
      clip.stop({ mode: "finish", quantize: "now" });
    }
  }
}
)QML";

const char* host_script = R"JS(
Score.handles = true;
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const sc = Score.createProcess(js, "Scenario", "");
Score.setName(sc, "clips");
const clip = Score.createBox(sc, "1s", "2s", 0.2, {startPoint: true, trigger: true});
Score.setName(clip, "clip");
const after = Score.createIntervalAfter(clip.endState, "1s", 0.2);
Score.setName(after, "after");
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 2500 }", Score);
t.triggered.connect(function() { console.log("B5 END"); });
t.start();
)JS";
}

TEST_CASE("An execution script launches and finishes the intervals of its hosted Scenario", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), host_exec);
  const auto script = dir.filePath("host.js");
  writeFile(script, QString::fromUtf8(host_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "B5 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B5 ");
  CHECK(l.contains("scenario 2 after,clip"));
  CHECK(l.contains("event clip started 1"));
  CHECK(l.contains("event clip ended 1"));
  CHECK(l.contains("event after started 1"));
  CHECK(l.indexOf("event clip ended 1") < l.indexOf("event after started 1"));
  // Long before the 2 s it lasts
  CHECK(startingWith(l, "clip left at true ").size() == 1);
}

namespace
{
// A script walks the document up and down from Self and acts on what it finds.
const char* tree_host = R"QML(import Score
Script {
  autoStartChildren: false
  property int step: 0
  tick: function(token, state) {
    if(!Self.exists)
      return;
    const out = (s) => console.log("B9 " + s);
    const clips = Self.child("clips");
    const tone = Self.child("tone");
    const fx = Self.child("fx");
    const box = Self.parent;
    const root = box.parent.parent;
    if(step === 0) {
      step = 1;
      out("self " + Self.kind + " " + Self.name);
      out("parents " + box.kind + ":" + box.name + " " + box.parent.kind + " "
          + root.kind + " " + (root.parent === null));
      out("children " + Self.children.map(c => c.kind + ":" + c.name).join(","));
      out("siblings " + box.processes.map(p => p.name).sort().join(","));
      out("before " + tone.running + " " + clips.running + " " + fx.running);
      out("inlets " + fx.child("probe").inlets.map(p => p.name + ":" + p.type + ":" + p.control).join(","));
      tone.start();
      fx.start();
      fx.child("probe").set("x", 0.25);
      fx.child("probe").set("x", 0.5);
      box.child("sib").set("y", 2);
      out("get x " + fx.child("probe").get("x"));
      clips.launch("A", { quantize: "1/4" });
    }
    // What the model reports of the first set arrives later: it does not
    // replace the second.
    if(step >= 1 && step < 3 && fx.child("probe").get("x") !== 0.5)
      out("x read back " + fx.child("probe").get("x"));
    for(const ev of clips.events)
      if(ev.interval === "A" && ev.kind === "started")
        out("A started event " + ev.runs + " " + ev.object.running);
    if(step === 1 && tone.running && tone.position > 1000) {
      step = 2;
      out("tone at " + (tone.position < 1200));
      tone.stop();
    }
    if(step === 2 && !tone.running) {
      step = 3;
      out("tone stopped " + clips.running);
      // At once: the box ends at the start of the buffer.
      clips.stop("A", { quantize: "now" });
    }
    if(step === 3 && !clips.child("A").running) {
      step = 4;
      out("A stopped");
      box.stop({ quantize: "now" });
    }
  }
}
)QML";

const char* tree_probe = R"QML(import Score
Script {
  FloatSlider { id: x; objectName: "x"; min: 0; max: 1; init: 0 }
  property double last: -1
  tick: function(token, state) {
    if(x.value !== last) {
      last = x.value;
      console.log("B9 probe x " + x.value);
    }
  }
}
)QML";

const char* tree_sib = R"QML(import Score
Script {
  FloatSlider { id: y; objectName: "y"; min: 0; max: 10; init: 0 }
  property double last: -1
  tick: function(token, state) {
    if(y.value !== last) {
      last = y.value;
      console.log("B9 sib y " + y.value);
    }
  }
}
)QML";

// Where the box it is in started, in quarters of the document.
const char* tree_marker = R"QML(import Score
Script {
  property bool fresh: true
  tick: function(token, state) {
    if(fresh) {
      fresh = false;
      console.log("B9 A first quarter " + token.musical_start_position.toFixed(4));
    }
  }
  stop: function() { console.log("B9 A marker stop called"); }
}
)QML";

const char* tree_tone = R"QML(import Score
Script {
  property bool ticked: false
  tick: function(token, state) {
    if(!ticked) {
      ticked = true;
      console.log("B9 tone ticked");
    }
  }
  stop: function() { console.log("B9 tone stop called"); }
}
)QML";

const char* tree_script = R"JS(
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "100ms", "30s", 0.3, {startPoint: true});
Score.setName(box, "cue");
const js = Score.createProcess(box, "Javascript", "%DIR%/host.qml");
Score.setName(js, "host");
const sib = Score.createProcess(box, "Javascript", "%DIR%/sib.qml");
Score.setName(sib, "sib");
const clips = Score.createProcess(js, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "100ms", "3s", 0.2, {startPoint: true, trigger: true});
Score.setName(a, "A");
Score.createProcess(a, "Javascript", "%DIR%/marker.qml");
const fx = Score.createProcess(js, "Nodal", "");
Score.setName(fx, "fx");
const probe = Score.createProcess(fx, "Javascript", "%DIR%/probe.qml");
Score.setName(probe, "probe");
const tone = Score.createProcess(js, "Javascript", "%DIR%/tone.qml");
Score.setName(tone, "tone");
Score.observe(tone, "executing", e => console.log("B9 tone executing " + e));
let ended = false;
const end = () => { if(!ended) { ended = true; console.log("B9 END"); } };
Score.observe(box, "executing", e => { if(!e) { console.log("B9 box stopped"); end(); } });
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 12000 }", Score);
t.triggered.connect(end);
t.start();
)JS";
}

TEST_CASE("An execution script walks the document from Self and drives what it finds", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), tree_host);
  writeFile(dir.filePath("probe.qml"), tree_probe);
  writeFile(dir.filePath("sib.qml"), tree_sib);
  writeFile(dir.filePath("tone.qml"), tree_tone);
  writeFile(dir.filePath("marker.qml"), tree_marker);
  const auto script = dir.filePath("tree.js");
  writeFile(script, QString::fromUtf8(tree_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "B9 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B9 ");

  // Up: the box, its scenario, the root interval, nothing above.
  CHECK(l.contains("self Javascript host"));
  CHECK(l.contains("parents Interval:cue Scenario Interval true"));
  // Down: the hosted processes, of any kind; beside: the box's processes.
  CHECK(l.contains("children Scenario:clips,Nodal:fx,Javascript:tone"));
  CHECK(l.contains("siblings host,sib"));
  CHECK(l.contains("inlets x:value:true"));

  // Hosted processes start stopped, and run when the script starts them.
  CHECK(l.contains("before false false false"));
  CHECK(l.contains("tone executing true"));
  CHECK(l.contains("tone ticked"));
  CHECK(l.contains("tone at true"));
  CHECK(l.contains("tone stop called"));
  CHECK(l.contains("tone executing false"));
  CHECK(l.indexOf("tone ticked") < l.indexOf("tone stop called"));
  // A box stopped by a launch request runs the stop of the scripts in it.
  CHECK(l.contains("A stopped"));
  CHECK(l.contains("A marker stop called"));
  CHECK(l.indexOf("A marker stop called") < l.indexOf("box stopped"));

  // Controls two levels down and beside reach their processes.
  CHECK(l.contains("get x 0.5"));
  CHECK_FALSE(r.log.contains("x read back"));
  CHECK(l.contains("probe x 0.5"));
  CHECK(l.contains("sib y 2"));

  // A launch in a hosted scenario that was not running starts it, and lands
  // on a beat of the document (500 ms at 120 BPM).
  CHECK(l.contains("A started event 1 true"));
  const auto first = startingWith(l, "A first quarter ");
  REQUIRE(first.size() == 1);
  const double q = first[0].mid(QStringLiteral("A first quarter ").size()).toDouble();
  INFO("A started at quarter " << q);
  CHECK(q > 0.);
  CHECK(std::abs(q - std::round(q)) < 0.001);
  CHECK(l.contains("tone stopped true"));

  // The script stops the box it is in.
  CHECK(l.contains("box stopped"));
}

namespace
{
// What a hosted process plays is heard where its host plays: a hosted script
// outputs a constant level, a probe listens to the root interval's outlet.
const char* audio_host = R"QML(import Score
Script {
  autoStartChildren: false
  property int ticks: 0
  tick: function(token, state) {
    if(!Self.exists)
      return;
    if(++ticks === 30) {
      console.log("B11 start tone");
      Self.child("tone").start();
    }
  }
}
)QML";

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

const char* audio_script = R"JS(
Score.handles = true;
const root = Score.rootInterval();
const js = Score.createProcess(root, "Javascript", "%DIR%/host.qml");
const tone = Score.createProcess(js, "Javascript", "%DIR%/tone.qml");
Score.setName(tone, "tone");
const probe = Score.createProcess(root, "Javascript", "%DIR%/probe.qml");
console.log("B11 cable " + (Score.createCable(root.outlets[0], probe.inlet("in")) !== null));
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 3000 }", Score);
t.triggered.connect(function() { console.log("B11 END"); });
t.start();
)JS";
}

TEST_CASE("What a hosted process plays is heard where its host plays", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), audio_host);
  writeFile(dir.filePath("tone.qml"), audio_tone);
  writeFile(dir.filePath("probe.qml"), audio_probe);
  const auto script = dir.filePath("audio.js");
  writeFile(script, QString::fromUtf8(audio_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "B11 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B11 ");
  REQUIRE(l.contains("cable true"));
  const int start = l.indexOf("start tone");
  REQUIRE(start >= 0);
  // Silent while the tone is stopped, then its level at the root interval.
  bool silentBefore = false, heardAfter = false;
  for(int i = 0; i < l.size(); i++)
  {
    if(!l[i].startsWith("peak "))
      continue;
    const double peak = l[i].mid(5).toDouble();
    if(i < start && peak == 0.)
      silentBefore = true;
    if(i > start && peak > 0.49)
      heardAfter = true;
  }
  CHECK(silentBefore);
  CHECK(heardAfter);
}

namespace
{
// The tree a script reads is rebuilt after an edit made during a second play:
// each play has its own execution context.
const char* replay_host = R"QML(import Score
Script {
  property string last: ""
  tick: function(token, state) {
    if(!Self.exists)
      return;
    const names = Self.children.map(c => c.name).join(",");
    if(names !== last) {
      last = names;
      console.log("B10 children " + names);
    }
  }
}
)QML";

const char* replay_script = R"JS(
Score.handles = true;
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const child = Score.createProcess(js, "Scenario", "");
Score.setName(child, "first");
const wait = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Score.play();
wait(800, () => Score.stop().then(() => {
  console.log("B10 stopped");
  Score.play();
  wait(800, () => {
    Score.setName(child, "renamed");
    wait(800, () => console.log("B10 END"));
  });
}));
)JS";
}

TEST_CASE("The tree a script reads follows edits made during a second play", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), replay_host);
  const auto script = dir.filePath("replay.js");
  writeFile(script, QString::fromUtf8(replay_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "B10 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "B10 ");
  CHECK(l.contains("children first"));
  CHECK(l.contains("stopped"));
  CHECK(l.contains("children renamed"));
  CHECK(l.indexOf("stopped") < l.indexOf("children renamed"));
}

namespace
{
//! A 16-bit mono WAV of `seconds` of silence at 44.1 kHz.
QByteArray wav(double seconds)
{
  const quint32 rate = 44100, frames = quint32(seconds * rate), bytes = frames * 2;
  QByteArray out;
  const auto u32 = [&](quint32 v) { for(int i = 0; i < 4; i++) out.append(char(v >> (8 * i))); };
  const auto u16 = [&](quint16 v) { out.append(char(v)); out.append(char(v >> 8)); };
  out.append("RIFF"); u32(36 + bytes); out.append("WAVEfmt "); u32(16);
  u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
  out.append("data"); u32(bytes);
  out.append(QByteArray(bytes, 0));
  return out;
}

//! `frames` 16x16 frames at 25 fps, as YUV4MPEG2: raw video libav reads
//! without any encoder.
QByteArray y4m(int frames)
{
  QByteArray out{"YUV4MPEG2 W16 H16 F25:1 Ip A1:1 C420jpeg\n"};
  for(int i = 0; i < frames; i++)
  {
    out.append("FRAME\n");
    out.append(QByteArray(16 * 16 * 3 / 2, char(16 + i)));
  }
  return out;
}

const char* media_reader = R"QML(import Score
Script {
  property bool done: false
  tick: function(token, state) {
    // The tree comes a few buffers after the start.
    if(done || !Self.exists)
      return;
    done = true;
    const box = Self.parent;
    for(const p of box.processes)
      console.log("MEDIA self " + p.kind + " " + Math.round(p.contentDuration));
    console.log("MEDIA self box " + Math.round(box.contentDuration));
    console.log("MEDIA END");
  }
}
)QML";

const char* media_script = R"JS(
const out = (s) => console.log("MEDIA " + s);
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "10s", 0.3, {startPoint: true});
const snd = Score.createProcess(box, "Sound file", "%DIR%/tone.wav");
const vid = Score.createProcess(box, "Video", "%DIR%/clip.y4m");
const auto_ = Score.createProcess(box, "Javascript", "%DIR%/reader.qml");
out("sound " + Math.round(snd.contentDuration));
out("video " + Math.round(vid.contentDuration));
out("script " + Math.round(auto_.contentDuration));
out("box " + Math.round(box.contentDuration));
// What a launcher does with it: the box as long as its sound.
Score.setDuration(box, snd.contentDuration);
out("box duration " + Math.round(box.duration));
Score.play();
)JS";
}

TEST_CASE("Scripts read how long the sound and video files of processes play", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("tone.wav"), wav(3.));
  writeFile(dir.filePath("clip.y4m"), y4m(50));
  writeFile(dir.filePath("reader.qml"), media_reader);
  const auto script = dir.filePath("media.js");
  writeFile(script, QString::fromUtf8(media_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "MEDIA END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "MEDIA ");

  // From the console, through handles.
  CHECK(l.contains("sound 3000"));
  CHECK(l.contains("video 2000"));
  CHECK(l.contains("script 0"));
  CHECK(l.contains("box 3000"));
  CHECK(l.contains("box duration 3000"));

  // From an execution script, through Self.
  CHECK(l.contains("self Sound file 3000"));
  CHECK(l.contains("self Video 2000"));
  CHECK(l.contains("self box 3000"));
}

namespace
{
const char* hosted_launch_host = R"QML(import Score
Script {
  autoStartChildren: false
  property bool restarted: false
  property bool stopped: false
  tick: function(token, state) {
    if(!Self.exists)
      return;
    const clips = Self.child("clips");
    if(!clips)
      return;
    for(const ev of clips.events) {
      console.log("LAUNCH host " + ev.interval + " " + ev.kind);
      // Stopped and launched again in one tick: the launch is kept.
      if(ev.interval === "A" && ev.kind === "started" && !restarted) {
        restarted = true;
        clips.stop();
        clips.launch("C", {quantize: "now"});
      }
    }
    // Stopping the scenario reports the stop of what played in it. C plays
    // a while first, so that the GUI sees it play.
    const c = clips.child("C");
    if(restarted && !stopped && c && c.running && c.position > 300) {
      stopped = true;
      clips.stop();
    }
  }
}
)QML";

const char* hosted_launch_script = R"JS(
Score.handles = true;
const out = (s) => console.log("LAUNCH " + s);
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "30s", 0.2, {startPoint: true});
const host = Score.createProcess(box, "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(host, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "0ms", "10s", 0.2, {startPoint: true, trigger: true});
Score.setName(a, "A");
const b = Score.createBox(clips, "0ms", "10s", 0.5, {startPoint: true, trigger: true});
Score.setName(b, "B");
const c = Score.createBox(clips, "0ms", "10s", 0.8, {startPoint: true, trigger: true});
Score.setName(c, "C");
for(const [n, itv] of [["A", a], ["B", b], ["C", c]]) {
  Score.observe(itv, "runs", r => out(n + " runs " + r));
  Score.observe(itv, "executing", e => out(n + " executing " + e));
}
Score.play();
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
later(600, () => {
  // Through the Editor, not Self: the hosted scenario has to start too.
  Score.launch(a, {quantize: "now"});
  // A launch cancelled before its grid point leaves nothing behind.
  Score.launch(b, {quantize: "2 bars"});
  Score.cancel(b);
});
later(2200, () => out("END"));
)JS";
}

TEST_CASE("Launches from the Editor play in hosted scenarios, and only what plays counts", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), hosted_launch_host);
  const auto script = dir.filePath("launch.js");
  writeFile(script, QString::fromUtf8(hosted_launch_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "LAUNCH END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "LAUNCH ");

  CHECK(l.contains("host A started"));
  CHECK(l.contains("host C started"));
  CHECK(l.contains("host C stopped"));
  CHECK(l.contains("C executing true"));
  CHECK(l.contains("A runs 1"));
  CHECK_FALSE(l.contains("host B started"));
  CHECK_FALSE(l.contains("B executing true"));
  CHECK_FALSE(l.contains("B runs 1"));
}

namespace
{
const char* self_start_qml = R"QML(import Score
Script {
  start: function() {
    console.log("SELFSTART exists " + Self.exists + " parent " + (Self.parent ? Self.parent.kind : "none"));
    console.log("SELFSTART END");
  }
}
)QML";

const char* self_start_script = R"JS(
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "10s", 0.2, {startPoint: true});
Score.createProcess(box, "Javascript", "%DIR%/start.qml");
Score.play();
)JS";
}

TEST_CASE("Self is there when a script starts", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("start.qml"), self_start_qml);
  const auto script = dir.filePath("start.js");
  writeFile(script, QString::fromUtf8(self_start_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "SELFSTART END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "SELFSTART ");
  CHECK(l.contains("exists true parent Interval"));
}

namespace
{
// A script made while the document plays: its interval starts it on the next
// buffer, before the GUI thread got to build the tree that lists it.
const char* late_self_qml = R"QML(import Score
Script {
  property bool first: true
  start: function() {
    console.log("LATESELF start " + Self.exists + " " + (Self.parent ? Self.parent.name : "none")
                + " " + Self.children.length);
  }
  tick: function(token, state) {
    if(first) {
      first = false;
      console.log("LATESELF tick " + Self.exists + " " + Self.name);
    }
  }
}
)QML";

const char* late_self_script = R"JS(
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "60s", 0.2, {startPoint: true});
Score.setName(box, "cue");
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
// The execution runs many buffers while the GUI thread is kept here.
const busy = (ms) => { const t0 = Date.now(); while(Date.now() - t0 < ms) { } };
Score.play();
later(600, () => {
  const js = Score.createProcess(box, "Javascript", "%DIR%/late.qml");
  busy(300);
  console.log("LATESELF created");
  later(400, () => {
    Score.setName(js, "late");
    later(300, () => {
      Score.remove(js);
      busy(300);
      console.log("LATESELF removed");
      later(300, () => {
        Score.undo();
        busy(300);
        console.log("LATESELF restored");
        later(500, () => console.log("LATESELF END"));
      });
    });
  });
});
)JS";
}

TEST_CASE("A script made while the document plays has Self from its start", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("late.qml"), late_self_qml);
  const auto script = dir.filePath("late.js");
  writeFile(script, QString::fromUtf8(late_self_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "LATESELF END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "LATESELF ");
  INFO(l.join("\n").toStdString());

  // Created, then restored by the undo of its removal: each time its start
  // and first tick read the document.
  CHECK(l.count("start true cue 0") == 2);
  CHECK(startingWith(l, "start false").isEmpty());
  CHECK(startingWith(l, "tick false").isEmpty());
  CHECK(startingWith(l, "tick true").size() == 2);
}

namespace
{
// What a sibling's value outlet last produced is read through Self, and stays
// what is read when an edit makes a new tree.
const char* outlet_src_qml = R"QML(import Score
Script {
  ValueOutlet { id: vout; objectName: "vout" }
  property int n: 0
  tick: function(token, state) {
    if(n++ < 20)
      vout.value = 7;
  }
}
)QML";

const char* outlet_reader_qml = R"QML(import Score
Script {
  ValueInlet { id: vin; objectName: "in" }
  property string last: "none"
  property string box: ""
  tick: function(token, state) {
    const v = String(Self.parent.child("src").get("vout"));
    if(Self.parent.name !== box) {
      box = Self.parent.name;
      console.log("OUTKEEP in " + box + " reads " + v);
    }
    if(v !== last) {
      last = v;
      console.log("OUTKEEP value " + v);
    }
  }
}
)QML";

const char* outlet_keep_script = R"JS(
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "60s", 0.2, {startPoint: true});
const src = Score.createProcess(box, "Javascript", "%DIR%/src.qml");
Score.setName(src, "src");
const reader = Score.createProcess(box, "Javascript", "%DIR%/reader.qml");
// The source runs before its reader.
console.log("OUTKEEP cable " + (Score.createCable(src.outlet("vout"), reader.inlet("in")) !== null));
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Score.play();
later(1500, () => {
  console.log("OUTKEEP edit");
  Score.setName(box, "renamed");
  later(700, () => console.log("OUTKEEP END"));
});
)JS";
}

TEST_CASE("A sibling's value outlet read through Self keeps its last value across an edit", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("src.qml"), outlet_src_qml);
  writeFile(dir.filePath("reader.qml"), outlet_reader_qml);
  const auto script = dir.filePath("outlet.js");
  writeFile(script, QString::fromUtf8(outlet_keep_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "OUTKEEP END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "OUTKEEP ");
  INFO(l.join("\n").toStdString());
  REQUIRE(l.contains("cable true"));
  const int edit = l.indexOf("edit");
  REQUIRE(edit >= 0);
  CHECK(l.indexOf("value 7") >= 0);
  CHECK(l.indexOf("value 7") < edit);
  // Read again after the edit: the value is still the last one.
  CHECK(l.mid(edit + 1).contains("in renamed reads 7"));
  CHECK(startingWith(l.mid(edit + 1), "value ").isEmpty());
}

namespace
{
const char* events_host_qml = R"QML(import Score
Script {
  tick: function(token, state) {
    for(const ev of Self.child("clips").events)
      console.log("EVENTS " + ev.interval + " " + ev.kind + " " + ev.runs);
  }
}
)QML";

const char* events_script = R"JS(
Score.handles = true;
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(js, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "0ms", "30s", 0.2, {startPoint: true});
Score.setName(a, "A");
const later = (ms, f) => {
  const t = Qt.createQmlObject("import QtQuick; Timer { interval: " + ms + " }", Score);
  t.triggered.connect(f);
  t.start();
};
Score.play();
later(800, () => {
  // Made and launched in one go: it starts while the tree that lists it is
  // still to be built.
  const b = Score.createBox(clips, "40s", "30s", 0.6, {startPoint: true, trigger: true});
  Score.setName(b, "B");
  Score.launch(b, {quantize: "now"});
  const t0 = Date.now();
  while(Date.now() - t0 < 50) { }
  console.log("EVENTS launched");
  later(600, () => console.log("EVENTS END"));
});
)JS";
}

TEST_CASE("A script is given the events of what starts with a scenario and of what was just made", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), events_host_qml);
  const auto script = dir.filePath("events.js");
  writeFile(script, QString::fromUtf8(events_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "EVENTS END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "EVENTS ");
  INFO(l.join("\n").toStdString());
  // The box that starts with the scenario, in the script's first buffer.
  CHECK(l.count("A started 1") == 1);
  // The box launched before the script's tree listed it.
  CHECK(l.count("B started 1") == 1);
  CHECK(l.indexOf("launched") < l.indexOf("B started 1"));
}

namespace
{
// An inlet and an outlet with the same name and the same index.
const char* sides_src_qml = R"QML(import Score
Script {
  FloatSlider { objectName: "v"; min: 0; max: 1; init: 0.25 }
  ValueOutlet { id: vout; objectName: "v" }
  tick: function(token, state) { vout.value = 9; }
}
)QML";

const char* sides_reader_qml = R"QML(import Score
Script {
  ValueInlet { objectName: "in" }
  property bool done: false
  tick: function(token, state) {
    const src = Self.parent.child("src");
    if(done || src.get({outlet: 0}) !== 9)
      return;
    done = true;
    const out = (s) => console.log("SIDES " + s);
    out("plain " + src.get("v") + " " + src.get(0));
    out("outlet " + src.get({outlet: "v"}) + " " + src.get({outlet: 0}));
    out("inlet " + src.get({inlet: "v"}) + " " + src.get({inlet: 0}));
    out("entries " + src.get(src.inlets[0]) + " " + src.get(src.outlets[0]));
    out("entry " + JSON.stringify(src.outlets[0]));
    out("missing " + src.get({outlet: 3}) + " " + src.get({inlet: "nope"}) + " " + src.get({}));
    try { src.set({outlet: 0}, 1); out("set outlet done"); }
    catch(e) { out("set outlet: " + e.message); }
    src.set(src.inlets[0], 0.5);
    out("set " + src.get("v") + " " + src.get({outlet: 0}));
    out("END");
  }
}
)QML";

const char* sides_script = R"JS(
Score.handles = true;
const sc = Score.rootInterval().processes.find(p => p.type === "Scenario");
const box = Score.createBox(sc, "0ms", "60s", 0.2, {startPoint: true});
const src = Score.createProcess(box, "Javascript", "%DIR%/src.qml");
Score.setName(src, "src");
const reader = Score.createProcess(box, "Javascript", "%DIR%/reader.qml");
console.log("SIDES cable " + (Score.createCable(src.outlet("v"), reader.inlet("in")) !== null));
Score.play();
)JS";
}

TEST_CASE("A script reads an outlet that has the name or the index of an inlet", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("src.qml"), sides_src_qml);
  writeFile(dir.filePath("reader.qml"), sides_reader_qml);
  const auto script = dir.filePath("sides.js");
  writeFile(script, QString::fromUtf8(sides_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "SIDES END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "SIDES ");
  INFO(l.join("\n").toStdString());
  REQUIRE(l.contains("cable true"));
  // A bare name or index is the inlet, as it always was.
  CHECK(l.contains("plain 0.25 0.25"));
  CHECK(l.contains("outlet 9 9"));
  CHECK(l.contains("inlet 0.25 0.25"));
  // The entries of inlets and outlets name their port.
  CHECK(l.contains("entries 0.25 9"));
  CHECK(l.contains(R"(entry {"name":"v","type":"value","control":false,"outlet":0})"));
  CHECK(l.contains("missing undefined undefined undefined"));
  CHECK(l.contains("set outlet: set: src has no inlet 0"));
  CHECK(l.contains("set 0.5 9"));
}

namespace
{
const char* options_host_qml = R"QML(import Score
Script {
  autoStartChildren: false
  property int step: 0
  tick: function(token, state) {
    const out = (s) => console.log("OPTIONS " + s);
    const clips = Self.child("clips");
    const a = clips.child("A");
    const attempt = (label, f) => {
      try { f(); out(label + ": done"); }
      catch(e) { out(label + ": " + e.message); }
    };
    if(step === 0) {
      step = 1;
      attempt("after nobody", () => clips.launch("A", {after: "nope"}));
      out("after a refused launch " + clips.running + " " + clips.startPending);
      attempt("legato nobody", () => clips.launch("A", {legatoFrom: "nope"}));
      attempt("misspelt", () => clips.launch("A", {quantise: "bar"}));
      attempt("not an object", () => clips.launch("A", 5));
      attempt("at NaN", () => clips.launch("A", {at: NaN}));
      attempt("at Infinity", () => clips.launch("A", {at: Infinity}));
      attempt("at numeric text", () => clips.launch("A", {at: "500"}));
      attempt("from negative", () => clips.launch("A", {from: -5}));
      attempt("fadeIn NaN", () => clips.launch("A", {fadeIn: NaN}));
      attempt("quantize negative", () => clips.launch("A", {quantize: -1}));
      attempt("quantize NaN", () => clips.launch("A", {quantize: NaN}));
      attempt("quantize text", () => clips.launch("A", {quantize: "soon"}));
      attempt("after and at", () => clips.launch("A", {after: "B", at: 100}));
      attempt("at and quantize", () => clips.launch("A", {at: 100, quantize: "bar"}));
      attempt("from and legato", () => clips.launch("A", {from: 10, legatoFrom: "B"}));
      attempt("start options", () => a.start({quantize: "now", loud: true}));
      attempt("stop fade", () => clips.stop("A", {fadeOut: -1}));
      attempt("stop misspelt", () => clips.stop("A", {when: 1}));
      attempt("stop at and quantize", () => clips.stop("A", {at: 1, quantize: "now"}));
      attempt("hosted options", () => clips.start({from: 10}));
      attempt("quantize Infinity", () => clips.launch("A", {quantize: Infinity}));
      attempt("speed Infinity", () => a.setSpeed(Infinity));
      attempt("speed NaN", () => a.setSpeed(NaN));
      attempt("speed negative", () => a.setSpeed(-1));
      out("after every refusal " + clips.running + " " + clips.startPending);
      return;
    }
    if(step === 1) {
      step = 2;
      out("a buffer later " + clips.running + " " + a.running);
      attempt("launch", () => clips.launch("A", {quantize: "now", from: "1s", fadeIn: "100ms"}));
      return;
    }
    if(step === 2 && a.running) {
      step = 3;
      out("from " + (a.position >= 1000 && a.position < 1500));
      attempt("speed", () => a.setSpeed(2));
      out("speed " + a.speed);
      attempt("speed zero", () => a.setSpeed(0));
      out("speed " + a.speed);
      out("END");
    }
  }
}
)QML";

const char* options_script = R"JS(
Score.handles = true;
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(js, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "100ms", "30s", 0.2, {startPoint: true, trigger: true});
Score.setName(a, "A");
const b = Score.createBox(clips, "100ms", "30s", 0.6, {startPoint: true, trigger: true});
Score.setName(b, "B");
Score.play();
)JS";
}

TEST_CASE("Options a script gives a launch or a stop are checked before anything starts", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), options_host_qml);
  const auto script = dir.filePath("options.js");
  writeFile(script, QString::fromUtf8(options_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "OPTIONS END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "OPTIONS ");
  INFO(l.join("\n").toStdString());
  const auto said = [&](const char* label, const char* message) {
    const auto found = startingWith(l, QLatin1String(label) + QStringLiteral(": "));
    INFO(label << " -> " << found.join(" | ").toStdString());
    return found.size() == 1 && found[0].contains(QLatin1String(message));
  };

  // A launch that is refused leaves the hosted scenario stopped.
  CHECK(said("after nobody", "start: no interval nope to start after in clips"));
  CHECK(l.contains("after a refused launch false false"));
  CHECK(l.contains("after every refusal false false"));
  CHECK(l.contains("a buffer later false false"));

  CHECK(said("legato nobody", "start: no interval nope to start legato from in clips"));
  CHECK(said("misspelt", "start: unknown option quantise; the options are quantize, at, after, fadeIn, from, legatoFrom"));
  CHECK(said("not an object", "start: the options are an object"));
  CHECK(said("at NaN", "start: at is a time in ms"));
  CHECK(said("at Infinity", "start: at is a time in ms"));
  CHECK(said("at numeric text", "start: at is a time in ms"));
  CHECK(said("from negative", "start: from is a time in ms"));
  CHECK(said("fadeIn NaN", "start: fadeIn is a time in ms"));
  CHECK(said("quantize negative", "start: quantize is"));
  CHECK(said("quantize NaN", "start: quantize is"));
  CHECK(said("quantize text", "start: quantize is"));
  CHECK(said("after and at", "start: after says when"));
  CHECK(said("at and quantize", "start: at and quantize both say when"));
  CHECK(said("from and legato", "start: from and legatoFrom both say where"));
  CHECK(said("start options", "start: unknown option loud"));
  CHECK(said("stop fade", "stop: fadeOut is a time in ms"));
  CHECK(said("stop misspelt", "stop: unknown option when; the options are quantize, at, fadeOut, mode"));
  CHECK(said("stop at and quantize", "stop: at and quantize both say when"));
  CHECK(said("hosted options", "start: a hosted process starts at the next buffer"));
  CHECK(said("quantize Infinity", "start: quantize is"));
  CHECK(said("speed Infinity", "setSpeed: the speed is a number, 0 or more"));
  CHECK(said("speed NaN", "setSpeed: the speed is a number, 0 or more"));
  CHECK(said("speed negative", "setSpeed: the speed is a number, 0 or more"));

  // Durations with a unit are times, and a speed set is the speed read.
  CHECK(said("launch", "done"));
  CHECK(l.contains("from true"));
  CHECK(said("speed", "done"));
  CHECK(l.contains("speed 2"));
  CHECK(said("speed zero", "done"));
  CHECK(l.contains("speed 0"));
}

namespace
{
// How far an interval goes in a buffer at the speeds a script gives it.
const char* speed_host_qml = R"QML(import Score
Script {
  autoStartChildren: false
  property int step: 0
  property int ticks: 0
  property double from: 0
  property double normal: 0
  property double twice: 0
  tick: function(token, state) {
    const out = (s) => console.log("SPEED " + s);
    const clips = Self.child("clips");
    const a = clips.child("A");
    if(step === 0) {
      step = 1;
      clips.launch("A", {quantize: "now"});
      return;
    }
    if(!a.running)
      return;
    // The speed set in a buffer applies from the next: one is skipped.
    if(ticks === 1)
      from = a.position;
    if(ticks++ < 21)
      return;
    const perBuffer = (a.position - from) / 20;
    ticks = 0;
    if(step === 1) {
      step = 2;
      normal = perBuffer;
      a.setSpeed(2);
      out("set " + a.speed);
    } else if(step === 2) {
      step = 3;
      twice = perBuffer;
      out("twice " + (twice / normal > 1.9 && twice / normal < 2.1) + " " + twice / normal);
      a.setSpeed(0);
      out("set " + a.speed);
    } else if(step === 3) {
      step = 4;
      out("still " + perBuffer + " " + a.running);
      a.setSpeed(1);
    } else if(step === 4) {
      step = 5;
      out("again " + (Math.abs(perBuffer - normal) < normal / 20));
      out("END");
    }
  }
}
)QML";

const char* speed_script = R"JS(
Score.handles = true;
const js = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/host.qml");
const clips = Score.createProcess(js, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "100ms", "60s", 0.2, {startPoint: true, trigger: true});
Score.setName(a, "A");
Score.play();
)JS";
}

TEST_CASE("A speed a script sets is the speed its interval plays at", "[integration][js][host]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("host.qml"), speed_host_qml);
  const auto script = dir.filePath("speed.js");
  writeFile(script, QString::fromUtf8(speed_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "SPEED END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "SPEED ");
  INFO(l.join("\n").toStdString());
  CHECK(l.contains("set 2"));
  CHECK(startingWith(l, "twice true ").size() == 1);
  CHECK(l.contains("set 0"));
  // At a speed of 0 it plays on, where it is.
  CHECK(l.contains("still 0 true"));
  CHECK(l.contains("again true"));
}

namespace
{
// A script drives a hosted scenario by its syncs and its pending requests.
const char* requests_host_qml = R"QML(import Score
Script {
  autoStartChildren: false
  ValueInlet { objectName: "in" }
  property int step: 0
  property int wait: 0
  property double last: 0
  tick: function(token, state) {
    const out = (s) => console.log("REQUESTS " + s);
    const clips = Self.child("clips");
    const a = clips.child("A");
    const l = clips.child("L");
    for(const ev of clips.events)
      out("event " + ev.interval + " " + ev.kind);
    if(step === 0) {
      step = 1;
      out("syncs " + clips.syncs.filter(s => s.name === "go").map(s => s.name + ":" + s.trigger).join(","));
      out("before " + clips.running + " " + clips.startPending);
      clips.trigger("go");
      out("triggered " + clips.running + " " + clips.startPending);
      try { clips.trigger("nobody"); } catch(e) { out("no sync: " + e.message); }
      try { out("sibling " + Self.parent.child("src").get("vout")); }
      catch(e) { out("sibling: " + e.message); }
    } else if(step === 1 && a.running) {
      step = 2;
      out("A runs " + clips.running + " " + clips.startPending);
      a.stop({quantize: "8 bars"});
      out("stop pending " + a.stopPending);
      a.cancel();
      out("stop cancelled " + a.stopPending);
      l.start({quantize: "8 bars"});
      out("start pending " + l.startPending + " " + l.running);
      clips.cancel("L");
      out("start cancelled " + l.startPending);
    } else if(step === 2 && ++wait === 30) {
      step = 3;
      out("after the cancels " + a.running + " " + l.running);
      l.start({quantize: "now"});
    } else if(step === 3 && l.running && l.position > 450) {
      step = 4;
      wait = 0;
      // Its process loops every 400 ms: the loop being played ends at 800.
      l.stop({quantize: "now", mode: "loopEnd"});
      out("loop end asked " + (l.position < 700) + " " + l.stopPending);
      last = l.position;
    } else if(step === 4 && l.running) {
      last = l.position;
    } else if(step === 4) {
      step = 5;
      // Within a buffer of the end of the loop.
      out("L over " + (last > 700 && last < 815) + " " + last);
    } else if(step === 5 && ++wait === 60) {
      step = 6;
      out("at the end " + a.running + " " + l.running);
      out("END");
    }
  }
}
)QML";

const char* requests_script = R"JS(
Score.handles = true;
const root = Score.rootInterval();
const src = Score.createProcess(root, "Javascript", "%DIR%/src.qml");
Score.setName(src, "src");
const js = Score.createProcess(root, "Javascript", "%DIR%/host.qml");
console.log("REQUESTS cable " + (Score.createCable(src.outlet("vout"), js.inlet("in")) !== null));
const clips = Score.createProcess(js, "Scenario", "");
Score.setName(clips, "clips");
const a = Score.createBox(clips, "100ms", "60s", 0.2, {startPoint: true, trigger: true});
Score.setName(a, "A");
Score.setName(a.startSync, "go");
const l = Score.createBox(clips, "100ms", "60s", 0.6, {startPoint: true, trigger: true});
Score.setName(l, "L");
Score.setLoopDuration(Score.createProcess(l, "Javascript", "%DIR%/src.qml"), 400);
Score.play();
)JS";

void requestsCase(bool parallel)
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  if(parallel)
  {
    // The settings of the application the test starts.
    const auto env = testEnvironment(dir);
    const auto conf = QStringLiteral("config/%1/%2.conf")
                          .arg(
                              env.value("SCORE_CUSTOM_APP_ORGANIZATION_NAME", "ossia"),
                              env.value("SCORE_CUSTOM_APP_APPLICATION_NAME", "score"));
    REQUIRE(QDir{dir.path()}.mkpath(QFileInfo{dir.filePath(conf)}.path()));
    writeFile(dir.filePath(conf), "[score_plugin_engine]\nParallel=true\nThreads=4\n");
  }
  writeFile(dir.filePath("src.qml"), outlet_src_qml);
  writeFile(dir.filePath("host.qml"), requests_host_qml);
  const auto script = dir.filePath("requests.js");
  writeFile(script, QString::fromUtf8(requests_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "REQUESTS END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "REQUESTS ");
  INFO(l.join("\n").toStdString());
  REQUIRE(l.contains("cable true"));

  // A value outlet of a sibling is read where its node wrote it, which
  // nodes running on several threads do not allow.
  if(parallel)
    CHECK(startingWith(l, "sibling: get: vout of src is written on another thread").size() == 1);
  else
    CHECK(l.contains("sibling 7"));

  // A trigger on a sync of a hosted scenario that does not play starts it.
  CHECK(l.contains("syncs go:true"));
  CHECK(l.contains("before false false"));
  CHECK(l.contains("triggered true true"));
  CHECK(l.contains("no sync: trigger: no sync nobody in clips"));
  CHECK(l.contains("A runs true false"));
  CHECK(l.count("event A started") == 1);

  // Requests wait for their date, and are forgotten when cancelled.
  CHECK(l.contains("stop pending true"));
  CHECK(l.contains("stop cancelled false"));
  CHECK(l.contains("start pending true false"));
  CHECK(l.contains("start cancelled false"));
  CHECK(l.contains("after the cancels true false"));
  CHECK(l.count("event A stopped") == 0);

  // A stop at the end of the loop lets the loop being played finish: the
  // interval ends there, it is not cut.
  const int asked = l.indexOf("loop end asked true true");
  REQUIRE(asked >= 0);
  const auto after = l.mid(asked + 1);
  CHECK(startingWith(after, "L over true ").size() == 1);
  CHECK(after.count("event L ended") == 1);
  CHECK(after.count("event L stopped") == 0);
  CHECK(l.contains("at the end true false"));
}
}

TEST_CASE("A script triggers a hosted scenario, cancels its requests and stops at the end of a loop", "[integration][js][host]")
{
  requestsCase(false);
}

TEST_CASE("A script drives a hosted scenario while nodes run on several threads", "[integration][js][host]")
{
  requestsCase(true);
}

namespace
{
const char* early_self = R"QML(import Score
Script {
  property bool once: true
  loadState: function(s) {
    try { Self.start(); } catch(e) { console.log("C18 loadState " + e.message); }
  }
  tick: function(token, state) {
    if(!once)
      return;
    once = false;
    try { uiSend(Self); console.log("C18 uiSend sent"); }
    catch(e) { console.log("C18 uiSend " + e.message); }
    try { Editor.launch(Self.parent); console.log("C18 Editor sent"); }
    catch(e) { console.log("C18 Editor " + e.message); }
    console.log("C18 END");
  }
}
)QML";

const char* early_self_script = R"JS(
Score.handles = true;
Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/early.qml");
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 3000 }", Score);
t.triggered.connect(() => Score.stop().then(() => Qt.exit(0)));
t.start();
)JS";
}

TEST_CASE("Self before the first tick, and objects from Self kept in the execution script", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("early.qml"), early_self);
  const auto script = dir.filePath("early.js");
  writeFile(script, QString::fromUtf8(early_self_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "C18 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "C18 ");

  // loadState runs on the execution thread, before the tree arrives.
  CHECK(l.contains("loadState start: the document reaches Self at the first tick; act from tick, start or later"));
  // Objects from Self do not leave the execution script.
  CHECK_FALSE(l.contains("uiSend sent"));
  CHECK(l.filter("uiSend uiSend: objects from Self").size() == 1);
  CHECK_FALSE(l.contains("Editor sent"));
  CHECK(l.filter("Editor Editor.launch: objects from Self").size() == 1);
}

namespace
{
const char* set_every_tick = R"QML(import Score
Script {
  FloatSlider { objectName: "x"; min: 0; max: 1; init: 0 }
  property int n: 0
  property double last: -1
  property int stale: 0
  tick: function(token, state) {
    if(n > 100)
      return;
    // What it set last tick is what it reads, whatever the model echoes back
    // meanwhile.
    if(last >= 0 && Self.get("x") !== last)
      stale++;
    if(n === 100) {
      console.log("C10 stale " + stale);
      console.log("C10 END");
      n++;
      return;
    }
    // Exact as a float, as the control keeps it.
    last = n / 128;
    Self.set("x", last);
    n++;
  }
}
)QML";

const char* set_every_tick_script = R"JS(
Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/setter.qml");
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 8000 }", Score);
t.triggered.connect(() => Score.stop().then(() => Qt.exit(0)));
t.start();
)JS";
}

// The race the pending sets guard against needs the execution queue drained
// between two edits of one GUI batch, too rare to bring about here: this
// checks what scripts read, not that guard.
TEST_CASE("A control a script sets every tick reads what it set last", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("setter.qml"), set_every_tick);
  const auto script = dir.filePath("setter.js");
  writeFile(script, QString::fromUtf8(set_every_tick_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "C10 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  CHECK(lines(r.log, "C10 ").contains("stale 0"));
}

namespace
{
const char* set_often = R"QML(import Score
Script {
  FloatSlider { objectName: "x"; min: 0; max: 1; init: 0 }
  Impulse { objectName: "bang" }
  property int n: 0
  property int stale: 0
  tick: function(token, state) {
    if(n >= 50)
      return;
    for(let i = 0; i < 1000; i++) {
      // A distinct, exactly representable last value before each bang.
      const v = (n * 1000 + i + 1) / 131072;
      Self.set("x", v);
      if(Self.get("x") !== v)
        stale++;
    }
    Self.set("bang", n + 1);
    if(++n === 50) {
      Self.set("x", 0.75);
      console.log("C11 stale " + stale);
    }
  }
}
)QML";

const char* set_often_script = R"JS(
const p = Score.createProcess(Score.rootInterval(), "Javascript", "%DIR%/often.qml");
const x = Score.port(p, "x");
let last = 0, bangs = 0, ordered = true;
// The interface can drain the queue even during the loop. Each bang
// must see the latest change, regardless of how often it did so.
x.valueChanged.connect(() => {
  const next = Number(x.value);
  ordered = ordered && next > last;
  last = next;
});
Score.port(p, "bang").valueChanged.connect(() => {
  bangs++;
  ordered = ordered && last === bangs * 1000 / 131072;
});
Score.play();
const t = Qt.createQmlObject("import QtQuick; Timer { interval: 6000 }", Score);
t.triggered.connect(function() {
  console.log("C11 followed " + (ordered && last === 0.75));
  console.log("C11 bangs " + bangs);
  console.log("C11 last " + Score.port(p, "x").value);
  console.log("C11 END");
});
t.start();
)JS";
}

TEST_CASE("The interface follows a control that a script sets often by its latest value", "[integration][js]")
{
  if(appBinary().isEmpty() || !QFile::exists(appBinary()))
    SKIP("the score application binary was not built");
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeFile(dir.filePath("often.qml"), set_often);
  const auto script = dir.filePath("often.js");
  writeFile(script, QString::fromUtf8(set_often_script).replace("%DIR%", dir.path()).toUtf8());
  const auto r = run(dir, script, "C11 END", false);
  INFO(r.log.toStdString());
  REQUIRE_FALSE(r.crashed);
  REQUIRE(r.finished);
  const auto l = lines(r.log, "C11 ");
  CHECK(l.contains("stale 0"));
  CHECK(l.filter("followed true").size() == 1);
  CHECK(l.contains("bangs 50"));
  CHECK(l.contains("last 0.75"));
}
