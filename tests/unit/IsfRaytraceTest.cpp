// RAW_RAYTRACE_PIPELINE, parser side: the header keys libisf accepts and the
// ones it rejects (with what it says), what the descriptor gives the renderer
// to build the pipeline and the shader binding table from, the GLSL generated
// for each stage kind, and the bindings of the resources shared with
// RAW_RASTER_PIPELINE, which must be the same on both.
//
// The generated stages are compiled by test_unit_isf_raytrace_glslang
// (IsfRaytraceGlslangTest.cpp). Nothing here touches a GPU.
#include <isf.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
using Catch::Matchers::ContainsSubstring;
using isf::raytrace_stage_kind;

std::string slurp(const std::filesystem::path& p)
{
  std::ifstream f{p, std::ios::binary};
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::string fixture(const char* name)
{
  return slurp(std::filesystem::path{RT_TEST_FIXTURE_DIR} / name);
}

isf::parser parse(const std::string& source)
{
  return isf::parser{source, isf::parser::ShaderType::RawRaytracePipeline};
}

// A header with `keys` after MODE, then `body`.
std::string shader(const std::string& keys, const std::string& body)
{
  return "/*{\n  \"MODE\": \"RAW_RAYTRACE_PIPELINE\"" + (keys.empty() ? "" : ",\n" + keys)
         + "\n}*/\n" + body;
}

const std::string raygenOnly = "#pragma stage raygen\nvoid main() {}\n";

const std::string onePayload = R"_("PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ])_";

std::string whyRejected(const std::string& source)
{
  try
  {
    parse(source);
  }
  catch(const isf::invalid_file& e)
  {
    return e.what();
  }
  return "(accepted)";
}

int stageIndex(const isf::raytrace_pipeline& rt, raytrace_stage_kind kind, std::string_view name)
{
  for(std::size_t i = 0; i < rt.stages.size(); i++)
    if(rt.stages[i].kind == kind && rt.stages[i].name == name)
      return (int)i;
  return -1;
}

// The declarations with a binding, as "<binding> <declaration head>", in the
// order the stage declares them.
std::vector<std::pair<int, std::string>> bindings(const std::string& glsl)
{
  std::vector<std::pair<int, std::string>> res;
  static const std::regex re{R"(^layout\(.*binding = (\d+).*$)"};
  std::istringstream in{glsl};
  for(std::string line; std::getline(in, line);)
  {
    std::smatch m;
    if(std::regex_match(line, m, re))
      res.emplace_back(std::stoi(m[1]), line);
  }
  return res;
}

int count(const std::string& hay, const std::string& needle)
{
  int n = 0;
  for(auto p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1))
    n++;
  return n;
}
}

TEST_CASE("RT parser: the smallest shader and its defaults", "[isf][rt]")
{
  auto p = parse(shader("", raygenOnly));
  const auto d = p.data();
  const auto& rt = d.raytrace;

  CHECK(d.mode == isf::descriptor::RawRaytrace);
  CHECK(rt.max_recursion_depth == 1);
  REQUIRE(rt.ray_types.size() == 1);
  CHECK(rt.ray_types[0].name == "primary");
  CHECK(rt.ray_types[0].payload == -1);
  CHECK(rt.max_payload_size == 0);

  // One acceleration structure and one output are declared for the shader.
  REQUIRE(rt.acceleration_structures.size() == 1);
  CHECK(rt.acceleration_structures[0].name == "scene_tlas");
  REQUIRE(d.outputs.size() == 1);
  CHECK(d.outputs[0].name == "outputImage");

  REQUIRE(rt.stages.size() == 1);
  CHECK(rt.stages[0].kind == raytrace_stage_kind::raygen);
  REQUIRE(rt.groups.size() == 1);
  CHECK(rt.groups[0].type == isf::raytrace_shader_group::general);
  CHECK(rt.groups[0].general_stage == 0);
  CHECK(rt.miss_group_offset == 1);
  CHECK(rt.hit_group_offset == 1);
  CHECK(rt.callable_group_offset == 1);

  // Bindings 0-2 are the renderer, process and material blocks, 3 the camera.
  CHECK(rt.first_binding == 4);
  CHECK(rt.acceleration_structures[0].binding == 4);
  REQUIRE(rt.output_bindings.size() == 1);
  CHECK(rt.output_bindings[0] == 5);

  REQUIRE(p.raytrace_stages().size() == 1);
  const auto& glsl = p.raytrace_stages()[0];
  CHECK(glsl.starts_with("#version 460\n"));
  CHECK_THAT(glsl, ContainsSubstring("#extension GL_EXT_ray_tracing : require\n"));
  CHECK_THAT(glsl, ContainsSubstring("layout(binding = 4) uniform accelerationStructureEXT scene_tlas;\n"));
  // No FORMAT: the engine picks it, so the image is write-only.
  CHECK_THAT(glsl, ContainsSubstring("layout(binding = 5) uniform writeonly image2D outputImage;\n"));
  CHECK_THAT(glsl, ContainsSubstring("#define VIEW_MATRIX camera.data[VIEW_INDEX].view_\n"));
  CHECK_THAT(glsl, ContainsSubstring("#define RAY_TYPE_PRIMARY 0\n"));
  CHECK_THAT(glsl, ContainsSubstring("#define RAY_TYPE_COUNT 1\n"));
  CHECK_THAT(glsl, ContainsSubstring("#define MAX_RECURSION_DEPTH 1\n"));
  CHECK_THAT(glsl, ContainsSubstring("#define ISF_STAGE_RAYGEN 1\n"));
  CHECK(d.warnings.empty());
}

TEST_CASE("RT parser: autodetection", "[isf][rt]")
{
  isf::parser p{{}, shader("", raygenOnly), 450, isf::parser::ShaderType::Autodetect};
  CHECK(p.data().mode == isf::descriptor::RawRaytrace);
  CHECK(p.raytrace_stages().size() == 1);

  // A raster shader stays one.
  isf::parser r{
      "void main() { gl_Position = vec4(0.0); }",
      "/*{ \"MODE\": \"RAW_RASTER_PIPELINE\", \"VERTEX_INPUTS\": [] }*/\n"
      "void main() { isf_FragColor = vec4(1.0); }",
      450, isf::parser::ShaderType::Autodetect};
  CHECK(r.data().mode == isf::descriptor::RawRaster);
  CHECK(r.raytrace_stages().empty());
}

TEST_CASE("RT parser: the ray tracing keys do not exist in the other modes", "[isf][rt]")
{
  using ShaderType = isf::parser::ShaderType;
  // Values every one of which is an error in a ray tracing header.
  const std::string rtKeys
      = "\"MAX_RECURSION_DEPTH\": -5, \"PAYLOADS\": 3, \"HIT_ATTRIBUTES\": \"x\", "
        "\"CALLABLE_DATA\": [1], \"RAY_TYPES\": [], \"MISS\": {}, \"HIT_GROUPS\": [{}], "
        "\"CALLABLES\": [{\"NAME\": 4}]";
  // And well-formed ones, which must leave no trace either.
  const std::string goodRtKeys
      = "\"MAX_RECURSION_DEPTH\": 4, \"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"vec3\"}], "
        "\"RAY_TYPES\": [\"a\", \"b\"], \"MISS\": [\"m\"], \"HIT_GROUPS\": [{\"NAME\": \"g\"}], "
        "\"CALLABLES\": [\"c\"], \"CALLABLE_DATA\": [{\"NAME\": \"d\", \"TYPE\": \"vec3\"}], "
        "\"HIT_ATTRIBUTES\": [{\"NAME\": \"h\", \"TYPE\": \"vec3\"}]";

  struct Mode
  {
    const char* what;
    ShaderType type;
    isf::descriptor::Mode mode;
    std::string vertex;
    std::string header; // without the closing brace
    std::string body;
  };
  const std::vector<Mode> modes{
      {"ISF", ShaderType::ISF, isf::descriptor::ISF, "",
       "/*{ \"ISFVSN\": \"2\", \"INPUTS\": [{\"NAME\": \"gain\", \"TYPE\": \"float\"}]",
       "void main() { gl_FragColor = vec4(gain); }\n"},
      {"raw raster", ShaderType::RawRasterPipeline, isf::descriptor::RawRaster,
       "void main() { gl_Position = vec4(0.0); }",
       "/*{ \"MODE\": \"RAW_RASTER_PIPELINE\", \"VERTEX_INPUTS\": []",
       "void main() { isf_FragColor = vec4(1.0); }\n"},
      {"compute", ShaderType::CSF, isf::descriptor::CSF, "",
       "/*{ \"MODE\": \"COMPUTE_SHADER\", \"RESOURCES\": [{\"NAME\": \"img\", \"TYPE\": \"image\", \"ACCESS\": \"write_only\", \"FORMAT\": \"RGBA8\"}], "
       "\"PASSES\": [{\"LOCAL_SIZE\": [8, 8, 1], \"EXECUTION_MODEL\": {\"TYPE\": \"2D_IMAGE\", \"TARGET\": \"img\"}}]",
       "void main() { imageStore(img, ivec2(gl_GlobalInvocationID.xy), vec4(1.0)); }\n"},
  };

  for(const auto& m : modes)
  {
    INFO(m.what);
    const auto make = [&](const std::string& extra, ShaderType type) {
      const std::string frag = m.header + (extra.empty() ? "" : ", " + extra) + " }*/\n" + m.body;
      return m.type == ShaderType::CSF && type == ShaderType::CSF
                 ? isf::parser{frag, type}
                 : isf::parser{m.vertex, frag, 450, type};
    };
    isf::parser plain = make("", m.type);
    REQUIRE(plain.data().mode == m.mode);

    for(const std::string* keys : {&rtKeys, &goodRtKeys})
    {
      for(ShaderType type : {m.type, ShaderType::Autodetect})
      {
        // The compute fixture is not what Autodetect looks for; its explicit
        // type is what the engine passes.
        if(m.type == ShaderType::CSF && type == ShaderType::Autodetect)
          continue;
        isf::parser p = make(*keys, type);
        const auto d = p.data();
        CHECK(d.mode == m.mode);
        CHECK(d.warnings == plain.data().warnings);
        // Same generated code as without the keys.
        CHECK(p.vertex() == plain.vertex());
        CHECK(p.fragment() == plain.fragment());
        CHECK(p.compute_shader() == plain.compute_shader());
        // Nothing of them in the descriptor.
        CHECK(d.raytrace.max_recursion_depth == 1);
        CHECK(d.raytrace.payloads.empty());
        CHECK(d.raytrace.hit_attributes.empty());
        CHECK(d.raytrace.callable_data.empty());
        CHECK(d.raytrace.ray_types.empty());
        CHECK(d.raytrace.miss.empty());
        CHECK(d.raytrace.hit_groups.empty());
        CHECK(d.raytrace.callables.empty());
        CHECK(p.raytrace_stages().empty());
      }
    }
  }

  // The header alone, as the library browser reads it: the mode it declares.
  {
    const auto [end, isfHeader] = isf::parser::parse_isf_header(
        "/*{ \"DESCRIPTION\": \"x\", " + rtKeys + " }*/\nvoid main() {}\n");
    CHECK(isfHeader.description == "x");
    CHECK(isfHeader.raytrace.payloads.empty());

    const auto [end2, rtHeader] = isf::parser::parse_isf_header(fixture("rt-shadow.rt"));
    CHECK(rtHeader.raytrace.payloads.size() == 2);
    CHECK(rtHeader.raytrace.ray_types.size() == 2);
    CHECK_THROWS_AS(
        isf::parser::parse_isf_header(shader("\"PAYLOADS\": 3", raygenOnly)), isf::invalid_file);
  }

  // The explicit type is enough, with or without MODE in the header.
  {
    auto p = parse("/*{ " + onePayload + ", \"MAX_RECURSION_DEPTH\": 3 }*/\n" + raygenOnly);
    CHECK(p.data().mode == isf::descriptor::RawRaytrace);
    CHECK(p.data().raytrace.payloads.size() == 1);
    CHECK(p.data().raytrace.max_recursion_depth == 3);
  }
}

TEST_CASE("RT parser: autodetection reads the MODE of the header", "[isf][rt]")
{
  using ShaderType = isf::parser::ShaderType;
  const auto autodetect = [](const std::string& frag) {
    return isf::parser{{}, frag, 450, ShaderType::Autodetect};
  };

  // The words in a description, in a GLSL comment or string, or as another
  // key's value do not make an ISF shader a ray tracing pipeline.
  for(const std::string& src : {
          std::string{"/*{ \"ISFVSN\": \"2\", \"DESCRIPTION\": \"not a \\\"RAW_RAYTRACE_PIPELINE\\\"\" }*/\n"
                      "void main() { gl_FragColor = vec4(1.0); }\n"},
          std::string{"/*{ \"ISFVSN\": \"2\" }*/\n"
                      "// see the \"RAW_RAYTRACE_PIPELINE\" version\n"
                      "void main() { gl_FragColor = vec4(1.0); }\n"},
          std::string{"/*{ \"ISFVSN\": \"2\", \"CATEGORIES\": [\"RAW_RAYTRACE_PIPELINE\"] }*/\n"
                      "void main() { gl_FragColor = vec4(1.0); }\n"},
          std::string{"/* licence */\n/*{ \"ISFVSN\": \"2\" }*/\n"
                      "/*{ \"MODE\": \"RAW_RAYTRACE_PIPELINE\" }*/\n"
                      "void main() { gl_FragColor = vec4(1.0); }\n"}})
  {
    INFO(src);
    auto p = autodetect(src);
    CHECK(p.data().mode == isf::descriptor::ISF);
    CHECK(p.raytrace_stages().empty());
    CHECK_THAT(p.fragment(), ContainsSubstring("void main()"));
  }

  // MODE in any case, after a licence comment.
  for(const std::string& src : {
          shader("", raygenOnly),
          std::string{"/* (c) someone */\n/*{ \"mode\": \"raw_raytrace_pipeline\" }*/\n"} + raygenOnly,
          std::string{"/*{ \"DESCRIPTION\": \"d\", \"Mode\": \"Raw_Raytrace_Pipeline\", }*/\n"} + raygenOnly})
  {
    INFO(src);
    auto p = autodetect(src);
    CHECK(p.data().mode == isf::descriptor::RawRaytrace);
    CHECK(p.raytrace_stages().size() == 1);
  }
}

TEST_CASE("RT parser: the material rule of a hit group", "[isf][rt]")
{
  const std::string stages = "#pragma stage raygen\nvoid main() {}\n"
                             "#pragma stage closest_hit c\nvoid main() {}\n"
                             "#pragma stage closest_hit d\nvoid main() {}\n";
  auto p = parse(shader(
      onePayload + R"_(,
  "HIT_GROUPS": [
    { "NAME": "any", "CLOSEST_HIT": "c" },
    { "NAME": "plain", "CLOSEST_HIT": "d",
      "MATERIAL": { "WITH": [ "alpha_mask" ], "WITHOUT": [ "has_clearcoat", "metallic" ] } },
    { "NAME": "all", "CLOSEST_HIT": "d", "MATERIAL": {} } ])_",
      stages));
  const auto rt = p.data().raytrace;
  REQUIRE(rt.hit_groups.size() == 3);
  CHECK_FALSE(rt.hit_groups[0].material_rule);
  CHECK(rt.hit_groups[0].material_with.empty());
  CHECK(rt.hit_groups[1].material_rule);
  CHECK(rt.hit_groups[1].material_with == std::vector<std::string>{"alpha_mask"});
  CHECK(rt.hit_groups[1].material_without
        == std::vector<std::string>{"has_clearcoat", "metallic"});
  // An empty rule holds for every material.
  CHECK(rt.hit_groups[2].material_rule);
  CHECK(rt.hit_groups[2].material_without.empty());

  const auto bad = [&](const char* material) {
    return shader(
        onePayload + ",\n\"HIT_GROUPS\": [ { \"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", "
                     "\"MATERIAL\": "
            + material + " } ]",
        stages);
  };
  // The same shader with a well-formed rule parses: what is refused below
  // is the rule.
  CHECK_NOTHROW(parse(bad("{ \"WITH\": [ \"metallic\" ] }")));
  CHECK_THROWS(parse(bad("[\"metallic\"]")));
  CHECK_THROWS(parse(bad("{ \"WITH\": \"metallic\" }")));
  CHECK_THROWS(parse(bad("{ \"WITH\": [ 3 ] }")));
  CHECK_THROWS(parse(bad("{ \"WITH\": [ \"not an identifier\" ] }")));
  CHECK_THROWS(parse(bad("{ \"ONLY\": [ \"metallic\" ] }")));
}

TEST_CASE("RT parser: the hit stage counts are declared for a shader that names them", "[isf][rt]")
{
  const auto stages = [&](const char* raygen) {
    return parse(shader(
               onePayload + ",\n\"HIT_GROUPS\": [ { \"NAME\": \"g\", \"CLOSEST_HIT\": \"c\" } ]",
               std::string{"#pragma stage raygen\nvoid main() { "} + raygen
                   + " }\n#pragma stage closest_hit c\nvoid main() {}\n"))
        .raytrace_stages();
  };
  const auto has = [](const std::vector<std::string>& s, const char* what) {
    return s.at(0).find(what) != std::string::npos;
  };
  const auto none = stages("prd = vec3(0.0);");
  CHECK_FALSE(has(none, "#define ISF_RT_HIT_STAGES"));
  CHECK_FALSE(has(none, "#define ISF_RT_HIT_STAGE_SHARE"));
  const auto count = stages("prd = vec3(float(ISF_RT_HIT_STAGES));");
  CHECK(has(count, "#define ISF_RT_HIT_STAGES int(isf_process_uniforms.NUMWORKGROUPS_.y)"));
  CHECK_FALSE(has(count, "#define ISF_RT_HIT_STAGE_SHARE"));
  const auto share = stages("prd = vec3(ISF_RT_HIT_STAGE_SHARE);");
  CHECK(has(share, "#define ISF_RT_HIT_STAGE_SHARE uintBitsToFloat("));
  // The longer name is not the shorter one.
  CHECK_FALSE(has(share, "#define ISF_RT_HIT_STAGES "));
  // Every stage gets it, as ACCUMULATION_INDEX.
  CHECK(share.at(1).find("#define ISF_RT_HIT_STAGE_SHARE") != std::string::npos);
}

TEST_CASE("RT parser: stage keywords and name forms", "[isf][rt]")
{
  // The glslang file suffixes are accepted as stage kinds, and MISS /
  // CALLABLES / RAY_TYPES entries as plain names or as objects.
  auto p = parse(shader(
      onePayload + R"_(,
  "CALLABLE_DATA": [ { "NAME": "io", "TYPE": "float" } ],
  "RAY_TYPES": [ "a", { "NAME": "b", "PAYLOAD": "prd" } ],
  "MISS": [ "m0", { "NAME": "m1" } ],
  "HIT_GROUPS": [ { "NAME": "g", "CLOSEST_HIT": "c", "ANY_HIT": "c" } ],
  "CALLABLES": [ { "NAME": "f", "DATA": "io" } ])_",
      "  #  pragma   stage   rgen\nvoid main() {}\n"
      "#pragma stage rmiss m0\nvoid main() {}\n"
      "#pragma stage miss m1\nvoid main() {}\n"
      "#pragma stage rchit c\nvoid main() {}\n"
      "#pragma stage anyhit c\nvoid main() {}\n"
      "#pragma stage rcall f\nvoid main() {}\n"));
  const auto rt = p.data().raytrace;
  REQUIRE(rt.stages.size() == 6);
  CHECK(rt.stages[0].kind == raytrace_stage_kind::raygen);
  CHECK(rt.stages[1].kind == raytrace_stage_kind::miss);
  CHECK(rt.stages[2].kind == raytrace_stage_kind::miss);
  // A closest-hit and an any-hit stage may share a name.
  CHECK(rt.stages[3].kind == raytrace_stage_kind::closest_hit);
  CHECK(rt.stages[4].kind == raytrace_stage_kind::any_hit);
  CHECK(rt.stages[5].kind == raytrace_stage_kind::callable);
  CHECK(rt.ray_types[0].payload == 0);
  CHECK(rt.ray_types[1].payload == 0);
  CHECK(rt.stages[5].callable_data == 0);
}

TEST_CASE("RT parser: descriptor of a two-ray-type pipeline", "[isf][rt]")
{
  auto p = parse(fixture("rt-shadow.rt"));
  const auto d = p.data();
  const auto& rt = d.raytrace;

  CHECK(d.warnings.empty());
  CHECK(rt.max_recursion_depth == 2);
  CHECK(d.execution_model.type == "MANUAL");
  CHECK(d.execution_model.count_expression == "2");

  // Payloads: location = index. Sizes count 4 bytes per component.
  REQUIRE(rt.payloads.size() == 2);
  CHECK(rt.payloads[0].name == "prd");
  CHECK(rt.payloads[0].size == 12 + 4 + 4);
  CHECK(rt.payloads[1].name == "occluded");
  CHECK(rt.payloads[1].size == 4);
  CHECK(rt.max_payload_size == 20);
  CHECK(rt.max_hit_attribute_size == 8); // barycentrics

  REQUIRE(rt.ray_types.size() == 2);
  CHECK(rt.ray_types[0].name == "radiance");
  CHECK(rt.ray_types[0].payload == 0);
  CHECK(rt.ray_types[1].name == "shadow");
  CHECK(rt.ray_types[1].payload == 1);
  CHECK(rt.hit_record_stride() == 2);

  // Stages: raygen, the miss stages in MISS order, the hit stages in order of
  // first use; "shade" is one stage though two groups use it.
  REQUIRE(rt.stages.size() == 6);
  const int raygen = stageIndex(rt, raytrace_stage_kind::raygen, "raygen");
  const int environment = stageIndex(rt, raytrace_stage_kind::miss, "environment");
  const int unoccluded = stageIndex(rt, raytrace_stage_kind::miss, "unoccluded");
  const int shade = stageIndex(rt, raytrace_stage_kind::closest_hit, "shade");
  const int alphaRadiance = stageIndex(rt, raytrace_stage_kind::any_hit, "alpha_radiance");
  const int alphaShadow = stageIndex(rt, raytrace_stage_kind::any_hit, "alpha_shadow");
  CHECK(raygen == 0);
  CHECK(environment == 1);
  CHECK(unoccluded == 2);
  CHECK(shade == 3);
  CHECK(alphaRadiance == 4);
  CHECK(alphaShadow == 5);

  // The payload each stage receives.
  CHECK(rt.stages[raygen].payload == -1);
  CHECK(rt.stages[environment].payload == 0);
  CHECK(rt.stages[unoccluded].payload == 1);
  CHECK(rt.stages[shade].payload == 0);
  CHECK(rt.stages[alphaRadiance].payload == 0);
  CHECK(rt.stages[alphaShadow].payload == 1);
  for(const auto& st : rt.stages)
    CHECK_FALSE(st.procedural);

  // Shader groups = shader binding table order.
  CHECK(rt.miss_group_offset == 1);
  CHECK(rt.hit_group_offset == 3);
  CHECK(rt.callable_group_offset == 7);
  REQUIRE(rt.groups.size() == 7);
  CHECK(rt.groups[0].general_stage == raygen);
  CHECK(rt.groups[1].general_stage == environment);
  CHECK(rt.groups[2].general_stage == unoccluded);

  // Hit record of (hit group h, ray type r) = hit_group_offset + h * R + r,
  // so an instance's SBT offset is hit_group_id * R.
  REQUIRE(rt.hit_groups.size() == 2);
  CHECK(rt.hit_group_index("opaque") == 0);
  CHECK(rt.hit_group_index("cutout") == 1);
  CHECK(rt.hit_group_index("nope") == -1);
  const auto record = [&](int h, int r) {
    return rt.groups[rt.hit_group_offset + h * rt.hit_record_stride() + r];
  };
  for(int h = 0; h < 2; h++)
    for(int r = 0; r < 2; r++)
    {
      CHECK(record(h, r).type == isf::raytrace_shader_group::triangles_hit);
      CHECK(record(h, r).general_stage == -1);
      CHECK(record(h, r).intersection == -1);
    }
  // opaque: shade for radiance rays; nothing at all for shadow rays ("RAYS": {"shadow": {}}).
  CHECK(record(0, 0).closest_hit == shade);
  CHECK(record(0, 0).any_hit == -1);
  CHECK(record(0, 1).closest_hit == -1);
  CHECK(record(0, 1).any_hit == -1);
  // cutout: the group's stages for radiance rays, the override for shadow rays.
  CHECK(record(1, 0).closest_hit == shade);
  CHECK(record(1, 0).any_hit == alphaRadiance);
  CHECK(record(1, 1).closest_hit == -1);
  CHECK(record(1, 1).any_hit == alphaShadow);

  // Bindings after the shared ones: the acceleration structure, the outputs.
  REQUIRE(rt.acceleration_structures.size() == 1);
  CHECK(rt.acceleration_structures[0].name == "tlas");
  CHECK(rt.acceleration_structures[0].binding == rt.first_binding);
  REQUIRE(rt.output_bindings.size() == 2);
  CHECK(rt.output_bindings[0] == rt.first_binding + 1);
  CHECK(rt.output_bindings[1] == rt.first_binding + 2);

  REQUIRE(p.raytrace_stages().size() == rt.stages.size());
}

