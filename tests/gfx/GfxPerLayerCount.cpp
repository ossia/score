// EXECUTION_MODEL PER_LAYER with a COUNT draws the first COUNT layers of its
// target and no more: shadow_cascades.frag declares 8 layers and draws as many
// as the scene has cascades ("$COUNT_shadow_cascade_matrices").
//
// The writer below draws green into each layer it renders, of a 4-layer array,
// with "COUNT": "$layers". A reader shows the four layers side by side. With
// `layers` at 2, layers 2 and 3 are clear; set to 4, they are drawn; back at 2,
// they are clear again. A count of 0 draws the first layer, as every count
// below 1 does.
//
// Every layer reads the shader's inputs through bindings of its own: the second
// writer draws the level of an audio input, whose texture comes and goes with
// the sound, and the layers have to agree on it.
#include "IsfTestCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <map>
#include <string>

using namespace score::test::gfx;

namespace
{
constexpr const char* kVert = R"(void main()
{
  isf_vertShaderInit();
  int idx = gl_VertexIndex % 3;
  vec2 ndc = vec2((idx & 1) != 0 ? 3.0 : -1.0, (idx & 2) != 0 ? 3.0 : -1.0);
  gl_Position = clipSpaceCorrMatrix * vec4(ndc, 0.0, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [
    { "NAME": "layered", "TYPE": "color", "FORMAT": "rgba8",
      "LAYERS": 4, "WIDTH": 16, "HEIGHT": 16 }
  ],
  "EXECUTION_MODEL": { "TYPE": "PER_LAYER", "TARGET": "layered", "COUNT": "$layers" },
  "INPUTS": [
    { "NAME": "layers", "TYPE": "float", "DEFAULT": 2, "MIN": 0, "MAX": 8 }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles"
  }
}*/
void main()
{
  isf_FragColor = vec4(0.0, 1.0, 0.0, 1.0);
}
)";

// Red: what the audio input holds. Green: the layer was drawn.
constexpr const char* kAudioFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [
    { "NAME": "layered", "TYPE": "color", "FORMAT": "rgba8",
      "LAYERS": 4, "WIDTH": 16, "HEIGHT": 16 }
  ],
  "EXECUTION_MODEL": { "TYPE": "PER_LAYER", "TARGET": "layered" },
  "INPUTS": [ { "NAME": "wave", "TYPE": "audio", "MAX": 256 } ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles"
  }
}*/
void main()
{
  isf_FragColor = vec4(IMG_NORM_PIXEL(wave, vec2(0.5, 0.0)).r, 1.0, 0.0, 1.0);
}
)";

// The four layers side by side, layer i in the i-th quarter.
constexpr const char* kReader = R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "src", "TYPE": "image", "IS_ARRAY": true } ]
}*/
void main()
{
  float layer = floor(isf_FragNormCoord.x * 4.0);
  gl_FragColor = texture(src, vec3(0.5, 0.5, layer));
}
)";

struct Out
{
  bool skipped{};
  std::string err;
  std::array<bool, 4> before{}, after{}, none{};
  std::array<std::array<uint8_t, 4>, 4> fewer{}, first{};
};
}

