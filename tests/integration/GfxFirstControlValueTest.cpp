// A value that a cable brings to a control on the first tick of the execution
// only, e.g. from a script that sends when something changes. The control's own
// value is written to the port on that tick too, and came after it: the cable's
// value was lost until it changed again.
//
// Drives the application binary through --script.

#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <score_test/AppProcess.hpp>

#include <cmath>
#include <cstdlib>

namespace
{
namespace app = score::test::app;

// Sends 1 on the first tick of each execution, and nothing after it.
const char* const k_once = R"QML(import Score 1.0
Script {
  ValueOutlet { id: out; objectName: "Out" }
  property bool sent: false
  start: function() { sent = false; }
  tick: function(token, state) { if(!sent) { sent = true; out.value = 1.0; } }
}
)QML";

const char* const k_isf = R"ISF(/*{ "ISFVSN": "2", "INPUTS": [
  { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 } ] }*/
void main() { gl_FragColor = vec4(vec3(level), 1.0); }
)ISF";

const char* const k_csf = R"CSF(/*{ "ISFVSN": "2", "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "result", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "RGBA8", "WIDTH": "64", "HEIGHT": "64" } ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "result" } } ] }*/
void main() { imageStore(result, ivec2(gl_GlobalInvocationID.xy), vec4(vec3(level), 1.0)); }
)CSF";

const char* const k_raster_fs = R"RAS(/*{ "ISFVSN": "2.0", "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [], "VERTEX_OUTPUTS": [], "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [ { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 } ],
  "PIPELINE_STATE": { "CULL_MODE": "none", "DEPTH_TEST": false, "DEPTH_WRITE": false,
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles" } }*/
void main() { isf_FragColor = vec4(vec3(level), 1.0); }
)RAS";

const char* const k_raster_vs = R"RAS(void main()
{
  isf_vertShaderInit();
  gl_Position = vec4(vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0);
  isf_vertShaderFinish();
}
)RAS";

double level(const QString& png)
{
  const QImage img = QImage{png}.convertToFormat(QImage::Format_RGB32);
  if(img.isNull())
    return -1.;
  return qRed(img.pixel(img.width() / 2, img.height() / 2)) / 255.;
}

void check(const QString& process, const QString& file, const QString& control, const QString& setup)
{
  if(!app::binary_available() || !app::has_display())
    SKIP("needs the score binary and a display");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  if(file.endsWith(".frag"))
    app::write_file(dir, "level.vert", k_raster_vs);
  const QString shader
      = file.isEmpty() ? QString{}
                       : app::write_file(
                             dir, file,
                             file.endsWith(".frag") ? k_raster_fs
                             : file.endsWith(".cs") ? k_csf
                                                    : k_isf);

  QString src;
  src += "var ONCE = Score.readFile(" + app::js_string(app::write_file(dir, "once.qml", k_once))
         + ");\n";
  src += "var DIR = " + app::js_string(dir.path()) + ";\n";
  src += "Score.createDevice(\"Window\", \"5a181207-7d40-4ad8-814e-879fcdf8cc31\", "
         "{\"Mode\": 1, \"Outputs\": [], \"InputWidth\": 64, \"InputHeight\": 64});\n";
  src += "var root = Score.rootInterval();\n";
  src += "var p = Score.createProcess(root, " + app::js_string(process) + ", "
         + app::js_string(shader) + ");\n";
  src += "var js = Score.createProcess(root, \"Javascript\", ONCE);\n";
  src += "if (!p || !js) { console.log(\"SCENE-ERROR: no process\"); Qt.exit(9); }\n";
  src += "var ctl = Score.inlet(p, " + app::js_string(control) + ");\n";
  src += setup;
  src += R"JS(
Score.setValue(ctl, 0.25);
Score.setAddress(Score.outlet(p, 0), "Window:/");
var dev = Score.device("Window");
// The rate holds for one execution.
function play() { dev.setStepRate(60); Score.play(); }
function frames(n, name) { dev.renderFrames(n); dev.grabTo(DIR + "/" + name + ".png"); }
play(); frames(10, "alone"); Score.stop();
var cable = Score.createCable(Score.outlet(js, 0), ctl);
if (!cable) { console.log("SCENE-ERROR: no cable"); Qt.exit(9); }
play(); frames(10, "cable");
Score.setValue(ctl, 0.5); frames(10, "interface"); Score.stop();
play(); frames(10, "restart"); Score.stop();
play(); Score.setValue(ctl, 0.75); frames(10, "at-start"); Score.stop();
Score.remove(cable);
play(); frames(10, "removed"); Score.stop();
console.log("FIRST-CONTROL-DONE");
Qt.exit(0);
)JS";

  app::options opts;
  opts.offscreen_windows = QStringLiteral("Window");
  const auto res = app::run_script(app::write_file(dir, "run.js", src.toUtf8()), opts);
  INFO(res.output.toStdString());
  REQUIRE(res.finished);
  REQUIRE(res.output.contains("FIRST-CONTROL-DONE"));

  const auto is = [&](const char* name, double expected) {
    const double v = level(dir.filePath(QString{name} + ".png"));
    CAPTURE(name, v, expected);
    CHECK(std::abs(v - expected) < 0.01);
  };
  // Nothing cabled: the control's own value.
  is("alone", 0.25);
  // Sent on the first tick only.
  is("cable", 1.0);
  // Changed by the user afterwards.
  is("interface", 0.5);
  // The execution starts again with the cable, then without.
  is("restart", 1.0);
  // Changed by the user before the first tick: not the initial value any more.
  is("at-start", 0.75);
  is("removed", 0.75);
}
}