TEST_CASE("RT parser: procedural groups, hit attributes, callables", "[isf][rt]")
{
  auto p = parse(fixture("rt-procedural.rt"));
  const auto d = p.data();
  const auto& rt = d.raytrace;
  CHECK(d.warnings.empty());

  const int flatShade = stageIndex(rt, raytrace_stage_kind::closest_hit, "flat_shade");
  const int unitSphere = stageIndex(rt, raytrace_stage_kind::intersection, "unit_sphere");
  const int sphereShade = stageIndex(rt, raytrace_stage_kind::closest_hit, "sphere_shade");
  const int lambert = stageIndex(rt, raytrace_stage_kind::callable, "lambert");
  const int normals = stageIndex(rt, raytrace_stage_kind::callable, "normals");
  REQUIRE(flatShade >= 0);
  REQUIRE(unitSphere >= 0);
  REQUIRE(sphereShade >= 0);
  REQUIRE(lambert >= 0);
  REQUIRE(normals >= 0);

  REQUIRE(rt.hit_attributes.size() == 1);
  CHECK(rt.hit_attributes[0].size == 12);
  CHECK(rt.max_hit_attribute_size == 12);

  CHECK_FALSE(rt.stages[flatShade].procedural);
  CHECK(rt.stages[flatShade].hit_attribute == -1);
  CHECK(rt.stages[unitSphere].procedural);
  CHECK(rt.stages[unitSphere].hit_attribute == 0);
  CHECK(rt.stages[sphereShade].procedural);
  CHECK(rt.stages[sphereShade].hit_attribute == 0);
  CHECK(rt.stages[lambert].callable_data == 0);
  CHECK(rt.stages[normals].callable_data == 0);

  CHECK(rt.hit_groups[0].procedural() == false);
  CHECK(rt.hit_groups[1].procedural() == true);
  const auto& triangles = rt.groups[rt.hit_group_offset + 0];
  const auto& spheres = rt.groups[rt.hit_group_offset + 1];
  CHECK(triangles.type == isf::raytrace_shader_group::triangles_hit);
  CHECK(triangles.closest_hit == flatShade);
  CHECK(triangles.intersection == -1);
  CHECK(spheres.type == isf::raytrace_shader_group::procedural_hit);
  CHECK(spheres.closest_hit == sphereShade);
  CHECK(spheres.intersection == unitSphere);

  CHECK(rt.callable_group_offset == rt.hit_group_offset + 2);
  CHECK(rt.groups[rt.callable_group_offset + 0].general_stage == lambert);
  CHECK(rt.groups[rt.callable_group_offset + 1].general_stage == normals);
}

TEST_CASE("RT parser: generated declarations per stage kind", "[isf][rt]")
{
  SECTION("payloads, per stage")
  {
    auto p = parse(fixture("rt-shadow.rt"));
    const auto rt = p.data().raytrace;
    const auto& stages = p.raytrace_stages();
    const auto glsl = [&](raytrace_stage_kind k, std::string_view n) -> const std::string& {
      const int i = stageIndex(rt, k, n);
      REQUIRE(i >= 0);
      return stages[i];
    };
    const std::string prdOut = "layout(location = 0) rayPayloadEXT Radiance prd;";
    const std::string prdIn = "layout(location = 0) rayPayloadInEXT Radiance prd;";
    const std::string occOut = "layout(location = 1) rayPayloadEXT bool occluded;";
    const std::string occIn = "layout(location = 1) rayPayloadInEXT bool occluded;";

    // Ray generation traces with every payload.
    const auto& rgen = glsl(raytrace_stage_kind::raygen, "raygen");
    CHECK_THAT(rgen, ContainsSubstring(prdOut));
    CHECK_THAT(rgen, ContainsSubstring(occOut));
    CHECK(count(rgen, "rayPayloadInEXT") == 0);
    CHECK(count(rgen, "hitAttributeEXT") == 0);
    CHECK_THAT(rgen, ContainsSubstring("#define ISF_STAGE_RAYGEN 1\n"));

    // A miss stage receives its payload and can trace with the others.
    const auto& miss = glsl(raytrace_stage_kind::miss, "unoccluded");
    CHECK_THAT(miss, ContainsSubstring(occIn));
    CHECK_THAT(miss, ContainsSubstring(prdOut));
    CHECK(count(miss, "hitAttributeEXT") == 0);
    CHECK_THAT(miss, ContainsSubstring("#define ISF_STAGE_MISS 1\n"));

    // So does a closest-hit stage, which also has the hit's barycentrics.
    const auto& chit = glsl(raytrace_stage_kind::closest_hit, "shade");
    CHECK_THAT(chit, ContainsSubstring(prdIn));
    CHECK_THAT(chit, ContainsSubstring(occOut));
    CHECK_THAT(chit, ContainsSubstring("hitAttributeEXT vec2 isf_HitBarycentrics;\n"));
    CHECK_THAT(chit, ContainsSubstring("#define BARYCENTRIC vec3("));
    CHECK_THAT(chit, ContainsSubstring("#define PRIMITIVE_ID gl_PrimitiveID\n"));
    CHECK_THAT(chit, ContainsSubstring("#define ISF_STAGE_CLOSEST_HIT 1\n"));

    // An any-hit stage cannot trace: only the payload it receives.
    const auto& ahit = glsl(raytrace_stage_kind::any_hit, "alpha_shadow");
    CHECK_THAT(ahit, ContainsSubstring(occIn));
    CHECK(count(ahit, "rayPayloadEXT") == 0);
    CHECK(count(ahit, " prd;") == 0);
    CHECK_THAT(ahit, ContainsSubstring("hitAttributeEXT vec2 isf_HitBarycentrics;\n"));
    CHECK_THAT(ahit, ContainsSubstring("#define ISF_STAGE_ANY_HIT 1\n"));

    // Index constants, the same in every stage.
    for(const auto& s : stages)
    {
      CHECK_THAT(s, ContainsSubstring("#define RAY_TYPE_RADIANCE 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define RAY_TYPE_SHADOW 1\n"));
      CHECK_THAT(s, ContainsSubstring("#define RAY_TYPE_COUNT 2\n"));
      CHECK_THAT(s, ContainsSubstring("#define MISS_ENVIRONMENT 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define MISS_UNOCCLUDED 1\n"));
      CHECK_THAT(s, ContainsSubstring("#define HIT_GROUP_OPAQUE 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define HIT_GROUP_CUTOUT 1\n"));
      CHECK_THAT(s, ContainsSubstring("#define HIT_GROUP_COUNT 2\n"));
      CHECK_THAT(s, ContainsSubstring("#define PAYLOAD_PRD 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define PAYLOAD_OCCLUDED 1\n"));
      CHECK_THAT(s, ContainsSubstring("#define MAX_RECURSION_DEPTH 2\n"));
      CHECK_THAT(s, ContainsSubstring("#define ISF_RAYTRACE 1\n"));
      // The TYPES structs come before what uses them.
      CHECK(s.find("struct Radiance {") < s.find("rayPayload"));
      CHECK(s.find("struct DrawInfo {") < s.find("per_draws_buf"));
      // One stage macro per stage.
      CHECK(count(s, "#define ISF_STAGE_") == 1);
      // Outputs with a FORMAT can be read back.
      CHECK_THAT(s, ContainsSubstring(") uniform image2D color;\n"));
      CHECK_THAT(s, ContainsSubstring(", r32f) uniform image2D hitDistance;\n"));
    }
  }

  SECTION("hit attributes and callable data")
  {
    auto p = parse(fixture("rt-procedural.rt"));
    const auto rt = p.data().raytrace;
    const auto& stages = p.raytrace_stages();
    const auto glsl = [&](raytrace_stage_kind k, std::string_view n) -> const std::string& {
      const int i = stageIndex(rt, k, n);
      REQUIRE(i >= 0);
      return stages[i];
    };

    // The intersection stage reports the group's hit attribute and has no
    // payload; the group's closest-hit stage reads it, with no barycentrics.
    const auto& rint = glsl(raytrace_stage_kind::intersection, "unit_sphere");
    CHECK_THAT(rint, ContainsSubstring("hitAttributeEXT SphereHit sphere;"));
    CHECK(count(rint, "rayPayload") == 0);
    CHECK(count(rint, "callableData") == 0);
    CHECK(count(rint, "isf_HitBarycentrics") == 0);
    CHECK_THAT(rint, ContainsSubstring("#define ISF_STAGE_INTERSECTION 1\n"));

    const auto& sphere = glsl(raytrace_stage_kind::closest_hit, "sphere_shade");
    CHECK_THAT(sphere, ContainsSubstring("hitAttributeEXT SphereHit sphere;"));
    CHECK(count(sphere, "isf_HitBarycentrics") == 0);
    CHECK_THAT(sphere, ContainsSubstring("layout(location = 0) callableDataEXT Shading shading;"));
    CHECK_THAT(sphere, ContainsSubstring("layout(location = 0) rayPayloadInEXT vec4 prd;"));

    // The triangle group's closest-hit stage has barycentrics instead.
    const auto& flat = glsl(raytrace_stage_kind::closest_hit, "flat_shade");
    CHECK_THAT(flat, ContainsSubstring("hitAttributeEXT vec2 isf_HitBarycentrics;\n"));
    CHECK(count(flat, "SphereHit sphere;") == 0);

    // A callable receives its data, and has no payload.
    const auto& call = glsl(raytrace_stage_kind::callable, "lambert");
    CHECK_THAT(call, ContainsSubstring("layout(location = 0) callableDataInEXT Shading shading;"));
    CHECK(count(call, "rayPayload") == 0);
    CHECK(count(call, "hitAttributeEXT") == 0);
    CHECK_THAT(call, ContainsSubstring("#define ISF_STAGE_CALLABLE 1\n"));

    for(const auto& s : stages)
    {
      CHECK_THAT(s, ContainsSubstring("#define CALLABLE_LAMBERT 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define CALLABLE_NORMALS 1\n"));
      CHECK_THAT(s, ContainsSubstring("#define CALLABLE_DATA_SHADING 0\n"));
      CHECK_THAT(s, ContainsSubstring("#define HIT_GROUP_SPHERES 1\n"));
    }
  }

  SECTION("a TYPE declared in the shader's own GLSL")
  {
    // The variables are declared after the common code, where the shader
    // declares their types, on one line that is numbered as the stage's
    // #pragma line; the stage's code follows with its own line number.
    const std::string src = shader(
        R"_("PAYLOADS": [ { "NAME": "prd", "TYPE": "Radiance" }, { "NAME": "occluded", "TYPE": "bool" } ],
  "HIT_ATTRIBUTES": [ { "NAME": "h", "TYPE": "SphereHit" } ],
  "CALLABLE_DATA": [ { "NAME": "io", "TYPE": "Tint" } ],
  "RAY_TYPES": [ { "NAME": "radiance", "PAYLOAD": "prd" } ],
  "MISS": [ { "NAME": "sky", "PAYLOAD": "prd" } ],
  "HIT_GROUPS": [ { "NAME": "g", "INTERSECTION": "sphere", "CLOSEST_HIT": "shade", "HIT_ATTRIBUTE": "h" } ],
  "CALLABLES": [ "warm" ])_",                                  // the header ends on line 10
        "struct Radiance { vec3 color; };\n"                   // 11
        "struct SphereHit { vec3 normal; };\n"                 // 12
        "struct Tint { vec3 color; };\n"                       // 13
        "#pragma stage raygen\n"                               // 14
        "void main() {}\n"
        "#pragma stage miss sky\n"                             // 16
        "void main() {}\n"
        "#pragma stage intersection sphere\n"                  // 18
        "void main() {}\n"
        "#pragma stage closest_hit shade\n"                    // 20
        "void main() {}\n"
        "#pragma stage callable warm\n"                        // 22
        "void main() {}\n");
    auto p = parse(src);
    const auto& stages = p.raytrace_stages();
    REQUIRE(stages.size() == 5);
    const std::string common = "struct Tint { vec3 color; };\n";

    CHECK_THAT(stages[0], ContainsSubstring(common + "#line 14\n"
        "layout(location = 0) rayPayloadEXT Radiance prd; "
        "layout(location = 1) rayPayloadEXT bool occluded; "
        "layout(location = 0) callableDataEXT Tint io;\n"
        "#line 15\nvoid main() {}\n"));
    CHECK_THAT(stages[1], ContainsSubstring(common + "#line 16\n"
        "layout(location = 0) rayPayloadInEXT Radiance prd; "
        "layout(location = 1) rayPayloadEXT bool occluded; "
        "layout(location = 0) callableDataEXT Tint io;\n"
        "#line 17\nvoid main() {}\n"));
    // The hit stages in order of first use: the intersection stage first.
    CHECK_THAT(stages[3], ContainsSubstring(common + "#line 20\n"
        "layout(location = 0) rayPayloadInEXT Radiance prd; "
        "layout(location = 1) rayPayloadEXT bool occluded; "
        "layout(location = 0) callableDataEXT Tint io; "
        "hitAttributeEXT SphereHit h;\n"
        "#line 21\nvoid main() {}\n"));
    CHECK_THAT(stages[2], ContainsSubstring(common + "#line 18\n"
        "hitAttributeEXT SphereHit h;\n"
        "#line 19\nvoid main() {}\n"));
    CHECK_THAT(stages[4], ContainsSubstring(common + "#line 22\n"
        "layout(location = 0) callableDataInEXT Tint io;\n"
        "#line 23\nvoid main() {}\n"));

    // A stage with nothing to declare goes straight from the common code to
    // its own.
    auto q = parse(shader("", "float f;\n" + raygenOnly));
    CHECK_THAT(q.raytrace_stages()[0], ContainsSubstring("float f;\n#line 6\nvoid main() {}\n"));
  }

  SECTION("output shapes")
  {
    auto p = parse(shader(
        R"_("OUTPUTS": [
    { "NAME": "a", "FORMAT": "RGBA16F" },
    { "NAME": "b", "FORMAT": "r32ui" },
    { "NAME": "c", "FORMAT": "rgba8", "LAYERS": 4 },
    { "NAME": "e", "FORMAT": "r32f", "DEPTH": 8 },
    { "NAME": "f", "FORMAT": "rgba16f", "CUBEMAP": true },
    { "NAME": "g" } ])_",
        raygenOnly));
    const auto& s = p.raytrace_stages()[0];
    CHECK_THAT(s, ContainsSubstring("layout(binding = 5, rgba16f) uniform image2D a;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 6, r32ui) uniform uimage2D b;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 7, rgba8) uniform image2DArray c;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 8, r32f) uniform image3D e;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 9, rgba16f) uniform imageCube f;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 10) uniform writeonly image2D g;\n"));
    CHECK(p.data().raytrace.output_bindings == std::vector<int>{5, 6, 7, 8, 9, 10});
  }

  SECTION("several acceleration structures, a shader-declared camera")
  {
    auto p = parse(shader(
        R"_("AUXILIARY": [
    { "NAME": "now", "TYPE": "acceleration_structure" },
    { "NAME": "camera", "TYPE": "uniform", "LAYOUT": [ { "NAME": "m", "TYPE": "mat4" } ] },
    { "NAME": "before", "TYPE": "acceleration_structure" } ])_",
        raygenOnly));
    const auto rt = p.data().raytrace;
    const auto& s = p.raytrace_stages()[0];
    REQUIRE(rt.acceleration_structures.size() == 2);
    CHECK(rt.acceleration_structures[0].name == "now");
    CHECK(rt.acceleration_structures[1].name == "before");
    CHECK_THAT(s, ContainsSubstring("layout(binding = 4) uniform accelerationStructureEXT now;\n"));
    CHECK_THAT(s, ContainsSubstring("layout(binding = 5) uniform accelerationStructureEXT before;\n"));
    CHECK(count(s, "scene_tlas") == 0);
    // The shader's own camera block: no accessors over the engine's layout.
    CHECK(count(s, "VIEW_MATRIX") == 0);
    CHECK(count(s, "isf_camera_t") == 0);
  }
}

TEST_CASE("RT parser: shared resources are bound as in raw raster", "[isf][rt]")
{
  // The same INPUTS, AUXILIARY and TYPES in both pipelines: every kind of
  // resource the two share.
  const std::string resources = R"_(
  "INPUTS": [
    { "NAME": "gain", "TYPE": "float", "DEFAULT": 1.0 },
    { "NAME": "tint", "TYPE": "color" },
    { "NAME": "envMap", "TYPE": "image" },
    { "NAME": "depthIn", "TYPE": "image", "DEPTH": true },
    { "NAME": "sky", "TYPE": "cubemap" },
    { "NAME": "volume", "TYPE": "texture", "DIMENSIONS": 3 },
    { "NAME": "accum", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba32f", "PERSISTENT": true, "VISIBILITY": "fragment" },
    { "NAME": "lights", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "items", "TYPE": "Light[]" } ] },
    { "NAME": "reservoirs", "TYPE": "storage", "ACCESS": "read_write", "PERSISTENT": true, "LAYOUT": [ { "NAME": "r", "TYPE": "vec4[]" } ] },
    { "NAME": "settings", "TYPE": "uniform", "LAYOUT": [ { "NAME": "a", "TYPE": "vec4" } ] },
    { "NAME": "hidden", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "none", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] }
  ],
  "AUXILIARY": [
    { "NAME": "per_draws", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "draws", "TYPE": "uint[]" } ] },
    { "NAME": "history", "ACCESS": "read_write", "PERSISTENT": true, "SIZE": 64, "LAYOUT": [ { "NAME": "h", "TYPE": "vec4[]" } ] },
    { "NAME": "frame", "TYPE": "uniform", "LAYOUT": [ { "NAME": "jitter", "TYPE": "vec4" } ] },
    { "NAME": "base_color_array", "TYPE": "texture", "IS_ARRAY": true },
    { "NAME": "skybox", "TYPE": "cubemap" },
    { "NAME": "voxels", "TYPE": "storage_3d", "FORMAT": "r32f", "ACCESS": "read_write" },
    { "NAME": "albedo0", "TYPE": "texture", "IS_ARRAY": true },
    { "NAME": "albedo1", "TYPE": "texture", "IS_ARRAY": true },
    { "NAME": "albedo2", "TYPE": "texture", "IS_ARRAY": true }
  ],
  "TYPES": [ { "NAME": "Light", "LAYOUT": [ { "NAME": "position", "TYPE": "vec4" }, { "NAME": "color", "TYPE": "vec4" } ] } ])_";

  isf::parser raster{
      "void main() { gl_Position = vec4(0.0); }",
      "/*{ \"MODE\": \"RAW_RASTER_PIPELINE\", \"VERTEX_INPUTS\": []," + resources
          + "}*/\nvoid main() { isf_FragColor = vec4(1.0); }",
      450, isf::parser::ShaderType::RawRasterPipeline};
  auto rt = parse(shader(resources, raygenOnly));
  const auto rtd = rt.data().raytrace;

  const auto rasterBindings = bindings(raster.fragment());
  const auto rtBindings = bindings(rt.raytrace_stages()[0]);

  // Raster ends the shared resources with its model block, at the binding
  // where ray tracing puts its first acceleration structure.
  int modelBinding = -1;
  for(const auto& [b, line] : rasterBindings)
    if(line.find("model_material_t") != std::string::npos)
      modelBinding = b;
  REQUIRE(modelBinding > 3);
  CHECK(rtd.first_binding == modelBinding);

  std::vector<std::pair<int, std::string>> rasterShared, rtShared;
  for(const auto& e : rasterBindings)
    if(e.first < modelBinding)
      rasterShared.push_back(e);
  for(const auto& e : rtBindings)
    if(e.first < rtd.first_binding)
      rtShared.push_back(e);

  // Same declarations, same bindings, same order, every binding used once.
  REQUIRE(rasterShared.size() == rtShared.size());
  for(std::size_t i = 0; i < rasterShared.size(); i++)
  {
    INFO(rasterShared[i].second);
    CHECK(rasterShared[i].first == rtShared[i].first);
    CHECK(rasterShared[i].second == rtShared[i].second);
  }
  // Every kind is in there: the count is the fixture's.
  //   0 renderer, 1 process, 2 material, 3-4 accum + accum_prev (storage
  //   image), 5 voxels (auxiliary storage image), 6 envMap, 7-8 depthIn +
  //   depthIn_depth, 9 sky, 10 volume, 11 lights, 12-13 reservoirs +
  //   reservoirs_prev, 14 settings, 15 per_draws, 16-17 history_prev +
  //   history, 18 frame, 19 camera, 20 base_color_array, 21 skybox, 22-23 the
  //   albedo ladder (textures + sampler).
  CHECK(rtd.first_binding == 24);
  std::vector<bool> used(rtd.first_binding, false);
  for(const auto& [b, line] : rtShared)
  {
    REQUIRE(b < rtd.first_binding);
    CHECK_FALSE(used[b]);
    used[b] = true;
  }
  for(int b = 0; b < rtd.first_binding; b++)
  {
    INFO(b);
    CHECK(used[b]);
  }

  // The stages of one pipeline all declare the same resources.
  auto full = parse(fixture("rt-shadow.rt"));
  const auto reference = bindings(full.raytrace_stages()[0]);
  for(const auto& s : full.raytrace_stages())
    CHECK(bindings(s) == reference);
}

