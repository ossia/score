// One test of "this material emits" behind the three things that ask
// (the `emissive` feature of a hit group rule, the instance mask, the emitted
// luminance), and the value of the `thin_walled` property. No GPU.
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/SceneTlasRequest.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/network/value/value.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

using namespace score::gfx;

namespace
{
bool featureEmissive(const ossia::material_component& m)
{
  return (sceneMaterialFeatures(m) & scene_material_feature::emissive) != 0;
}
bool maskEmissive(const ossia::material_component& m)
{
  return (sceneInstanceMask(&m, false) & SceneRtMask::Emissive) != 0;
}
bool thinWalled(const ossia::material_component& m)
{
  return (sceneMaterialFeatures(m) & material_feature::thin_walled) != 0;
}
}

TEST_CASE("scene materials: the feature, the mask and the luminance agree on what emits", "[rt][scene]")
{
  int dummy = 0;
  ossia::material_component m;
  const auto agree = [&](bool emits) {
    CHECK(featureEmissive(m) == emits);
    CHECK(maskEmissive(m) == emits);
    CHECK((sceneEmittedLuminance(&m) > 0.f) == emits);
  };

  // glTF's default: no factor.
  agree(false);

  m.emissive_factor[2] = 0.5f;
  m.emissive_strength = 2.f;
  agree(true);

  m.emissive_strength = 0.f;
  agree(false);

  // A texture modulates the factor: under a factor of 0 it emits nothing,
  // and the texture has a feature of its own.
  m = ossia::material_component{};
  m.emissive_texture.texture.native_handle = &dummy;
  REQUIRE(m.emissive_texture.valid());
  agree(false);
  CHECK((sceneMaterialFeatures(m) & material_feature::has_emissive_texture) != 0);

  m.emissive_factor[0] = 1.f;
  agree(true);
}

TEST_CASE("scene materials: thin_walled is the property's value", "[rt][scene]")
{
  ossia::material_component m;
  CHECK_FALSE(thinWalled(m));
  m.properties["thin_walled"] = true;
  CHECK(thinWalled(m));
  m.properties["thin_walled"] = false;
  CHECK_FALSE(thinWalled(m));
  m.properties["thin_walled"] = 1;
  CHECK(thinWalled(m));
  m.properties["thin_walled"] = 0;
  CHECK_FALSE(thinWalled(m));
  m.properties["thin_walled"] = 0.f;
  CHECK_FALSE(thinWalled(m));
  // Not a number: set by being there.
  m.properties["thin_walled"] = std::string{"yes"};
  CHECK(thinWalled(m));
}

TEST_CASE("scene materials: a property that is not a number of any use", "[rt][scene]")
{
  ossia::material_component m;
  const std::string groups[]{"a", "b", "c"};
  // Neither converts to an integer: the first group, and no user bit.
  for(const float f : {std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity(), -3.0e38f, 3.0e38f})
  {
    m.properties["hit_group_id"] = f;
    m.properties["rt_mask"] = f;
    CHECK(resolveSceneHitGroup(&m, groups, {}) == 0);
    CHECK((sceneInstanceMask(&m, false) & (SceneRtMask::User0 | SceneRtMask::User1)) == 0);
  }
  m.properties["hit_group_id"] = 2.f;
  CHECK(resolveSceneHitGroup(&m, groups, {}) == 2);
}
