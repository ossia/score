// A volume cabled into a 2D input shows its middle slice. Sampled at a depth of
// 0.5, an even number of slices gave the mean of two: a 3D checkerboard was
// plain grey.
#include "IsfTestCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

using namespace score::test::gfx;

namespace
{
// Slice z is (z + 1) / 8.
constexpr auto kVolume = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "volume", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "@FORMAT@",
      "WIDTH": "4", "HEIGHT": "4", "DEPTH": "@DEPTH@" }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1],
                "EXECUTION_MODEL": { "TYPE": "3D_IMAGE", "TARGET": "volume" } } ]
}*/
void main()
{
  ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
  imageStore(volume, pos, vec4(vec3(float(pos.z + 1) / 8.0), 1.0));
}
)_";
}

TEST_CASE("The 2D view of a volume is one slice of it", "[gfx][csf][volume]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto [depth, slice] = GENERATE(
      std::pair{1, 0}, std::pair{2, 1}, std::pair{3, 1}, std::pair{4, 2},
      std::pair{5, 2});
  const auto format = GENERATE("rgba8", "r32f");
  CAPTURE(backend_name(api), depth, format);

  QTemporaryDir dir;
  const QString path = dir.filePath("volume.cs");
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(QByteArray{kVolume}
              .replace("@DEPTH@", QByteArray::number(depth))
              .replace("@FORMAT@", format));
  f.close();

  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int csf = p.addCsf(path);
    if(csf < 0)
    {
      r.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(csf, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.skip_reason = p.skipReason();
      r.error = p.error();
      return;
    }
    p.render(3);
    r.outputs.push_back(p.readback(sink));
  });
  if(r.skipped)
    SKIP(r.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(r.error);
  REQUIRE(r.error.empty());
  const int want = (slice + 1) * 255 / 8;
  const auto c = r.outputs.at(0).center();
  INFO("centre " << int(c[0]) << ", expected " << want);
  CHECK(std::abs(int(c[0]) - want) <= 1);
}