TEST_CASE("RT parser: VISIBILITY none hides a resource, anything else binds it", "[isf][rt]")
{
  auto p = parse(shader(
      R"_("INPUTS": [
    { "NAME": "a", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] },
    { "NAME": "b", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "none", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] },
    { "NAME": "c", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "compute", "LAYOUT": [ { "NAME": "x", "TYPE": "uint[]" } ] } ])_",
      raygenOnly));
  const auto& s = p.raytrace_stages()[0];
  CHECK(count(s, "buffer a_buf") == 1);
  CHECK(count(s, "buffer b_buf") == 0);
  CHECK(count(s, "buffer c_buf") == 1);
}

TEST_CASE("RT parser: sections map back to the lines of the source", "[isf][rt]")
{
  // The header is 4 lines long once the keys below are added to it.
  const std::string src = shader(
      "", "vec3 common_code;\n"            // line 5
          "#pragma stage raygen\n"          // 6
          "void main() {}\n"                // 7
          "#line 1 \"inc.glsl\"\n"          // (an #include, framed by the engine)
          "float included;\n"               // inc.glsl:1
          "#line 8 \"main.rt\"\n"
          "float after;\n"                  // main.rt:8
          "#pragma stage miss m\n"          // main.rt:9
          "void main() {}\n");              // main.rt:10
  auto p = parse(
      std::regex_replace(src, std::regex{"\n\\}\\*/"}, ",\n  \"PAYLOADS\": [ { \"NAME\": \"p\", \"TYPE\": \"float\" } ], \"MISS\": [ \"m\" ]\n}*/"));
  const auto rt = p.data().raytrace;
  REQUIRE(rt.stages.size() == 2);
  CHECK(rt.stages[0].line == 6);
  CHECK(rt.stages[1].line == 9);

  const auto& rgen = p.raytrace_stages()[0];
  const auto& miss = p.raytrace_stages()[1];
  // The common code, the stage's variables on its #pragma line, then the
  // stage, each introduced by its own line number.
  // The body starts on the line the header ends on (4, its remainder empty).
  CHECK_THAT(rgen, ContainsSubstring("#line 4\n\nvec3 common_code;\n#line 6\nlayout(location = 0) rayPayloadEXT float p;\n#line 7\nvoid main() {}\n#line 1 \"inc.glsl\"\nfloat included;\n#line 8 \"main.rt\"\nfloat after;\n"));
  // A section after an #include keeps the file name of the #line before it.
  CHECK_THAT(miss, ContainsSubstring("#line 4\n\nvec3 common_code;\n#line 9 \"main.rt\"\nlayout(location = 0) rayPayloadInEXT float p;\n#line 10 \"main.rt\"\nvoid main() {}\n"));
  // The #pragma lines themselves are not in the generated code.
  CHECK(count(rgen, "#pragma stage") == 0);
  CHECK(count(miss, "#pragma stage") == 0);
}

TEST_CASE("RT parser: a #line file name is kept whole", "[isf][rt]")
{
  // What the include resolver emits for a file in a directory whose name has
  // a space: the operand is the quoted string, not the first word of it.
  const std::string src = shader(
      onePayload + ",\n\"MISS\": [ \"m\", \"n\", \"o\" ]",
      "#line 1 \"my shaders/common part.glsl\"\n"
      "float included;\n"
      "#line 6 \"main file.rt\"\n"
      "#pragma stage raygen\n"             // main file.rt:6
      "void main() {}\n"                   // 7
      "#pragma stage miss m\n"             // 8
      "void main() {}\n"                   // 9
      "#  line\t20\t\"tab\tfile.glsl\"  // a comment\n"
      "#pragma stage miss n\n"             // tab file.glsl:20
      "void main() {}\n"                   // 21
      "#line 30 2\n"                       // a source string number
      "#pragma stage miss o\n"             // 30
      "void main() {}\n");                 // 31
  auto p = parse(src);
  REQUIRE(p.raytrace_stages().size() == 4);
  const auto& rgen = p.raytrace_stages()[0];
  CHECK_THAT(rgen, ContainsSubstring("#line 1 \"my shaders/common part.glsl\"\nfloat included;\n#line 6 \"main file.rt\"\n"));
  CHECK_THAT(rgen, ContainsSubstring("#line 7 \"main file.rt\"\nvoid main() {}\n"));
  CHECK_THAT(p.raytrace_stages()[1], ContainsSubstring("#line 9 \"main file.rt\"\nvoid main() {}\n"));
  CHECK_THAT(p.raytrace_stages()[2], ContainsSubstring("#line 21 \"tab\tfile.glsl\"\nvoid main() {}\n"));
  CHECK_THAT(p.raytrace_stages()[3], ContainsSubstring("#line 31 2\nvoid main() {}\n"));
  // No stage holds an unterminated string.
  for(const auto& s : p.raytrace_stages())
    CHECK(count(s, "\"") % 2 == 0);
}

TEST_CASE("RT parser: unused sections are reported, not compiled", "[isf][rt]")
{
  auto p = parse(shader(
      onePayload, raygenOnly + "#pragma stage miss leftover\nvoid main() {}\n"));
  const auto d = p.data();
  CHECK(d.raytrace.stages.size() == 1);
  REQUIRE(d.warnings.size() == 1);
  CHECK_THAT(d.warnings[0], ContainsSubstring("\"miss leftover\""));
  CHECK_THAT(d.warnings[0], ContainsSubstring("line 7"));
  CHECK_THAT(d.warnings[0], ContainsSubstring("not referenced"));
}

TEST_CASE("RT parser: rejected shaders say what to change", "[isf][rt]")
{
  const std::string hit = "#pragma stage closest_hit c\nvoid main() {}\n";
  const std::string twoPayloads
      = R"_("PAYLOADS": [ { "NAME": "a", "TYPE": "vec3" }, { "NAME": "b", "TYPE": "bool" } ])_";

  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"no raygen section", shader("", "void main() {}\n"),
       {"no \"#pragma stage raygen\" section"}},
      {"two raygen sections", shader("", raygenOnly + "#pragma stage raygen other\nvoid main() {}\n"),
       {"2 \"#pragma stage raygen\" sections", "one ray generation"}},
      {"unknown stage kind", shader("", "#pragma stage fragment\nvoid main() {}\n"),
       {"line 4", "\"#pragma stage fragment\"", "raygen, miss, closest_hit"}},
      {"stage kind missing", shader("", "#pragma stage\nvoid main() {}\n"),
       {"line 4", "needs a stage kind"}},
      {"stage without name", shader("", raygenOnly + "#pragma stage miss\nvoid main() {}\n"),
       {"line 6", "\"#pragma stage miss\" needs a name"}},
      {"stage name not an identifier", shader("", raygenOnly + "#pragma stage miss my-sky\n"),
       {"line 6", "\"my-sky\"", "GLSL identifier"}},
      {"extra token", shader("", raygenOnly + "#pragma stage miss sky radiance\n"),
       {"line 6", "\"radiance\"", "one name"}},
      {"stage defined twice",
       shader(onePayload + ",\n\"MISS\": [\"sky\"]", raygenOnly + "#pragma stage miss sky\nvoid main() {}\n#pragma stage miss sky\nvoid main() {}\n"),
       {"line 10", "\"miss sky\"", "already defined at line 8"}},

      {"miss without section", shader(onePayload + ",\n\"MISS\": [\"sky\"]", raygenOnly),
       {"MISS \"sky\"", "no \"#pragma stage miss sky\" section"}},
      {"miss naming a stage of another kind",
       shader(onePayload + ",\n\"MISS\": [\"c\"]", raygenOnly + hit),
       {"MISS \"c\"", "no \"#pragma stage miss c\" section", "\"c\" is a closest_hit stage, line 8"}},
      {"miss without payload", shader("\"MISS\": [\"sky\"]", raygenOnly + "#pragma stage miss sky\nvoid main() {}\n"),
       {"MISS \"sky\"", "receives a payload", "PAYLOADS"}},
      {"miss with several payloads and no choice",
       shader(twoPayloads + ",\n\"MISS\": [\"sky\"]", raygenOnly + "#pragma stage miss sky\nvoid main() {}\n"),
       {"MISS \"sky\"", "2 entries (\"a\", \"b\")", "\"PAYLOAD\""}},
      {"miss with an unknown payload",
       shader(twoPayloads + ",\n\"MISS\": [{\"NAME\": \"sky\", \"PAYLOAD\": \"c\"}]", raygenOnly + "#pragma stage miss sky\nvoid main() {}\n"),
       {"MISS \"sky\"", "PAYLOAD \"c\" is not in PAYLOADS (\"a\", \"b\")"}},
      {"miss declared twice", shader(onePayload + ",\n\"MISS\": [\"sky\", \"SKY\"]", raygenOnly),
       {"MISS[1] \"SKY\" is declared twice"}},
      {"miss with an unknown key",
       shader(onePayload + ",\n\"MISS\": [{\"NAME\": \"sky\", \"DATA\": \"prd\"}]", raygenOnly),
       {"MISS[0]", "unknown key \"DATA\"", "PAYLOAD"}},

      {"ray type with several payloads and no choice",
       shader(
           twoPayloads + ",\n\"RAY_TYPES\": [\"radiance\", \"shadow\"],\n"
                         "\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\"}]",
           raygenOnly + hit),
       {"HIT_GROUPS \"g\"", "closest_hit stage \"c\"", "ray type \"radiance\"",
        "2 entries (\"a\", \"b\")", "\"PAYLOAD\""}},
      {"empty RAY_TYPES", shader("\"RAY_TYPES\": []", raygenOnly),
       {"RAY_TYPES is empty", "\"primary\""}},
      {"RAY_TYPES not an array", shader("\"RAY_TYPES\": 2", raygenOnly),
       {"RAY_TYPES must be an array"}},

      {"hit group stage without section",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"shade\"}]", raygenOnly),
       {"HIT_GROUPS \"g\"", "no \"#pragma stage closest_hit shade\" section"}},
      {"hit stage without payload",
       shader("\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\"}]", raygenOnly + hit),
       {"HIT_GROUPS \"g\"", "closest_hit stage \"c\"", "PAYLOADS"}},
      {"one hit stage for two payloads",
       shader(
           twoPayloads + ",\n\"RAY_TYPES\": [{\"NAME\": \"radiance\", \"PAYLOAD\": \"a\"}, {\"NAME\": \"shadow\", \"PAYLOAD\": \"b\"}],\n"
                         "\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\"}]",
           raygenOnly + hit),
       {"HIT_GROUPS \"g\"", "closest_hit stage \"c\"", "payload \"b\" for ray type \"shadow\"",
        "payload \"a\" for ray type \"radiance\"", "RAYS"}},
      {"RAYS naming an unknown ray type",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", \"RAYS\": {\"shadow\": {}}}]", raygenOnly + hit),
       {"HIT_GROUPS \"g\"", "RAYS \"shadow\" is not a ray type (\"primary\")"}},
      {"RAYS with INTERSECTION",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"RAYS\": {\"primary\": {\"INTERSECTION\": \"i\"}}}]", raygenOnly),
       {"HIT_GROUPS[0]", "RAYS \"primary\"", "unknown key \"INTERSECTION\"", "belongs to the group"}},
      {"hit group with a misspelt key",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSESTHIT\": \"c\"}]", raygenOnly + hit),
       {"HIT_GROUPS[0]", "unknown key \"CLOSESTHIT\"", "CLOSEST_HIT"}},
      {"hit group without name",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"CLOSEST_HIT\": \"c\"}]", raygenOnly + hit),
       {"HIT_GROUPS[0]: NAME must be a GLSL identifier"}},
      {"hit group declared twice",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\"}, {\"NAME\": \"g\"}]", raygenOnly),
       {"HIT_GROUPS[1] \"g\" is declared twice"}},
      {"HIT_ATTRIBUTE on a triangle group",
       shader(
           onePayload + ",\n\"HIT_ATTRIBUTES\": [{\"NAME\": \"h\", \"TYPE\": \"vec3\"}],\n"
                        "\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", \"HIT_ATTRIBUTE\": \"h\"}]",
           raygenOnly + hit),
       {"HIT_GROUPS \"g\"", "HIT_ATTRIBUTE", "INTERSECTION", "BARYCENTRIC"}},
      {"unknown HIT_ATTRIBUTE",
       shader(
           onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"INTERSECTION\": \"i\", \"HIT_ATTRIBUTE\": \"h\"}]",
           raygenOnly + "#pragma stage intersection i\nvoid main() {}\n"),
       {"HIT_GROUPS \"g\"", "HIT_ATTRIBUTE \"h\" is not in HIT_ATTRIBUTES (none)"}},
      {"one hit stage for triangles and procedural geometry",
       shader(
           onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"tri\", \"CLOSEST_HIT\": \"c\"}, {\"NAME\": \"proc\", \"INTERSECTION\": \"i\", \"CLOSEST_HIT\": \"c\"}]",
           raygenOnly + hit + "#pragma stage intersection i\nvoid main() {}\n"),
       {"HIT_GROUPS \"proc\"", "closest_hit stage \"c\"", "hit group \"tri\"", "INTERSECTION", "stage for each"}},

      {"callable without data",
       shader("\"CALLABLES\": [\"f\"]", raygenOnly + "#pragma stage callable f\nvoid main() {}\n"),
       {"CALLABLES \"f\"", "CALLABLE_DATA"}},
      {"payload without type", shader("\"PAYLOADS\": [{\"NAME\": \"p\"}]", raygenOnly),
       {"PAYLOADS[0] \"p\": TYPE is missing"}},
      {"payload without name", shader("\"PAYLOADS\": [{\"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS[0]: NAME must be a GLSL identifier"}},
      {"payload declared twice",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"vec3\"}, {\"NAME\": \"p\", \"TYPE\": \"vec4\"}]", raygenOnly),
       {"PAYLOADS[1] \"p\" is declared twice"}},
      {"PAYLOADS not an array", shader("\"PAYLOADS\": \"vec3\"", raygenOnly),
       {"PAYLOADS must be an array"}},
      {"negative recursion depth", shader("\"MAX_RECURSION_DEPTH\": -1", raygenOnly),
       {"MAX_RECURSION_DEPTH must be an integer >= 0"}},

      {"depth output", shader("\"OUTPUTS\": [{\"NAME\": \"z\", \"TYPE\": \"depth\"}]", raygenOnly),
       {"OUTPUTS[0] \"z\"", "no depth attachment", "r32f"}},
      {"multisampled output", shader("\"OUTPUTS\": [{\"NAME\": \"c\", \"SAMPLES\": 4}]", raygenOnly),
       {"OUTPUTS[0] \"c\"", "SAMPLES"}},
      {"output format that is no storage format",
       shader("\"OUTPUTS\": [{\"NAME\": \"c\", \"FORMAT\": \"d32f\"}]", raygenOnly),
       {"OUTPUTS[0] \"c\"", "FORMAT \"d32f\"", "rgba16f"}},
      {"output without name", shader("\"OUTPUTS\": [{\"FORMAT\": \"rgba8\"}]", raygenOnly),
       {"OUTPUTS[0]: NAME must be a GLSL identifier"}},
      {"output declared twice", shader("\"OUTPUTS\": [{\"NAME\": \"c\"}, {\"NAME\": \"c\"}]", raygenOnly),
       {"OUTPUTS[1] \"c\" is declared twice"}},

      {"unknown execution model", shader("\"EXECUTION_MODEL\": {\"TYPE\": \"PER_PIXEL\"}", raygenOnly),
       {"EXECUTION_MODEL TYPE \"PER_PIXEL\"", "SINGLE, MANUAL"}},
      {"MANUAL without COUNT", shader("\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\"}", raygenOnly),
       {"EXECUTION_MODEL MANUAL needs a COUNT"}},
      {"launch sizes without MANUAL",
       shader("\"EXECUTION_MODEL\": {\"TYPE\": \"SINGLE\", \"LAUNCH_SIZES\": [[8, 8]]}", raygenOnly),
       {"LAUNCH_SIZES needs TYPE MANUAL"}},
      {"launch size that is no pair",
       shader(
           "\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": 2, \"LAUNCH_SIZES\": [[8]]}",
           raygenOnly),
       {"LAUNCH_SIZES is a list of [width, height] pairs"}},
      // What iterates a render target: the node has none, and says so at
      // parse time rather than in the log when the node starts.
      {"PER_LAYER",
       shader(
           "\"OUTPUTS\": [{\"NAME\": \"layers\", \"LAYERS\": 4}],\n"
           "\"EXECUTION_MODEL\": {\"TYPE\": \"PER_LAYER\", \"TARGET\": \"layers\"}",
           raygenOnly),
       {"EXECUTION_MODEL PER_LAYER", "render target", "MANUAL with a COUNT"}},
      {"PER_MIP", shader("\"EXECUTION_MODEL\": {\"TYPE\": \"per_mip\", \"TARGET\": \"outputImage\"}", raygenOnly),
       {"EXECUTION_MODEL PER_MIP", "render target", "MANUAL with a COUNT"}},
      {"PER_CUBE_FACE", shader("\"EXECUTION_MODEL\": {\"TYPE\": \"PER_CUBE_FACE\"}", raygenOnly),
       {"EXECUTION_MODEL PER_CUBE_FACE", "render target", "MANUAL with a COUNT"}},
      {"negative launch size",
       shader(
           "\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": 1, \"LAUNCH_SIZES\": [[-8, 8]]}",
           raygenOnly),
       {"LAUNCH_SIZES is a list of [width, height] pairs"}},
      {"fractional launch size",
       shader(
           "\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": 1, \"LAUNCH_SIZES\": [[8.5, 8]]}",
           raygenOnly),
       {"LAUNCH_SIZES is a list of [width, height] pairs"}},

      // Accepted by the header of a raster pipeline, without effect here.
      {"output with GENERATE_MIPS",
       shader("\"OUTPUTS\": [{\"NAME\": \"c\", \"GENERATE_MIPS\": true}]", raygenOnly),
       {"OUTPUTS[0] \"c\"", "GENERATE_MIPS", "one mip level"}},
      {"pipeline state", shader("\"PIPELINE_STATE\": {\"DEPTH_TEST\": true}", raygenOnly),
       {"PIPELINE_STATE", "raster pipeline", "Remove it"}},
      {"pipeline state, lower case", shader("\"pipeline_state\": {}", raygenOnly),
       {"PIPELINE_STATE", "raster pipeline"}},
      {"queue", shader("\"QUEUE\": \"transparent\"", raygenOnly), {"QUEUE", "raster pipeline"}},
      {"layer", shader("\"LAYER\": {\"NAME\": \"l\"}", raygenOnly), {"LAYER", "raster pipeline"}},
      {"depth layout", shader("\"DEPTH_LAYOUT\": \"less\"", raygenOnly),
       {"DEPTH_LAYOUT", "raster pipeline"}},
      {"clip distances", shader("\"CLIP_DISTANCES\": 2", raygenOnly),
       {"CLIP_DISTANCES", "raster pipeline"}},
      {"primitive mode", shader("\"PRIMITIVE_MODE\": \"LINES\"", raygenOnly),
       {"PRIMITIVE_MODE", "raster pipeline"}},
      {"geometry columns",
       shader("\"INPUTS\": [{\"NAME\": \"geo\", \"TYPE\": \"geometry\", \"COLUMNS\": [\"position\"]}]", raygenOnly),
       {"geometry \"geo\"", "COLUMNS are read by compute shaders"}},

      // true or false, not something that reads as false.
      {"SCENE_GEOMETRY as a number", shader("\"SCENE_GEOMETRY\": 1", raygenOnly),
       {"\"SCENE_GEOMETRY\" must be true or false"}},
      {"SCENE_GEOMETRY as a string", shader("\"scene_geometry\": \"true\"", raygenOnly),
       {"\"SCENE_GEOMETRY\" must be true or false"}},
      {"SCENE_EMITTERS as a number",
       shader("\"SCENE_GEOMETRY\": true, \"SCENE_EMITTERS\": 1", raygenOnly),
       {"\"SCENE_EMITTERS\" must be true or false"}},

      {"a ray type given twice in RAYS",
       shader(
           onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"RAYS\": {\"primary\": {}, \"primary\": {\"CLOSEST_HIT\": \"c\"}}}]",
           raygenOnly + hit),
       {"HIT_GROUPS[0]", "RAYS \"primary\" is given twice"}},
      {"a material feature both wanted and refused",
       shader(
           onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", "
                        "\"MATERIAL\": {\"WITH\": [\"alpha_test\"], \"WITHOUT\": [\"alpha_test\"]}}]",
           raygenOnly + hit),
       {"HIT_GROUPS[0]", "\"alpha_test\" in both WITH and WITHOUT"}},

      {"raster keys", shader("\"VERTEX_INPUTS\": [{\"NAME\": \"position\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"VERTEX_INPUTS", "raster pipeline", "acceleration structure"}},
      {"multiview", shader("\"MULTIVIEW\": 2", raygenOnly), {"MULTIVIEW", "raster"}},
      {"acceleration structure without name",
       shader("\"AUXILIARY\": [{\"TYPE\": \"acceleration_structure\"}]", raygenOnly),
       {"AUXILIARY[0]", "acceleration_structure", "NAME"}},
      {"acceleration structure declared twice",
       shader("\"AUXILIARY\": [{\"NAME\": \"t\", \"TYPE\": \"acceleration_structure\"}, {\"NAME\": \"t\", \"TYPE\": \"acceleration_structure\"}]", raygenOnly),
       {"AUXILIARY[1] \"t\" is declared twice"}},
      {"input with a reserved name",
       shader("\"INPUTS\": [{\"NAME\": \"TIME\", \"TYPE\": \"float\"}]", raygenOnly),
       {"input \"TIME\"", "built-in name"}},
      {"no header", "#pragma stage raygen\nvoid main() {}\n", {"Missing start comment"}},
  };

  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }
}