TEST_CASE(
    "a PER_LAYER pass with a COUNT draws that many layers", "[gfx][raster][per_layer]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const char* name, const char* text) {
    QFile f(dir.filePath(name));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
    return dir.filePath(name);
  };
  const QString vs = write("layers.vert", kVert);
  const QString fs = write("layers.frag", kFrag);
  const QString reader = write("reader.fs", kReader);

  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addRaster(vs, fs);
    const int view = p.addIsf(reader);
    if(writer < 0 || view < 0)
    {
      out.err = "build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({64, 16});
    p.wire(p.imageOut(writer, 0), p.imageIn(view, 0));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    // The node's own pipeline-state controls come first: `layers` is the one
    // float.
    int layers = -1;
    {
      const auto& in = p.isf(writer)->input;
      for(int i = 0; i < (int)in.size(); ++i)
        if(in[i]->type == score::gfx::Types::Float)
          layers = i;
    }
    if(layers < 0)
    {
      out.err = "no `layers` inlet";
      return;
    }
    const auto read = [&](std::array<bool, 4>& green,
                          std::array<std::array<uint8_t, 4>, 4>& pixels) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        out.err = "readback failed";
        return;
      }
      for(int i = 0; i < 4; i++)
      {
        const auto px = img.at(i * 16 + 8, 8);
        pixels[i] = px;
        green[i] = px[0] < 20 && px[1] > 235 && px[2] < 20;
      }
    };
    p.render(3);
    read(out.before, out.first);
    setControl(*p.isf(writer), layers, ossia::value{4.f});
    p.render(3);
    std::array<std::array<uint8_t, 4>, 4> all;
    read(out.after, all);
    setControl(*p.isf(writer), layers, ossia::value{2.f});
    p.render(3);
    std::array<bool, 4> green;
    read(green, out.fewer);
    setControl(*p.isf(writer), layers, ossia::value{0.f});
    p.render(3);
    std::array<std::array<uint8_t, 4>, 4> unused;
    read(out.none, unused);
  });
  if(out.skipped)
    SKIP("backend unavailable");
  INFO("error=" << out.err);
  REQUIRE(out.err.empty());
  CAPTURE(out.before[0], out.before[1], out.before[2], out.before[3]);
  CAPTURE(out.after[0], out.after[1], out.after[2], out.after[3]);
  CHECK(out.before[0]);
  CHECK(out.before[1]);
  CHECK_FALSE(out.before[2]);
  CHECK_FALSE(out.before[3]);
  CHECK(out.after == std::array<bool, 4>{true, true, true, true});
  CHECK(out.none == std::array<bool, 4>{true, false, false, false});

  // The layers that are not drawn: nothing in them, before anything drew them
  // and once they are not drawn any more.
  for(int i = 2; i < 4; i++)
  {
    CAPTURE(i);
    for(int c = 0; c < 3; c++)
    {
      CHECK(int(out.first[i][c]) == 0);
      CHECK(int(out.fewer[i][c]) == 0);
    }
  }
  CHECK(int(out.fewer[0][1]) > 235);
  CHECK(int(out.fewer[1][1]) > 235);
}

TEST_CASE(
    "every layer of a PER_LAYER pass follows an audio input",
    "[gfx][raster][per_layer][audio]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const char* name, const char* text) {
    QFile f(dir.filePath(name));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
    return dir.filePath(name);
  };
  const QString vs = write("audio.vert", kVert);
  const QString fs = write("audio.frag", kAudioFrag);
  const QString reader = write("reader.fs", kReader);

  bool skipped = false;
  std::string err;
  std::map<std::string, std::array<std::array<uint8_t, 4>, 4>> layers;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addRaster(vs, fs);
    const int view = p.addIsf(reader);
    if(writer < 0 || view < 0)
    {
      err = "build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({64, 16});
    p.wire(p.imageOut(writer, 0), p.imageIn(view, 0));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    int wave = -1;
    const auto& in = p.isf(writer)->input;
    for(int i = 0; i < (int)in.size(); ++i)
      if(in[i]->type == score::gfx::Types::Audio)
        wave = i;
    if(wave < 0)
    {
      err = "no `wave` inlet";
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      for(int i = 0; i < 4; i++)
        layers[name][i] = img.at(i * 16 + 8, 8);
    };
    shot("silent");
    setAudio(*p.isf(writer), wave, const_audio(1.0, 128));
    shot("sound");
    auto& audio = *static_cast<score::gfx::AudioTexture*>(in[wave]->value);
    audio.channels = 0;
    audio.data.clear();
    shot("silent again");
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());

  for(int i = 0; i < 4; i++)
  {
    CAPTURE(i);
    // A sample of 1 is stored as 1; the placeholder is black.
    CHECK(int(layers.at("silent")[i][0]) < 20);
    CHECK(int(layers.at("sound")[i][0]) > 235);
    CHECK(int(layers.at("silent again")[i][0]) < 20);
    for(const auto& [name, l] : layers)
      CHECK(int(l[i][1]) > 235);
  }
}
