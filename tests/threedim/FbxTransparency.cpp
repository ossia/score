// How transparent the materials of an FBX file are.
//
// fbx-transparency.fbx has Phong materials with a TransparencyFactor, a
// TransparentColor and an Opacity, each of them present or not, and an Arnold
// one, whose transmission has a weight and a tint instead. What goes through a
// Phong material is the factor times the colour: many exporters write a factor
// of 1 and leave the colour black for what is opaque. A factor that a material
// does not have is the 0 of the file's template.
#include <Threedim/FbxParser.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_CASE("FBX transparency is the factor times the colour", "[threedim][fbx][material]")
{
  using fbx_port = Threedim::FbxParser::ins::fbx_t;
  fbx_port::file_type file{};
  file.filename = THREEDIM_TEST_DIR "/fbx-transparency.fbx";
  auto apply = fbx_port::process(file);
  REQUIRE(apply);
  Threedim::FbxParser parser;
  apply(parser);
  REQUIRE(parser.m_raw_state);
  REQUIRE(parser.m_raw_state->materials);

  struct Expected
  {
    std::string name;
    float amount;
    float tint[3];
  };
  const Expected all[]{
      {"OpaqueFactorOne", 0.f, {1.f, 1.f, 1.f}},
      {"OpaqueBlack", 0.f, {1.f, 1.f, 1.f}},
      {"Plain", 0.f, {1.f, 1.f, 1.f}},
      {"FactorZero", 0.f, {1.f, 1.f, 1.f}},
      {"Glass", 0.8f, {1.f, 1.f, 1.f}},
      {"Tinted", 0.5f, {1.f, 0.5f, 0.f}},
      {"NoFactor", 0.f, {1.f, 1.f, 1.f}},
      {"Clear", 1.f, {1.f, 1.f, 1.f}},
      {"OpacityOnly", 0.75f, {1.f, 1.f, 1.f}},
      {"BlenderGlass", 0.9f, {1.f, 0.5f, 1.f}},
      {"ArnoldGlass", 0.75f, {0.5f, 1.f, 1.f}},
  };
  for(const auto& e : all)
  {
    INFO(e.name);
    const ossia::material_component* found = nullptr;
    for(const auto& m : *parser.m_raw_state->materials)
      if(m && m->tag == e.name)
        found = m.get();
    CHECK(found);
    if(!found)
      continue;
    CHECK(found->transmission.factor == Catch::Approx(e.amount));
    for(int i = 0; i < 3; i++)
      CHECK(found->volume.attenuation_color[i] == Catch::Approx(e.tint[i]));
  }
}