TEST_CASE("RT parser: names that collide are rejected, naming both", "[isf][rt]")
{
  const std::string miss = "#pragma stage miss sky\nvoid main() {}\n";
  const std::string call = "#pragma stage callable data_x\nvoid main() {}\n";
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      // Index macros are upper-cased.
      {"payloads differing by case",
       shader("\"PAYLOADS\": [{\"NAME\": \"prd\", \"TYPE\": \"vec3\"}, {\"NAME\": \"PRD\", \"TYPE\": \"vec4\"}]", raygenOnly),
       {"PAYLOADS \"PRD\"", "PAYLOADS \"prd\"", "both define the macro PAYLOAD_PRD"}},
      {"callable data differing by case",
       shader("\"CALLABLE_DATA\": [{\"NAME\": \"io\", \"TYPE\": \"vec3\"}, {\"NAME\": \"Io\", \"TYPE\": \"vec4\"}]", raygenOnly),
       {"CALLABLE_DATA \"Io\"", "CALLABLE_DATA \"io\"", "both define the macro CALLABLE_DATA_IO"}},
      {"a ray type named count", shader("\"RAY_TYPES\": [\"radiance\", \"Count\"]", raygenOnly),
       {"RAY_TYPES \"Count\"", "the number of ray types", "both define the macro RAY_TYPE_COUNT"}},
      {"a hit group named count",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"count\"}]", raygenOnly),
       {"HIT_GROUPS \"count\"", "the number of hit groups", "both define the macro HIT_GROUP_COUNT"}},
      {"callable data_x and callable data x",
       shader("\"CALLABLE_DATA\": [{\"NAME\": \"x\", \"TYPE\": \"vec3\"}],\n\"CALLABLES\": [\"data_x\"]", raygenOnly + call),
       {"CALLABLE_DATA \"x\"", "CALLABLES \"data_x\"", "both define the macro CALLABLE_DATA_X"}},

      // Globals of the generated stages.
      {"payload and output",
       shader(onePayload + ",\n\"OUTPUTS\": [{\"NAME\": \"prd\"}]", raygenOnly),
       {"PAYLOADS \"prd\"", "OUTPUTS \"prd\"", "both declared as \"prd\""}},
      {"payload and the default output",
       shader("\"PAYLOADS\": [{\"NAME\": \"outputImage\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"outputImage\"", "the default output \"outputImage\""}},
      {"payload and acceleration structure",
       shader(onePayload + ",\n\"AUXILIARY\": [{\"NAME\": \"prd\", \"TYPE\": \"acceleration_structure\"}]", raygenOnly),
       {"PAYLOADS \"prd\"", "AUXILIARY \"prd\"", "both declared as \"prd\""}},
      {"payload and the default acceleration structure",
       shader("\"PAYLOADS\": [{\"NAME\": \"scene_tlas\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"scene_tlas\"", "the default acceleration structure \"scene_tlas\""}},
      {"payload and input",
       shader(onePayload + ",\n\"INPUTS\": [{\"NAME\": \"prd\", \"TYPE\": \"float\"}]", raygenOnly),
       {"PAYLOADS \"prd\"", "INPUTS \"prd\"", "both declared as \"prd\""}},
      {"output and input",
       shader("\"OUTPUTS\": [{\"NAME\": \"gain\"}],\n\"INPUTS\": [{\"NAME\": \"gain\", \"TYPE\": \"float\"}]", raygenOnly),
       {"OUTPUTS \"gain\"", "INPUTS \"gain\"", "both declared as \"gain\""}},
      {"output and acceleration structure",
       shader("\"OUTPUTS\": [{\"NAME\": \"scene\"}],\n\"AUXILIARY\": [{\"NAME\": \"scene\", \"TYPE\": \"acceleration_structure\"}]", raygenOnly),
       {"OUTPUTS \"scene\"", "AUXILIARY \"scene\"", "both declared as \"scene\""}},
      {"payload and callable data",
       shader(onePayload + ",\n\"CALLABLE_DATA\": [{\"NAME\": \"prd\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"CALLABLE_DATA \"prd\"", "PAYLOADS \"prd\"", "both declared as \"prd\""}},
      {"payload and hit attribute",
       shader(onePayload + ",\n\"HIT_ATTRIBUTES\": [{\"NAME\": \"prd\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"HIT_ATTRIBUTES \"prd\"", "PAYLOADS \"prd\"", "both declared as \"prd\""}},
      {"an output spelt like an index macro",
       shader(onePayload + ",\n\"MISS\": [\"sky\"],\n\"OUTPUTS\": [{\"NAME\": \"MISS_SKY\"}]", raygenOnly + miss),
       {"OUTPUTS \"MISS_SKY\"", "the macro MISS_SKY", "MISS \"sky\""}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // Not collisions: hit attributes have no macro and GLSL tells `h` from `H`;
  // the same name in two families of macros.
  auto p = parse(shader(
      onePayload + ",\n\"HIT_ATTRIBUTES\": [{\"NAME\": \"h\", \"TYPE\": \"vec3\"}, {\"NAME\": \"H\", \"TYPE\": \"vec2\"}],\n"
                   "\"RAY_TYPES\": [\"sky\"], \"MISS\": [\"sky\"], \"HIT_GROUPS\": [{\"NAME\": \"sky\"}]",
      raygenOnly + miss));
  CHECK(p.data().raytrace.hit_attributes.size() == 2);
  CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("#define RAY_TYPE_SKY 0\n"));
  CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("#define MISS_SKY 0\n"));
  CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("#define HIT_GROUP_SKY 0\n"));
}

TEST_CASE("RT parser: #pragma stage lines are read as the preprocessor reads them", "[isf][rt]")
{
  const std::string missSky = onePayload + ",\n\"MISS\": [\"sky\"]";

  // One name: a token after it is an error in every spelling of the directive.
  for(const char* line :
      {"#pragma stage miss sky extra", "# pragma stage miss sky extra",
       "#  pragma\tstage miss sky extra", "#pragma stage miss sky a b c d"})
  {
    const std::string why = whyRejected(shader(missSky, raygenOnly + line + "\nvoid main() {}\n"));
    INFO(line << ": " << why);
    CHECK_THAT(why, ContainsSubstring("line 8"));
    CHECK_THAT(why, ContainsSubstring("takes a kind and one name"));
  }

  // A comment after the name is not a token.
  for(const char* line :
      {"#pragma stage miss sky // the sky", "#pragma stage miss sky /* the sky */",
       "# pragma stage miss /* which */ sky", "/* here */ #pragma stage miss sky"})
  {
    INFO(line);
    auto p = parse(shader(missSky, raygenOnly + line + "\nvoid main() {}\n"));
    CHECK(p.data().raytrace.stages.size() == 2);
    CHECK(p.data().warnings.empty());
  }

  // A directive inside a block comment is a comment: no section, no line
  // renumbering, and the text stays where it was written.
  {
    const std::string src = shader(
        missSky,
        "#pragma stage raygen\n"              // 6
        "void main() {}\n"                    // 7
        "/* disabled:\n"                      // 8
        "#pragma stage miss ghost\n"          // 9
        "#line 100 \"ghost.glsl\"\n"          // 10
        "#pragma stage fragment\n"            // 11
        "*/ float still_raygen;\n"            // 12
        "// #pragma stage miss ghost2\n"      // 13
        "#pragma stage miss sky\n"            // 14
        "void main() {}\n");                  // 15
    auto p = parse(src);
    const auto d = p.data();
    REQUIRE(d.raytrace.stages.size() == 2);
    CHECK(d.warnings.empty());
    CHECK(d.raytrace.stages[1].line == 14);
    const auto& rgen = p.raytrace_stages()[0];
    CHECK_THAT(rgen, ContainsSubstring("void main() {}\n/* disabled:\n#pragma stage miss ghost\n#line 100 \"ghost.glsl\"\n#pragma stage fragment\n*/ float still_raygen;\n// #pragma stage miss ghost2\n"));
    CHECK_THAT(p.raytrace_stages()[1], ContainsSubstring("#line 15\nvoid main() {}\n"));
    CHECK(count(p.raytrace_stages()[1], "ghost") == 0);
  }

  // A comment that opens and closes on the directive's line does not hide the
  // next one, and a // inside a #line file name is not a comment.
  {
    auto p = parse(shader(
        missSky, "#pragma stage raygen /* a */ /* b\n"
                 "*/\n"
                 "void main() {}\n"
                 "#line 3 \"//server/share/a.glsl\"\n"
                 "#pragma stage miss sky\n"
                 "void main() {}\n"));
    REQUIRE(p.data().raytrace.stages.size() == 2);
    CHECK_THAT(p.raytrace_stages()[1], ContainsSubstring("#line 4 \"//server/share/a.glsl\"\nvoid main() {}\n"));
  }
}

TEST_CASE("RT parser: a shader that traces needs a miss stage", "[isf][rt]")
{
  const std::string trace
      = "  traceRayEXT(scene_tlas, 0u, 0xFFu, 0u, 1u, 0u, vec3(0.0), 0.0, vec3(1.0), 1.0, 0);\n";
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"raygen traces", shader(onePayload, "#pragma stage raygen\nvoid main() {\n" + trace + "}\n"),
       {"Stage \"raygen raygen\" traces rays (line 7)", "MISS is empty", "#pragma stage miss"}},
      {"the common code traces",
       shader(onePayload, "void shoot() {\n" + trace + "}\n" + raygenOnly),
       {"The code before the first \"#pragma stage\" traces rays (line 6)", "MISS is empty"}},
      {"a closest-hit stage traces",
       shader(
           onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\"}]",
           raygenOnly + "#pragma stage closest_hit c\nvoid main() {\n" + trace + "}\n"),
       {"Stage \"closest_hit c\" traces rays (line 10)", "MISS is empty"}},
      {"a hit object trace",
       shader(onePayload, "#pragma stage raygen\nvoid main() { hitObjectEXT h; hitObjectTraceRayEXT(h, scene_tlas, 0u, 0xFFu, 0u, 1u, 0u, vec3(0.0), 0.0, vec3(1.0), 1.0, 0); }\n"),
       {"Stage \"raygen raygen\" traces rays (line 6)", "MISS is empty"}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // Not traces: a call in a comment, a longer identifier, a ray query, a
  // section that is not compiled; and the same code with a miss stage.
  const std::vector<std::string> accepted{
      shader(onePayload, "#pragma stage raygen\nvoid main() {\n//" + trace + "/*\n" + trace + "*/ }\n"),
      shader(onePayload, "void my_traceRayEXT() {}\nvoid traceRayEXT2() {}\n" + raygenOnly),
      shader("", "#pragma stage raygen\nvoid main() { rayQueryEXT q; rayQueryInitializeEXT(q, scene_tlas, 0u, 0xFFu, vec3(0.0), 0.0, vec3(1.0), 1.0); }\n"),
      shader(onePayload, raygenOnly + "#pragma stage miss unused\nvoid main() {\n" + trace + "}\n"),
      shader(
          onePayload + ",\n\"MISS\": [\"sky\"]",
          "#pragma stage raygen\nvoid main() {\n" + trace + "}\n#pragma stage miss sky\nvoid main() {}\n"),
  };
  for(const auto& src : accepted)
  {
    const std::string why = whyRejected(src);
    INFO(src);
    CHECK(why == "(accepted)");
  }
}

TEST_CASE("RT parser: a TYPE is the name of a type", "[isf][rt]")
{
  const auto payload = [](const std::string& type) {
    return shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"" + type + "\"}]", raygenOnly);
  };
  const std::pair<const char*, const char*> rejected[]{
      {"vec3 q", "is not the name of a type"},
      {"vec3; float q", "is not the name of a type"},
      {"layout(location = 3) vec3", "is not the name of a type"},
      {"3vec", "is not the name of a type"},
      {"vec3[2] q", "array size"},
      {"float[0]", "array size"},
      {"float[-1]", "array size"},
      {"float[]", "array size"},
      {"float[n]", "array size"},
      {"void", "not a type a ray can carry"},
      {"uniform", "not a type a ray can carry"},
      {"sampler2D", "not a type a ray can carry"},
      {"uimage3D", "not a type a ray can carry"},
      {"accelerationStructureEXT", "not a type a ray can carry"},
      {"rayQueryEXT", "not a type a ray can carry"},
      {"gl_Thing", "GLSL reserves"},
      {"my__type", "GLSL reserves"},
  };
  for(const auto& [type, expect] : rejected)
  {
    const std::string why = whyRejected(payload(type));
    INFO(type << ": " << why);
    CHECK_THAT(why, ContainsSubstring(std::string{"PAYLOADS \"p\": TYPE \""} + type + "\""));
    CHECK_THAT(why, ContainsSubstring(expect));
    CHECK_THAT(why, ContainsSubstring("the NAME of a TYPES entry"));
  }
  // The other two lists are checked the same way.
  CHECK_THAT(
      whyRejected(shader("\"HIT_ATTRIBUTES\": [{\"NAME\": \"h\", \"TYPE\": \"vec3 q\"}]", raygenOnly)),
      ContainsSubstring("HIT_ATTRIBUTES \"h\": TYPE \"vec3 q\""));
  CHECK_THAT(
      whyRejected(shader("\"CALLABLE_DATA\": [{\"NAME\": \"c\", \"TYPE\": \"sampler2D\"}]", raygenOnly)),
      ContainsSubstring("CALLABLE_DATA \"c\": TYPE \"sampler2D\""));

  for(const char* type :
      {"float", "bool", "uint", "double", "vec4[3]", "ivec2", "dmat3x2", "mat4 [2][3]",
       "float[2 * 4]", "MyStruct", "MyStruct[4]", "Declared", "Declared[2]"})
  {
    const std::string src = shader(
        "\"TYPES\": [{\"NAME\": \"Declared\", \"LAYOUT\": [{\"NAME\": \"f\", \"TYPE\": \"float\"}]}],\n"
        "\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"" + std::string{type} + "\"}]",
        raygenOnly);
    INFO(type << ": " << whyRejected(src));
    CHECK(whyRejected(src) == "(accepted)");
  }
}

TEST_CASE("RT parser: payload sizes of large and nested TYPES", "[isf][rt]")
{
  const auto sizes = [](const std::string& types, const std::string& payloads) {
    return parse(shader("\"TYPES\": [" + types + "],\n\"PAYLOADS\": [" + payloads + "]", raygenOnly))
        .data()
        .raytrace.payloads;
  };
  const auto type = [](const std::string& name, const std::string& fields) {
    return "{\"NAME\": \"" + name + "\", \"LAYOUT\": [" + fields + "]}";
  };
  const auto field = [](const std::string& name, const std::string& t) {
    return "{\"NAME\": \"" + name + "\", \"TYPE\": \"" + t + "\"}";
  };
  const auto payload = [](const std::string& name, const std::string& t) {
    return "{\"NAME\": \"" + name + "\", \"TYPE\": \"" + t + "\"}";
  };

  SECTION("a size that does not fit is unknown, not wrapped")
  {
    // 4 * 1073741820 + 20 bytes is 4 modulo 2^32.
    const std::string big = field("a", "float[268435455]") + "," + field("b", "float[268435455]") + ","
                            + field("c", "float[268435455]") + "," + field("d", "float[268435455]") + ","
                            + field("e", "float[5]");
    const auto p = sizes(
        type("Huge", big),
        payload("huge", "Huge") + "," + payload("fits", "float[268435455]") + ","
            + payload("exact", "float[268435456]") + ","
            // 65537 * 65535 * 641 * 6700417 is 2^64 - 1: twice, 1 modulo 2^64.
            + payload("wraps", "float[65537][65535][641][6700417][65537][65535][641][6700417]") + ","
            + payload("many", "vec4[65536][65536]"));
    REQUIRE(p.size() == 5);
    CHECK(p[0].size == 0);
    CHECK(p[1].size == 1073741820);
    CHECK(p[2].size == 0); // 2^30 bytes
    CHECK(p[3].size == 0);
    CHECK(p[4].size == 0);
  }

  SECTION("structs nested deeper than a few levels")
  {
    // T0 { float; T1 } ... T11 { float; T12 }, T12 { float }.
    std::string types;
    for(int i = 0; i < 12; i++)
      types += type("T" + std::to_string(i), field("f", "float") + "," + field("n", "T" + std::to_string(i + 1))) + ",";
    types += type("T12", field("f", "float"));
    const auto p = sizes(types, payload("deep", "T0") + "," + payload("mid", "T6[2]"));
    CHECK(p[0].size == 13 * 4);
    CHECK(p[1].size == 2 * 7 * 4);
  }

  SECTION("a struct used by many fields is sized once")
  {
    // F0 has 15 fields of F1, ... F5 has 15 fields of F6, F6 15 floats:
    // 15^7 floats, which walking every field one by one would visit.
    std::string types;
    for(int i = 0; i < 7; i++)
    {
      std::string fields;
      for(int f = 0; f < 15; f++)
        fields += (f ? "," : "") + field("f" + std::to_string(f), i == 6 ? "float" : "F" + std::to_string(i + 1));
      types += (i ? "," : "") + type("F" + std::to_string(i), fields);
    }
    const auto p = sizes(types, payload("wide", "F0"));
    CHECK(p[0].size == 170859375 * 4);
  }

  SECTION("a struct that contains itself has no size")
  {
    const auto p = sizes(
        type("A", field("b", "B")) + "," + type("B", field("a", "A[2]")) + ","
            + type("C", field("c", "C")),
        payload("a", "A") + "," + payload("b", "B") + "," + payload("c", "C"));
    CHECK(p[0].size == 0);
    CHECK(p[1].size == 0);
    CHECK(p[2].size == 0);
  }

  SECTION("structs nested more than 64 deep have no size")
  {
    std::string types;
    for(int i = 0; i < 200; i++)
      types += type("T" + std::to_string(i), field("n", "T" + std::to_string(i + 1))) + ",";
    types += type("T200", field("f", "float"));
    const auto p = sizes(types, payload("deep", "T0") + "," + payload("shallow", "T190"));
    CHECK(p[0].size == 0);
    CHECK(p[1].size == 4);
  }
}

TEST_CASE("RT parser: a value of the wrong type is an error", "[isf][rt]")
{
  const std::string hit = "#pragma stage closest_hit c\nvoid main() {}\n";
  const auto group = [](const std::string& keys) {
    return onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", " + keys + "}]";
  };
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"CLOSEST_HIT a number", shader(group("\"CLOSEST_HIT\": 3"), raygenOnly),
       {"HIT_GROUPS[0]", "CLOSEST_HIT must be a string, not a number"}},
      {"ANY_HIT an array", shader(group("\"ANY_HIT\": [\"a\"]"), raygenOnly),
       {"HIT_GROUPS[0]", "ANY_HIT must be a string, not an array"}},
      {"INTERSECTION a boolean", shader(group("\"INTERSECTION\": true"), raygenOnly),
       {"HIT_GROUPS[0]", "INTERSECTION must be a string, not a boolean"}},
      {"HIT_ATTRIBUTE an object", shader(group("\"INTERSECTION\": \"i\", \"HIT_ATTRIBUTE\": {}"), raygenOnly),
       {"HIT_GROUPS[0]", "HIT_ATTRIBUTE must be a string, not an object"}},
      {"hit group NAME a number",
       shader(onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": 1}]", raygenOnly),
       {"HIT_GROUPS[0]", "NAME must be a string, not a number"}},
      {"RAYS CLOSEST_HIT null",
       shader(group("\"CLOSEST_HIT\": \"c\", \"RAYS\": {\"primary\": {\"CLOSEST_HIT\": null}}"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "RAYS \"primary\"", "CLOSEST_HIT must be a string, not null"}},
      {"RAYS ANY_HIT a number",
       shader(group("\"RAYS\": {\"primary\": {\"ANY_HIT\": 0}}"), raygenOnly),
       {"HIT_GROUPS[0]", "RAYS \"primary\"", "ANY_HIT must be a string, not a number"}},

      {"payload SIZE a string",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"S\", \"SIZE\": \"x\"}]", raygenOnly),
       {"PAYLOADS[0]", "SIZE (in bytes) must be an integer >= 1, not a string"}},
      {"payload SIZE fractional",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"S\", \"SIZE\": 12.5}]", raygenOnly),
       {"PAYLOADS[0]", "SIZE (in bytes) must be an integer >= 1, got 12.5"}},
      {"payload SIZE zero",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"S\", \"SIZE\": 0}]", raygenOnly),
       {"PAYLOADS[0]", "SIZE (in bytes) must be an integer >= 1, got 0"}},
      {"payload SIZE negative",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"S\", \"SIZE\": -4}]", raygenOnly),
       {"PAYLOADS[0]", "SIZE (in bytes) must be an integer >= 1, got -4"}},
      {"payload TYPE a number",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": 3}]", raygenOnly),
       {"PAYLOADS[0]", "TYPE must be a string, not a number"}},
      {"payload NAME an array",
       shader("\"PAYLOADS\": [{\"NAME\": [\"p\"], \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS[0]", "NAME must be a string, not an array"}},
      {"payload with an unknown key",
       shader("\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"vec3\", \"SIZ\": 12}]", raygenOnly),
       {"PAYLOADS[0]", "unknown key \"SIZ\"", "NAME, TYPE, SIZE"}},
      {"hit attribute TYPE a boolean",
       shader("\"HIT_ATTRIBUTES\": [{\"NAME\": \"h\", \"TYPE\": false}]", raygenOnly),
       {"HIT_ATTRIBUTES[0]", "TYPE must be a string, not a boolean"}},
      {"callable data SIZE a string",
       shader("\"CALLABLE_DATA\": [{\"NAME\": \"d\", \"TYPE\": \"S\", \"SIZE\": \"12\"}]", raygenOnly),
       {"CALLABLE_DATA[0]", "SIZE (in bytes) must be an integer >= 1, not a string"}},

      {"miss NAME a number", shader(onePayload + ",\n\"MISS\": [{\"NAME\": 0}]", raygenOnly),
       {"MISS[0]", "NAME must be a string, not a number"}},
      {"miss PAYLOAD a number",
       shader(onePayload + ",\n\"MISS\": [{\"NAME\": \"sky\", \"PAYLOAD\": 0}]", raygenOnly),
       {"MISS[0]", "PAYLOAD must be a string, not a number"}},
      {"ray type PAYLOAD an array",
       shader(onePayload + ",\n\"RAY_TYPES\": [{\"NAME\": \"r\", \"PAYLOAD\": [\"prd\"]}]", raygenOnly),
       {"RAY_TYPES[0]", "PAYLOAD must be a string, not an array"}},
      {"callable DATA a boolean",
       shader("\"CALLABLES\": [{\"NAME\": \"f\", \"DATA\": true}]", raygenOnly),
       {"CALLABLES[0]", "DATA must be a string, not a boolean"}},

      {"fractional recursion depth", shader("\"MAX_RECURSION_DEPTH\": 1.7", raygenOnly),
       {"MAX_RECURSION_DEPTH must be an integer >= 0, got 1.7"}},
      {"recursion depth a string", shader("\"MAX_RECURSION_DEPTH\": \"2\"", raygenOnly),
       {"MAX_RECURSION_DEPTH must be an integer >= 0, not a string"}},
      {"recursion depth too large", shader("\"MAX_RECURSION_DEPTH\": 1e12", raygenOnly),
       {"MAX_RECURSION_DEPTH must be an integer >= 0"}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // A whole number written as a double is that number.
  auto p = parse(shader(
      "\"MAX_RECURSION_DEPTH\": 3.0,\n\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"S\", \"SIZE\": 24.0}]",
      raygenOnly));
  CHECK(p.data().raytrace.max_recursion_depth == 3);
  CHECK(p.data().raytrace.payloads[0].size == 24);
  CHECK(parse(shader("\"MAX_RECURSION_DEPTH\": 0", raygenOnly)).data().raytrace.max_recursion_depth == 0);
}

