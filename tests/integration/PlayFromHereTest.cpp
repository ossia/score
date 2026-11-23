// Play from here while playing, and an interval's play button afterwards.
// The scenario is A, B, C in sequence, B and C waiting on a trigger that never
// holds; an automation in B writes sink:/b from 0 to 1, read back by --script.

#include <QByteArray>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <score_test/AppProcess.hpp>

#include <vector>

namespace
{
namespace app = score::test::app;

int freePort()
{
  QUdpSocket s;
  REQUIRE(s.bind(QHostAddress::LocalHost, 0));
  return s.localPort();
}

QString prelude()
{
  return QStringLiteral(R"JS(
var FL = 705600000;
Score.createOSCDevice("sink", "127.0.0.1", %1, %2);
Score.createAddress("sink:/b", "float");
Score.createAddress("sink:/never", "float");
var root = Score.rootInterval();
Score.setIntervalDuration(root, 30 * FL);
var scen = Score.process(root, 0);
// Starting and stopping intervals waits for nothing unless a test says so,
// whatever a new document defaults to
Score.setIntervalQuantization(root, 0);
var A = Score.createIntervalAfter(Score.startState(scen), 2 * FL, 0.1);
var B = Score.createIntervalAfter(Score.endState(A), 3 * FL, 0.3);
var C = Score.createIntervalAfter(Score.endState(B), 3 * FL, 0.5);
[B, C].forEach(function(itv) {
  Score.setIntervalMinDuration(itv, 0);
  Score.setIntervalMaxInfinite(itv, true);
  Score.enableTrigger(itv);
  Score.setExpression(itv, "{ %sink:/never% > 0.5 }");
});
var au = Score.createProcess(B, "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f", "");
Score.setAddress(Score.outlet(au, 0), "sink:/b");

function after(ms, f) {
  var t = Qt.createQmlObject('import QtQml; Timer { repeat: false }', Score, "t");
  t.interval = ms;
  t.triggered.connect(f);
  t.running = true;
}
function b() { return Number(Device.read("sink:/b")); }
)JS")
      .arg(freePort())
      .arg(freePort());
}

//! The values printed as `B=<value>` by the script, in order.
std::vector<double> run(const QString& steps)
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path
      = app::write_file(dir, "play-from-here.js", (prelude() + steps).toUtf8());
  const auto r = app::run_script(path);
  INFO(r.output.toStdString());
  REQUIRE(r.finished);

  std::vector<double> values;
  static const QRegularExpression re{QStringLiteral("B=(-?[0-9.e+-]+)")};
  for(auto it = re.globalMatch(r.output); it.hasNext();)
    values.push_back(it.next().captured(1).toDouble());
  return values;
}
}

