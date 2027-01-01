// A storage image declared without VISIBILITY defaulted to "compute" in every
// shader, so a graphics ISF never declared or bound it; and "all" was a
// graphics visibility for the binding code but not for the code generator
// (shader board U43). The default follows the shader (compute in a CSF,
// fragment in a graphics shader), the spellings are normalised, and an unknown
// VISIBILITY is an error.
//
// A buffer whose VISIBILITY names one stage is declared in that stage alone,
// and the shader resource bindings say the same: a stage counts every storage
// block it declares, and OpenGL links 16 of them in a vertex stage.
#include <isf.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>

namespace
{
std::string isf_with(const std::string& visibility)
{
  return R"_(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "accum", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "r32f")_"
         + visibility + R"_( } ]
}*/
void main() { gl_FragColor = vec4(imageLoad(accum, ivec2(0)).r); }
)_";
}

// A copy: parser::data() returns the descriptor by value, so a reference into
// it dangles once the statement ends (the visibility read "" on macOS).
isf::csf_image_input image_of(const isf::parser& p)
{
  return ossia::get<isf::csf_image_input>(p.data().inputs.at(0).data);
}
}

TEST_CASE("a graphics storage image defaults to fragment visibility", "[gfx][isf][U43]")
{
  ::isf::parser p{{}, isf_with(""), 450, ::isf::parser::ShaderType::ISF};
  CHECK(image_of(p).visibility == "fragment");
  CHECK(p.fragment().find(" accum;") != std::string::npos);
}

TEST_CASE("a CSF storage image defaults to compute visibility", "[gfx][csf][U43]")
{
  const std::string cs = R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [ { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "8", "HEIGHT": "8" } ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } } ]
}*/
void main() { }
)_";
  ::isf::parser p{{}, cs, 450, ::isf::parser::ShaderType::CSF};
  CHECK(image_of(p).visibility == "compute");
}

TEST_CASE("VISIBILITY spellings are normalised", "[gfx][isf][U43]")
{
  struct Case
  {
    std::string json, expected;
  };
  const auto c = GENERATE(
      Case{R"_(, "VISIBILITY": "all")_", "vertex+fragment"},
      Case{R"_(, "VISIBILITY": "Both")_", "vertex+fragment"},
      Case{R"_(, "VISIBILITY": "graphics")_", "vertex+fragment"},
      Case{R"_(, "VISIBILITY": "VERTEX")_", "vertex"});
  CAPTURE(c.json);
  ::isf::parser p{{}, isf_with(c.json), 450, ::isf::parser::ShaderType::ISF};
  CHECK(image_of(p).visibility == c.expected);
  CHECK(p.fragment().find(" accum;") != std::string::npos);
}

TEST_CASE("an unknown VISIBILITY is rejected", "[gfx][isf][U43]")
{
  CHECK_THROWS_WITH(
      (::isf::parser{{}, isf_with(R"_(, "VISIBILITY": "pixel")_"), 450, ::isf::parser::ShaderType::ISF}),
      Catch::Matchers::ContainsSubstring("VISIBILITY"));
}

namespace
{
// The binding of the block `name` in a generated stage, -1 when not declared.
int block_binding(const std::string& glsl, const std::string& name)
{
  const auto block = glsl.find(" " + name + " {");
  if(block == std::string::npos)
    return -1;
  const auto layout = glsl.rfind("binding = ", block);
  if(layout == std::string::npos || glsl.find('\n', layout) < block)
    return -1;
  return std::stoi(glsl.substr(layout + 10));
}

struct stage_bindings
{
  int vertex{-1}, fragment{-1};
  bool operator==(const stage_bindings&) const = default;
};

std::string raw_with(const std::string& inputs, const std::string& auxiliary)
{
  return R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [)_" + inputs + R"_(],
  "AUXILIARY": [)_" + auxiliary + R"_(]
}*/
void main() { isf_FragColor = vec4(1.0); }
)_";
}

isf::parser raw_parser(const std::string& inputs, const std::string& auxiliary)
{
  return isf::parser{
      "void main() { gl_Position = position; }", raw_with(inputs, auxiliary), 450,
      isf::parser::ShaderType::RawRasterPipeline};
}

std::string buffer(const std::string& name, const std::string& rest)
{
  return R"_({ "NAME": ")_" + name + "\"" + rest
         + R"_(, "ACCESS": "read_only", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[4]" } ] })_";
}