TEST_CASE("RT parser: counts the shader binding table cannot index are rejected", "[isf][rt]")
{
  const auto rayTypes = [](int n) {
    std::string s = "\"RAY_TYPES\": [";
    for(int i = 0; i < n; i++)
      s += (i ? ", \"r" : "\"r") + std::to_string(i) + "\"";
    return s + "]";
  };

  // 15 ray types: offsets 0..14 and a stride of 15 fit the 4 bits traceRayEXT
  // reads of each.
  {
    auto p = parse(shader(rayTypes(15), raygenOnly));
    CHECK(p.data().raytrace.ray_types.size() == 15);
    CHECK(p.data().raytrace.hit_record_stride() == 15);
    CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("#define RAY_TYPE_R14 14\n"));
    CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("#define RAY_TYPE_COUNT 15\n"));
  }
  // 16: the stride would be read as 0.
  for(int n : {16, 17, 40})
  {
    const std::string why = whyRejected(shader(rayTypes(n), raygenOnly));
    INFO(n << ": " << why);
    CHECK_THAT(why, ContainsSubstring("RAY_TYPES declares " + std::to_string(n) + " ray types"));
    CHECK_THAT(why, ContainsSubstring("at most 15"));
    CHECK_THAT(why, ContainsSubstring("sbtRecordStride"));
  }

  using isf::raytrace_count_error;
  using limits = isf::raytrace_limits;
  CHECK(limits::max_ray_types == 15);
  CHECK(raytrace_count_error(1, 0, 0).empty());
  CHECK(raytrace_count_error(15, limits::max_miss, limits::max_hit_groups).empty());
  CHECK_FALSE(raytrace_count_error(16, 0, 0).empty());

  CHECK_THAT(
      raytrace_count_error(1, limits::max_miss + 1, 0),
      ContainsSubstring("MISS declares " + std::to_string(limits::max_miss + 1) + " stages"));
  CHECK_THAT(
      raytrace_count_error(15, 0, limits::max_hit_groups + 1),
      ContainsSubstring(
          "HIT_GROUPS declares " + std::to_string(limits::max_hit_groups + 1) + " hit groups"));
  CHECK_FALSE(raytrace_count_error(15, 0, ~std::size_t(0)).empty());

  // What the limits allow, the shader binding table can index: missIndex is
  // 16 bits, and an instance's offset, hit group * ray types, 24 bits.
  CHECK(limits::max_miss <= 65536);
  CHECK((limits::max_hit_groups - 1) * limits::max_ray_types <= 16777215);
}

TEST_CASE("RT parser: the lists every generated stage repeats have a length limit", "[isf][rt]")
{
  using limits = isf::raytrace_limits;
  const auto variables = [](const char* key, std::size_t n) {
    std::string s = std::string{"\""} + key + "\": [";
    for(std::size_t i = 0; i < n; i++)
      s += std::string{i ? ", " : ""} + "{\"NAME\": \"v" + std::to_string(i)
           + "\", \"TYPE\": \"float\"}";
    return s + "]";
  };
  const auto names = [](const char* key, std::size_t n) {
    std::string s = std::string{"\""} + key + "\": [";
    for(std::size_t i = 0; i < n; i++)
      s += (i ? ", \"n" : "\"n") + std::to_string(i) + "\"";
    return s + "]";
  };
  const auto sections = [](const char* kind, std::size_t n) {
    std::string s;
    for(std::size_t i = 0; i < n; i++)
      s += std::string{"#pragma stage "} + kind + " n" + std::to_string(i) + "\nvoid main() {}\n";
    return s;
  };
  const auto refused = [](const std::string& source, const std::string& what, std::size_t max) {
    const std::string why = whyRejected(source);
    INFO(why.substr(0, 300));
    CHECK_THAT(why, ContainsSubstring(what));
    CHECK_THAT(why, ContainsSubstring("at most " + std::to_string(max)));
  };

  // PAYLOADS, HIT_ATTRIBUTES, CALLABLE_DATA.
  {
    const std::pair<const char*, std::size_t> lists[]{
        {"PAYLOADS", limits::max_payloads},
        {"HIT_ATTRIBUTES", limits::max_hit_attributes},
        {"CALLABLE_DATA", limits::max_callable_data}};
    for(const auto& [key, max] : lists)
    {
      INFO(key);
      refused(
          shader(variables(key, max + 1), raygenOnly),
          std::string{key} + " declares " + std::to_string(max + 1) + " entries", max);
      CHECK_NOTHROW(parse(shader(variables(key, max), raygenOnly)));
    }
    auto p = parse(shader(variables("PAYLOADS", limits::max_payloads), raygenOnly));
    CHECK(p.data().raytrace.payloads.size() == limits::max_payloads);
  }

  // MISS and CALLABLES: one stage each.
  {
    refused(
        shader(onePayload + ",\n" + names("MISS", limits::max_miss + 1), raygenOnly),
        "MISS declares " + std::to_string(limits::max_miss + 1) + " stages", limits::max_miss);
    auto p = parse(shader(
        onePayload + ",\n" + names("MISS", limits::max_miss),
        raygenOnly + sections("miss", limits::max_miss)));
    CHECK(p.data().raytrace.miss.size() == limits::max_miss);
    CHECK(p.raytrace_stages().size() == limits::max_miss + 1);
  }
  {
    const std::string data = "\"CALLABLE_DATA\": [{\"NAME\": \"io\", \"TYPE\": \"vec3\"}],\n";
    refused(
        shader(data + names("CALLABLES", limits::max_callables + 1), raygenOnly),
        "CALLABLES declares " + std::to_string(limits::max_callables + 1) + " stages",
        limits::max_callables);
    auto p = parse(shader(
        data + names("CALLABLES", limits::max_callables),
        raygenOnly + sections("callable", limits::max_callables)));
    CHECK(p.data().raytrace.callables.size() == limits::max_callables);
  }

  // HIT_GROUPS, with every ray type there can be.
  {
    const auto groups = [](std::size_t n) {
      std::string s = "\"RAY_TYPES\": [";
      for(std::size_t i = 0; i < limits::max_ray_types; i++)
        s += (i ? ", \"r" : "\"r") + std::to_string(i) + "\"";
      s += "],\n\"HIT_GROUPS\": [";
      for(std::size_t i = 0; i < n; i++)
        s += std::string{i ? ", " : ""} + "{\"NAME\": \"g" + std::to_string(i)
             + "\", \"CLOSEST_HIT\": \"c\"}";
      return s + "]";
    };
    const std::string hit = "#pragma stage closest_hit c\nvoid main() {}\n";
    refused(
        shader(onePayload + ",\n" + groups(limits::max_hit_groups + 1), raygenOnly + hit),
        "HIT_GROUPS declares " + std::to_string(limits::max_hit_groups + 1) + " hit groups",
        limits::max_hit_groups);
    auto p = parse(shader(onePayload + ",\n" + groups(limits::max_hit_groups), raygenOnly + hit));
    CHECK(p.data().raytrace.groups.size() == 1 + limits::max_hit_groups * limits::max_ray_types);
  }

  // "#pragma stage" sections, compiled or not.
  {
    const std::string why
        = whyRejected(shader("", raygenOnly + sections("miss", limits::max_stages)));
    INFO(why.substr(0, 300));
    CHECK_THAT(why, ContainsSubstring("\"#pragma stage\" sections"));
    CHECK_THAT(why, ContainsSubstring("at most " + std::to_string(limits::max_stages)));
    // The line of the first section past the limit: the header is 3 lines,
    // the ray generation stage 2, and so is each of the others.
    CHECK_THAT(why, ContainsSubstring("line " + std::to_string(6 + 2 * (limits::max_stages - 1))));
    auto p = parse(shader("", raygenOnly + sections("miss", limits::max_stages - 1)));
    CHECK(p.raytrace_stages().size() == 1);
    CHECK(p.data().warnings.size() == limits::max_stages - 1);
  }

  // Everything at its limit: what is generated stays small. (Without the
  // limits, ten thousand MISS names and their sections, a 350 kB file, were
  // gigabytes of generated stages.)
  {
    auto p = parse(shader(
        variables("PAYLOADS", limits::max_payloads) + ",\n"
            + "\"CALLABLE_DATA\": [{\"NAME\": \"io\", \"TYPE\": \"vec3\"}],\n"
            + "\"MISS\": [" + [&] {
                std::string s;
                for(std::size_t i = 0; i < limits::max_miss; i++)
                  s += std::string{i ? ", " : ""} + "{\"NAME\": \"n" + std::to_string(i)
                       + "\", \"PAYLOAD\": \"v0\"}";
                return s;
              }() + "]",
        raygenOnly + sections("miss", limits::max_miss)));
    std::size_t total = 0;
    for(const auto& st : p.raytrace_stages())
      total += st.size();
    CHECK(total < std::size_t(64) << 20);
  }
}

TEST_CASE("RT parser: a compute shader reads an acceleration structure", "[isf][rt]")
{
  // Through ray queries: the structure is declared after every other
  // resource, with the extension that gives rayQueryEXT.
  isf::parser p{
      {},
      "/*{ \"MODE\": \"COMPUTE_SHADER\","
      " \"RESOURCES\": [ { \"NAME\": \"img\", \"TYPE\": \"image\", \"ACCESS\": \"write_only\","
      " \"FORMAT\": \"rgba16f\", \"WIDTH\": \"64\", \"HEIGHT\": \"64\" } ],"
      " \"AUXILIARY\": [ { \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" } ],"
      " \"PASSES\": [ { \"LOCAL_SIZE\": [8, 8, 1],"
      " \"EXECUTION_MODEL\": { \"TYPE\": \"2D_IMAGE\", \"TARGET\": \"img\" } } ] }*/\n"
      "void main() { }",
      450, isf::parser::ShaderType::CSF};
  const auto d = p.data();
  REQUIRE(d.raytrace.acceleration_structures.size() == 1);
  const int binding = d.raytrace.acceleration_structures[0].binding;
  CHECK(binding >= 3);
  const std::string src = p.compute_shader();
  CHECK_THAT(src, ContainsSubstring("#extension GL_EXT_ray_query : require"));
  CHECK_THAT(
      src, ContainsSubstring(
               "layout(binding = " + std::to_string(binding)
               + ") uniform accelerationStructureEXT scene_tlas;"));
  // No other resource has its binding.
  std::size_t count = 0;
  const std::string needle = "binding = " + std::to_string(binding) + ")";
  const std::string needle2 = "binding = " + std::to_string(binding) + ",";
  for(auto at = src.find(needle); at != std::string::npos; at = src.find(needle, at + 1))
    count++;
  for(auto at = src.find(needle2); at != std::string::npos; at = src.find(needle2, at + 1))
    count++;
  CHECK(count == 1);
}

TEST_CASE("RT parser: a hit group declares its boxes, a structure its content", "[isf][rt]")
{
  const std::string stages = raygenOnly + "#pragma stage miss m\nvoid main() {}\n"
                             + "#pragma stage intersection i\nvoid main() {}\n"
                             + "#pragma stage closest_hit c\nvoid main() {}\n"
                             + "#pragma stage closest_hit t\nvoid main() {}\n";
  const std::string common
      = onePayload + R"_(, "MISS": [ "m" ], "HIT_ATTRIBUTES": [ { "NAME": "h", "TYPE": "vec3" } ])_";
  const auto groups = [](const std::string& more) {
    return R"_(, "HIT_GROUPS": [ { "NAME": "tri", "CLOSEST_HIT": "t" )_" + more
           + R"_( }, { "NAME": "balls", "INTERSECTION": "i", "CLOSEST_HIT": "c", "HIT_ATTRIBUTE": "h", "BOXES": "sphere_boxes" } ])_";
  };
  const auto structures = [](const std::string& content) {
    return R"_(, "AUXILIARY": [ { "NAME": "scene_tlas", "TYPE": "acceleration_structure" }, { "NAME": "box_tlas", "TYPE": "acceleration_structure")_"
           + content + " } ]";
  };

  {
    auto p = parse(shader(common + groups("") + structures(R"_(, "CONTENT": "boxes")_"), stages));
    const auto d = p.data();
    const auto& rt = d.raytrace;
    REQUIRE(rt.hit_groups.size() == 2);
    CHECK(rt.hit_groups[0].boxes.empty());
    CHECK(rt.hit_groups[1].boxes == "sphere_boxes");
    REQUIRE(rt.acceleration_structures.size() == 2);
    CHECK_FALSE(rt.acceleration_structures[0].boxes_only);
    CHECK(rt.acceleration_structures[1].boxes_only);
    CHECK(rt.acceleration_structures[0].binding != rt.acceleration_structures[1].binding);
  }
  {
    // "geometry" is the default, written out.
    auto p = parse(shader(common + groups("") + structures(R"_(, "CONTENT": "geometry")_"), stages));
    CHECK_FALSE(p.data().raytrace.acceleration_structures[1].boxes_only);
  }

  using Catch::Matchers::ContainsSubstring;
  // Boxes need the stage that says what is in them.
  CHECK_THAT(
      whyRejected(shader(
          common + groups(R"_(, "BOXES": "other_boxes")_") + structures(""), stages)),
      ContainsSubstring("HIT_GROUPS[0]") && ContainsSubstring("BOXES needs an INTERSECTION"));
  CHECK_THAT(
      whyRejected(shader(common + groups("") + structures(R"_(, "CONTENT": "spheres")_"), stages)),
      ContainsSubstring("CONTENT") && ContainsSubstring("\"geometry\"")
          && ContainsSubstring("\"boxes\""));
  // A structure of boxes in a shader that declares none.
  CHECK_THAT(
      whyRejected(shader(
          common + R"_(, "HIT_GROUPS": [ { "NAME": "tri", "CLOSEST_HIT": "t" } ])_"
              + structures(R"_(, "CONTENT": "boxes")_"),
          stages)),
      ContainsSubstring("box_tlas") && ContainsSubstring("no hit group declares BOXES"));
}

TEST_CASE("RT parser: an acceleration structure outside a ray tracing pipeline", "[isf][rt]")
{
  // Fragment shaders have no ray queries yet.
  try
  {
    isf::parser r{
        "void main() { gl_Position = vec4(0.0); }",
        "/*{ \"MODE\": \"RAW_RASTER_PIPELINE\", \"VERTEX_INPUTS\": [],"
        " \"AUXILIARY\": [ { \"NAME\": \"tlas\", \"TYPE\": \"acceleration_structure\" } ] }*/\n"
        "void main() { isf_FragColor = vec4(1.0); }",
        450, isf::parser::ShaderType::RawRasterPipeline};
    FAIL("accepted");
  }
  catch(const isf::invalid_file& e)
  {
    CHECK_THAT(e.what(), ContainsSubstring("AUXILIARY \"tlas\""));
    CHECK_THAT(e.what(), ContainsSubstring("only supported by RAW_RAYTRACE_PIPELINE"));
  }
}

TEST_CASE("RT parser: payload sizes", "[isf][rt]")
{
  // Several payloads and one unnamed ray type: fine while no hit stage has to
  // be told which one it receives.
  auto p = parse(shader(
      R"_("TYPES": [
    { "NAME": "Inner", "LAYOUT": [ { "NAME": "m", "TYPE": "mat3" }, { "NAME": "d", "TYPE": "dvec2" } ] },
    { "NAME": "Outer", "LAYOUT": [ { "NAME": "i", "TYPE": "Inner[2]" }, { "NAME": "f", "TYPE": "uint" } ] } ],
  "PAYLOADS": [
    { "NAME": "a", "TYPE": "float" },
    { "NAME": "b", "TYPE": "ivec3" },
    { "NAME": "c", "TYPE": "mat4x3" },
    { "NAME": "e", "TYPE": "Outer" },
    { "NAME": "f", "TYPE": "vec4[3]" },
    { "NAME": "g", "TYPE": "NotInTypes" },
    { "NAME": "h", "TYPE": "NotInTypes", "SIZE": 24 } ])_",
      raygenOnly));
  const auto rt = p.data().raytrace;
  REQUIRE(rt.payloads.size() == 7);
  CHECK(rt.payloads[0].size == 4);
  CHECK(rt.payloads[1].size == 12);
  CHECK(rt.payloads[2].size == 48);
  CHECK(rt.payloads[3].size == 2 * (36 + 16) + 4);
  CHECK(rt.payloads[4].size == 48);
  CHECK(rt.payloads[5].size == 0); // a struct the header does not describe
  CHECK(rt.payloads[6].size == 24);
  CHECK(rt.max_payload_size == 108);
}

TEST_CASE("RT parser: capability defines", "[isf][rt]")
{
  CHECK(isf::raytrace_capability_defines({}) == "#define ISF_RT_MAX_RECURSION_DEPTH 1\n");
  CHECK(
      isf::raytrace_capability_defines(
          {.invocation_reorder = true, .opacity_micromap = true, .max_recursion_depth = 31})
      == "#define ISF_RT_INVOCATION_REORDER 1\n"
         "#define ISF_RT_OPACITY_MICROMAP 1\n"
         "#define ISF_RT_MAX_RECURSION_DEPTH 31\n");

  // The stages turn them into the matching GLSL extensions.
  auto p = parse(shader("", raygenOnly));
  const auto& s = p.raytrace_stages()[0];
  CHECK_THAT(s, ContainsSubstring("#if defined(ISF_RT_INVOCATION_REORDER)\n#extension GL_EXT_shader_invocation_reorder : require\n#endif\n"));
  CHECK_THAT(s, ContainsSubstring("#if defined(ISF_RT_OPACITY_MICROMAP)\n#extension GL_EXT_opacity_micromap : require\n#endif\n"));
}

TEST_CASE("RT parser: MAX_RECURSION_DEPTH is never above the device's limit", "[isf][rt]")
{
  // The pipeline is created with the lower of what the header asks and what
  // the device allows; a stage that bounds its traces with the define gets
  // the same number. The device's limit arrives as a preamble define.
  auto p = parse(shader(onePayload + ", \"MAX_RECURSION_DEPTH\": 10", raygenOnly));
  const auto& s = p.raytrace_stages()[0];
  CHECK_THAT(s, ContainsSubstring("#define MAX_RECURSION_DEPTH 10\n"));
  CHECK_THAT(
      s, ContainsSubstring(
             "#if defined(ISF_RT_MAX_RECURSION_DEPTH) && ISF_RT_MAX_RECURSION_DEPTH < 10\n"
             "#undef MAX_RECURSION_DEPTH\n"
             "#define MAX_RECURSION_DEPTH ISF_RT_MAX_RECURSION_DEPTH\n"
             "#endif\n"));
}

TEST_CASE("RT parser: an array size nested too deep is refused, not followed", "[isf][rt]")
{
  // Each parenthesis or sign of an array size is a level of the parser: a
  // header with a hundred thousand of them is an error, not a stack to fill.
  const auto payload = [](const std::string& extent) {
    return shader(
        "\"PAYLOADS\": [{\"NAME\": \"p\", \"TYPE\": \"float[" + extent + "]\"}]", raygenOnly);
  };
  CHECK_THAT(whyRejected(payload(std::string(100000, '(') + "2")), ContainsSubstring("array size"));
  CHECK_THAT(whyRejected(payload(std::string(100000, '-') + "2")), ContainsSubstring("array size"));
  // What a person writes still goes through.
  CHECK(whyRejected(payload("((2 + 2) * -(-2))")) == "(accepted)");
}

// -----------------------------------------------------------------------------
// "SCENE_GEOMETRY": true

namespace
{
const char* const kSceneAuxiliaries[] = {
    "scene_rt_draws",      "scene_indices",     "scene_vtx_position",
    "scene_vtx_normal",    "scene_vtx_texcoord0", "scene_vtx_tangent",
    "scene_vtx_color0",    "scene_vtx_texcoord1",
    "scene_vtx_position_deformed", "scene_vtx_normal_deformed",
    "scene_vtx_tangent_deformed",  "scene_vtx_position_deformed_prev",
    "scene_instance_attribs",      "scene_instance_attribs_prev",
    "per_draws"};

bool hasAuxiliary(const isf::descriptor& d, std::string_view name)
{
  for(const auto& aux : d.auxiliary)
    if(aux.name == name)
      return true;
  return false;
}
}

TEST_CASE("RT parser: SCENE_GEOMETRY is off unless asked for, and changes nothing then", "[isf][rt][scene]")
{
  auto plain = parse(shader("", raygenOnly));
  CHECK_FALSE(plain.data().scene_geometry);
  for(const char* name : kSceneAuxiliaries)
  {
    INFO(name);
    CHECK_FALSE(hasAuxiliary(plain.data(), name));
  }
  const auto& s = plain.raytrace_stages()[0];
  CHECK_THAT(s, !ContainsSubstring("isf_scene_"));
  CHECK_THAT(s, !ContainsSubstring("isf_hit_"));
  CHECK_THAT(s, !ContainsSubstring("isf_rq_"));
  CHECK_THAT(s, !ContainsSubstring("ISF_RT_MASK_"));
  CHECK_THAT(s, !ContainsSubstring("RtDraw"));

  // false is off, and generates the same stage as a header without the key
  // (with another key on that line, for the line numbers of the stage).
  auto off = parse(shader("\"SCENE_GEOMETRY\": false", raygenOnly));
  auto other = parse(shader("\"DESCRIPTION\": \"none\"", raygenOnly));
  CHECK_FALSE(off.data().scene_geometry);
  CHECK(off.raytrace_stages()[0] == other.raytrace_stages()[0]);
}

TEST_CASE("RT parser: SCENE_GEOMETRY declares the scene's streams and per-draw table", "[isf][rt][scene]")
{
  auto p = parse(shader("\"SCENE_GEOMETRY\": true", raygenOnly));
  const auto d = p.data();
  CHECK(d.scene_geometry);
  CHECK(d.warnings.empty());

  // Read-only storage buffers, matched by name against the geometry.
  for(const char* name : kSceneAuxiliaries)
  {
    INFO(name);
    REQUIRE(hasAuxiliary(d, name));
    for(const auto& aux : d.auxiliary)
      if(aux.name == name)
      {
        CHECK(aux.access == "read_only");
        CHECK_FALSE(aux.is_uniform);
        CHECK_FALSE(aux.persistent);
        REQUIRE(aux.layout.size() == 1);
        CHECK(aux.layout[0].name == "data");
      }
  }

  // One binding each, after the camera block (3) and before the structure
  // and the output: 4 to 18, then scene_tlas at 19 and outputImage at 20.
  const auto& s = p.raytrace_stages()[0];
  const auto b = bindings(s);
  const auto bindingOf = [&](const std::string& what) {
    for(const auto& [n, line] : b)
      if(line.find(what) != std::string::npos)
        return n;
    return -1;
  };
  CHECK(bindingOf("camera_buf") == 3);
  CHECK(bindingOf("readonly buffer scene_rt_draws_buf") == 4);
  CHECK(bindingOf("readonly buffer scene_indices_buf") == 5);
  CHECK(bindingOf("readonly buffer scene_vtx_position_buf") == 6);
  CHECK(bindingOf("readonly buffer scene_vtx_normal_buf") == 7);
  CHECK(bindingOf("readonly buffer scene_vtx_texcoord0_buf") == 8);
  CHECK(bindingOf("readonly buffer scene_vtx_tangent_buf") == 9);
  CHECK(bindingOf("readonly buffer scene_vtx_color0_buf") == 10);
  CHECK(bindingOf("readonly buffer scene_vtx_texcoord1_buf") == 11);
  CHECK(bindingOf("readonly buffer scene_vtx_position_deformed_buf") == 12);
  CHECK(bindingOf("readonly buffer scene_vtx_normal_deformed_buf") == 13);
  CHECK(bindingOf("readonly buffer scene_vtx_tangent_deformed_buf") == 14);
  CHECK(bindingOf("readonly buffer scene_vtx_position_deformed_prev_buf") == 15);
  CHECK(bindingOf("readonly buffer scene_instance_attribs_buf") == 16);
  CHECK(bindingOf("readonly buffer scene_instance_attribs_prev_buf") == 17);
  CHECK(bindingOf("readonly buffer per_draws_buf") == 18);
  CHECK(bindingOf("accelerationStructureEXT scene_tlas") == 19);
  CHECK(d.raytrace.acceleration_structures[0].binding == 19);
  REQUIRE(d.raytrace.output_bindings.size() == 1);
  CHECK(d.raytrace.output_bindings[0] == 20);

  // The row type, twelve uint, and the layouts the helpers read.
  CHECK_THAT(s, ContainsSubstring("struct RtDraw"));
  for(const char* field :
      {"uint first_index;", "uint base_vertex;", "uint index_count;", "uint vertex_count;",
       "uint material_index;", "uint flags;", "uint deformed_vertex;",
       "uint deformed_vertex_prev;", "uint inst_slot_base;", "uint tlas_instance_base;",
       "uint transform_slot;", "uint emitter_index;"})
  {
    INFO(field);
    CHECK(count(s, field) >= 1);
  }
  CHECK_THAT(s, ContainsSubstring("RtDraw data[];"));
  CHECK_THAT(s, ContainsSubstring("isf_per_draw_t data[];"));

  // The request the node makes of the preprocessor is unchanged by the key:
  // it is the structure's name that asks.
  CHECK(d.raytrace.acceleration_structures[0].name == "scene_tlas");
}

