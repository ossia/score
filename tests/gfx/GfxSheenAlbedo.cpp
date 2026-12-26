// score_sheen_albedo (score_pbr_brdf.glsl) is the integral of the lobe beside it.
//
// The function is a fit, and the lobe it stands for (score_D_Charlie,
// score_V_Neubelt) is a few lines above: a change to one without the other
// shows as sheen that is too weak or too strong under an environment, never as
// an error. The shader integrates the lobe over the hemisphere at each pixel,
// NoV along x and the sheen roughness along y, and compares.
//
//   ctest -R gfx_sheen_albedo
#include "IsfTestCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

using namespace score::test::gfx::isf;

namespace
{
constexpr const char* header = R"_(/*{
  "DESCRIPTION": "red: score_sheen_albedo; green: the integral; blue: 10 times their difference around 0.5.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "CATEGORIES": ["TEST-SYNTHETIC"],
  "INPUTS": []
}*/
)_";

constexpr const char* body = R"_(
void main()
{
  float NoV = isf_FragNormCoord.x;
  float roughness = mix(0.07, 1.0, isf_FragNormCoord.y);
  float sinV = sqrt(1.0 - NoV * NoV);

  const int cosines = 128;
  const int angles = 64;
  float sum = 0.0;
  for(int i = 0; i < cosines; i++)
  {
    float NoL = (float(i) + 0.5) / float(cosines);
    float sinL = sqrt(1.0 - NoL * NoL);
    float V = score_V_Neubelt(NoV, NoL);
    for(int j = 0; j < angles; j++)
    {
      float phi = SCORE_PI * (float(j) + 0.5) / float(angles);
      vec3 H = normalize(vec3(sinV + sinL * cos(phi), sinL * sin(phi), NoV + NoL));
      sum += score_D_Charlie(roughness, H.z) * V * NoL;
    }
  }
  float integral = min(2.0 * SCORE_PI * sum / float(cosines * angles), 1.0);
  float albedo = score_sheen_albedo(NoV, roughness);
  gl_FragColor = vec4(albedo, integral, 0.5 + 10.0 * (albedo - integral), 1.0);
}
)_";
}

TEST_CASE("the sheen's albedo is the integral of its lobe", "[gfx][pbr][sheen]")
{
  QFile brdf{QStringLiteral(SCORE_PBR_BRDF_FILE)};
  REQUIRE(brdf.open(QIODevice::ReadOnly));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("sheen-albedo.fs");
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    REQUIRE(f.write(header + brdf.readAll() + body) > 0);
  }

  bool rendered = false;
  for(const auto& [api, result] : render_all({path}, {32, 32}, 1))
  {
    INFO("backend " << int(api) << " " << result.error);
    if(result.skipped)
      continue;
    REQUIRE(result.error.empty());
    REQUIRE(!result.outputs.empty());
    const auto& img = result.outputs[0];
    REQUIRE(img.valid());
    rendered = true;

    int highest = 0;
    for(int y = 0; y < img.height; y++)
      for(int x = 0; x < img.width; x++)
      {
        const auto [albedo, integral, difference, alpha] = img.at(x, y);
        highest = std::max<int>(highest, integral);
        // The fit is at its worst at grazing angles, where the integral
        // reaches 1 and is held there.
        const double tolerance = x < img.width / 10 ? 0.025 : 0.011;
        INFO("(" << x << ", " << y << ") albedo " << int(albedo) << " integral "
                 << int(integral));
        CHECK(std::abs(difference / 255. - 0.5) / 10. < tolerance);
      }
    CHECK(highest == 255);
  }
  if(!rendered)
    SKIP("no backend available");
}