TEST_CASE(
    "play from here to an earlier date while playing plays what comes after",
    "[execution][transport]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // At 1 s in A, B starts 1 s later: read it 1 s and 1.5 s into B.
  const auto values = run(QStringLiteral(R"JS(
Score.playFromHere(6000);
after(500, function() { Score.playFromHere(1000); });
after(2500, function() { console.log("B=" + b()); });
after(3000, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 2);
  CHECK(values[0] > 0.1);
  CHECK(values[1] > values[0]);
}

TEST_CASE(
    "an interval stopped and played again after play from here starts over",
    "[execution][transport][quantization]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // Play from here 1.5 s into B: halfway. Stopped, then played again, it
  // starts from 0.
  const auto values = run(QStringLiteral(R"JS(
Score.playFromHere(3500);
after(500, function() { console.log("B=" + b()); Score.stop(B); });
after(800, function() { Score.play(B); });
after(1100, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 2);
  CHECK(values[0] > 0.5);
  CHECK(values[1] < 0.3);
}

TEST_CASE(
    "an interval stopped while its parent is quantized to the bar stops on the next bar line",
    "[execution][transport][quantization]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // At 120 a bar is 2 s. Play from 3.5 s: B is 1.5 s in, the next bar line
  // of the root is at 4 s. Stopped at 3.6 s, B goes on until the line, then
  // holds what it last wrote; played again after it, it starts over.
  const auto values = run(QStringLiteral(R"JS(
Score.setIntervalQuantization(root, 1);
Score.playFromHere(3500);
after(100, function() { Score.stop(B); });
after(300, function() { console.log("B=" + b()); });
after(800, function() { console.log("B=" + b()); });
after(1100, function() { console.log("B=" + b()); });
after(1200, function() { Score.play(B); });
after(2000, function() { console.log("B=" + b()); });
after(3000, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 5);
  // Still going before the bar line: 1.7 s into B
  CHECK(values[0] > 0.52);
  CHECK(values[0] < 0.62);
  // Stopped on it: 2 s into B, and no further
  CHECK(values[1] > 0.6);
  CHECK(values[1] < 0.72);
  CHECK(values[2] == values[1]);
  // Played again at 4.7 s: it waits for the line at 6 s (5.5 s: not yet),
  // then starts over from it (6.5 s: half a second in)
  CHECK(values[3] == values[1]);
  CHECK(values[4] > 0.1);
  CHECK(values[4] < 0.25);
}

TEST_CASE(
    "play from here in an interval while the score plays moves that interval only",
    "[execution][transport]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // Half a second into A, B has not started: play from 1.5 s into B starts it
  // there. Then, B playing, 2.4 s into it moves it there.
  const auto values = run(QStringLiteral(R"JS(
Score.play();
after(500, function() { Score.playIntervalFromHere(B, 1500); });
after(800, function() { console.log("B=" + b()); });
after(900, function() { Score.playIntervalFromHere(B, 2400); });
after(1100, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 2);
  // 1.5 s + 0.3 s of 3 s; then 2.4 s + 0.2 s.
  CHECK(values[0] > 0.5);
  CHECK(values[0] < 0.75);
  CHECK(values[1] > 0.8);
}

TEST_CASE(
    "play from here in an interval while stopped plays that interval from there",
    "[execution][transport]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  const auto values = run(QStringLiteral(R"JS(
Score.playIntervalFromHere(B, 1500);
after(300, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 1);
  CHECK(values[0] > 0.5);
  CHECK(values[0] < 0.75);
}

TEST_CASE(
    "play from here past the end of an interval starts it on its last instant",
    "[execution][transport]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // B lasts 3 s and its ruler extends past that: a date beyond its end starts
  // it on its last instant, playing (its maximum is infinite) rather than
  // stopped at once.
  const auto values = run(QStringLiteral(R"JS(
Score.playIntervalFromHere(B, 4500);
after(300, function() { console.log("B=" + b()); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 1);
  CHECK(values[0] > 0.95);
}

TEST_CASE(
    "an interval entered by play from here reports its end and its run",
    "[execution][transport]")
{
  if(!app::binary_available())
    SKIP("no application binary");

  // E then F, 1 s each: play from 1.5 s is halfway through F. Read while it
  // plays, then after its end: whether it runs, then how many times it ran.
  const auto values = run(QStringLiteral(R"JS(
var E = Score.createIntervalAfter(Score.startState(scen), 1 * FL, 0.7);
var F = Score.createIntervalAfter(Score.endState(E), 1 * FL, 0.8);
Score.setName(F, "second");
Score.setScriptable(F, true);
function state() {
  console.log("B=" + (Device.read("score:/intervals/second/running") ? 1 : 0));
  console.log("B=" + Number(Device.read("score:/intervals/second/runs")));
}
Score.playFromHere(1500);
after(250, state);
after(1200, function() { state(); Score.stop(); Qt.exit(0); });
)JS"));
  REQUIRE(values.size() == 4);
  CHECK(values[0] == 1.);
  CHECK(values[2] == 0.);
  CHECK(values[3] == 1.);
}
