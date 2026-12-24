// A fragment shader whose passes each draw one LAYER of its layered OUTPUT: the
// layer drawn is the pass's LAYER, not its index, and every pass gets its own
// PASSINDEX. The consumer shows layers 0 to 3 in the four quarters.
#include "IsfTestCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
constexpr auto kPasses = R"_(
  "PASSES": [
    { "TARGET": "layered", "LAYER": 2 },
    { "TARGET": "layered", "LAYER": 0 },
    { "TARGET": "layered", "LAYER": 3 },
    { "TARGET": "layered", "LAYER": 1 }
  ]
}*/
)_";

QByteArray shader(const char* output, const char* passes, const char* body)
{
  return QByteArray{R"_(/*{
  "ISFVSN": "2.0",
  "INPUTS": [],
  "OUTPUTS": [ { "NAME": "layered", "TYPE": "color", "FORMAT": "rgba8", "LAYERS": 4)_"}
         + output + " } ]," + passes + body;
}

IsfResult draw(score::gfx::GraphicsApi api, const QByteArray& source, int frames = 3)
{
  QTemporaryDir dir;
  const QString path = dir.filePath("layers.fs");
  QFile f{path};
  if(!dir.isValid() || !f.open(QIODevice::WriteOnly))
    return {.error = "cannot write the shader"};
  f.write(source);
  f.close();
  return score::test::gfx::isf::render(api, {path, corpus("csf-array-image-read.fs")}, {64, 64}, frames);
}
}

TEST_CASE("Each pass of an ISF draws its LAYER of the OUTPUT", "[gfx][isf][layers]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = draw(api, shader("", kPasses, R"_(
void main()
{
  vec3 c[4] = vec3[](vec3(1,0,0), vec3(0,1,0), vec3(0,0,1), vec3(1,1,0));
  layered = vec4(c[PASSINDEX], 1.0);
})_"));
  if(r.skipped)
    SKIP(r.skip_reason);
  INFO(r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  const auto& im = r.outputs[0];
  // Layers 0 and 1, drawn by the passes 1 and 3, are in the bottom row.
  CHECK(near(im.at(16, 48), {0, 255, 0, 255}, 2));
  CHECK(near(im.at(48, 48), {255, 255, 0, 255}, 2));
  CHECK(near(im.at(16, 16), {255, 0, 0, 255}, 2));
  CHECK(near(im.at(48, 16), {0, 0, 255, 255}, 2));
}

TEST_CASE("Every layer an ISF draws is premultiplied", "[gfx][isf][layers][alpha]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = draw(
      api, shader(R"_(, "ALPHA": "straight", "COMPOSITE": "screen")_", kPasses, R"_(
void main() { layered = vec4(1.0, 1.0, 1.0, 0.5); })_"));
  if(r.skipped)
    SKIP(r.skip_reason);
  INFO(r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  const auto& im = r.outputs[0];
  const auto first = im.at(16, 48);
  INFO("layer 0: " << int(first[0]));
  CHECK(first[0] > 0);
  for(auto [x, y] : {std::pair{48, 48}, {16, 16}, {48, 16}})
    CHECK(near(im.at(x, y), first, 2));
}

TEST_CASE("A LAYER the OUTPUT does not have is refused", "[gfx][isf][layers]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto r = draw(
      api, shader(
               "", R"_( "PASSES": [ { "TARGET": "layered", "LAYER": 4 } ] }*/)_",
               "\nvoid main() { layered = vec4(1.0); }"));
  if(r.skipped)
    SKIP(r.skip_reason);
  INFO(r.error);
  CHECK(!r.error.empty());
}