TEST_CASE("A cable's value on the first tick: ISF", "[integration][gfx][gui]")
{
  check("ISF Shader", "level.fs", "level", {});
}

TEST_CASE("A cable's value on the first tick: compute shader", "[integration][gfx][gui]")
{
  check("Compute Shader", "level.cs", "level", {});
}

TEST_CASE("A cable's value on the first tick: raw raster", "[integration][gfx][gui]")
{
  check("Render Pipeline", "level.frag", "level", {});
}

TEST_CASE("A cable's value on the first tick: texture generator", "[integration][gfx][gui]")
{
  check(
      "Text to Texture", {}, "BG R",
      "Score.setValue(Score.inlet(p, \"Text\"), \"\"); Score.setValue(Score.inlet(p, \"BG A\"), 1.0);\n");
}

// The value of an address is the state of its device: the control has it on every
// tick, whether it was there before the execution or a script sends it once. The
// shader keeps the lowest level that any frame got.
TEST_CASE("An address's value on the first tick", "[integration][gfx][gui]")
{
  if(!app::binary_available() || !app::has_display())
    SKIP("needs the score binary and a display");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString shader = app::write_file(dir, "lowest.fs", R"ISF(/*{ "ISFVSN": "2",
  "INPUTS": [ { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 } ],
  "PASSES": [ { "TARGET": "seen", "PERSISTENT": true, "FLOAT": true }, {} ] }*/
void main()
{
  float seen_before = IMG_NORM_PIXEL(seen, isf_FragNormCoord).r;
  if(PASSINDEX == 0)
    gl_FragColor = vec4(max(seen_before, 1.0 - level));
  else
    gl_FragColor = vec4(vec3(1.0 - seen_before), 1.0);
}
)ISF");
  // Two sockets at once: two different ports
  QUdpSocket in, out;
  REQUIRE(in.bind(QHostAddress::LocalHost, 0));
  REQUIRE(out.bind(QHostAddress::LocalHost, 0));
  const int in_port = in.localPort(), out_port = out.localPort();
  in.close();
  out.close();
  QString src;
  src += "var DIR = " + app::js_string(dir.path()) + ", SHADER = " + app::js_string(shader)
         + ", IN = " + QString::number(in_port) + ", OUT = " + QString::number(out_port) + ";\n";
  src += "var ONCE = Score.readFile(" + app::js_string(app::write_file(dir, "once.qml", k_once))
         + ");\n";
  src += R"JS(