TEST_CASE("RT parser: SCENE_GEOMETRY helpers, stage by stage", "[isf][rt][scene]")
{
  auto p = parse(fixture("rt-scene-geometry.rt"));
  const auto d = p.data();
  const auto& rt = d.raytrace;
  CHECK(d.warnings.empty());
  REQUIRE(rt.stages.size() == 6);
  const auto& stages = p.raytrace_stages();

  const auto stage = [&](raytrace_stage_kind kind, const char* name) -> const std::string& {
    const int i = stageIndex(rt, kind, name);
    REQUIRE(i >= 0);
    return stages[i];
  };
  const auto& raygen = stage(raytrace_stage_kind::raygen, "raygen");
  const auto& miss = stage(raytrace_stage_kind::miss, "sky");
  const auto& chit = stage(raytrace_stage_kind::closest_hit, "shade");
  const auto& ahit = stage(raytrace_stage_kind::any_hit, "cut");
  const auto& isect = stage(raytrace_stage_kind::intersection, "sphere");
  const auto& sphere = stage(raytrace_stage_kind::closest_hit, "sphere_shade");

  // In every stage: the constants, the scene helpers, the ray query ones.
  for(const std::string* s : {&raygen, &miss, &chit, &ahit, &isect, &sphere})
  {
    CHECK(count(*s, "#define ISF_SCENE_GEOMETRY 1") == 1);
    for(const char* macro :
        {"#define ISF_RT_MASK_VISIBLE 0x01", "#define ISF_RT_MASK_SHADOW_CASTER 0x02",
         "#define ISF_RT_MASK_REFLECTION_CASTER 0x04", "#define ISF_RT_MASK_ALPHA_BLEND 0x08",
         "#define ISF_RT_MASK_EMISSIVE 0x10", "#define ISF_RT_MASK_DEFORMING 0x20",
         "#define ISF_RT_MASK_USER0 0x40", "#define ISF_RT_MASK_USER1 0x80",
         "#define ISF_RT_MASK_ALL 0xFF", "#define ISF_RT_DRAW_INSTANCE_GROUP 0x002u",
         "#define ISF_RT_DRAW_DOUBLE_SIDED 0x020u", "#define ISF_RT_DRAW_ALPHA_MASK 0x040u",
         "#define ISF_RT_DRAW_ALPHA_BLEND 0x080u",
         "#define ISF_RT_DRAW_SKINNED_BIND_POSE 0x100u",
         "#define ISF_RT_NO_INSTANCE 0xFFFFFFFFu"})
    {
      INFO(macro);
      CHECK(count(*s, macro) == 1);
    }
    for(const char* fn :
        {"RtDraw isf_scene_draw(uint draw)", "uvec3 isf_scene_triangle(RtDraw d, uint prim)",
         "vec3 isf_bary3(vec2 b)", "vec3 isf_scene_position_object(RtDraw d, uvec3 t, vec3 b)",
         "vec3 isf_scene_normal_object(RtDraw d, uvec3 t, vec3 b)",
         "vec4 isf_scene_tangent_object(RtDraw d, uvec3 t, vec3 b)",
         "vec2 isf_scene_uv(RtDraw d, uvec3 t, vec3 b, int set)",
         "vec4 isf_scene_color(RtDraw d, uvec3 t, vec3 b)", "uint isf_rq_draw(rayQueryEXT q)",
         "RtDraw isf_rq_draw_info(rayQueryEXT q)", "uint isf_rq_material_index(rayQueryEXT q)",
         "uvec3 isf_rq_triangle(rayQueryEXT q)", "vec3 isf_rq_barycentrics(rayQueryEXT q)",
         "vec3 isf_rq_position_object(rayQueryEXT q)", "vec3 isf_rq_position(rayQueryEXT q)",
         "vec3 isf_rq_geometric_normal(rayQueryEXT q)", "vec3 isf_rq_normal(rayQueryEXT q)",
         "vec4 isf_rq_tangent(rayQueryEXT q)", "vec2 isf_rq_uv(rayQueryEXT q, int set)",
         "vec4 isf_rq_color(rayQueryEXT q)", "bool isf_rq_front_facing(rayQueryEXT q)",
         "uint isf_rq_instance_slot(rayQueryEXT q)", "Material isf_rq_material(rayQueryEXT q)"})
    {
      INFO(fn);
      CHECK(count(*s, fn) == 1);
    }
  }

  // The hit helpers: in the closest-hit and any-hit stages of the triangle
  // group, after the barycentrics they read and before the shader's code.
  const char* const hitHelpers[] = {
      "uint isf_hit_draw()", "RtDraw isf_hit_draw_info()", "uint isf_hit_material_index()",
      "uvec3 isf_hit_triangle()", "vec3 isf_hit_barycentrics()",
      "vec3 isf_hit_position_object()", "vec3 isf_hit_position()",
      "vec3 isf_hit_geometric_normal()", "vec3 isf_hit_normal()", "vec4 isf_hit_tangent()",
      "vec2 isf_hit_uv(int set)", "vec4 isf_hit_color()", "bool isf_hit_front_facing()",
      "uint isf_hit_instance_slot()", "Material isf_hit_material()"};
  for(const std::string* s : {&chit, &ahit})
  {
    for(const char* fn : hitHelpers)
    {
      INFO(fn);
      CHECK(count(*s, fn) == 1);
    }
    const auto attribute = s->find("hitAttributeEXT vec2 isf_HitBarycentrics;");
    const auto helper = s->find("uint isf_hit_draw()");
    const auto common = s->find("vec3 firstVertexNormal(uint draw)");
    REQUIRE(attribute != std::string::npos);
    REQUIRE(helper != std::string::npos);
    REQUIRE(common != std::string::npos);
    CHECK(attribute < helper);
    CHECK(helper < common);
  }
  // Not where there is no triangle hit: the other stages, and the stages of
  // the procedural group.
  for(const std::string* s : {&raygen, &miss, &isect, &sphere})
    for(const char* fn : hitHelpers)
    {
      INFO(fn);
      CHECK(count(*s, fn) == 0);
    }

  // The material entry comes from the field of scene_materials that is an
  // array of the shader's Material type.
  CHECK_THAT(chit, ContainsSubstring("return scene_materials.entries[isf_hit_material_index()];"));
  CHECK_THAT(raygen, ContainsSubstring("return scene_materials.entries[isf_rq_material_index(q)];"));

  // The run of two texture arrays is one array of textures and one sampler,
  // as in a raster shader: what the node binds as separate images and sampler.
  CHECK_THAT(chit, ContainsSubstring("uniform texture2DArray materialArray_tex[2];"));
  CHECK_THAT(chit, ContainsSubstring("uniform sampler materialArray_smp;"));
}

TEST_CASE("RT parser: SCENE_GEOMETRY without the Material type has no material helper", "[isf][rt][scene]")
{
  // No TYPES: nothing to return.
  {
    auto p = parse(shader(
        "\"SCENE_GEOMETRY\": true,\n" + onePayload + R"_(,
  "MISS": [ "sky" ], "HIT_GROUPS": [ { "NAME": "g", "CLOSEST_HIT": "hit" } ])_",
        raygenOnly + "#pragma stage miss sky\nvoid main() {}\n"
                     "#pragma stage closest_hit hit\nvoid main() {}\n"));
    for(const auto& s : p.raytrace_stages())
    {
      CHECK(count(s, "isf_hit_material()") == 0);
      CHECK(count(s, "isf_rq_material(") == 0);
    }
    const int hit = stageIndex(p.data().raytrace, raytrace_stage_kind::closest_hit, "hit");
    REQUIRE(hit >= 0);
    CHECK(count(p.raytrace_stages()[hit], "uint isf_hit_material_index()") == 1);
  }
  // The type without scene_materials, and scene_materials of another type.
  for(const char* aux :
      {"", R"_(, "AUXILIARY": [ { "NAME": "scene_materials", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "entries", "TYPE": "vec4[]" } ] } ])_"})
  {
    auto p = parse(shader(
        std::string{"\"SCENE_GEOMETRY\": true,\n"}
            + R"_("TYPES": [ { "NAME": "Material", "LAYOUT": [ { "NAME": "baseColor", "TYPE": "vec4" } ] } ])_"
            + aux,
        raygenOnly));
    CHECK(count(p.raytrace_stages()[0], "isf_rq_material(") == 0);
  }
}

TEST_CASE("RT parser: SCENE_GEOMETRY keeps the shader's per_draws and refuses its own names", "[isf][rt][scene]")
{
  // per_draws is declared by the raster presets with their own type: kept.
  {
    auto p = parse(shader(
        R"_("SCENE_GEOMETRY": true,
  "TYPES": [ { "NAME": "PerDraw", "LAYOUT": [ { "NAME": "model", "TYPE": "mat4" } ] } ],
  "AUXILIARY": [ { "NAME": "per_draws", "ACCESS": "read_only",
                   "LAYOUT": [ { "NAME": "entries", "TYPE": "PerDraw[]" } ] } ])_",
        raygenOnly));
    const auto& s = p.raytrace_stages()[0];
    CHECK_THAT(s, ContainsSubstring("PerDraw entries[];"));
    CHECK(count(s, "isf_per_draw_t") == 0);
    CHECK(count(s, "buffer per_draws_buf") == 1);
  }

  // A field named like the placeholder the helpers are written with: the
  // parser comes back (it used to replace the name by itself for ever), and
  // refuses a name that is no identifier.
  for(const char* extra : {"", ", \"SCENE_EMITTERS\": true"})
  {
    const std::string why = whyRejected(shader(
        std::string{R"_("SCENE_GEOMETRY": true,
  "TYPES": [ { "NAME": "PerDraw", "LAYOUT": [ { "NAME": "model", "TYPE": "mat4" } ] } ],
  "AUXILIARY": [ { "NAME": "per_draws", "ACCESS": "read_only",
                   "LAYOUT": [ { "NAME": "x@PER_DRAWS_FIELD@", "TYPE": "PerDraw[]" } ] } ])_"}
            + extra,
        raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("AUXILIARY \"per_draws\""));
    CHECK_THAT(why, ContainsSubstring("LAYOUT field \"x@PER_DRAWS_FIELD@\""));
    CHECK_THAT(why, ContainsSubstring("GLSL identifier"));
  }

  // What the helpers read cannot be declared with another layout.
  for(const char* name :
      {"scene_rt_draws", "scene_indices", "scene_vtx_position", "scene_vtx_normal",
       "scene_vtx_texcoord0", "scene_vtx_tangent", "scene_vtx_color0", "scene_vtx_texcoord1"})
  {
    const std::string why = whyRejected(shader(
        std::string{"\"SCENE_GEOMETRY\": true,\n  \"AUXILIARY\": [ { \"NAME\": \""} + name
            + "\", \"ACCESS\": \"read_only\", \"LAYOUT\": [ { \"NAME\": \"v\", \"TYPE\": "
              "\"vec4[]\" } ] } ]",
        raygenOnly));
    INFO(name << ": " << why);
    CHECK_THAT(why, ContainsSubstring(std::string{"\""} + name + "\" is declared by \"SCENE_GEOMETRY\": true"));
  }
  // Without the key they are the shader's to declare.
  CHECK(whyRejected(shader(
            R"_("AUXILIARY": [ { "NAME": "scene_rt_draws", "ACCESS": "read_only",
                   "LAYOUT": [ { "NAME": "words", "TYPE": "uint[]" } ] } ])_",
            raygenOnly))
        == "(accepted)");

  const std::string type = whyRejected(shader(
      R"_("SCENE_GEOMETRY": true,
  "TYPES": [ { "NAME": "RtDraw", "LAYOUT": [ { "NAME": "x", "TYPE": "uint" } ] } ])_",
      raygenOnly));
  INFO(type);
  CHECK_THAT(type, ContainsSubstring("TYPES \"RtDraw\" is declared by \"SCENE_GEOMETRY\": true"));
}

// -----------------------------------------------------------------------------
// "SCENE_EMITTERS": true

TEST_CASE("RT parser: SCENE_EMITTERS is off unless asked for, and changes nothing then", "[isf][rt][scene][emitters]")
{
  auto geometry = parse(shader("\"SCENE_GEOMETRY\": true", raygenOnly));
  CHECK_FALSE(geometry.data().scene_emitters);
  for(const char* name : {"scene_emitters", "scene_emitter_alias", "scene_emitter_tri_cdf"})
  {
    INFO(name);
    CHECK_FALSE(hasAuxiliary(geometry.data(), name));
  }
  const auto& s = geometry.raytrace_stages()[0];
  CHECK_THAT(s, !ContainsSubstring("isf_sample_emitter"));
  CHECK_THAT(s, !ContainsSubstring("isf_emitter_"));
  CHECK_THAT(s, !ContainsSubstring("RtEmitter"));
  CHECK_THAT(s, !ContainsSubstring("ISF_SCENE_EMITTERS"));

  // false is off, and generates the same stage as SCENE_GEOMETRY alone
  // (with another key on that line, for the line numbers of the stage).
  auto off = parse(
      shader("\"SCENE_GEOMETRY\": true,\n  \"SCENE_EMITTERS\": false", raygenOnly));
  auto other = parse(
      shader("\"SCENE_GEOMETRY\": true,\n  \"DESCRIPTION\": \"none\"", raygenOnly));
  CHECK_FALSE(off.data().scene_emitters);
  CHECK(off.raytrace_stages()[0] == other.raytrace_stages()[0]);
}

TEST_CASE("RT parser: SCENE_EMITTERS declares the emitter tables and their helpers", "[isf][rt][scene][emitters]")
{
  auto p = parse(fixture("rt-scene-emitters.rt"));
  const auto d = p.data();
  const auto& rt = d.raytrace;
  CHECK(d.warnings.empty());
  CHECK(d.scene_geometry);
  CHECK(d.scene_emitters);
  REQUIRE(rt.stages.size() == 4);
  for(const char* name : {"scene_emitters", "scene_emitter_alias", "scene_emitter_tri_cdf"})
  {
    INFO(name);
    CHECK(hasAuxiliary(d, name));
  }
  const auto& stages = p.raytrace_stages();
  const auto stage = [&](raytrace_stage_kind kind, const char* name) -> const std::string& {
    const int i = stageIndex(rt, kind, name);
    REQUIRE(i >= 0);
    return stages[i];
  };
  const auto& raygen = stage(raytrace_stage_kind::raygen, "raygen");
  const auto& miss = stage(raytrace_stage_kind::miss, "sky");
  const auto& chit = stage(raytrace_stage_kind::closest_hit, "shade");
  const auto& ahit = stage(raytrace_stage_kind::any_hit, "cut");

  for(const std::string* s : {&raygen, &miss, &chit, &ahit})
  {
    CHECK(count(*s, "#define ISF_SCENE_EMITTERS 1") == 1);
    CHECK(count(*s, "#define ISF_RT_NO_EMITTER 0xFFFFFFFFu") == 1);
    // The tables, with the layouts of score::gfx::SceneEmitter*GPU.
    CHECK_THAT(*s, ContainsSubstring("struct RtEmitter"));
    CHECK_THAT(*s, ContainsSubstring("struct RtEmitterAlias"));
    CHECK_THAT(*s, ContainsSubstring("uint cdf_offset;"));
    CHECK_THAT(*s, ContainsSubstring("float probability;"));
    CHECK_THAT(*s, ContainsSubstring("RtEmitter data[];"));
    CHECK_THAT(*s, ContainsSubstring("RtEmitterAlias data[];"));
    CHECK_THAT(*s, ContainsSubstring("float total_weight;"));
    CHECK(count(*s, "buffer scene_emitters_buf") == 1);
    CHECK(count(*s, "buffer scene_emitter_alias_buf") == 1);
    CHECK(count(*s, "buffer scene_emitter_tri_cdf_buf") == 1);
    for(const char* helper :
        {"struct IsfEmitterSample", "uint isf_emitter_count()", "uint isf_emitter_pick(float u)",
         "float isf_emitter_triangle_probability(RtEmitter e, uint prim)",
         "uint isf_emitter_triangle_pick(RtEmitter e, float u)",
         "void isf_scene_triangle_world(uint draw, uint prim, out vec3 p0, out vec3 p1, out vec3 p2)",
         "bool isf_sample_emitter(vec4 u, out IsfEmitterSample s)",
         "float isf_emitter_pdf(uint draw, uint prim, float area)",
         "float isf_rq_emitter_pdf(rayQueryEXT q)"})
    {
      INFO(helper);
      CHECK(count(*s, helper) == 1);
    }
    // The draw's transform is read from the per_draws the parser declared:
    // by the triangle helper, and for the instances of an emitting group.
    CHECK(count(*s, "per_draws.data[draw].model") == 2);
    CHECK(count(*s, "per_draws.data[s.draw].model") == 1);
    CHECK(count(*s, "@PER_DRAWS_FIELD@") == 0);
  }
  // What is about the hit of this invocation: only where there is one.
  for(const char* helper :
      {"uint isf_hit_emitter()", "float isf_hit_triangle_area()", "float isf_hit_emitter_pdf()"})
  {
    INFO(helper);
    CHECK(count(chit, helper) == 1);
    CHECK(count(ahit, helper) == 1);
    CHECK(count(raygen, helper) == 0);
    CHECK(count(miss, helper) == 0);
  }
}

TEST_CASE("RT parser: SCENE_EMITTERS reads the shader's own per_draws, and refuses its own names", "[isf][rt][scene][emitters]")
{
  {
    auto p = parse(shader(
        R"_("SCENE_GEOMETRY": true,
  "SCENE_EMITTERS": true,
  "TYPES": [ { "NAME": "PerDraw", "LAYOUT": [ { "NAME": "model", "TYPE": "mat4" } ] } ],
  "AUXILIARY": [ { "NAME": "per_draws", "ACCESS": "read_only",
                   "LAYOUT": [ { "NAME": "entries", "TYPE": "PerDraw[]" } ] } ])_",
        raygenOnly));
    const auto& s = p.raytrace_stages()[0];
    CHECK(count(s, "per_draws.entries[draw].model") == 2);
    CHECK(count(s, "per_draws.data[draw]") == 0);
  }
  for(const char* name : {"scene_emitters", "scene_emitter_alias", "scene_emitter_tri_cdf"})
  {
    const std::string why = whyRejected(shader(
        std::string{"\"SCENE_GEOMETRY\": true,\n  \"SCENE_EMITTERS\": true,\n  "
                    "\"AUXILIARY\": [ { \"NAME\": \""}
            + name
            + "\", \"ACCESS\": \"read_only\", \"LAYOUT\": [ { \"NAME\": \"v\", \"TYPE\": "
              "\"vec4[]\" } ] } ]",
        raygenOnly));
    INFO(name << ": " << why);
    CHECK_THAT(
        why, ContainsSubstring(
                 std::string{"\""} + name + "\" is declared by \"SCENE_EMITTERS\": true"));
  }
  const std::string type = whyRejected(shader(
      R"_("SCENE_GEOMETRY": true,
  "SCENE_EMITTERS": true,
  "TYPES": [ { "NAME": "RtEmitter", "LAYOUT": [ { "NAME": "x", "TYPE": "uint" } ] } ])_",
      raygenOnly));
  INFO(type);
  CHECK_THAT(type, ContainsSubstring("TYPES \"RtEmitter\" is declared by \"SCENE_EMITTERS\": true"));

  // The tables refer to the scene's draws: not without them.
  const std::string alone = whyRejected(shader("\"SCENE_EMITTERS\": true", raygenOnly));
  INFO(alone);
  CHECK_THAT(alone, ContainsSubstring("\"SCENE_EMITTERS\": true needs \"SCENE_GEOMETRY\": true"));
}

TEST_CASE("RT parser: SCENE_GEOMETRY outside a ray tracing pipeline is ignored, with a warning", "[isf][rt][scene]")
{
  const std::string raster = R"_(/*{
  "MODE": "RAW_RASTER_PIPELINE",
  "SCENE_GEOMETRY": true
}*/
void main() { isf_FragColor = vec4(1.0); }
)_";
  isf::parser p{"void main() { gl_Position = vec4(0.0); }\n", raster, 450,
                isf::parser::ShaderType::Autodetect};
  const auto d = p.data();
  CHECK_FALSE(d.scene_geometry);
  bool warned = false;
  for(const auto& w : d.warnings)
    warned = warned || w.find("SCENE_GEOMETRY") != std::string::npos;
  CHECK(warned);
  CHECK_FALSE(hasAuxiliary(d, "scene_rt_draws"));
  CHECK_THAT(p.fragment(), !ContainsSubstring("isf_scene_"));
}

