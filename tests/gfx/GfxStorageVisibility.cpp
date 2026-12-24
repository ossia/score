// =============================================================================
// L3 — storage-visibility binding-drift guard.
//
// isf-storage-visibility-drift.fs declares a storage_input `pad` VISIBILITY:"all"
// before a PERSISTENT read_write storage `counter`. libisf's GLSL codegen only
// emits and advances its binding counter for the graphics-visibility set, so it
// skips `pad`, and the runtime SRB assignment must agree: skipping only
// stages=={} is not enough, since visibilityToStages("all") is non-empty ->
// fragment. `pad` would then consume a graphics binding the codegen never
// emitted, drifting `counter` and its `_prev` twin one slot -- `counter`'s
// writes land on `pad`'s buffer, `counter_prev` reads a buffer the shader never
// wrote, and the persistent ping-pong accumulator is stuck.
// collectGraphicsStorageResources is gated on the same is_graphics_visibility
// predicate as the codegen (skip "all"/unknown/compute).
//
// Observable, mirroring IsfPersistent's short-vs-long comparison: the counter
// advances +1 per frame only if the binding is correct. A short run (few frames)
// and a long run (more frames) are compared -- with a correct binding the
// encoded grey level is higher for the long run; with the drift both runs read
// back the same grey.
//
// Regression guard: long-run grey must exceed short-run grey on both backends.
//
//   DISPLAY=:0 SCORE_TEST_API=opengl ctest -R gfx_storage_visibility
//   DISPLAY=:0 SCORE_TEST_API=vulkan ctest -R gfx_storage_visibility
// =============================================================================
#include "IsfTestCommon.hpp"

#include <score_test/Gfx.hpp>

#include <QFile>
#include <QTemporaryDir>

using namespace score::test::gfx;
using namespace score::test::gfx::isf;

TEST_CASE(
    "storage VISIBILITY:all does not drift a later persistent binding",
    "[gfx][l3][isf][binding][storage-visibility]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  struct Run
  {
    bool skipped = false;
    std::string skip_reason, backend, error;
    ReadbackImage shortRun, longRun;
  } out;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    auto r3 = score::test::gfx::render_isf_chain(
        backend, {corpus("isf-storage-visibility-drift.fs")}, {64, 64}, 3);
    auto r11 = score::test::gfx::render_isf_chain(
        backend, {corpus("isf-storage-visibility-drift.fs")}, {64, 64}, 11);
    out.skipped = r3.skipped;
    out.skip_reason = r3.skip_reason;
    out.backend = r3.backend;
    out.error = r3.error.empty() ? r11.error : r3.error;
    if(!r3.outputs.empty())
      out.shortRun = r3.outputs[0];
    if(!r11.outputs.empty())
      out.longRun = r11.outputs[0];
  });

  if(out.skipped)
    SKIP(out.backend + ": " + out.skip_reason);
  if(const char* why = storage_buffer_skip_reason(backend))
    SKIP(why);
  INFO("backend=" << out.backend);
  REQUIRE(out.error.empty());
  REQUIRE(out.shortRun.valid());
  REQUIRE(out.longRun.valid());

  // Grey encodes (counter mod 16) * 16. A correct binding advances the counter
  // +1 per frame, so 3 frames -> ~48 and 11 frames -> ~176 (both < 256, no wrap).
  const int gShort = out.shortRun.center()[0];
  const int gLong = out.longRun.center()[0];
  INFO("counter grey short(3)=" << gShort << " long(11)=" << gLong);

  // The counter is actually running (non-black) ...
  CHECK(gLong > 40);
  // ... and advances with frame count. With the binding drift the accumulator is
  // stuck (counter writes hit `pad`, counter_prev reads a never-written buffer),
  // so short and long read back the same stuck value.
  CHECK(gLong > gShort + 40);
}

// 12 storage buffers of the fragment stage, 4 of the vertex stage and one of
// both: no stage uses more than 13, but 17 were declared in each, and OpenGL
// links 16 ("Too many vertex shader storage blocks (17/16)").
TEST_CASE(
    "a raw raster shader has the storage buffers of each stage to itself",
    "[gfx][raw][binding][storage-visibility]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  std::string auxiliary, vsum = "both.v[1]", fsum = "both.v[0]";
  const auto declare = [&](const std::string& name, const std::string& visibility) {
    auxiliary += R"_({ "NAME": ")_" + name
                 + R"_(", "ACCESS": "read_only", "VISIBILITY": ")_" + visibility
                 + R"_(", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[4]" } ] },)_";
  };
  for(int i = 0; i < 12; i++)
  {
    declare("frag" + std::to_string(i), "fragment");
    fsum += " + frag" + std::to_string(i) + ".v[0]";
  }
  for(int i = 0; i < 4; i++)
  {
    declare("vert" + std::to_string(i), "vertex");
    vsum += " + vert" + std::to_string(i) + ".v[0]";
  }
  declare("both", "vertex+fragment");
  auxiliary.pop_back();

  // Nothing is wired: every buffer reads zero.
  const std::string fs = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "AUXILIARY": [)_" + auxiliary
                         + R"_(],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles"
  }
}*/
void main() { isf_FragColor = vec4(0.0, 1.0, 0.0, 1.0) + )_"
                         + fsum + "; }\n";
  const std::string vs = R"_(void main()
{
  isf_vertShaderInit();
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0) + )_"
                         + vsum + ";\n  isf_vertShaderFinish();\n}\n";

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const QString& name, const std::string& text) {
    QFile f{dir.filePath(name)};
    return f.open(QIODevice::WriteOnly) && f.write(text.data(), text.size()) > 0;
  };
  REQUIRE(write("visibility.fs", fs));
  REQUIRE(write("visibility.vs", vs));

  bool skipped = false;
  std::string err;
  ReadbackImage img;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster
        = p.addRaster(dir.filePath("visibility.vs"), dir.filePath("visibility.fs"));
    if(raster < 0)
    {
      err = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(backend))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    img = p.readback(sink);
    if(!img.valid())
      err = "empty readback";
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(backend))
    SKIP(why);
  INFO(err);
  REQUIRE(err.empty());
  CHECK(near(img.at(8, 8), {0, 255, 0, 255}, 2));
}