Score.createDevice("Window", "5a181207-7d40-4ad8-814e-879fcdf8cc31", {"Mode": 1, "Outputs": [], "InputWidth": 64, "InputHeight": 64});
Score.createOSCDevice("src", "127.0.0.1", IN, OUT);
Score.createAddress("src:/v", "float");
var root = Score.rootInterval();
var p = Score.createProcess(root, "ISF Shader", SHADER), js = Score.createProcess(root, "Javascript", ONCE);
if (!p || !js) { console.log("SCENE-ERROR: no process"); Qt.exit(9); }
var ctl = Score.inlet(p, "level"), dev = Score.device("Window");
Score.setValue(ctl, 0.25);
Score.setAddress(ctl, "src:/v");
Score.setAddress(Score.outlet(p, 0), "Window:/");
function play() { dev.setStepRate(60); Score.play(); }
function frames(n, name) { dev.renderFrames(n); dev.grabTo(DIR + "/" + name + ".png"); }
Device.write("src:/v", 1.0);
play(); frames(1, "before-first"); frames(9, "before-later");
Device.write("src:/v", 0.5); dev.renderFrames(5);
Device.write("src:/v", 1.0); frames(5, "changed"); Score.stop();
Score.setAddress(Score.outlet(js, 0), "src:/v");
play(); frames(10, "sent-once"); Score.stop();
console.log("FIRST-CONTROL-DONE");
Qt.exit(0);
)JS";

  app::options opts;
  opts.offscreen_windows = QStringLiteral("Window");
  const auto res = app::run_script(app::write_file(dir, "run.js", src.toUtf8()), opts);
  INFO(res.output.toStdString());
  REQUIRE(res.finished);
  REQUIRE(res.output.contains("FIRST-CONTROL-DONE"));

  const auto is = [&](const char* name, double expected) {
    const double v = level(dir.filePath(QString{name} + ".png"));
    CAPTURE(name, v, expected);
    CHECK(std::abs(v - expected) < 0.01);
  };
  is("before-first", 1.0);
  is("before-later", 1.0);
  is("changed", 0.5);
  is("sent-once", 1.0);
}

// It has a loop of its own over its controls. The filter scales a cube: the
// size of what is drawn tells the value that it got.
TEST_CASE("A cable's value on the first tick: geometry filter", "[integration][gfx][gui]")
{
  if(!app::binary_available() || !app::has_display())
    SKIP("needs the score binary and a display");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString filter = app::write_file(dir, "scale.glsl", R"GEO(/*{ "ISFVSN": "2", "MODE": "GEOMETRY_FILTER",
  "INPUTS": [ { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 } ] }*/
void process_vertex(inout vec3 position, inout vec3 normal, inout vec2 uv, inout vec3 tangent, inout vec4 color)
{ position *= this_filter.level; }
)GEO");
  QString src;
  src += "var DIR = " + app::js_string(dir.path()) + ", FILTER = " + app::js_string(filter) + ";\n";
  src += "var ONCE = Score.readFile(" + app::js_string(app::write_file(dir, "once.qml", k_once))
         + ");\n";
  src += R"JS(
Score.createDevice("Window", "5a181207-7d40-4ad8-814e-879fcdf8cc31", {"Mode": 1, "Outputs": [], "InputWidth": 128, "InputHeight": 128});
var root = Score.rootInterval();
var cube = Score.createProcess(root, "Cube", ""), filter = Score.createProcess(root, "Geometry Filter", FILTER);
var view = Score.createProcess(root, "Model Display", ""), js = Score.createProcess(root, "Javascript", ONCE);
if (!cube || !filter || !view || !js) { console.log("SCENE-ERROR: no process"); Qt.exit(9); }
Score.createCable(Score.outlet(cube, 0), Score.inlet(filter, 0));
Score.createCable(Score.outlet(filter, 0), Score.inlet(view, 1));
Score.setAddress(Score.outlet(view, 0), "Window:/");
var ctl = Score.inlet(filter, "level"), dev = Score.device("Window");
function run(name) { dev.setStepRate(60); Score.play(); dev.renderFrames(10); dev.grabTo(DIR + "/" + name + ".png"); Score.stop(); }
Score.setValue(ctl, 1.0); run("one");
Score.setValue(ctl, 0.25); run("quarter");
Score.createCable(Score.outlet(js, 0), ctl); run("cable");
console.log("FIRST-CONTROL-DONE");
Qt.exit(0);
)JS";

  app::options opts;
  opts.offscreen_windows = QStringLiteral("Window");
  const auto res = app::run_script(app::write_file(dir, "run.js", src.toUtf8()), opts);
  INFO(res.output.toStdString());
  REQUIRE(res.finished);
  REQUIRE(res.output.contains("FIRST-CONTROL-DONE"));

  const auto covered = [&](const char* name) {
    const QImage img = QImage{dir.filePath(QString{name} + ".png")}.convertToFormat(
        QImage::Format_RGB32);
    int n = 0;
    for(int y = 0; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        n += img.pixel(x, y) != img.pixel(0, 0);
    return n;
  };
  const int one = covered("one"), quarter = covered("quarter"), cable = covered("cable");
  CAPTURE(one, quarter, cable);
  REQUIRE(quarter > 0);
  REQUIRE(one > 4 * quarter);
  CHECK(cable == one);
}