TEST_CASE("RT parser: a name of the generated stages is not taken twice", "[isf][rt]")
{
  const std::string buffer
      = R"_("ACCESS": "read_only", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[]" } ])_";
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      // What the generator declares on its own.
      {"payload named like the camera block",
       shader("\"PAYLOADS\": [{\"NAME\": \"camera\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"camera\"", "\"camera\" of the generated code", "both declared as \"camera\""}},
      {"output named like a scene buffer",
       shader("\"SCENE_GEOMETRY\": true,\n\"OUTPUTS\": [{\"NAME\": \"scene_indices\"}]", raygenOnly),
       {"OUTPUTS \"scene_indices\"", "\"scene_indices\" of the generated code"}},
      {"payload named like a scene type",
       shader("\"SCENE_GEOMETRY\": true,\n\"PAYLOADS\": [{\"NAME\": \"RtDraw\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"RtDraw\"", "the type \"RtDraw\" of the generated code"}},
      {"auxiliary buffer named like the default output",
       shader("\"AUXILIARY\": [{\"NAME\": \"outputImage\", " + buffer + "}]", raygenOnly),
       {"AUXILIARY \"outputImage\"", "the default output \"outputImage\""}},

      // Two sections of the header.
      {"auxiliary buffer and payload",
       shader(onePayload + ",\n\"AUXILIARY\": [{\"NAME\": \"prd\", " + buffer + "}]", raygenOnly),
       {"AUXILIARY \"prd\"", "PAYLOADS \"prd\"", "both declared as \"prd\""}},
      {"auxiliary buffer and output",
       shader("\"OUTPUTS\": [{\"NAME\": \"lights\"}],\n\"AUXILIARY\": [{\"NAME\": \"lights\", " + buffer + "}]", raygenOnly),
       {"AUXILIARY \"lights\"", "OUTPUTS \"lights\"", "both declared as \"lights\""}},
      {"the block of an auxiliary buffer and a payload",
       shader(
           "\"PAYLOADS\": [{\"NAME\": \"lights_buf\", \"TYPE\": \"vec3\"}],\n"
           "\"AUXILIARY\": [{\"NAME\": \"lights\", " + buffer + "}]",
           raygenOnly),
       {"the block of AUXILIARY \"lights\"", "PAYLOADS \"lights_buf\""}},
      {"the block of a storage input and an output",
       shader(
           "\"OUTPUTS\": [{\"NAME\": \"cells_buf\"}],\n"
           "\"INPUTS\": [{\"NAME\": \"cells\", \"TYPE\": \"storage\", \"ACCESS\": \"read_only\", "
           "\"LAYOUT\": [{\"NAME\": \"v\", \"TYPE\": \"float[]\"}]}]",
           raygenOnly),
       {"the block of INPUTS \"cells\"", "OUTPUTS \"cells_buf\""}},
      {"a type and a payload",
       shader(
           "\"TYPES\": [{\"NAME\": \"Ray\", \"LAYOUT\": [{\"NAME\": \"o\", \"TYPE\": \"vec3\"}]}],\n"
           "\"PAYLOADS\": [{\"NAME\": \"Ray\", \"TYPE\": \"vec3\"}]",
           raygenOnly),
       {"TYPES \"Ray\"", "PAYLOADS \"Ray\"", "both declared as \"Ray\""}},

      // Names GLSL or the generated code keep: the rules of INPUTS, for every
      // name the header gives.
      {"payload named like a built-in", shader("\"PAYLOADS\": [{\"NAME\": \"TIME\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"TIME\"", "built-in name of the generated code"}},
      {"payload named ACCUMULATION_INDEX",
       shader("\"PAYLOADS\": [{\"NAME\": \"ACCUMULATION_INDEX\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"ACCUMULATION_INDEX\"", "built-in name of the generated code"}},
      {"output with a gl_ name", shader("\"OUTPUTS\": [{\"NAME\": \"gl_out\"}]", raygenOnly),
       {"OUTPUTS \"gl_out\"", "gl_ prefix"}},
      {"payload with an isf_ name", shader("\"PAYLOADS\": [{\"NAME\": \"isf_p\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"PAYLOADS \"isf_p\"", "isf_ / ISF_ / IMG_ prefix"}},
      {"hit attribute with two underscores",
       shader("\"HIT_ATTRIBUTES\": [{\"NAME\": \"a__b\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"HIT_ATTRIBUTES \"a__b\"", "two consecutive underscores"}},
      {"callable data named like a keyword",
       shader("\"CALLABLE_DATA\": [{\"NAME\": \"sample\", \"TYPE\": \"vec3\"}]", raygenOnly),
       {"CALLABLE_DATA \"sample\"", "GLSL reserved word"}},
      {"acceleration structure named main",
       shader("\"AUXILIARY\": [{\"NAME\": \"main\", \"TYPE\": \"acceleration_structure\"}]", raygenOnly),
       {"AUXILIARY \"main\"", "built-in name of the generated code"}},
      {"auxiliary buffer named like a type of GLSL",
       shader("\"AUXILIARY\": [{\"NAME\": \"vec3\", " + buffer + "}]", raygenOnly),
       {"AUXILIARY \"vec3\"", "GLSL reserved word"}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // An acceleration structure and a buffer of the same name: refused, by
  // whichever check sees it first.
  CHECK(
      whyRejected(shader(
          "\"AUXILIARY\": [{\"NAME\": \"t\", \"TYPE\": \"acceleration_structure\"}, {\"NAME\": \"t\", "
              + buffer + "}]",
          raygenOnly))
      != "(accepted)");

  // Not collisions: a buffer and one named as its previous frame would be,
  // when the first is not PERSISTENT and so has no such twin.
  auto p = parse(shader(
      "\"AUXILIARY\": [{\"NAME\": \"world_transforms\", " + buffer
          + "}, {\"NAME\": \"world_transforms_prev\", " + buffer + "}]",
      raygenOnly));
  CHECK(hasAuxiliary(p.data(), "world_transforms"));
  CHECK(hasAuxiliary(p.data(), "world_transforms_prev"));
  CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring("} world_transforms_prev;"));

  // The fixtures, which use the scene helpers, the camera and types of their
  // own, go through the same checks.
  for(const char* name :
      {"rt-minimal.rt", "rt-shadow.rt", "rt-procedural.rt", "rt-glsl-types.rt",
       "rt-query-reorder.rt", "rt-scene-geometry.rt", "rt-scene-emitters.rt"})
  {
    INFO(name);
    CHECK_NOTHROW(parse(fixture(name)));
  }
}

TEST_CASE("RT parser: a root key the header does not know is warned about", "[isf][rt]")
{
  const auto unknown = [](const isf::descriptor& d) {
    std::vector<std::string> res;
    for(const auto& w : d.warnings)
      if(w.find("is not a key of a RAW_RAYTRACE_PIPELINE header") != std::string::npos)
        res.push_back(w);
    return res;
  };

  // The usual slips: the singular, a plural, a missing underscore. The
  // pipeline they leave has none of what the author meant, and says why.
  {
    auto p = parse(shader(
        "\"HIT_GROUP\": [{\"NAME\": \"g\"}], \"MISSES\": [\"sky\"], \"RayTypes\": [\"a\"]",
        raygenOnly));
    const auto d = p.data();
    CHECK(d.raytrace.hit_groups.empty());
    CHECK(d.raytrace.miss.empty());
    const auto w = unknown(d);
    REQUIRE(w.size() == 3);
    // Named as the author wrote them.
    CHECK_THAT(w[0] + w[1] + w[2], ContainsSubstring("\"HIT_GROUP\""));
    CHECK_THAT(w[0] + w[1] + w[2], ContainsSubstring("\"MISSES\""));
    CHECK_THAT(w[0] + w[1] + w[2], ContainsSubstring("\"RayTypes\""));
  }

  // Keys every header may have, in any case, and every key of the tables.
  {
    auto p = parse(
        "/*{ \"ISFVSN\": \"2\", \"VSN\": \"1\", \"mode\": \"RAW_RAYTRACE_PIPELINE\", "
        "\"DESCRIPTION\": \"d\", \"CREDIT\": \"c\", \"CATEGORIES\": [\"x\"], \"NOTES\": \"n\", "
        "\"IMPORTED\": {}, \"Inputs\": [], \"TYPES\": [], \"EXTENSIONS\": [], "
        "\"MAX_RECURSION_DEPTH\": 2, " + onePayload + " }*/\n" + raygenOnly);
    CHECK(unknown(p.data()).empty());
  }
  for(const char* name :
      {"rt-minimal.rt", "rt-shadow.rt", "rt-procedural.rt", "rt-glsl-types.rt",
       "rt-query-reorder.rt", "rt-scene-geometry.rt", "rt-scene-emitters.rt"})
  {
    INFO(name);
    CHECK(unknown(parse(fixture(name)).data()).empty());
  }

  // Another mode ignores a key it does not know, as before.
  {
    isf::parser p{
        {},
        "/*{ \"ISFVSN\": \"2\", \"HIT_GROUP\": [] }*/\nvoid main() { gl_FragColor = vec4(1.0); }\n",
        450, isf::parser::ShaderType::ISF};
    CHECK(unknown(p.data()).empty());
  }
}

TEST_CASE("RT parser: the count of a list is checked before the list is read", "[isf][rt]")
{
  const auto names = [](const char* key, int n, bool same) {
    std::string s = std::string{"\""} + key + "\": [";
    for(int i = 0; i < n; i++)
      s += (i ? ", \"n" : "\"n") + (same ? std::string{} : std::to_string(i)) + "\"";
    return s + "]";
  };

  // Too many, and all the same name: the count is what is wrong first. (Read
  // one by one against the ones before, 65537 entries are two thousand
  // million comparisons.)
  {
    const std::string why = whyRejected(shader(names("MISS", 65537, true), raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("MISS declares 65537 stages"));
  }
  {
    const std::string why = whyRejected(shader(names("MISS", 65537, false), raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("MISS declares 65537 stages"));
  }
  {
    const std::string why = whyRejected(shader(names("RAY_TYPES", 16, true), raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("RAY_TYPES declares 16 ray types"));
  }

  // Within the limits a repeated name is still found, wherever it is, in any
  // case for the names that define index macros.
  {
    std::string miss = names("MISS", 200, false);
    miss.insert(miss.size() - 1, ", \"N150\"");
    const std::string why = whyRejected(shader(onePayload + ",\n" + miss, raygenOnly));
    INFO(why.substr(0, 200));
    CHECK_THAT(why, ContainsSubstring("MISS[200] \"N150\" is declared twice"));
  }
  {
    std::string groups = "\"HIT_GROUPS\": [";
    for(int i = 0; i < 1000; i++)
      groups += std::string{i ? ", " : ""} + "{\"NAME\": \"g" + std::to_string(i) + "\"}";
    const std::string twice = groups + ", {\"NAME\": \"G999\"}]";
    const std::string why = whyRejected(shader(onePayload + ",\n" + twice, raygenOnly));
    INFO(why.substr(0, 200));
    CHECK_THAT(why, ContainsSubstring("HIT_GROUPS[1000] \"G999\" is declared twice"));
  }
  {
    std::string payloads = "\"PAYLOADS\": [";
    for(int i = 0; i < 200; i++)
      payloads += std::string{i ? ", " : ""} + "{\"NAME\": \"p" + std::to_string(i)
                  + "\", \"TYPE\": \"float\"}";
    const std::string why
        = whyRejected(shader(payloads + ", {\"NAME\": \"p7\", \"TYPE\": \"vec3\"}]", raygenOnly));
    INFO(why.substr(0, 200));
    CHECK_THAT(why, ContainsSubstring("PAYLOADS[200] \"p7\" is declared twice"));
  }
  // Two groups cannot own the same boxes.
  {
    const std::string why = whyRejected(shader(
        onePayload
            + ",\n\"HIT_GROUPS\": [{\"NAME\": \"a\", \"INTERSECTION\": \"i\", \"BOXES\": \"b\"}, "
              "{\"NAME\": \"c\", \"INTERSECTION\": \"i\", \"BOXES\": \"b\"}]",
        raygenOnly + "#pragma stage intersection i\nvoid main() {}\n"));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("BOXES \"b\" is already the boxes of \"a\""));
  }

  // Many hit groups sharing their stages: every group of every ray type finds
  // the same two stages.
  {
    std::string groups = "\"RAY_TYPES\": [\"a\", \"b\", \"c\"],\n\"HIT_GROUPS\": [";
    for(int i = 0; i < 1000; i++)
      groups += std::string{i ? ", " : ""} + "{\"NAME\": \"g" + std::to_string(i)
                + "\", \"CLOSEST_HIT\": \"c\", \"ANY_HIT\": \"h\"}";
    groups += "]";
    auto p = parse(shader(
        onePayload + ",\n" + groups,
        raygenOnly + "#pragma stage closest_hit c\nvoid main() {}\n"
            + "#pragma stage any_hit h\nvoid main() {}\n"));
    const auto rt = p.data().raytrace;
    CHECK(rt.stages.size() == 3);
    REQUIRE(rt.groups.size() == 1 + 1000 * 3);
    const int chit = stageIndex(rt, raytrace_stage_kind::closest_hit, "c");
    const int ahit = stageIndex(rt, raytrace_stage_kind::any_hit, "h");
    CHECK(rt.groups.back().closest_hit == chit);
    CHECK(rt.groups.back().any_hit == ahit);
    CHECK(rt.groups[1].closest_hit == chit);
  }
}

TEST_CASE("RT parser: the header of a compute shader with an acceleration structure reads alone", "[isf][rt]")
{
  // As the library browser reads it, for the author and the description.
  const std::string compute
      = "/*{ \"DESCRIPTION\": \"ray queries\", \"CREDIT\": \"someone\", \"MODE\": \"COMPUTE_SHADER\","
        " \"RESOURCES\": [ { \"NAME\": \"img\", \"TYPE\": \"image\", \"ACCESS\": \"write_only\","
        " \"FORMAT\": \"rgba16f\", \"WIDTH\": \"64\", \"HEIGHT\": \"64\" } ],"
        " \"AUXILIARY\": [ { \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" } ],"
        " \"PASSES\": [ { \"LOCAL_SIZE\": [8, 8, 1],"
        " \"EXECUTION_MODEL\": { \"TYPE\": \"2D_IMAGE\", \"TARGET\": \"img\" } } ] }*/\n"
        "void main() { }";
  {
    const auto [end, d] = isf::parser::parse_isf_header(compute);
    CHECK(d.description == "ray queries");
    CHECK(d.credits == "someone");
    REQUIRE(d.raytrace.acceleration_structures.size() == 1);
    CHECK(d.raytrace.acceleration_structures[0].name == "scene_tlas");
  }
  // The MODE alone says it, whatever the passes look like.
  {
    const auto [end, d] = isf::parser::parse_isf_header(
        "/*{ \"DESCRIPTION\": \"d\", \"mode\": \"compute_shader\","
        " \"AUXILIARY\": [ { \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" } ] }*/\n"
        "void main() { }");
    CHECK(d.description == "d");
    CHECK(d.raytrace.acceleration_structures.size() == 1);
  }
  // A fragment shader still has no use for one.
  try
  {
    isf::parser::parse_isf_header(
        "/*{ \"ISFVSN\": \"2\","
        " \"AUXILIARY\": [ { \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" } ] }*/\n"
        "void main() { gl_FragColor = vec4(1.0); }");
    FAIL("accepted");
  }
  catch(const isf::invalid_file& e)
  {
    CHECK_THAT(std::string{e.what()}, ContainsSubstring("acceleration_structure is only supported"));
  }
}

TEST_CASE("RT parser: a #line number the lines after it cannot be counted from", "[isf][rt]")
{
  const auto body = [](const std::string& directive) {
    return directive + "\nvec3 f() { return vec3(0.0); }\n#pragma stage raygen\nvoid main() {}\n";
  };
  // An ordinary one renumbers the stage that follows.
  {
    auto p = parse(shader("", body("#line 100")));
    const auto rt = p.data().raytrace;
    REQUIRE(rt.stages.size() == 1);
    CHECK(rt.stages[0].line == 101);
  }
  // At the limit of int, or negative: not followed, and no overflow in the
  // lines counted after it. The directive stays in the code for the compiler
  // to refuse.
  const int plain = parse(shader("", body("// no directive"))).data().raytrace.stages[0].line;
  for(const char* directive : {"#line 2147483647", "#line 2147483646", "#line -5"})
  {
    INFO(directive);
    auto p = parse(shader("", body(directive)));
    const auto rt = p.data().raytrace;
    REQUIRE(rt.stages.size() == 1);
    CHECK(rt.stages[0].line == plain);
    CHECK_THAT(p.raytrace_stages()[0], ContainsSubstring(directive));
  }
}

TEST_CASE("RT parser: EXTENSIONS are required once, with the ones every stage has", "[isf][rt]")
{
  auto p = parse(shader(
      "\"EXTENSIONS\": [\"GL_EXT_ray_query\", \"GL_EXT_shader_explicit_arithmetic_types\", "
      "\"GL_EXT_shader_explicit_arithmetic_types\", \"GL_EXT_scalar_block_layout\"]",
      raygenOnly));
  const auto& s = p.raytrace_stages()[0];
  CHECK(count(s, "#extension GL_EXT_ray_query : require\n") == 1);
  CHECK(count(s, "#extension GL_EXT_scalar_block_layout : require\n") == 1);
  CHECK(count(s, "#extension GL_EXT_shader_explicit_arithmetic_types : require\n") == 1);
  // Before any declaration.
  CHECK(
      s.find("#extension GL_EXT_shader_explicit_arithmetic_types")
      < s.find("layout("));

  const std::string why
      = whyRejected(shader("\"EXTENSIONS\": [\"GL_EXT_ray_query : enable\\n#define x\"]", raygenOnly));
  INFO(why);
  CHECK_THAT(why, ContainsSubstring("EXTENSIONS[0] is not a GLSL extension name"));
}

TEST_CASE("RT parser: RUN_ONCE and LAUNCH_SIZES where they do nothing", "[isf][rt]")
{
  const auto warned = [](const isf::descriptor& d, const char* what) {
    for(const auto& w : d.warnings)
      if(w.find(what) != std::string::npos)
        return true;
    return false;
  };
  // A pipeline traces every frame: the key is read, kept, and said to be
  // ignored.
  {
    auto p = parse(shader("\"RUN_ONCE\": true", raygenOnly));
    CHECK(p.data().run_once);
    CHECK(warned(p.data(), "\"RUN_ONCE\" is ignored"));
    CHECK(warned(p.data(), "RAW_RAYTRACE_PIPELINE traces every frame"));
  }
  {
    auto p = parse(shader("\"RUN_ONCE\": false", raygenOnly));
    CHECK_FALSE(p.data().run_once);
    CHECK_FALSE(warned(p.data(), "RUN_ONCE"));
  }
  CHECK_THAT(
      whyRejected(shader("\"RUN_ONCE\": 1", raygenOnly)),
      ContainsSubstring("RUN_ONCE must be true or false"));

  // LAUNCH_SIZES belongs to this mode: a raster pipeline is told it is not
  // read.
  {
    isf::parser p{
        "void main() { gl_Position = vec4(0.0); }\n",
        "/*{ \"MODE\": \"RAW_RASTER_PIPELINE\", \"EXECUTION_MODEL\": { \"TYPE\": \"MANUAL\", "
        "\"COUNT\": 2, \"LAUNCH_SIZES\": [[8, 8], [4, 4]] } }*/\n"
        "void main() { isf_FragColor = vec4(1.0); }\n",
        450, isf::parser::ShaderType::RawRasterPipeline};
    CHECK(warned(p.data(), "\"LAUNCH_SIZES\" is only implemented for RAW_RAYTRACE_PIPELINE"));
  }
  {
    auto p = parse(shader(
        "\"EXECUTION_MODEL\": { \"TYPE\": \"MANUAL\", \"COUNT\": 2, \"LAUNCH_SIZES\": [[8.0, 8], []] }",
        raygenOnly));
    const auto d = p.data();
    CHECK_FALSE(warned(d, "LAUNCH_SIZES"));
    REQUIRE(d.execution_model.launch_sizes.size() == 2);
    // 8.0 is 8.
    CHECK(d.execution_model.launch_sizes[0][0] == "8");
    CHECK(d.execution_model.launch_sizes[0][1] == "8");
  }
}

TEST_CASE("RT parser: an emitter sample's normal is on the side a hit calls the front", "[isf][rt][scene][emitters]")
{
  auto p = parse(shader("\"SCENE_GEOMETRY\": true,\n\"SCENE_EMITTERS\": true", raygenOnly));
  const auto& s = p.raytrace_stages()[0];
  // cross(L a, L b) is det(L) * transpose(inverse(L)) * cross(a, b): the
  // cross product of the transformed vertices points to the other side from
  // isf_hit_geometric_normal (transpose(inverse) of the object-space one)
  // when the transform mirrors. The determinants of the instance's and the
  // draw's linear parts give the sign back.
  CHECK(count(s, "side = determinant(l);") == 1);
  CHECK(count(s, "side *= determinant(mat3(m));") == 1);
  CHECK(count(s, "s.normal = (side < 0.0 ? -n : n) / twice;") == 1);
  CHECK(count(s, "s.normal = n / twice;") == 0);
  // The area and the density do not depend on the side.
  CHECK(count(s, "s.area = 0.5 * twice;") == 1);
}