constexpr auto storage = R"_(, "TYPE": "storage")_";
constexpr auto uniform = R"_(, "TYPE": "uniform")_";
std::string seen_by(const std::string& v)
{
  return R"_(, "VISIBILITY": ")_" + v + "\"";
}
}

TEST_CASE(
    "a buffer is declared in the stages its VISIBILITY names, at one binding",
    "[gfx][isf][raw][visibility]")
{
  // A section with every VISIBILITY; the bindings follow the declaration order
  // whether or not a stage declares the block.
  const std::string type = GENERATE(std::string{storage}, std::string{uniform});
  const std::string section = buffer("both", type + seen_by("vertex+fragment")) + ","
                              + buffer("frag", type + seen_by("fragment")) + ","
                              + buffer("vert", type + seen_by("vertex")) + ","
                              + buffer("off", type + seen_by("none")) + ","
                              + buffer("plain", type);
  const bool aux = GENERATE(false, true);
  CAPTURE(type, aux);
  auto p = aux ? raw_parser("", section) : raw_parser(section, "");
  const std::string vs = p.vertex(), fs = p.fragment();
  const std::string suffix = !aux && type == uniform ? "_t" : "_buf";
  auto at = [&](const char* name) {
    return stage_bindings{block_binding(vs, name + suffix), block_binding(fs, name + suffix)};
  };
  INFO(vs);
  CHECK(at("both") == stage_bindings{3, 3});
  CHECK(at("frag") == stage_bindings{-1, 4});
  CHECK(at("vert") == stage_bindings{5, -1});
  CHECK(at("off") == stage_bindings{-1, -1});
  // Without VISIBILITY: as it always was, in both stages.
  CHECK(at("plain") == stage_bindings{6, 6});
  // The camera block the parser adds, then the model block.
  CHECK(block_binding(vs, "model_material_t") == 8);
  CHECK(block_binding(fs, "model_material_t") == 8);
}

TEST_CASE("an ISF buffer follows its VISIBILITY too", "[gfx][isf][visibility]")
{
  const std::string fs = R"_(/*{
  "ISFVSN": "2.0",
  "INPUTS": [)_" + buffer("frag", storage + seen_by("fragment"))
                         + "," + buffer("vert", uniform + seen_by("vertex")) + ","
                         + buffer("plain", storage) + R"_( ]
}*/
void main() { gl_FragColor = vec4(1.0); }
)_";
  isf::parser p{{}, fs, 450, isf::parser::ShaderType::ISF};
  INFO(p.vertex());
  CHECK(block_binding(p.vertex(), "frag_buf") == -1);
  CHECK(block_binding(p.fragment(), "frag_buf") == 3);
  CHECK(block_binding(p.vertex(), "vert_t") == 4);
  CHECK(block_binding(p.fragment(), "vert_t") == -1);
  CHECK(block_binding(p.vertex(), "plain_buf") == 5);
  CHECK(block_binding(p.fragment(), "plain_buf") == 5);
}

TEST_CASE(
    "a persistent buffer keeps its pair of bindings in the stage that sees it",
    "[gfx][isf][raw][visibility]")
{
  auto p = raw_parser(
      "", buffer("history", R"_(, "PERSISTENT": true)_" + seen_by("fragment")) + ","
              + buffer("plain", storage));
  CHECK(block_binding(p.vertex(), "history_prev_buf") == -1);
  CHECK(block_binding(p.vertex(), "history_buf") == -1);
  CHECK(block_binding(p.fragment(), "history_prev_buf") == 3);
  CHECK(block_binding(p.fragment(), "history_buf") == 4);
  CHECK(block_binding(p.vertex(), "plain_buf") == 5);
  CHECK(block_binding(p.fragment(), "plain_buf") == 5);
}

TEST_CASE("a header written back keeps the VISIBILITY", "[gfx][isf][visibility]")
{
  const std::string body = "\nvoid main() { gl_FragColor = vec4(1.0); }\n";
  isf::parser p{
      {},
      "/*{ \"ISFVSN\": \"2.0\", \"INPUTS\": ["
          + buffer("frag", storage + seen_by("fragment")) + "," + buffer("plain", storage)
          + "] }*/" + body,
      450, isf::parser::ShaderType::ISF};
  isf::parser again{{}, p.write_isf() + body, 450, isf::parser::ShaderType::ISF};
  CHECK(block_binding(again.vertex(), "frag_buf") == -1);
  CHECK(block_binding(again.fragment(), "frag_buf") == 3);
  CHECK(block_binding(again.vertex(), "plain_buf") == 4);
}