TEST_CASE("RT parser: a section of the wrong shape is an error", "[isf][rt]")
{
  const std::string hit = "#pragma stage closest_hit c\nvoid main() {}\n";
  const auto group = [](const std::string& more) {
    return onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", " + more + "}]";
  };
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"HIT_GROUPS an object", shader("\"HIT_GROUPS\": {\"NAME\": \"g\"}", raygenOnly),
       {"HIT_GROUPS must be an array"}},
      {"a hit group that is a name", shader("\"HIT_GROUPS\": [\"g\"]", raygenOnly),
       {"HIT_GROUPS[0] must be an object with a NAME"}},
      {"MISS a string", shader("\"MISS\": \"sky\"", raygenOnly), {"MISS must be an array"}},
      {"a miss entry that is a number", shader("\"MISS\": [3]", raygenOnly),
       {"MISS[0] must be a stage name or an object with a NAME"}},
      {"CALLABLES an object", shader("\"CALLABLES\": {}", raygenOnly),
       {"CALLABLES must be an array"}},
      {"a payload that is a name", shader("\"PAYLOADS\": [\"prd\"]", raygenOnly),
       {"PAYLOADS[0] must be an object with a NAME and a TYPE"}},
      {"RAYS an array", shader(group("\"RAYS\": [\"primary\"]"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "RAYS must be an object"}},
      {"a RAYS entry that is a name", shader(group("\"RAYS\": {\"primary\": \"c\"}"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "RAYS \"primary\" must be an object"}},
      {"MATERIAL an array", shader(group("\"MATERIAL\": [\"alpha_test\"]"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "MATERIAL must be an object"}},
      {"MATERIAL with an unknown key", shader(group("\"MATERIAL\": {\"HAS\": []}"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "MATERIAL: unknown key \"HAS\"", "WITH, WITHOUT"}},
      {"MATERIAL WITH a name", shader(group("\"MATERIAL\": {\"WITH\": \"alpha_test\"}"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "MATERIAL \"WITH\" must be an array of feature names"}},
      {"MATERIAL WITHOUT holding a number", shader(group("\"MATERIAL\": {\"WITHOUT\": [1]}"), raygenOnly + hit),
       {"HIT_GROUPS[0]", "MATERIAL \"WITHOUT\" must hold feature names"}},
      {"CONTENT a number",
       shader("\"AUXILIARY\": [{\"NAME\": \"t\", \"TYPE\": \"acceleration_structure\", \"CONTENT\": 3}]", raygenOnly),
       {"AUXILIARY[0]", "CONTENT of an acceleration_structure", "\"boxes\""}},
      {"empty RAY_TYPES", shader("\"RAY_TYPES\": []", raygenOnly),
       {"RAY_TYPES is empty"}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }
}

TEST_CASE("RT parser: long lists are read in linear time", "[isf][rt]")
{
  // Each of these headers took seconds when every entry was compared with
  // all the ones before it. The bound is loose: a linear read takes
  // milliseconds.
  const auto timed = [](const std::string& source) {
    const auto t0 = std::chrono::steady_clock::now();
    std::string why = whyRejected(source);
    const std::chrono::duration<double> dt = std::chrono::steady_clock::now() - t0;
    return std::pair{std::move(why), dt.count()};
  };
  const double bound = 2.;
  const std::string hit = "#pragma stage closest_hit c\nvoid main() {}\n";
  const auto group = [](const std::string& more) {
    return onePayload + ",\n\"HIT_GROUPS\": [{\"NAME\": \"g\", \"CLOSEST_HIT\": \"c\", " + more + "}]";
  };

  // RAYS: one key per ray type, so never more than there can be ray types.
  {
    std::string rays = "\"RAYS\": {";
    for(int i = 0; i < 100000; i++)
      rays += std::string{i ? ", " : ""} + "\"r" + std::to_string(i) + "\": {}";
    const auto [why, seconds] = timed(shader(group(rays + "}"), raygenOnly + hit));
    INFO(why.substr(0, 300));
    CHECK_THAT(why, ContainsSubstring("HIT_GROUPS[0]"));
    CHECK_THAT(why, ContainsSubstring("RAYS has 100000 keys"));
    CHECK_THAT(why, ContainsSubstring("at most 15"));
    CHECK(seconds < bound);
  }
  // A key given twice is still found.
  {
    const std::string why = whyRejected(shader(
        "\"RAY_TYPES\": [\"a\", \"b\"],\n"
            + group("\"RAYS\": {\"a\": {}, \"b\": {}, \"a\": {\"ANY_HIT\": \"h\"}}"),
        raygenOnly + hit));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("RAYS \"a\" is given twice"));
  }

  // MATERIAL: a feature in both lists, the last of each.
  {
    const auto features = [](const char* prefix, int n) {
      std::string s = "[";
      for(int i = 0; i < n; i++)
        s += std::string{i ? ", " : ""} + "\"" + prefix + std::to_string(i) + "\"";
      return s + ", \"both\"]";
    };
    const auto [why, seconds] = timed(shader(
        group(
            "\"MATERIAL\": {\"WITH\": " + features("w", 80000) + ", \"WITHOUT\": "
            + features("o", 80000) + "}"),
        raygenOnly + hit));
    INFO(why.substr(0, 300));
    CHECK_THAT(why, ContainsSubstring("MATERIAL has \"both\" in both WITH and WITHOUT"));
    CHECK(seconds < bound);
  }

  // OUTPUTS: a name given twice, the last one.
  {
    std::string outputs = "\"OUTPUTS\": [";
    for(int i = 0; i < 120000; i++)
      outputs += "{\"NAME\": \"o" + std::to_string(i) + "\"}, ";
    const auto [why, seconds] = timed(shader(outputs + "{\"NAME\": \"o119999\"}]", raygenOnly));
    INFO(why.substr(0, 300));
    CHECK_THAT(why, ContainsSubstring("OUTPUTS[120000] \"o119999\" is declared twice"));
    CHECK(seconds < bound);
  }

  // TYPES: a payload whose struct has many fields, each of the last of many
  // types.
  {
    const int types = 60000, fields = 100000;
    std::string header = "\"TYPES\": [";
    for(int i = 0; i < types; i++)
      header += "{\"NAME\": \"T" + std::to_string(i)
                + "\", \"LAYOUT\": [{\"NAME\": \"x\", \"TYPE\": \"vec2\"}]}, ";
    header += "{\"NAME\": \"Big\", \"LAYOUT\": [";
    for(int i = 0; i < fields; i++)
      header += std::string{i ? ", " : ""} + "{\"NAME\": \"f" + std::to_string(i)
                + "\", \"TYPE\": \"T" + std::to_string(types - 1) + "\"}";
    header += "]}],\n\"PAYLOADS\": [{\"NAME\": \"prd\", \"TYPE\": \"Big\"}]";

    const auto t0 = std::chrono::steady_clock::now();
    auto p = parse(shader(header, raygenOnly));
    const std::chrono::duration<double> dt = std::chrono::steady_clock::now() - t0;
    CHECK(p.data().raytrace.payloads[0].size == 8 * fields);
    CHECK(dt.count() < bound);
  }
}

TEST_CASE("RT parser: an input cannot take a name the generated stages keep", "[isf][rt]")
{
  for(const char* name :
      {"ACCUMULATION_INDEX", "renderer_t", "process_t", "material_t", "clipSpaceCorrMatrix",
       "IsfEmitterSample"})
  {
    const std::string why = whyRejected(shader(
        std::string{"\"INPUTS\": [{\"NAME\": \""} + name + "\", \"TYPE\": \"float\"}]",
        raygenOnly));
    INFO(name << ": " << why);
    CHECK_THAT(why, ContainsSubstring(std::string{"INPUTS \""} + name + "\""));
    CHECK_THAT(why, ContainsSubstring("built-in name of the generated code"));
  }
  // Any type of input.
  {
    const std::string why = whyRejected(shader(
        "\"INPUTS\": [{\"NAME\": \"process_t\", \"TYPE\": \"image\"}]", raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("INPUTS \"process_t\""));
    CHECK_THAT(why, ContainsSubstring("built-in name of the generated code"));
  }
}

TEST_CASE("RT parser: the sizes and counts declared next to an input are names too", "[isf][rt]")
{
  // A storage input whose last field is a runtime array, and a geometry input
  // whose counts the user sets, each get an int in the material block.
  const std::string storage
      = "{\"NAME\": \"particles\", \"TYPE\": \"storage\", \"ACCESS\": \"read_write\", "
        "\"LAYOUT\": [{\"NAME\": \"v\", \"TYPE\": \"vec4[]\"}]}";
  const std::string geometry
      = "{\"NAME\": \"cloud\", \"TYPE\": \"geometry\", \"VERTEX_COUNT\": \"$USER\", "
        "\"INSTANCE_COUNT\": \"$USER * 2\", "
        "\"ATTRIBUTES\": [{\"NAME\": \"position\", \"TYPE\": \"vec3\", \"ACCESS\": \"read_only\"}], "
        "\"AUXILIARY\": [{\"NAME\": \"links\", \"SIZE\": \"$USER\", \"ACCESS\": \"read_only\", "
        "\"LAYOUT\": [{\"NAME\": \"v\", \"TYPE\": \"int[]\"}]}]}";
  const auto control = [](const std::string& name) {
    return "{\"NAME\": \"" + name + "\", \"TYPE\": \"float\"}";
  };
  struct Case
  {
    std::string inputs;
    std::string name;
    std::string of;
  };
  const std::vector<Case> cases{
      {storage + ", " + control("particles_size"), "particles_size", "INPUTS \"particles\""},
      {control("particles_size") + ", " + storage, "particles_size", "INPUTS \"particles\""},
      {geometry + ", " + control("cloud_vertex_count"), "cloud_vertex_count", "INPUTS \"cloud\""},
      {geometry + ", " + control("cloud_instance_count"), "cloud_instance_count", "INPUTS \"cloud\""},
      {geometry + ", " + control("cloud_links_size"), "cloud_links_size", "INPUTS \"cloud\""},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(shader("\"INPUTS\": [" + c.inputs + "]", raygenOnly));
    INFO(c.name << ": " << why);
    CHECK_THAT(why, ContainsSubstring("INPUTS \"" + c.name + "\""));
    CHECK_THAT(why, ContainsSubstring(c.of));
    CHECK_THAT(why, ContainsSubstring("both declared as \"" + c.name + "\""));
  }
  // An output, a payload: any other name of the stages.
  {
    const std::string why = whyRejected(shader(
        "\"INPUTS\": [" + storage + "],\n\"PAYLOADS\": [{\"NAME\": \"particles_size\", \"TYPE\": \"vec3\"}]",
        raygenOnly));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("PAYLOADS \"particles_size\""));
    CHECK_THAT(why, ContainsSubstring("both declared as \"particles_size\""));
  }

  // Not collisions: the names exist only for what declares them.
  {
    const std::string fixed
        = "{\"NAME\": \"particles\", \"TYPE\": \"storage\", \"ACCESS\": \"read_only\", "
          "\"LAYOUT\": [{\"NAME\": \"v\", \"TYPE\": \"vec4[]\"}]}";
    auto p = parse(shader("\"INPUTS\": [" + fixed + ", " + control("particles_size") + "]", raygenOnly));
    CHECK(count(p.raytrace_stages()[0], "int particles_size;") == 0);
    CHECK(count(p.raytrace_stages()[0], "float particles_size;") == 1);
  }
  // What the checks name is what the stages declare.
  {
    auto p = parse(shader("\"INPUTS\": [" + storage + ", " + geometry + "]", raygenOnly));
    const std::string& src = p.raytrace_stages()[0];
    for(const char* decl :
        {"int particles_size;", "int cloud_vertex_count;", "int cloud_instance_count;",
         "int cloud_links_size;"})
      CHECK_THAT(src, ContainsSubstring(decl));
  }
}

TEST_CASE("RT parser: a name or a type pasted into the stages is an identifier", "[isf][rt]")
{
  const std::string layout = R"_("LAYOUT": [ { "NAME": "v", "TYPE": "vec4[]" } ])_";
  const auto buffer = [](const std::string& name, const std::string& fields) {
    return "\"AUXILIARY\": [{\"NAME\": \"" + name + "\", \"ACCESS\": \"read_only\", \"LAYOUT\": ["
           + fields + "]}]";
  };
  const auto type = [](const std::string& name, const std::string& fields) {
    return "\"TYPES\": [{\"NAME\": \"" + name + "\", \"LAYOUT\": [" + fields + "]}]";
  };
  const auto field = [](const std::string& name, const std::string& type) {
    return "{\"NAME\": \"" + name + "\", \"TYPE\": \"" + type + "\"}";
  };
  const auto storage = [](const std::string& fields) {
    return "\"INPUTS\": [{\"NAME\": \"cells\", \"TYPE\": \"storage\", \"ACCESS\": \"read_only\", "
           "\"LAYOUT\": [" + fields + "]}]";
  };
  struct Case
  {
    const char* what;
    std::string source;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"input with a blank", shader("\"INPUTS\": [{\"NAME\": \"a b\", \"TYPE\": \"float\"}]", raygenOnly),
       {"\"a b\"", "not a GLSL identifier"}},
      {"input with a semicolon",
       shader("\"INPUTS\": [{\"NAME\": \"a; float b\", \"TYPE\": \"float\"}]", raygenOnly),
       {"\"a; float b\"", "not a GLSL identifier"}},
      {"input with a new line",
       shader("\"INPUTS\": [{\"NAME\": \"a\\nb\", \"TYPE\": \"image\"}]", raygenOnly),
       {"\"a\nb\"", "not a GLSL identifier"}},
      {"input starting with a digit",
       shader("\"INPUTS\": [{\"NAME\": \"2d\", \"TYPE\": \"float\"}]", raygenOnly),
       {"\"2d\"", "not a GLSL identifier"}},
      {"auxiliary buffer with a blank", shader(buffer("my lights", field("v", "vec4[]")), raygenOnly),
       {"AUXILIARY \"my lights\"", "not a GLSL identifier"}},
      {"type with a blank", shader(type("My Type", field("o", "vec3")), raygenOnly),
       {"TYPES \"My Type\"", "not a GLSL identifier"}},
      {"type field name", shader(type("Ray", field("o; vec3 d", "vec3")), raygenOnly),
       {"TYPES \"Ray\"", "LAYOUT field \"o; vec3 d\"", "NAME", "GLSL identifier"}},
      {"type field type", shader(type("Ray", field("o", "vec3 a; float")), raygenOnly),
       {"TYPES \"Ray\"", "LAYOUT field \"o\"", "TYPE \"vec3 a; float\""}},
      {"type field without a type", shader(type("Ray", "{\"NAME\": \"o\"}"), raygenOnly),
       {"TYPES \"Ray\"", "LAYOUT field \"o\"", "TYPE \"\""}},
      {"auxiliary field name", shader(buffer("lights", field("a b", "vec4[]")), raygenOnly),
       {"AUXILIARY \"lights\"", "LAYOUT field \"a b\"", "NAME", "GLSL identifier"}},
      {"auxiliary field type", shader(buffer("lights", field("v", "vec4[]; int x")), raygenOnly),
       {"AUXILIARY \"lights\"", "LAYOUT field \"v\"", "TYPE \"vec4[]; int x\""}},
      {"storage input field name", shader(storage(field("a\\nb", "float[]")), raygenOnly),
       {"INPUTS \"cells\"", "LAYOUT field \"a\nb\"", "NAME", "GLSL identifier"}},
      {"storage input field type", shader(storage(field("v", "float x; int")), raygenOnly),
       {"INPUTS \"cells\"", "LAYOUT field \"v\"", "TYPE \"float x; int\""}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(c.source);
    INFO(c.what << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // An input is checked the same way in the other modes.
  {
    std::string why = "(accepted)";
    try
    {
      isf::parser p{
          {},
          "/*{ \"INPUTS\": [{\"NAME\": \"a b\", \"TYPE\": \"float\"}] }*/\n"
          "void main() { gl_FragColor = vec4(1.); }",
          450, isf::parser::ShaderType::ISF};
    }
    catch(const isf::invalid_file& e)
    {
      why = e.what();
    }
    CHECK_THAT(why, ContainsSubstring("input \"a b\""));
    CHECK_THAT(why, ContainsSubstring("not a GLSL identifier"));
  }

  // What stays accepted: arrays, sized by expressions, of types of the header
  // or of GLSL.
  CHECK_NOTHROW(parse(shader(
      type("Ray", field("o", "vec3") + ", " + field("m", "mat4[2 * 2]")) + ",\n"
          + buffer("rays", field("count", "uint") + ", " + field("data", "Ray[]")),
      raygenOnly)));
}

namespace
{
// A compute shader writing one image, with `auxiliary` as its AUXILIARY list.
std::string computeShader(const std::string& auxiliary)
{
  return "/*{ \"MODE\": \"COMPUTE_SHADER\","
         " \"RESOURCES\": [ { \"NAME\": \"img\", \"TYPE\": \"image\", \"ACCESS\": \"write_only\","
         " \"FORMAT\": \"rgba16f\", \"WIDTH\": \"64\", \"HEIGHT\": \"64\" } ],"
         " \"TYPES\": [ { \"NAME\": \"Light\", \"LAYOUT\": [ { \"NAME\": \"p\", \"TYPE\": \"vec4\" } ] } ],"
         " \"AUXILIARY\": [ " + auxiliary + " ],"
         " \"PASSES\": [ { \"LOCAL_SIZE\": [8, 8, 1],"
         " \"EXECUTION_MODEL\": { \"TYPE\": \"2D_IMAGE\", \"TARGET\": \"img\" } } ] }*/\n"
         "void main() { }";
}

std::string whyComputeRejected(const std::string& auxiliary)
{
  try
  {
    isf::parser p{{}, computeShader(auxiliary), 450, isf::parser::ShaderType::CSF};
  }
  catch(const isf::invalid_file& e)
  {
    return e.what();
  }
  return "(accepted)";
}
}

TEST_CASE("RT parser: the name of a compute shader's acceleration structure", "[isf][rt]")
{
  const auto structure = [](const std::string& name) {
    return "{ \"NAME\": \"" + name + "\", \"TYPE\": \"acceleration_structure\" }";
  };
  const std::string lights
      = "{ \"NAME\": \"lights\", \"ACCESS\": \"read_only\", "
        "\"LAYOUT\": [ { \"NAME\": \"v\", \"TYPE\": \"vec4[]\" } ] }";
  struct Case
  {
    std::string auxiliary;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      // Names GLSL or the generated code keep.
      {structure("TIME"), {"AUXILIARY \"TIME\"", "built-in name of the generated code"}},
      {structure("sample"), {"AUXILIARY \"sample\"", "GLSL reserved word"}},
      {structure("vec3"), {"AUXILIARY \"vec3\"", "GLSL reserved word"}},
      {structure("gl_tlas"), {"AUXILIARY \"gl_tlas\"", "gl_ prefix"}},
      {structure("isf_tlas"), {"AUXILIARY \"isf_tlas\"", "isf_ / ISF_ / IMG_ prefix"}},
      {structure("main"), {"AUXILIARY \"main\"", "built-in name of the generated code"}},
      // The other resources of the shader.
      {structure("img"), {"AUXILIARY \"img\"", "input \"img\"", "both declared as \"img\""}},
      {structure("lights") + ", " + lights,
       {"AUXILIARY \"lights\"", "both declared as \"lights\""}},
      {lights + ", " + structure("lights"),
       {"AUXILIARY \"lights\"", "both declared as \"lights\""}},
      {structure("Light"), {"AUXILIARY \"Light\"", "TYPES \"Light\"", "both declared as \"Light\""}},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyComputeRejected(c.auxiliary);
    INFO(c.auxiliary << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  CHECK(whyComputeRejected(structure("scene_tlas") + ", " + lights) == "(accepted)");
}

TEST_CASE("RT parser: a compute shader's acceleration structure holds geometry", "[isf][rt]")
{
  // CONTENT "boxes" selects the boxes of the hit groups of a ray tracing
  // pipeline, which a compute shader does not have.
  const std::string why = whyComputeRejected(
      "{ \"NAME\": \"box_tlas\", \"TYPE\": \"acceleration_structure\", \"CONTENT\": \"boxes\" }");
  INFO(why);
  CHECK_THAT(why, ContainsSubstring("AUXILIARY \"box_tlas\""));
  CHECK_THAT(why, ContainsSubstring("CONTENT \"boxes\""));
  CHECK_THAT(why, ContainsSubstring("RAW_RAYTRACE_PIPELINE"));

  // The default, written out or not.
  CHECK(
      whyComputeRejected(
          "{ \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\", \"CONTENT\": \"geometry\" }")
      == "(accepted)");
  CHECK(
      whyComputeRejected("{ \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" }")
      == "(accepted)");
}

TEST_CASE("RT parser: EXECUTION_MODEL values of the wrong type are errors", "[isf][rt]")
{
  struct Case
  {
    const char* model;
    std::vector<std::string> expect;
  };
  const std::vector<Case> cases{
      {"\"MANUAL\"", {"EXECUTION_MODEL must be an object", "not a string"}},
      {"[\"MANUAL\", 4]", {"EXECUTION_MODEL must be an object", "not an array"}},
      {"{\"TYPE\": 3}", {"EXECUTION_MODEL: TYPE must be a string, not a number"}},
      {"{\"TYPE\": [\"MANUAL\"], \"COUNT\": 2}",
       {"EXECUTION_MODEL: TYPE must be a string, not an array"}},
      {"{\"TYPE\": \"MANUAL\", \"COUNT\": true}",
       {"EXECUTION_MODEL: COUNT must be an integer or an expression", "not a boolean"}},
      {"{\"TYPE\": \"MANUAL\", \"COUNT\": [4]}",
       {"EXECUTION_MODEL: COUNT must be an integer or an expression", "not an array"}},
      {"{\"TYPE\": \"MANUAL\", \"COUNT\": 4.5}",
       {"EXECUTION_MODEL: COUNT must be an integer or an expression", "got 4.5"}},
      {"{\"TYPE\": \"MANUAL\", \"COUNT\": 1e12}",
       {"EXECUTION_MODEL: COUNT must be an integer or an expression"}},
  };
  for(const auto& c : cases)
  {
    const std::string why
        = whyRejected(shader(std::string{"\"EXECUTION_MODEL\": "} + c.model, raygenOnly));
    INFO(c.model << ": " << why);
    CHECK(why != "(accepted)");
    for(const auto& e : c.expect)
      CHECK_THAT(why, ContainsSubstring(e));
  }

  // A whole number written as a double is that number, as in LAUNCH_SIZES.
  {
    auto p = parse(shader("\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": 4.0}", raygenOnly));
    CHECK(p.data().execution_model.type == "MANUAL");
    CHECK(p.data().execution_model.count_expression == "4");
  }
  {
    auto p = parse(shader("\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": 3}", raygenOnly));
    CHECK(p.data().execution_model.count_expression == "3");
  }
  {
    auto p = parse(shader(
        "\"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\", \"COUNT\": \"$frames * 2\"}", raygenOnly));
    CHECK(p.data().execution_model.count_expression == "$frames * 2");
  }
}

TEST_CASE("RT parser: what a geometry input has in compute shaders only", "[isf][rt]")
{
  // The three features a raw raster pipeline refuses, with its messages.
  const auto geometry = [](const std::string& more) {
    return shader(
        "\"INPUTS\": [{\"NAME\": \"geo\", \"TYPE\": \"geometry\", " + more + "}]", raygenOnly);
  };
  {
    const std::string why = whyRejected(geometry(
        "\"ATTRIBUTES\": [{\"NAME\": \"color\", \"TYPE\": \"vec4\", \"ACCESS\": \"read_only\", "
        "\"REQUIRED\": false, \"DEFAULT\": [1, 1, 1, 1]}]"));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("geometry \"geo\" attribute \"color\""));
    CHECK_THAT(why, ContainsSubstring("DEFAULT is only supported in compute shaders"));
  }
  {
    const std::string why = whyRejected(geometry(
        "\"RUNTIME\": true, \"ATTRIBUTES\": [{\"NAME\": \"position\", \"TYPE\": \"vec3\", "
        "\"ACCESS\": \"read_only\"}]"));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("geometry \"geo\""));
    CHECK_THAT(why, ContainsSubstring("RUNTIME is only supported in compute shaders"));
  }
  {
    const std::string why = whyRejected(geometry("\"COLUMNS\": [\"position\"]"));
    INFO(why);
    CHECK_THAT(why, ContainsSubstring("geometry \"geo\""));
    CHECK_THAT(why, ContainsSubstring("COLUMNS are read by compute shaders"));
  }
  // Without them the input is accepted.
  CHECK_NOTHROW(parse(geometry(
      "\"RUNTIME\": false, \"ATTRIBUTES\": [{\"NAME\": \"position\", \"TYPE\": \"vec3\", "
      "\"ACCESS\": \"read_only\"}]")));
}

TEST_CASE("RT parser: PASSES and DISPATCH belong to the other modes", "[isf][rt]")
{
  struct Case
  {
    const char* key;
    const char* value;
  };
  const std::vector<Case> cases{
      {"PASSES", "[{\"TARGET\": \"buffer\", \"PERSISTENT\": true}, {}]"},
      {"PASSES", "[]"},
      {"passes", "[{\"LOCAL_SIZE\": [8, 8, 1]}]"},
      {"DISPATCH", "[{\"LOCAL_SIZE\": [8, 8, 1], \"EXECUTION_MODEL\": {\"TYPE\": \"MANUAL\"}}]"},
      {"DISPATCH", "{\"LOCAL_SIZE\": [8, 8, 1]}"},
  };
  for(const auto& c : cases)
  {
    const std::string why = whyRejected(
        shader(std::string{"\""} + c.key + "\": " + c.value, raygenOnly));
    INFO(c.key << " " << c.value << ": " << why);
    std::string key = c.key;
    for(char& ch : key)
      ch = (char)std::toupper((unsigned char)ch);
    CHECK_THAT(why, ContainsSubstring(key + " describes"));
    CHECK_THAT(why, ContainsSubstring("does nothing in a RAW_RAYTRACE_PIPELINE"));
    CHECK_THAT(why, ContainsSubstring("EXECUTION_MODEL"));
  }
}
