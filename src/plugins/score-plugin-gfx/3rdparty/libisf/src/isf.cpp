#include "isf.hpp"

#include "isf_glsl_prelude.hpp"
#include "sajson.h"

#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/string_map.hpp>

#include <boost/algorithm/string.hpp>
#include <boost/regex.hpp>

#include <ctre.hpp>
#include <fmt/format.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
extern "C" {
#include <glsl-parser/glsl_ast.h>
#include <glsl-parser/glsl_parser.h>
}
#include <glsl-parser/glsl_tokens.hpp>

namespace isf
{
// A header key, uppercased: header keys are case-independent, and every
// keyword comparison is against the uppercase spelling (shader board U02).
// Not for keys that are names (TYPES, AUXILIARY maps).
static std::string header_key(const sajson::string& k)
{
  std::string s = k.as_string();
  for(char& c : s)
    c = (char)std::toupper((unsigned char)c);
  return s;
}

// Keyword values are case-independent too: ACCESS and BUFFER_USAGE are
// compared in lowercase, execution-model TYPEs in uppercase (U02).
static std::string lower_value(const sajson::value& v)
{
  std::string s = v.as_string();
  for(char& c : s)
    c = (char)std::tolower((unsigned char)c);
  return s;
}
static std::string upper_value(const sajson::value& v)
{
  std::string s = v.as_string();
  for(char& c : s)
    c = (char)std::toupper((unsigned char)c);
  return s;
}

// VISIBILITY, normalised: "vertex+fragment" also spelled "both", "graphics"
// or "all"; an unknown value is an error rather than a silent fragment-only
// or unbound resource (shader board U43).
static std::string parse_visibility(const sajson::value& v)
{
  std::string s = v.as_string();
  for(char& c : s)
    c = (char)std::tolower((unsigned char)c);
  if(s == "both" || s == "graphics" || s == "all")
    return "vertex+fragment";
  if(s == "fragment" || s == "vertex" || s == "vertex+fragment" || s == "compute"
     || s == "none")
    return s;
  throw invalid_file{
      "VISIBILITY \"" + v.as_string()
      + "\" is not one of fragment, vertex, vertex+fragment (both, graphics, all), "
        "compute, none."};
}

// A storage image without VISIBILITY is seen by the stage that can use it:
// compute in a compute shader, fragment in a graphics one. The default was
// "compute" everywhere, which a graphics shader never binds.
static void default_image_visibility(descriptor& d, std::string_view vis)
{
  for(auto& inp : d.inputs)
    if(auto* img = ossia::get_if<csf_image_input>(&inp.data); img && img->visibility.empty())
      img->visibility = vis;
}

static std::string relax_isf_json(std::string_view json);
static bool header_mode_is_raytrace(const sajson::value& root);

// The INPUTS / RESOURCES entry being parsed, so that an error from deep in its
// parsing says which entry it is about (review F-19). A scope per entry: when
// an exception leaves it, it records "INPUTS[i] "name"" for parse_isf_header,
// which prefixes the message unless the message already names the entry.
static thread_local std::string t_failed_entry;
struct entry_scope
{
  const char* section;
  std::size_t index;
  std::string name;
  int exceptions = std::uncaught_exceptions();
  ~entry_scope()
  {
    if(std::uncaught_exceptions() > exceptions && t_failed_entry.empty())
      t_failed_entry = std::string{section} + "[" + std::to_string(index) + "]"
                       + (name.empty() ? std::string{} : " \"" + name + "\"");
  }
};

// Warnings of the header being parsed: parse_isf_header points this at the
// descriptor's warnings, which the shader's UI and stderr both show.
static thread_local std::vector<std::string>* t_header_warnings = nullptr;
static void header_warning(std::string w)
{
  if(t_header_warnings)
    t_header_warnings->push_back(std::move(w));
  else
    fprintf(stderr, "[isf] %s\n", w.c_str());
}

// WORKGROUPS: three integers. Anything else leaves 1, or what was read before.
static void parse_workgroups(const sajson::value& v, std::array<int, 3>& workgroups)
{
  if(v.get_type() != sajson::TYPE_ARRAY || v.get_length() < 3)
  {
    header_warning(
        "WORKGROUPS is not an array of three integers and is ignored: the pass "
        "dispatches 1 work group per axis");
    return;
  }
  for(int i = 0; i < 3; i++)
  {
    const auto elem = v.get_array_element(i);
    if(elem.get_type() == sajson::TYPE_INTEGER)
      workgroups[i] = elem.get_integer_value();
    else
      header_warning(fmt::format(
          "WORKGROUPS[{}]{} is not an integer and is read as {}: this key takes "
          "no expression",
          i,
          elem.get_type() == sajson::TYPE_STRING ? " \"" + elem.as_string() + "\""
                                                 : std::string{},
          workgroups[i]));
  }
}

// RUN_ONCE is read in every mode, and honoured by two renderers: the compute
// one, and the one that draws a fragment shader of a single pass straight
// into its destination (ISFNode::createRenderer picks it, and it keeps
// drawing every frame with several attachments). Everywhere else the shader
// would run every frame without a word.
static void warn_run_once_ignored(descriptor& d, bool geometry_filter)
{
  if(!d.run_once)
    return;
  const char* why = nullptr;
  if(geometry_filter)
    why = "a geometry filter runs with the shader it is part of";
  else
    switch(d.mode)
    {
      case descriptor::CSF:
        break;
      case descriptor::RawRaytrace:
        why = "a RAW_RAYTRACE_PIPELINE traces every frame";
        break;
      case descriptor::RawRaster:
        // Kept in the node's own targets (PER_MIP, PER_CUBE_FACE, sized or
        // several OUTPUTS...); the renderer warns when the shader draws into
        // its consumer's target instead.
        break;
      case descriptor::VSA:
        why = "a vertex shader art shader draws every frame";
        break;
      case descriptor::ISF:
      default: {
        if(d.passes.size() != 1)
        {
          why = "it is implemented for a fragment shader of one pass";
          break;
        }
        const auto& pass = d.passes[0];
        std::string format = pass.format;
        for(char& c : format)
          c = (char)std::tolower((unsigned char)c);
        int colors = 0;
        bool attachments = d.multiview_count >= 2;
        for(const auto& out : d.outputs)
        {
          if(out.type == "depth" || out.layers > 1)
            attachments = true;
          else
            colors++;
        }
        if(pass.persistent)
          why = "it is not implemented for a PERSISTENT pass";
        else if(
            d.outputs.empty()
            && (!pass.width_expression.empty() || !pass.height_expression.empty()
                || format == "r8" || format == "r16f" || format == "r32f"))
          why = "it is not implemented for a pass with its own WIDTH, HEIGHT or "
                "single-channel FORMAT";
        else if(attachments || colors > 1)
          why = "it is not implemented for a shader with several OUTPUTS, a depth "
                "or layered output, or MULTIVIEW";
        break;
      }
    }
  if(!why)
    return;
  d.warnings.push_back(std::string{"\"RUN_ONCE\" is ignored: "} + why);
  fprintf(stderr, "[isf] %s\n", d.warnings.back().c_str());
}

// The ISF header: the first block comment whose content is a JSON object,
// so that a licence comment may come first (shader board U01), including one
// that starts with a brace ("/* {c} 2024 ... */"): of the comments that start
// with '{', the first that parses as JSON, else the first of them, whose
// error is then reported. Returns the offsets of its "/*" and of its "*/", or
// npos.
static std::pair<std::size_t, std::size_t> find_isf_header(std::string_view src) noexcept
{
  std::pair<std::size_t, std::size_t> first{std::string_view::npos, std::string_view::npos};
  for(auto start = src.find("/*"); start != std::string_view::npos;)
  {
    const auto end = src.find("*/", start + 2);
    if(end == std::string_view::npos)
      return first.first != std::string_view::npos ? first
                                                    : std::pair{start, end};
    const auto body = src.find_first_not_of(" \t\r\n", start + 2);
    if(body < end && src[body] == '{')
    {
      std::string json = relax_isf_json(src.substr(start + 2, end - start - 2));
      const auto doc = sajson::parse(
          sajson::dynamic_allocation(),
          sajson::mutable_string_view(json.size(), json.data()));
      if(doc.is_valid() && doc.get_root().get_type() == sajson::TYPE_OBJECT)
        return {start, end};
      if(first.first == std::string_view::npos)
        first = {start, end};
    }
    start = src.find("/*", end + 2);
  }
  return first;
}

// JSON as authors write it: // line comments and trailing commas are blanked
// out, outside strings, with spaces, so that error lines and columns still
// point into the source (shader board U01).
static std::string relax_isf_json(std::string_view json)
{
  std::string out{json};
  bool in_string = false;
  for(std::size_t i = 0; i < out.size(); i++)
  {
    const char c = out[i];
    if(in_string)
    {
      if(c == '\\')
        i++;
      else if(c == '"')
        in_string = false;
      continue;
    }
    if(c == '"')
      in_string = true;
    else if(c == '/' && i + 1 < out.size() && out[i + 1] == '/')
    {
      for(; i < out.size() && out[i] != '\n'; i++)
        out[i] = ' ';
    }
    else if(c == ',')
    {
      // A comma followed, past blanks and comments, by } or ].
      std::size_t j = i + 1;
      while(j < out.size())
      {
        if(out[j] == ' ' || out[j] == '\t' || out[j] == '\r' || out[j] == '\n')
          j++;
        else if(out[j] == '/' && j + 1 < out.size() && out[j + 1] == '/')
          while(j < out.size() && out[j] != '\n')
            j++;
        else
          break;
      }
      if(j < out.size() && (out[j] == '}' || out[j] == ']'))
        out[i] = ' ';
    }
  }
  return out;
}

namespace
{
// The GLSL preludes, uniforms, macros and helpers: isf_glsl_prelude.hpp.

static const ossia::hash_map<std::string, attribute_type>& attribute_type_parse{[] {
  static const ossia::hash_map<std::string, attribute_type> i{
      {"float", attribute_type::Float},     {"vec2", attribute_type::Vec2},
      {"vec3", attribute_type::Vec3},       {"vec4", attribute_type::Vec4},
      {"mat2", attribute_type::Mat2},       {"mat2x3", attribute_type::Mat2x3},
      {"mat2x4", attribute_type::Mat2x4},   {"mat3", attribute_type::Mat3},
      {"mat3x2", attribute_type::Mat3x2},   {"mat3x4", attribute_type::Mat3x4},
      {"mat4", attribute_type::Mat4},       {"mat4x2", attribute_type::Mat4x2},
      {"mat4x3", attribute_type::Mat4x3},   {"int", attribute_type::Int},
      {"ivec2", attribute_type::Int2},      {"ivec3", attribute_type::Int3},
      {"ivec4", attribute_type::Int4},      {"uint", attribute_type::Uint},
      {"uvec2", attribute_type::Uint2},     {"uvec3", attribute_type::Uint3},
      {"uvec4", attribute_type::Uint4},     {"bool", attribute_type::Bool},
      {"bvec2", attribute_type::Bool2},     {"bvec3", attribute_type::Bool3},
      {"bvec4", attribute_type::Bool4},     {"double", attribute_type::Double},
      {"dvec2", attribute_type::Double2},   {"dvec3", attribute_type::Double3},
      {"dvec4", attribute_type::Double4},   {"dmat2", attribute_type::DMat2},
      {"dmat2x3", attribute_type::DMat2x3}, {"dmat2x4", attribute_type::DMat2x4},
      {"dmat3", attribute_type::DMat3},     {"dmat3x2", attribute_type::DMat3x2},
      {"dmat3x4", attribute_type::DMat3x4}, {"dmat4", attribute_type::DMat4},
      {"dmat4x2", attribute_type::DMat4x2}, {"dmat4x3", attribute_type::DMat4x3}};
  return i;
}()};
static const std::array<std::string_view, 70>& attribute_type_map{[] {
  static const std::array<std::string_view, 70> i{
      "Unknown", "float", "vec2",    "vec3",    "vec4",    "mat2",   "mat2x3",
      "mat2x4",  "mat3",  "mat3x2",  "mat3x4",  "mat4",    "mat4x2", "mat4x3",
      "int",     "ivec2", "ivec3",   "ivec4",   "uint",    "uvec2",  "uvec3",
      "uvec4",   "bool",  "bvec2",   "bvec3",   "bvec4",   "double", "dvec2",
      "dvec3",   "dvec4", "dmat2",   "dmat2x3", "dmat2x4", "dmat3",  "dmat3x2",
      "dmat3x4", "dmat4", "dmat4x2", "dmat4x3",
      "sampler1D", "sampler2D", "sampler2DMS", "sampler3D",
      "samplerCube", "sampler1DArray", "sampler2DArray", "sampler2DMSArray",
      "sampler3DArray", "samplerCubeArray", "samplerRect", "samplerBuffer",
      "samplerExternalOES", "sampler",
      "image1D", "image2D", "image2DMS", "image3D",
      "imageCube", "image1DArray", "image2DArray", "image2DMSArray",
      "image3DArray", "imageCubeArray", "imageRect", "imageBuffer",
      "Unknown", // Struct
      "float", "vec2", "vec3", "vec4" // Half, Half2, Half3, Half4
  };

  return i;
}()};
}

parser::parser(std::string geom, ShaderType t)
{
  switch(t)
  {
    case ShaderType::GeometryFilter:

      m_source_geometry_filter = std::move(geom);
      parse_geometry_filter();
      break;
    case ShaderType::CSF:
      m_sourceFragment = std::move(geom);
      parse_csf();
      break;
    case ShaderType::RawRaytracePipeline:
      m_sourceFragment = std::move(geom);
      parse_raw_raytrace_pipeline();
      break;
    default:
      break;
  }
  warn_run_once_ignored(m_desc, t == ShaderType::GeometryFilter);
}

parser::parser(std::string vert, std::string frag, int glslVersion, ShaderType t)
    : m_sourceVertex{std::move(vert)}
    , m_sourceFragment{std::move(frag)}
    , m_version{glslVersion}
{
  this->m_desc.default_vertex_shader = m_sourceVertex.empty();

  static const auto is_isf = [](const std::string& str) {
    // Header keys are case-independent (U02).
    bool has_isf
        = (str.find("isf") != std::string::npos || str.find("ISF") != std::string::npos
           || str.find("IMG_") != std::string::npos
           || !boost::algorithm::ifind_first(str, "\"INPUTS\"").empty());
    if(!has_isf)
      return false;

    return find_isf_header(str).second != std::string::npos;
  };
  static const auto is_shadertoy_json
      = [](const std::string& str) { return str.starts_with("[{\"ver\":\""); };
  static const auto is_shadertoy = [](const std::string& str) {
    return str.find("void mainImage(") != std::string::npos
           && boost::algorithm::ifind_first(str, "\"ISFVSN\"").empty();
  };
  static const auto is_glslsandbox = [](const std::string& str) {
    return (str.find("uniform float time;") != std::string::npos
            || str.find("glslsandbox") != std::string::npos)
           && boost::algorithm::ifind_first(str, "\"ISFVSN\"").empty();
  };
  static const auto is_vsa = [](const std::string& str) {
    // Check for common VSA patterns
    bool has_vertexId = str.find("vertexId") != std::string::npos;
    bool has_v_color = str.find("v_color") != std::string::npos;
    bool no_frag_color = str.find("_FragColor") == std::string::npos;

    return (has_vertexId || has_v_color) && (no_frag_color);
  };
  static const auto is_csf = [](const std::string& str) {
    bool has_dispatch = !boost::algorithm::ifind_first(str, "\"DISPATCH\"").empty();
    bool has_local_size = !boost::algorithm::ifind_first(str, "\"LOCAL_SIZE\"").empty();
    bool has_resources = !boost::algorithm::ifind_first(str, "\"RESOURCES\"").empty();

    return has_dispatch && has_local_size && (has_resources || is_isf(str));
  };
  static const auto is_raw_raster_pipeline = [](const std::string& str) {
    bool res = !boost::algorithm::ifind_first(str, "\"RAW_RASTER_PIPELINE\"").empty();
    return res;
  };

  // The MODE of the header, not the words anywhere in the file. Only a file
  // that has the words pays for reading its header here.
  static const auto is_raw_raytrace_pipeline = [](const std::string& str) {
    if(boost::algorithm::ifind_first(str, "\"RAW_RAYTRACE_PIPELINE\"").empty())
      return false;
    const auto [start, end] = find_isf_header(str);
    if(start == std::string::npos || end == std::string::npos)
      return false;
    std::string json
        = relax_isf_json(std::string_view{str}.substr(start + 2, end - start - 2));
    const auto doc = sajson::parse(
        sajson::dynamic_allocation(),
        sajson::mutable_string_view(json.size(), json.data()));
    return doc.is_valid() && header_mode_is_raytrace(doc.get_root());
  };

  switch(t)
  {
    case ShaderType::Autodetect: {
      if(is_raw_raytrace_pipeline(m_sourceFragment))
        parse_raw_raytrace_pipeline();
      else if(is_csf(m_sourceFragment))
        parse_csf();
      else if(is_raw_raster_pipeline(m_sourceFragment))
        parse_raw_raster_pipeline();
      else if(is_shadertoy_json(m_sourceFragment))
        parse_shadertoy_json(m_sourceFragment);
      else if(is_shadertoy(m_sourceFragment))
        parse_shadertoy();
      else if(is_vsa(m_sourceVertex))
        parse_vsa();
      else if(is_isf(m_sourceFragment))
        parse_isf();
      else if(is_glslsandbox(m_sourceFragment))
        parse_glsl_sandbox();
      else
        m_fragment = m_sourceFragment;
      break;
    }

    case ShaderType::ISF: {
      parse_isf();
      break;
    }
    case ShaderType::RawRasterPipeline: {
      parse_raw_raster_pipeline();
      break;
    }
    case ShaderType::RawRaytracePipeline: {
      parse_raw_raytrace_pipeline();
      break;
    }
    case ShaderType::CSF: {
      parse_csf();
      break;
    }
    case ShaderType::ShaderToy: {
      if(is_shadertoy_json(m_sourceFragment))
        parse_shadertoy_json(m_sourceFragment);
      else
        parse_shadertoy();
      break;
    }
    case ShaderType::GLSLSandBox: {
      parse_glsl_sandbox();
      break;
    }
    case ShaderType::VertexShaderArt: {
      parse_vsa();
      break;
    }
    default:
      break;
  }
  warn_run_once_ignored(m_desc, false);
}

descriptor parser::data() const
{
  return m_desc;
}

std::string parser::vertex() const
{
  return m_vertex;
}

std::string parser::fragment() const
{
  return m_fragment;
}

std::string parser::geometry_filter() const
{
  return m_geometry_filter;
}

static bool is_number(sajson::value& v)
{
  auto t = v.get_type();
  return t == sajson::TYPE_INTEGER || t == sajson::TYPE_DOUBLE;
}

static void parse_input_base(input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "NAME")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
      {
        inp.name = val.as_string();
      }
    }
    else if(k == "LABEL")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
      {
        inp.label = val.as_string();
      }
    }
  }
}

template <std::size_t N>
static std::array<double, N> parse_input_impl(sajson::value& v, std::array<double, N>)
{
  if(v.get_type() == sajson::TYPE_ARRAY && v.get_length() >= N)
  {
    std::array<double, N> arr{};
    for(std::size_t i = 0; i < N; i++)
    {
      auto val = v.get_array_element(i);
      if(is_number(val))
        arr[i] = val.get_number_value();
    }
    return arr;
  }
  return {};
}

static double parse_input_impl(sajson::value& v, double)
{
  if(is_number(v))
    return v.get_number_value();
  return 0.;
}
static int64_t parse_input_impl(sajson::value& v, int64_t)
{
  if(is_number(v))
    return v.get_number_value();
  return 0;
}

static bool parse_input_impl(sajson::value& v, bool)
{
  // Many ISF files write a bool DEFAULT as 0 / 1.
  if(is_number(v))
    return v.get_number_value() != 0.;
  return v.get_type() == sajson::TYPE_TRUE;
}

// Parse sampler-config fields from a JSON input object directly (flat fields,
// no nested "SAMPLER" object). All fields optional; missing = keep default.
static void parse_sampler_config(sampler_config& s, const sajson::value& v)
{
  auto str_field = [&](const char* key, std::string& out) {
    if(auto k = v.find_object_key_insensitive(sajson::literal(key));
       k != v.get_length())
    {
      auto val = v.get_object_value(k);
      if(val.get_type() == sajson::TYPE_STRING)
        out = val.as_string();
    }
  };
  auto float_field = [&](const char* key, std::optional<float>& out) {
    if(auto k = v.find_object_key_insensitive(sajson::literal(key));
       k != v.get_length())
    {
      auto val = v.get_object_value(k);
      if(is_number(val))
        out = (float)val.get_number_value();
    }
  };

  str_field("WRAP",          s.wrap);
  str_field("WRAP_S",        s.wrap_s);
  str_field("WRAP_T",        s.wrap_t);
  str_field("WRAP_R",        s.wrap_r);
  str_field("FILTER",        s.filter);
  str_field("MIN_FILTER",    s.min_filter);
  str_field("MAG_FILTER",    s.mag_filter);
  str_field("MIPMAP_MODE",   s.mipmap_mode);
  str_field("BORDER_COLOR",  s.border_color);
  str_field("COMPARE",       s.compare);
  float_field("ANISOTROPY",  s.anisotropy);
  float_field("LOD_BIAS",    s.lod_bias);
  float_field("MIN_LOD",     s.min_lod);
  float_field("MAX_LOD",     s.max_lod);
}

// Audio inputs expose only FILTER and WRAP — audio textures are 1-mip
// 2D samplers so the rest of sampler_config (COMPARE / BORDER_COLOR / LOD
// / anisotropy) has no meaningful effect.
static void parse_audio_sampler_config(audio_sampler_config& s, const sajson::value& v)
{
  auto str_field = [&](const char* key, std::string& out) {
    if(auto k = v.find_object_key_insensitive(sajson::literal(key));
       k != v.get_length())
    {
      auto val = v.get_object_value(k);
      if(val.get_type() == sajson::TYPE_STRING)
        out = val.as_string();
    }
  };
  str_field("FILTER", s.filter);
  str_field("WRAP",   s.wrap);
}

// Drop COMPARE from a sampler config whose texture shape has no corresponding
// *Shadow GLSL sampler type. A non-"never" COMPARE makes the runtime call
// QRhiSampler::setTextureCompareOp, which on Vulkan requires the shader-side
// binding to be a shadow sampler (compareEnable=VK_TRUE is a validation
// error otherwise) and on the other backends produces undefined reads. The
// only core-GLSL shape without a shadow variant is 3D — sampler3DShadow is
// not a core type. 2D / 2D-array / cube / cube-array all have shadow
// counterparts and are handled by the emitter.
static void drop_unsupported_compare_3d(sampler_config& s, const char* where)
{
  if(s.compare.empty()) return;
  std::string c = s.compare;
  for(auto& ch : c) ch = (char)tolower(ch);
  if(c == "never") return;
  fmt::print(
      stderr,
      "[isf] {}: COMPARE is set but sampler3DShadow is not a core GLSL "
      "sampler type — ignoring. Use a 2D, 2D-array, cubemap or cubemap-array "
      "shadow sampler instead.\n",
      where);
  s.compare.clear();
}

// IS_DEPTH: the texture holds depth (sampled with COMPARE for shadows). DEPTH
// is the extent of a volume (shader board R44); a boolean DEPTH is the older
// spelling of IS_DEPTH, still read for the libraries and documents that use it.
static void parse_is_depth(const sajson::value& v, bool& depth)
{
  if(auto k = v.find_object_key_insensitive(sajson::literal("DEPTH")); k != v.get_length())
  {
    const auto t = v.get_object_value(k).get_type();
    if(t == sajson::TYPE_TRUE || t == sajson::TYPE_FALSE)
      depth = t == sajson::TYPE_TRUE;
  }
  if(auto k = v.find_object_key_insensitive(sajson::literal("IS_DEPTH")); k != v.get_length())
    depth = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
}

static void parse_input(image_input& inp, const sajson::value& v)
{
  if(auto k = v.find_object_key_insensitive(sajson::literal("DIMENSIONS"));
     k != v.get_length())
  {
    auto val = v.get_object_value(k);
    if(val.get_type() == sajson::TYPE_INTEGER)
    {
      auto d = val.get_integer_value();
      if(d != 2 && d != 3)
        throw invalid_file{
            "image_input DIMENSIONS must be 2 or 3 (got " + std::to_string(d)
            + "). 1D and 4D textures are not supported."};
      inp.dimensions = d;
    }
  }
  parse_is_depth(v, inp.depth);
  if(auto k = v.find_object_key_insensitive(sajson::literal("IS_ARRAY"));
     k != v.get_length())
  {
    inp.is_array = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
  }
  else if(auto k2 = v.find_object_key_insensitive(sajson::literal("ARRAY"));
          k2 != v.get_length())
  {
    inp.is_array = v.get_object_value(k2).get_type() == sajson::TYPE_TRUE;
  }
  // STATIC: shader author opts into "upstream publishes a long-lived
  // QRhiTexture, bind it directly". Engine path = same Flag::GrabsFromSource
  // already used for cube / 3D / array inputs (those grab implicitly
  // because they can't be 2D color attachments). For plain 2D texture
  // inputs both modes are valid — RT-render (compositor pattern) is the
  // safe default; STATIC: true opts into direct binding for static-LUT /
  // IBL-bake / asset-cache producers (avnd gpu_texture_output, etc.).
  if(auto k = v.find_object_key_insensitive(sajson::literal("STATIC"));
     k != v.get_length())
  {
    inp.is_static = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
  }
  parse_sampler_config(inp.sampler, v);
  if(inp.dimensions == 3)
  {
    // A depth companion is a render target's depth attachment; a volume has
    // none (shader board U32).
    if(inp.depth)
      throw invalid_file{
          "image input: IS_DEPTH on a DIMENSIONS: 3 volume -- a volume has no depth "
          "attachment to sample. Declare the depth field as a separate input."};
    drop_unsupported_compare_3d(inp.sampler, "image input (DIMENSIONS: 3)");
    if(inp.is_array)
    {
      throw invalid_file{
          "image input: DIMENSIONS: 3 with ARRAY: true is not supported — "
          "sampler3DArray is not a core GLSL type. Use a 3D texture and drop "
          "ARRAY, or a 2D-array texture and drop DIMENSIONS: 3."};
    }
  }
}
static void parse_input(cubemap_input& inp, const sajson::value& v)
{
  parse_is_depth(v, inp.depth);
  parse_sampler_config(inp.sampler, v);
}

static void parse_input(event_input& inp, const sajson::value& v) { }

static void parse_input(audio_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "MAX")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
      {
        inp.max = val.get_integer_value();
      }
    }
  }
  parse_audio_sampler_config(inp.sampler, v);
}

static void parse_input(audioHist_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "MAX")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
      {
        inp.max = val.get_integer_value();
      }
    }
  }
  parse_audio_sampler_config(inp.sampler, v);
}

namespace
{
// Integer constant expression of an array extent: + - * / % and parentheses
// over decimal literals. Returns -1 when malformed, divided by zero or out of
// int32 range.
struct extent_parser
{
  std::string_view s;
  std::size_t i{};
  bool ok{true};
  // Nesting of parentheses and signs: the text comes from a shader header,
  // and each level is a call.
  int depth{};
  static constexpr int max_depth = 64;

  void skip()
  {
    while(i < s.size() && std::isspace((unsigned char)s[i]))
      i++;
  }
  int64_t primary()
  {
    skip();
    if(i < s.size() && (s[i] == '(' || s[i] == '-' || s[i] == '+'))
    {
      if(depth >= max_depth)
      {
        ok = false;
        i = s.size();
        return 0;
      }
      depth++;
      int64_t v = 0;
      if(s[i] == '(')
      {
        i++;
        v = sum();
        skip();
        if(i < s.size() && s[i] == ')')
          i++;
        else
          ok = false;
      }
      else
      {
        const bool neg = s[i++] == '-';
        v = primary();
        if(neg)
          v = -v;
      }
      depth--;
      return v;
    }
    if(i >= s.size() || !std::isdigit((unsigned char)s[i]))
    {
      ok = false;
      return 0;
    }
    int64_t v = 0;
    while(i < s.size() && std::isdigit((unsigned char)s[i]))
    {
      // Out of range once, out of range for good: the digits that follow are
      // skipped, not added to a value that would overflow.
      if(ok)
        v = v * 10 + (s[i] - '0');
      i++;
      if(v > INT32_MAX)
        ok = false;
    }
    // GLSL integer literal suffix.
    if(i < s.size() && (s[i] == 'u' || s[i] == 'U'))
      i++;
    return v;
  }
  int64_t product()
  {
    int64_t v = primary();
    for(;;)
    {
      skip();
      if(i >= s.size() || (s[i] != '*' && s[i] != '/' && s[i] != '%'))
        return v;
      const char op = s[i++];
      const int64_t r = primary();
      if(op == '*')
        v *= r;
      else if(r == 0)
        ok = false;
      else
        v = op == '/' ? v / r : v % r;
      if(v > INT32_MAX || v < -INT32_MAX)
        ok = false;
      if(!ok)
        return 0;
    }
  }
  int64_t sum()
  {
    int64_t v = product();
    for(;;)
    {
      skip();
      if(i >= s.size() || (s[i] != '+' && s[i] != '-'))
        return v;
      const char op = s[i++];
      const int64_t r = product();
      v = op == '+' ? v + r : v - r;
      if(v > INT32_MAX || v < -INT32_MAX)
        ok = false;
      if(!ok)
        return 0;
    }
  }
  int64_t parse()
  {
    const int64_t v = sum();
    skip();
    return ok && i == s.size() && v > 0 ? v : -1;
  }
};
}

array_type parse_array_type(std::string_view type)
{
  array_type r;
  const auto lbr = type.find('[');
  auto base = type.substr(0, lbr);
  while(!base.empty() && std::isspace((unsigned char)base.back()))
    base.remove_suffix(1);
  while(!base.empty() && std::isspace((unsigned char)base.front()))
    base.remove_prefix(1);
  r.base = base;
  std::size_t i = lbr;
  while(i != std::string_view::npos && i < type.size())
  {
    if(type[i] != '[')
    {
      if(!std::isspace((unsigned char)type[i]))
      {
        r.extents.push_back(-1);
        break;
      }
      i++;
      continue;
    }
    const auto rbr = type.find(']', i + 1);
    if(rbr == std::string_view::npos)
    {
      r.extents.push_back(-1);
      break;
    }
    auto inner = type.substr(i + 1, rbr - i - 1);
    bool blank = true;
    for(char c : inner)
      blank &= bool(std::isspace((unsigned char)c));
    r.extents.push_back(blank ? 0 : extent_parser{inner}.parse());
    i = rbr + 1;
  }
  return r;
}

// A LAYOUT field TYPE whose array extents the engine can size: integer
// constant expressions, a runtime-sized [] only as the outermost one.
static void validate_layout_type(
    std::string_view block, const std::string& field, const std::string& type)
{
  const auto t = parse_array_type(type);
  for(std::size_t k = 0; k < t.extents.size(); k++)
  {
    if(t.extents[k] < 0)
      throw invalid_file{fmt::format(
          "{}: LAYOUT field \"{}\" has TYPE \"{}\": an array size must be a "
          "positive integer constant expression, e.g. float[16] or float[4 * 4].",
          block, field, type)};
    if(t.extents[k] == 0 && k != 0)
      throw invalid_file{fmt::format(
          "{}: LAYOUT field \"{}\" has TYPE \"{}\": only the outermost array "
          "can be runtime-sized ([]).",
          block, field, type)};
  }
}

// CSF-specific parsing functions
static void parse_input(storage_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "ACCESS")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.access = lower_value(val);
    }
    else if(k == "LAYOUT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t layout_size = val.get_length();
        inp.layout.reserve(layout_size);

        for(std::size_t j = 0; j < layout_size; j++)
        {
          auto field = val.get_array_element(j);
          if(field.get_type() == sajson::TYPE_OBJECT)
          {
            storage_input::layout_field lf;

            // Parse NAME and TYPE
            for(std::size_t f = 0; f < field.get_length(); f++)
            {
              auto field_key = header_key(field.get_object_key(f));
              if(field_key == "NAME")
              {
                auto name_val = field.get_object_value(f);
                if(name_val.get_type() == sajson::TYPE_STRING)
                  lf.name = name_val.as_string();
              }
              else if(field_key == "TYPE")
              {
                auto type_val = field.get_object_value(f);
                if(type_val.get_type() == sajson::TYPE_STRING)
                  lf.type = type_val.as_string();
              }
            }

            validate_layout_type("storage", lf.name, lf.type);
            inp.layout.push_back(lf);
          }
        }
      }
    }
    else if(k == "BUFFER_USAGE")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.buffer_usage = lower_value(val);
    }
    else if(k == "DEFAULT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
        inp.default_count = std::clamp(val.get_integer_value(), 1, 536870911);
    }
    else if(k == "PERSISTENT")
    {
      inp.persistent = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "VISIBILITY")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
      {
        inp.visibility = parse_visibility(val);
        inp.visibility_declared = true;
      }
    }
  }

  // PERSISTENT keeps last frame's contents as `_prev`, read while the shader
  // updates the buffer: only read_write means that. A write_only buffer is
  // never read back, a read_only one never written.
  if(inp.persistent && (inp.access == "write_only" || inp.access == "read_only"))
  {
    throw invalid_file{
        "storage input declared as PERSISTENT + ACCESS: " + inp.access
        + " is invalid — PERSISTENT keeps the previous frame as <name>_prev "
          "for a shader that reads and updates the buffer. Use ACCESS: "
          "read_write with PERSISTENT, or drop PERSISTENT if you don't need "
          "frame history."};
  }

  // Reject empty LAYOUT for non-indirect storage_inputs. The graphics
  // emit at isf_emit_graphics_storage / isf_emit_ssbo_decl produces an
  // empty `readonly buffer NAME_buf { };` block which is invalid GLSL
  // (`buffer { };` requires at least one member declarator). shaderc
  // then fails with a cryptic message pointing at the auto-emitted
  // block. uniform_input has the symmetric check at parse_input(uniform).
  // Indirect-draw SSBOs LEGITIMATELY have empty LAYOUT — they are
  // skipped from graphics emit (isf.cpp:3361-3363) when buffer_usage is
  // non-empty. Match that gate here so legitimate indirect-draw paths
  // pass through unchallenged.
  if(inp.layout.empty() && inp.buffer_usage.empty())
  {
    throw invalid_file{
        "storage_input declares an empty LAYOUT and no BUFFER_USAGE — "
        "the SSBO graphics emit would produce `readonly buffer NAME_buf "
        "{ };` which is invalid GLSL (a buffer block must have at least "
        "one member declarator). Empty LAYOUT only makes sense for "
        "indirect-draw SSBOs which set BUFFER_USAGE: \"indirect_draw\" "
        "or \"indirect_draw_indexed\". Either declare members in LAYOUT "
        "or set BUFFER_USAGE."};
  }
}

static void parse_input(uniform_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();
  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "LAYOUT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t layout_size = val.get_length();
        inp.layout.reserve(layout_size);
        for(std::size_t j = 0; j < layout_size; j++)
        {
          auto field = val.get_array_element(j);
          if(field.get_type() != sajson::TYPE_OBJECT)
            continue;
          uniform_input::layout_field lf;
          for(std::size_t f = 0; f < field.get_length(); f++)
          {
            auto fk = header_key(field.get_object_key(f));
            if(fk == "NAME")
            {
              auto nv = field.get_object_value(f);
              if(nv.get_type() == sajson::TYPE_STRING)
                lf.name = nv.as_string();
            }
            else if(fk == "TYPE")
            {
              auto tv = field.get_object_value(f);
              if(tv.get_type() == sajson::TYPE_STRING)
                lf.type = tv.as_string();
            }
          }
          validate_layout_type("uniform", lf.name, lf.type);
          inp.layout.push_back(lf);
        }
      }
    }
    else if(k == "VISIBILITY")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.visibility = parse_visibility(val);
    }
  }
  if(inp.layout.empty())
  {
    throw invalid_file{
        "uniform_input declares an empty LAYOUT — std140 interface blocks "
        "must contain at least one field. Either declare its members in "
        "LAYOUT: [{ NAME, TYPE }, ...] or remove the input."};
  }
}

static void parse_input(texture_input& inp, const sajson::value& v)
{
  if(auto k = v.find_object_key_insensitive(sajson::literal("DIMENSIONS"));
     k != v.get_length())
  {
    auto val = v.get_object_value(k);
    if(val.get_type() == sajson::TYPE_INTEGER)
    {
      auto d = val.get_integer_value();
      if(d != 2 && d != 3)
        throw invalid_file{
            "texture_input DIMENSIONS must be 2 or 3 (got " + std::to_string(d)
            + "). 1D and 4D textures are not supported."};
      inp.dimensions = d;
    }
  }
  if(auto k = v.find_object_key_insensitive(sajson::literal("IS_ARRAY"));
     k != v.get_length())
    inp.is_array = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
  else if(auto k2 = v.find_object_key_insensitive(sajson::literal("ARRAY"));
          k2 != v.get_length())
    inp.is_array = v.get_object_value(k2).get_type() == sajson::TYPE_TRUE;
  if(auto k = v.find_object_key_insensitive(sajson::literal("STATIC"));
     k != v.get_length())
    inp.is_static = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
  if(auto k = v.find_object_key_insensitive(sajson::literal("CUBE"));
     k != v.get_length())
    inp.cube = v.get_object_value(k).get_type() == sajson::TYPE_TRUE;
  if(inp.cube && (inp.dimensions == 3 || inp.is_array))
    throw invalid_file{
        "texture input: CUBE is a 2D cubemap, without DIMENSIONS: 3 or IS_ARRAY "
        "(no QRhi backend binds a cube array)."};
  // A depth companion (<name>_depth) is only bound for an ISF image input.
  bool depth{};
  parse_is_depth(v, depth);
  if(depth)
    throw invalid_file{
        "texture input: IS_DEPTH is not supported on a texture; in an ISF, "
        "declare an \"image\" input with IS_DEPTH."};
  parse_sampler_config(inp.sampler, v);
  if(inp.dimensions == 3)
  {
    drop_unsupported_compare_3d(inp.sampler, "texture input (DIMENSIONS: 3)");
    if(inp.is_array)
      throw invalid_file{
          "texture input: DIMENSIONS: 3 with IS_ARRAY: true is not supported -- "
          "sampler3DArray is not a core GLSL type."};
  }
}

// Parse a COPY_FROM JSON object.
static std::optional<geometry_input::copy_from>
parse_copy_from(const sajson::value& obj)
{
  if(obj.get_type() != sajson::TYPE_OBJECT)
    return std::nullopt;

  geometry_input::copy_from cf;
  for(std::size_t i = 0; i < obj.get_length(); i++)
  {
    auto k = header_key(obj.get_object_key(i));
    auto v = obj.get_object_value(i);
    if(v.get_type() != sajson::TYPE_STRING)
      continue;

    if(k == "GEOMETRY")
      cf.geometry = v.as_string();
    else if(k == "ATTRIBUTE")
      cf.attribute = v.as_string();
    else if(k == "AUXILIARY")
      cf.auxiliary = v.as_string();
  }

  if(cf.geometry.empty())
    return std::nullopt;

  return cf;
}

// Detect whether an AUXILIARY entry declares a texture (TYPE: "image" /
// "cubemap" / "texture") rather than a buffer. Buffers are the default
// (TYPE absent, or "storage" / "buffer").
// Three-way classification of an AUXILIARY JSON entry:
//   Ssbo    — default; declared either without TYPE or with TYPE:
//             "storage" / "buffer" / "ssbo". Layout maps to an std430
//             `buffer` block bound as bufferLoad / bufferStore / bufferLoadStore.
//   Ubo     — TYPE: "uniform" / "ubo". Layout maps to an std140 `uniform`
//             block bound as uniformBuffer.
//   Texture — TYPE: "image" / "texture" / "cubemap" / "image_cube" /
//             "storage_*". Goes through the auxiliary_texture_request pool.
enum class aux_kind { Ssbo, Ubo, Texture, AccelerationStructure };

static aux_kind aux_entry_kind(const sajson::value& aux_obj)
{
  auto k = aux_obj.find_object_key_insensitive(sajson::literal("TYPE"));
  if(k == aux_obj.get_length())
    return aux_kind::Ssbo;
  auto v = aux_obj.get_object_value(k);
  if(v.get_type() != sajson::TYPE_STRING)
    return aux_kind::Ssbo;
  std::string t = v.as_string();
  for(auto& c : t) c = (char)tolower((unsigned char)c);
  if(t == "image" || t == "texture" || t == "cubemap" || t == "image_cube"
     || t == "storage_image" || t == "storage_cube"
     || t == "storage_image_array" || t == "storage_3d")
    return aux_kind::Texture;
  if(t == "uniform" || t == "ubo")
    return aux_kind::Ubo;
  // A top-level acceleration structure to trace rays against
  // (RAW_RAYTRACE_PIPELINE).
  if(t == "acceleration_structure")
    return aux_kind::AccelerationStructure;
  return aux_kind::Ssbo;
}

// Parse a single texture auxiliary entry.
static void parse_auxiliary_texture(
    const sajson::value& aux_obj,
    geometry_input::auxiliary_texture_request& out)
{
  for(std::size_t f = 0; f < aux_obj.get_length(); f++)
  {
    auto fkey = header_key(aux_obj.get_object_key(f));
    auto fval = aux_obj.get_object_value(f);

    if(fkey == "NAME" && fval.get_type() == sajson::TYPE_STRING)
      out.name = fval.as_string();
    else if(fkey == "TYPE" && fval.get_type() == sajson::TYPE_STRING)
    {
      std::string t = fval.as_string();
      for(auto& c : t) c = (char)tolower((unsigned char)c);
      if(t == "cubemap" || t == "image_cube")
        out.is_cubemap = true;
      else if(t == "storage_image")
        out.is_storage = true;
      else if(t == "storage_cube")
      { out.is_storage = true; out.is_cubemap = true; }
      else if(t == "storage_image_array")
      { out.is_storage = true; out.is_array = true; }
      else if(t == "storage_3d")
      { out.is_storage = true; out.dimensions = 3; }
    }
    else if(fkey == "DIMENSIONS")
    {
      if(fval.get_type() == sajson::TYPE_INTEGER)
        out.dimensions = fval.get_integer_value();
    }
    else if(fkey == "IS_ARRAY" || fkey == "ARRAY")
      out.is_array = (fval.get_type() == sajson::TYPE_TRUE);
    else if(fkey == "IS_DEPTH")
      // The texture holds depth (paired with COMPARE for shadow samplers).
      out.is_depth = fval.get_type() == sajson::TYPE_TRUE;
    else if(fkey == "DEPTH")
    {
      // The depth of a volume, a literal or an expression (shader board R44).
      // A boolean DEPTH is the older spelling of IS_DEPTH, still read.
      const auto t = fval.get_type();
      if(t == sajson::TYPE_TRUE || t == sajson::TYPE_FALSE)
        out.is_depth = t == sajson::TYPE_TRUE;
      else if(t == sajson::TYPE_INTEGER)
        out.depth_expression = std::to_string(fval.get_integer_value());
      else if(t == sajson::TYPE_DOUBLE)
        out.depth_expression = std::to_string(fval.get_double_value());
      else if(t == sajson::TYPE_STRING)
        out.depth_expression = fval.as_string();
    }
    else if(fkey == "STORAGE")
      throw invalid_file{
          "auxiliary texture \"" + out.name
          + "\": a storage image is declared by its TYPE: storage_image, storage_3d, "
            "storage_cube or storage_image_array."};
    else if(fkey == "FORMAT" && fval.get_type() == sajson::TYPE_STRING)
      out.format = lower_value(fval);
    else if(fkey == "ACCESS" && fval.get_type() == sajson::TYPE_STRING)
      out.access = lower_value(fval);
    // WIDTH / HEIGHT / LAYERS — same expression-or-literal convention as
    // csf_image_input. Strings allow `$var` substitution against the
    // shader's long/float inputs at allocation time.
    else if(fkey == "WIDTH")
    {
      const auto t = fval.get_type();
      if(t == sajson::TYPE_INTEGER)
        out.width_expression = std::to_string(fval.get_integer_value());
      else if(t == sajson::TYPE_DOUBLE)
        out.width_expression = std::to_string(fval.get_double_value());
      else if(t == sajson::TYPE_STRING)
        out.width_expression = fval.as_string();
    }
    else if(fkey == "HEIGHT")
    {
      const auto t = fval.get_type();
      if(t == sajson::TYPE_INTEGER)
        out.height_expression = std::to_string(fval.get_integer_value());
      else if(t == sajson::TYPE_DOUBLE)
        out.height_expression = std::to_string(fval.get_double_value());
      else if(t == sajson::TYPE_STRING)
        out.height_expression = fval.as_string();
    }
    else if(fkey == "LAYERS")
    {
      const auto t = fval.get_type();
      if(t == sajson::TYPE_INTEGER)
        out.layers_expression = std::to_string(fval.get_integer_value());
      else if(t == sajson::TYPE_DOUBLE)
        out.layers_expression = std::to_string(fval.get_double_value());
      else if(t == sajson::TYPE_STRING)
        out.layers_expression = fval.as_string();
    }
  }

  // depth_expression non-empty implies a 3D texture even if DIMENSIONS
  // wasn't set explicitly. Mirrors csf_image_input::is3D() semantics —
  // saves the author from writing both fields.
  if(!out.depth_expression.empty() && out.dimensions == 2)
    out.dimensions = 3;

  // A storage image is what its TYPE says (storage_*), never inferred from a
  // FORMAT other than rgba8 (shader board R44).
  // Inherit the flat sampler_config fields (WRAP/FILTER/COMPARE/…).
  parse_sampler_config(out.sampler, aux_obj);
  // Storage images don't use the sampler; regular samplers on a 3D texture
  // have no shadow variant. Cubemap and 2D-array shapes have shadow variants
  // and are fine.
  if(!out.is_storage && !out.is_cubemap && out.dimensions == 3)
    drop_unsupported_compare_3d(
        out.sampler,
        fmt::format("auxiliary texture '{}' (DIMENSIONS: 3)", out.name).c_str());
  // Cube-arrays (samplerCubeArray / imageCubeArray) are unsupported: every
  // QRhi backend silently collapses `CubeMap | TextureArray` to one flag or
  // the other at view-creation time (Vulkan qrhivulkan.cpp:7736+,
  // D3D12:1160+, Metal:4025+, GL:6124+), so the shader-side type and the
  // bound resource disagree. Reject at parse time rather than ship broken
  // bindings. Same story for 3D cubemaps (nonsensical).
  if(out.is_cubemap && out.is_array)
  {
    throw invalid_file{
        "auxiliary texture '" + out.name
        + "': cubemap + ARRAY is not supported on any QRhi backend "
          "(cube-array views are not constructible). Use a plain cubemap, "
          "or decompose to a 2D array and do face math in the shader."};
  }
  if(out.is_cubemap && out.dimensions == 3)
  {
    fmt::print(
        stderr,
        "[isf] auxiliary texture '{}': cubemap with DIMENSIONS: 3 is "
        "meaningless (cube faces are 2D). Ignoring DIMENSIONS.\n",
        out.name);
    out.dimensions = 2;
  }
}

// N combined bindings become one texture array plus one sampler, so bindings
// break even at 2 and sampler slots -- the tighter budget on Metal, 16 per
// stage -- start saving there too. The material channels ScenePreprocessor
// emits are 16 wide; its dynamic slots come in pairs.
static constexpr std::size_t isf_min_ladder = 2;
// One array is one shader resource binding, and QRhi's holds 16 textures
// (QRhiShaderResourceBinding::Data::MAX_TEX_SAMPLER_ARRAY_SIZE). The rungs of
// a longer run past the 16th stay textures of their own.
static constexpr std::size_t isf_max_ladder = 16;

static bool isf_is_comparison_sampler(const sampler_config& s);

// Stamp ladder_base / ladder_index / ladder_size on runs of sampled auxiliary
// textures whose names differ only by a trailing index starting at 0 and whose
// shape and sampler config match. See auxiliary_texture_request::ladder_base.
static void isf_group_auxiliary_texture_ladders(
    std::vector<geometry_input::auxiliary_texture_request>& textures)
{
  const auto strip_index = [](const std::string& n) -> std::pair<std::string, int> {
    std::size_t k = n.size();
    while(k > 0 && n[k - 1] >= '0' && n[k - 1] <= '9')
      k--;
    if(k == 0 || k == n.size())
      return {{}, -1};
    // A leading zero makes "<base>01" and "<base>1" collide on the same rung.
    if(n.size() - k > 1 && n[k] == '0')
      return {{}, -1};
    int idx{};
    const auto [end, ec] = std::from_chars(n.data() + k, n.data() + n.size(), idx);
    if(ec != std::errc{} || end != n.data() + n.size())
      return {{}, -1};
    return {n.substr(0, k), idx};
  };

  const auto same_shape = [](const geometry_input::auxiliary_texture_request& a,
                             const geometry_input::auxiliary_texture_request& b) {
    return a.dimensions == b.dimensions && a.is_array == b.is_array
           && a.is_cubemap == b.is_cubemap && a.is_depth == b.is_depth
           && a.sampler == b.sampler;
  };

  std::size_t i = 0;
  while(i < textures.size())
  {
    // is_depth is excluded: a depth texture is sampled on its own. A comparison sampler is excluded
    // too: its combined type is sampler*Shadow, whose separated form needs
    // samplerShadow, and every such entry in the tree is a singleton anyway.
    auto [base, idx] = strip_index(textures[i].name);
    if(textures[i].is_storage || textures[i].is_depth || base.empty() || idx != 0
       || isf_is_comparison_sampler(textures[i].sampler))
    {
      i++;
      continue;
    }

    std::size_t run = 1;
    while(run < isf_max_ladder && i + run < textures.size())
    {
      const auto& nxt = textures[i + run];
      if(nxt.is_storage || !same_shape(textures[i], nxt))
        break;
      auto [nbase, nidx] = strip_index(nxt.name);
      if(nbase != base || nidx != (int)run)
        break;
      run++;
    }

    if(run < isf_min_ladder)
    {
      i++;
      continue;
    }

    for(std::size_t k = 0; k < run; k++)
    {
      textures[i + k].ladder_base = base;
      textures[i + k].ladder_index = (int)k;
      textures[i + k].ladder_size = (int)run;
    }
    i += run;
  }
}

// Parse an AUXILIARY JSON array, dispatching each entry by TYPE into
// either the buffer list or the texture list.
// Shared by geometry_input parsing and top-level AUXILIARY key.
static void parse_auxiliary_array(
    const sajson::value& val,
    std::vector<geometry_input::auxiliary_request>& out_buffers,
    std::vector<geometry_input::auxiliary_texture_request>& out_textures,
    std::vector<raytrace_acceleration_structure>* out_acceleration_structures = nullptr)
{
  if(val.get_type() != sajson::TYPE_ARRAY)
    return;

  std::size_t aux_count = val.get_length();
  out_buffers.reserve(out_buffers.size() + aux_count);

  for(std::size_t j = 0; j < aux_count; j++)
  {
    auto aux_obj = val.get_array_element(j);
    if(aux_obj.get_type() != sajson::TYPE_OBJECT)
      continue;

    const aux_kind kind = aux_entry_kind(aux_obj);
    if(kind == aux_kind::AccelerationStructure)
    {
      const std::string where = "AUXILIARY[" + std::to_string(j) + "]";
      if(!out_acceleration_structures)
        throw invalid_file{
            where + ": an acceleration_structure is declared in the top-level "
                    "AUXILIARY of the shader, not in a geometry's."};
      raytrace_acceleration_structure as;
      if(auto k = aux_obj.find_object_key_insensitive(sajson::literal("NAME"));
         k != aux_obj.get_length())
      {
        auto nv = aux_obj.get_object_value(k);
        if(nv.get_type() == sajson::TYPE_STRING)
          as.name = nv.as_string();
      }
      if(auto k = aux_obj.find_object_key_insensitive(sajson::literal("CONTENT"));
         k != aux_obj.get_length())
      {
        auto cv = aux_obj.get_object_value(k);
        const std::string content
            = cv.get_type() == sajson::TYPE_STRING ? cv.as_string() : std::string{};
        if(boost::algorithm::iequals(content, "boxes"))
          as.boxes_only = true;
        else if(!boost::algorithm::iequals(content, "geometry"))
          throw invalid_file{
              where + ": CONTENT of an acceleration_structure is \"geometry\" (the "
                      "default) or \"boxes\"."};
      }
      if(as.name.empty() || std::isdigit((unsigned char)as.name[0])
         || !std::all_of(as.name.begin(), as.name.end(), [](char c) {
              return std::isalnum((unsigned char)c) || c == '_';
            }))
        throw invalid_file{
            where + ": an acceleration_structure needs a NAME that is a GLSL "
                    "identifier."};
      for(const auto& other : *out_acceleration_structures)
        if(other.name == as.name)
          throw invalid_file{where + " \"" + as.name + "\" is declared twice."};
      out_acceleration_structures->push_back(std::move(as));
      continue;
    }
    if(kind == aux_kind::Texture)
    {
      geometry_input::auxiliary_texture_request tr;
      parse_auxiliary_texture(aux_obj, tr);
      if(!tr.name.empty())
        out_textures.push_back(std::move(tr));
      continue;
    }

    geometry_input::auxiliary_request ar;
    // UBO kind: flag set on the request so both parser-side GLSL emission
    // and runtime-side binding know to treat it as a std140 uniform block.
    // Buffer-kind SSBO is the default (is_uniform stays false).
    ar.is_uniform = (kind == aux_kind::Ubo);

    for(std::size_t f = 0; f < aux_obj.get_length(); f++)
    {
      auto fkey = header_key(aux_obj.get_object_key(f));
      auto fval = aux_obj.get_object_value(f);

      if(fkey == "NAME" && fval.get_type() == sajson::TYPE_STRING)
        ar.name = fval.as_string();
      else if(fkey == "ACCESS" && fval.get_type() == sajson::TYPE_STRING)
        ar.access = lower_value(fval);
      else if(fkey == "SIZE")
      {
        if(fval.get_type() == sajson::TYPE_STRING)
          ar.size = fval.as_string();
        else if(fval.get_type() == sajson::TYPE_INTEGER)
          ar.size = std::to_string(fval.get_integer_value());
        else if(fval.get_type() == sajson::TYPE_DOUBLE)
          ar.size = std::to_string((int)fval.get_double_value());
      }
      else if(fkey == "LAYOUT" && fval.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t layout_size = fval.get_length();
        ar.layout.reserve(layout_size);
        for(std::size_t l = 0; l < layout_size; l++)
        {
          auto field = fval.get_array_element(l);
          if(field.get_type() != sajson::TYPE_OBJECT)
            continue;
          storage_input::layout_field lf;
          for(std::size_t ff = 0; ff < field.get_length(); ff++)
          {
            auto field_key = header_key(field.get_object_key(ff));
            if(field_key == "NAME")
            {
              auto name_val = field.get_object_value(ff);
              if(name_val.get_type() == sajson::TYPE_STRING)
                lf.name = name_val.as_string();
            }
            else if(field_key == "TYPE")
            {
              auto type_val = field.get_object_value(ff);
              if(type_val.get_type() == sajson::TYPE_STRING)
                lf.type = type_val.as_string();
            }
          }
          ar.layout.push_back(lf);
        }
      }
      else if(fkey == "COPY_FROM")
      {
        ar.forward = parse_copy_from(fval);
      }
      else if(fkey == "PERSISTENT")
      {
        if(fval.get_type() == sajson::TYPE_TRUE)
          ar.persistent = true;
        else if(fval.get_type() == sajson::TYPE_FALSE)
          ar.persistent = false;
      }
      else if(fkey == "VISIBILITY" && fval.get_type() == sajson::TYPE_STRING)
        ar.visibility = parse_visibility(fval);
    }

    if(ar.access.empty())
      ar.access = "read_only";

    out_buffers.push_back(std::move(ar));
  }
}

// Validate that every geometry_input ATTRIBUTE.TYPE either names a
// built-in GLSL scalar/vector/matrix type or matches a user-defined
// struct declared in descriptor::types. Run AFTER both RESOURCES and
// TYPES are parsed (TYPES may appear in any order in the JSON).
static void validate_attribute_types(const descriptor& d)
{
  static constexpr std::string_view builtins[] = {
    "float", "int",   "uint",  "bool",
    "vec2",  "vec3",  "vec4",
    "ivec2", "ivec3", "ivec4",
    "uvec2", "uvec3", "uvec4",
    "mat2",  "mat3",  "mat4"
  };
  auto is_builtin = [](std::string_view t) noexcept {
    for(auto b : builtins) if(t == b) return true;
    return false;
  };
  auto is_user_type = [&](std::string_view t) noexcept {
    for(const auto& td : d.types) if(td.name == t) return true;
    return false;
  };
  for(const auto& inp : d.inputs)
  {
    auto* gi = ossia::get_if<geometry_input>(&inp.data);
    if(!gi) continue;
    for(const auto& ar : gi->attributes)
    {
      if(ar.type.empty()) continue;
      if(is_builtin(ar.type) || is_user_type(ar.type)) continue;
      throw invalid_file{
          "ATTRIBUTES \"" + ar.name + "\" on geometry resource \"" + inp.name
          + "\" declares TYPE \"" + ar.type
          + "\", which is neither a built-in GLSL scalar/vector/matrix type "
            "nor a user-defined type from the TYPES section."};
    }
  }
}

// The component kind ('f', 'i' or 'u') and count of an attribute type that can
// take a DEFAULT, or {0, 0}.
static std::pair<char, int> attribute_default_shape(std::string_view t) noexcept
{
  if(t == "float")
    return {'f', 1};
  if(t == "int")
    return {'i', 1};
  if(t == "uint")
    return {'u', 1};
  if(t.size() == 4 && t.starts_with("vec") && t[3] >= '2' && t[3] <= '4')
    return {'f', t[3] - '0'};
  if(t.size() == 5 && (t[0] == 'i' || t[0] == 'u') && t.substr(1, 3) == "vec"
     && t[4] >= '2' && t[4] <= '4')
    return {t[0], t[4] - '0'};
  return {0, 0};
}

// An attribute's DEFAULT: a number, or one number per component, stored as
// the declared type's words. A read_write attribute the upstream lacks starts
// from it and then keeps what the shader writes, as a missing one starts from
// zeros. A number the type cannot hold exactly (a fraction
// or an out-of-range value for int and uint, a value past float's range) is
// refused rather than rounded.
static std::vector<uint32_t> parse_attribute_default(
    const geometry_input::attribute_request& ar, const sajson::value& v)
{
  const auto fail = [&](const std::string& why) {
    return invalid_file{"geometry attribute \"" + ar.name + "\" DEFAULT: " + why};
  };
  const auto [kind, components] = attribute_default_shape(ar.type);
  if(components == 0)
    throw fail(
        "only float, int and uint scalars and vectors take a DEFAULT, not \"" + ar.type
        + "\".");
  if((ar.access != "read_only" && ar.access != "read_write") || ar.required)
    throw fail(
        "a DEFAULT is what an optional attribute the shader reads holds when the "
        "upstream lacks it: declare ACCESS read_only, read_write or gather, and "
        "REQUIRED false.");

  std::vector<double> values;
  const auto number = [&](const sajson::value& x) {
    if(x.get_type() != sajson::TYPE_INTEGER && x.get_type() != sajson::TYPE_DOUBLE)
      throw fail("expected a number or an array of numbers.");
    values.push_back(x.get_number_value());
  };
  if(v.get_type() == sajson::TYPE_ARRAY)
    for(std::size_t i = 0; i < v.get_length(); i++)
      number(v.get_array_element(i));
  else
    number(v);
  if(values.size() != 1 && values.size() != std::size_t(components))
    throw fail(
        "expected one number or " + std::to_string(components) + ", got "
        + std::to_string(values.size()) + ".");

  std::vector<uint32_t> words(components);
  for(int c = 0; c < components; c++)
  {
    const double x = values[values.size() == 1 ? 0 : c];
    switch(kind)
    {
      case 'f':
        if(!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
          throw fail(fmt::format("{} is not a float.", x));
        words[c] = std::bit_cast<uint32_t>(float(x));
        break;
      case 'i':
        if(x != std::trunc(x) || x < std::numeric_limits<int32_t>::min()
           || x > std::numeric_limits<int32_t>::max())
          throw fail(fmt::format("{} is not an int.", x));
        words[c] = std::bit_cast<uint32_t>(int32_t(x));
        break;
      default:
        if(x != std::trunc(x) || x < 0 || x > std::numeric_limits<uint32_t>::max())
          throw fail(fmt::format("{} is not a uint.", x));
        words[c] = uint32_t(x);
        break;
    }
  }
  return words;
}

static void parse_input(geometry_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "ATTRIBUTES")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t attr_count = val.get_length();
        inp.attributes.reserve(attr_count);

        for(std::size_t j = 0; j < attr_count; j++)
        {
          auto attr_obj = val.get_array_element(j);
          if(attr_obj.get_type() != sajson::TYPE_OBJECT)
            continue;

          geometry_input::attribute_request ar;
          std::optional<sajson::value> default_value;

          for(std::size_t f = 0; f < attr_obj.get_length(); f++)
          {
            auto fkey = header_key(attr_obj.get_object_key(f));
            auto fval = attr_obj.get_object_value(f);

            if(fkey == "NAME" && fval.get_type() == sajson::TYPE_STRING)
              ar.name = fval.as_string();
            else if(fkey == "SEMANTIC" && fval.get_type() == sajson::TYPE_STRING)
              ar.semantic = fval.as_string();
            else if(fkey == "TYPE" && fval.get_type() == sajson::TYPE_STRING)
              ar.type = fval.as_string();
            else if(fkey == "ACCESS" && fval.get_type() == sajson::TYPE_STRING)
              ar.access = lower_value(fval);
            else if(fkey == "RATE" && fval.get_type() == sajson::TYPE_STRING)
              ar.rate = fval.as_string();
            else if(fkey == "REQUIRED")
            {
              if(fval.get_type() == sajson::TYPE_FALSE)
                ar.required = false;
              else if(fval.get_type() == sajson::TYPE_TRUE)
                ar.required = true;
            }
            else if(fkey == "COPY_FROM")
            {
              ar.forward = parse_copy_from(fval);
            }
            else if(fkey == "DEFAULT")
            {
              default_value.emplace(fval);
            }
          }

          // A COPY_FROM attribute is filled from the geometry it names rather
          // than by this shader, which is what access "none" means downstream.
          if(ar.forward)
            ar.access = "none";

          if(ar.access.empty())
          {
            throw invalid_file{
                "geometry attribute \"" + ar.name
                + "\" has no ACCESS. Declare one of: write_only (the shader "
                  "only writes it), read_only (only reads it), read_write (reads "
                  "and writes its OWN index), gather (reads indices other than "
                  "its own invocation's -- neighbour stencils, N-body force "
                  "loops, indirections through a slot table)."};
          }

          // "gather" is read_write plus the promise that foreign indices are
          // read, which forces _in and _out onto separate buffers.
          if(ar.access == "gather")
          {
            ar.access = "read_write";
            ar.gathers = true;
          }

          // "none" is the COPY_FROM marker: the attribute is filled from the
          // geometry it names, so this shader neither reads nor writes it.
          if(ar.access != "read_only" && ar.access != "write_only"
             && ar.access != "read_write" && ar.access != "none")
          {
            throw invalid_file{
                "geometry attribute \"" + ar.name + "\" has unknown ACCESS \""
                + ar.access
                + "\". Expected read_only, write_only, read_write or gather."};
          }

          // Default semantic to the attribute name if not specified
          if(ar.semantic.empty())
            ar.semantic = ar.name;

          if(default_value)
            ar.default_value = parse_attribute_default(ar, *default_value);

          inp.attributes.push_back(std::move(ar));
        }
      }
    }
    else if(k == "VERTEX_COUNT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.vertex_count = val.as_string();
      else if(val.get_type() == sajson::TYPE_INTEGER)
        inp.vertex_count = std::to_string(val.get_integer_value());
      else if(val.get_type() == sajson::TYPE_DOUBLE)
        inp.vertex_count = std::to_string((int)val.get_double_value());
    }
    else if(k == "INSTANCE_COUNT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.instance_count = val.as_string();
      else if(val.get_type() == sajson::TYPE_INTEGER)
        inp.instance_count = std::to_string(val.get_integer_value());
      else if(val.get_type() == sajson::TYPE_DOUBLE)
        inp.instance_count = std::to_string((int)val.get_double_value());
    }
    else if(k == "PERSISTENT")
    {
      inp.persistent = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "RUNTIME")
    {
      const auto val = v.get_object_value(i);
      if(val.get_type() != sajson::TYPE_TRUE && val.get_type() != sajson::TYPE_FALSE)
        throw invalid_file{"geometry RUNTIME is true or false."};
      inp.runtime = val.get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "SCENE_GEOMETRY" || k == "SCENE_EMITTERS")
    {
      const auto type = v.get_object_value(i).get_type();
      if(type != sajson::TYPE_TRUE && type != sajson::TYPE_FALSE)
        throw invalid_file{"geometry " + k + " is true or false."};
      (k == "SCENE_GEOMETRY" ? inp.scene_geometry : inp.scene_emitters)
          = type == sajson::TYPE_TRUE;
    }
    else if(k == "FORMAT_ID")
    {
      // String tag stamped on the consumer geometry's filter_tag
      // (rapidhash truncated to 32 bits). Lets a CSF that produces
      // primitive-cloud-shaped output declare its format identity in
      // the JSON header without engine-side knowledge of the format.
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.format_id = val.as_string();
    }
    else if(k == "TOPOLOGY")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
      {
        std::string t = val.as_string();
        boost::algorithm::to_lower(t);
        if(t != "triangles" && t != "triangle_strip" && t != "triangle_fan"
           && t != "lines" && t != "line_strip" && t != "points")
        {
          throw invalid_file{
              "geometry TOPOLOGY \"" + t
              + "\" is unknown. Expected triangles, triangle_strip, triangle_fan, "
                "lines, line_strip or points."};
        }
        inp.topology = std::move(t);
      }
    }
    else if(k == "AUXILIARY")
    {
      parse_auxiliary_array(v.get_object_value(i), inp.auxiliary, inp.auxiliary_textures);
    }
    else if(k == "COLUMNS")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() != sajson::TYPE_ARRAY)
        throw invalid_file{"COLUMNS must be an array of { NAME, TYPE } objects or names."};
      const auto identifier = [](const std::string& n) {
        if(n.empty() || !(std::isalpha((unsigned char)n[0]) || n[0] == '_'))
          return false;
        for(char c : n)
          if(!(std::isalnum((unsigned char)c) || c == '_'))
            return false;
        return n.find("__") == std::string::npos;
      };
      for(std::size_t j = 0; j < val.get_length(); j++)
      {
        auto c = val.get_array_element(j);
        geometry_input::column_request col;
        if(c.get_type() == sajson::TYPE_STRING)
        {
          col.name = c.as_string();
        }
        else if(c.get_type() == sajson::TYPE_OBJECT)
        {
          for(std::size_t f = 0; f < c.get_length(); f++)
          {
            auto fkey = header_key(c.get_object_key(f));
            auto fval = c.get_object_value(f);
            if(fkey == "NAME" && fval.get_type() == sajson::TYPE_STRING)
              col.name = fval.as_string();
            else if(fkey == "TYPE" && fval.get_type() == sajson::TYPE_STRING)
              col.type = fval.as_string();
          }
        }
        if(col.type.empty())
          col.type = "float";
        if(!identifier(col.name))
          throw invalid_file{
              "COLUMNS entry \"" + col.name
              + "\" is not a GLSL identifier; a column is read as "
                "ISF_COLUMN(geo, name, idx)."};
        if(col.type != "float" && col.type != "int" && col.type != "uint")
          throw invalid_file{
              "COLUMNS entry \"" + col.name + "\" declares TYPE \"" + col.type
              + "\"; a column reads one scalar as float, int or uint."};
        for(const auto& other : inp.columns)
          if(other.name == col.name)
            throw invalid_file{"COLUMNS entry \"" + col.name + "\" is declared twice."};
        inp.columns.push_back(std::move(col));
      }
    }
    else if(k == "INDIRECT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_OBJECT)
      {
        geometry_input::indirect_request req;
        for(std::size_t j = 0; j < val.get_length(); j++)
        {
          auto ik = val.get_object_key(j).as_string();
          boost::algorithm::to_upper(ik);
          if(ik == "COUNT")
          {
            auto iv = val.get_object_value(j);
            if(iv.get_type() == sajson::TYPE_STRING)
              req.count = iv.as_string();
            else if(iv.get_type() == sajson::TYPE_INTEGER)
              req.count = std::to_string(iv.get_integer_value());
            else if(iv.get_type() == sajson::TYPE_DOUBLE)
              req.count = std::to_string((int)iv.get_double_value());
          }
          else if(ik == "DRAW_COUNT")
          {
            auto iv = val.get_object_value(j);
            req.draw_count = iv.get_type() == sajson::TYPE_TRUE
                             || (iv.get_type() == sajson::TYPE_INTEGER
                                 && iv.get_integer_value() != 0);
          }
          else if(ik == "INDEXED")
          {
            auto iv = val.get_object_value(j);
            req.indexed = iv.get_type() == sajson::TYPE_TRUE
                          || (iv.get_type() == sajson::TYPE_INTEGER
                              && iv.get_integer_value() != 0);
          }
        }
        if(req.count.empty())
          req.count = "1";
        inp.indirect = req;
      }
    }
    else if(k == "INDIRECT_DRAW")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_TRUE)
        inp.indirect = geometry_input::indirect_request{.count = "1"};
    }
  }

  if(inp.runtime && !inp.reads_upstream())
    throw invalid_file{
        "geometry RUNTIME describes the upstream geometry, and this one reads "
        "none: it needs a read_only, read_write or gather attribute, or COLUMNS."};
}

// Known GLSL image format qualifiers. Used for a parse-time sanity check —
// lets the shader author see a typo ("rgba16" vs "rgba16f") before the
// runtime silently falls back to rgba8. Strict GLSL image-format typing
// validation (matching imageStore argument types to declared formats) would
// need a full GLSL AST which this parser does not build; the most useful
// check we can do cheaply is reject unknown format strings.
static bool isf_is_known_image_format(std::string fmt)
{
  // The GLSL image format qualifiers QRhi can allocate a texture for
  // (imageFormatFromQualifier in Gfx/Graph/Utils.cpp). Valid GLSL beyond these
  // (snorm, rg16f / rg32f, 8 / 16-bit integers, r11f_g11f_b10f, rgba16) would be
  // declared in the shader and allocated as something else.
  boost::algorithm::to_lower(fmt);
  static const ossia::hash_set<std::string> known{
      "rgba8",  "r8",      "rg8",    "r16",     "rg16",
      "r16f",   "r32f",    "rgba16f", "rgba32f", "rgb10_a2",
      "r8ui",   "r32ui",   "rg32ui", "rgba32ui",
      "r8i",    "r32i",    "rg32i",  "rgba32i"};
  return known.count(fmt) > 0;
}

static composite_mode parse_composite_mode(const sajson::value& v)
{
  if(v.get_type() == sajson::TYPE_STRING)
  {
    std::string s = v.as_string();
    for(char& c : s)
      c = (char)tolower((unsigned char)c);
    if(s == "over")
      return composite_mode::over;
    if(s == "add")
      return composite_mode::add;
    if(s == "multiply")
      return composite_mode::multiply;
    if(s == "screen")
      return composite_mode::screen;
    if(s == "replace")
      return composite_mode::replace;
  }
  throw invalid_file{
      "COMPOSITE must be \"over\", \"add\", \"multiply\", \"screen\" or "
      "\"replace\""};
}

static void parse_input(csf_image_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "ACCESS")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.access = lower_value(val);
    }
    else if(k == "FORMAT")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
      {
        inp.format = lower_value(val);
        if(inp.format == "bgra8")
        {
          // GLSL has no BGRA image qualifier. A storage image of rgba8 reads
          // and samples as the same (r, g, b, a) values; the channel order in
          // memory is not observable from shaders.
          inp.format = "rgba8";
        }
        else if(!inp.format.empty() && !isf_is_known_image_format(inp.format))
        {
          header_warning(fmt::format(
              "image FORMAT \"{}\" is not an image format the engine can allocate "
              "— falling back to rgba8. Check for typos (e.g. \"rgba16\" vs "
              "\"rgba16f\").",
              inp.format));
          // Emitting the unknown spelling as a layout qualifier would fail to
          // compile; fall back for the declaration and the allocation alike.
          inp.format = "rgba8";
        }
      }
    }
    else if(k == "WIDTH")
    {
      auto val = v.get_object_value(i);
      auto t = val.get_type();
      if(t == sajson::TYPE_STRING)
      {
        inp.width_expression = val.as_string();
      }
      else if(t == sajson::TYPE_DOUBLE)
      {
        inp.width_expression = std::to_string(val.get_double_value());
      }
      else if(t == sajson::TYPE_INTEGER)
      {
        inp.width_expression = std::to_string(val.get_integer_value());
      }
    }
    else if(k == "HEIGHT")
    {
      auto val = v.get_object_value(i);
      auto t = val.get_type();
      if(t == sajson::TYPE_STRING)
      {
        inp.height_expression = val.as_string();
      }
      else if(t == sajson::TYPE_DOUBLE)
      {
        inp.height_expression = std::to_string(val.get_double_value());
      }
      else if(t == sajson::TYPE_INTEGER)
      {
        inp.height_expression = std::to_string(val.get_integer_value());
      }
    }
    else if(k == "DEPTH")
    {
      auto val = v.get_object_value(i);
      auto t = val.get_type();
      if(t == sajson::TYPE_STRING)
      {
        inp.depth_expression = val.as_string();
      }
      else if(t == sajson::TYPE_DOUBLE)
      {
        inp.depth_expression = std::to_string(val.get_double_value());
      }
      else if(t == sajson::TYPE_INTEGER)
      {
        inp.depth_expression = std::to_string(val.get_integer_value());
      }
    }
    else if(k == "DIMENSIONS")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
      {
        auto d = val.get_integer_value();
        if(d != 2 && d != 3)
          throw invalid_file{
              "csf_image_input DIMENSIONS must be 2 or 3 (got " + std::to_string(d)
              + "). 1D and 4D textures are not supported."};
        inp.dimensions = d;
      }
      else if(val.get_type() == sajson::TYPE_DOUBLE)
      {
        auto d = (int)val.get_double_value();
        if(d != 2 && d != 3)
          throw invalid_file{
              "csf_image_input DIMENSIONS must be 2 or 3 (got " + std::to_string(d)
              + "). 1D and 4D textures are not supported."};
        inp.dimensions = d;
      }
    }
    else if(k == "VISIBILITY")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_STRING)
        inp.visibility = parse_visibility(val);
    }
    else if(k == "PERSISTENT")
    {
      inp.persistent = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "GENERATE_MIPS")
    {
      inp.generate_mips = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "IS_ARRAY" || k == "ARRAY")
    {
      inp.is_array = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "LAYERS")
    {
      auto val = v.get_object_value(i);
      auto t = val.get_type();
      if(t == sajson::TYPE_STRING)
        inp.layers_expression = val.as_string();
      else if(t == sajson::TYPE_INTEGER)
        inp.layers_expression = std::to_string(val.get_integer_value());
      else if(t == sajson::TYPE_DOUBLE)
        inp.layers_expression = std::to_string(val.get_double_value());
    }
    else if(k == "CUBEMAP" || k == "IS_CUBE")
    {
      inp.cubemap = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
    }
    else if(k == "COMPOSITE")
    {
      inp.composite = parse_composite_mode(v.get_object_value(i));
    }
  }

  // See the matching note on storage_input: PERSISTENT is read_write only.
  if(inp.persistent && (inp.access == "write_only" || inp.access == "read_only"))
  {
    throw invalid_file{
        "csf_image_input declared as PERSISTENT + ACCESS: " + inp.access
        + " is invalid — PERSISTENT keeps the previous frame as <name>_prev "
          "for a shader that reads and updates the image. Use ACCESS: "
          "read_write with PERSISTENT, or drop PERSISTENT."};
  }

  // Cube-array writable images are unsupported (see sampler-side analysis in
  // parse_auxiliary_texture / isf.hpp). Reject here so downstream allocators
  // and the GLSL emitter can assume the combo never shows up.
  if(inp.is_array && inp.cubemap)
  {
    throw invalid_file{
        "csf_image_input: IS_ARRAY + image_cube is not supported — "
        "imageCubeArray views are broken on every QRhi backend. Bind N "
        "separate cubemaps or use image2DArray and do face math in the "
        "shader."};
  }
  // 3D arrays do not exist as a core GLSL image type either.
  if(inp.is_array && inp.is3D())
  {
    throw invalid_file{
        "csf_image_input: IS_ARRAY + 3D image (DIMENSIONS: 3 or a DEPTH "
        "expression) is not supported — image3DArray is not a GLSL type. Use a "
        "3D image with the layers along its depth, or a 2D array."};
  }
}

static void parse_input(audioFFT_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "MAX")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
      {
        inp.max = val.get_integer_value();
      }
    }
  }
  parse_audio_sampler_config(inp.sampler, v);
}

//! Position of \p needle in \p values, comparing numbers numerically and
//! strings by name.
static std::optional<std::size_t> index_of_value(
    const std::vector<ossia::variant<int64_t, double, std::string>>& values,
    const ossia::variant<int64_t, double, std::string>& needle) noexcept
{
  const auto* wanted_str = ossia::get_if<std::string>(&needle);
  double wanted_num = 0.;
  if(!wanted_str)
  {
    if(auto* i = ossia::get_if<int64_t>(&needle))
      wanted_num = double(*i);
    else if(auto* d = ossia::get_if<double>(&needle))
      wanted_num = *d;
  }

  for(std::size_t i = 0; i < values.size(); i++)
  {
    const auto& v = values[i];
    if(wanted_str)
    {
      if(auto* s = ossia::get_if<std::string>(&v); s && *s == *wanted_str)
        return i;
    }
    else if(auto* iv = ossia::get_if<int64_t>(&v))
    {
      if(double(*iv) == wanted_num)
        return i;
    }
    else if(auto* dv = ossia::get_if<double>(&v))
    {
      if(*dv == wanted_num)
        return i;
    }
  }
  return std::nullopt;
}

static void parse_input(long_input& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  // ISF says a long input's DEFAULT names one of VALUES, not a position in it.
  // long_input::def stays an index because every input libisf synthesizes
  // fills it in as one, so the value is resolved here, once, at parse time.
  bool has_default = false;
  ossia::variant<int64_t, double, std::string> raw_default{int64_t{}};

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "VALUES")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        const std::size_t N = val.get_length();
        inp.values.reserve(N);
        for(std::size_t i = 0; i < N; i++)
        {
          auto arr_value = val.get_array_element(i);
          if(arr_value.get_type() == sajson::TYPE_INTEGER)
          {
            inp.values.push_back(int64_t(arr_value.get_integer_value()));
          }
          else if(arr_value.get_type() == sajson::TYPE_DOUBLE)
          {
            inp.values.push_back(arr_value.get_double_value());
          }
          else if(arr_value.get_type() == sajson::TYPE_STRING)
          {
            inp.values.push_back(arr_value.as_string());
          }
        }
      }
    }
    else if(k == "LABELS")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        const std::size_t N = val.get_length();
        inp.labels.reserve(N);
        for(std::size_t i = 0; i < N; i++)
        {
          auto arr_value = val.get_array_element(i);
          if(arr_value.get_type() == sajson::TYPE_STRING)
          {
            inp.labels.push_back(arr_value.as_string());
          }
        }
      }
    }
    else if(k == "DEFAULT")
    {
      auto val = v.get_object_value(i);
      has_default = true;
      switch(val.get_type())
      {
        case sajson::TYPE_INTEGER:
          raw_default = int64_t(val.get_integer_value());
          break;
        case sajson::TYPE_DOUBLE:
          raw_default = val.get_double_value();
          break;
        case sajson::TYPE_STRING:
          raw_default = std::string(val.as_string());
          break;
        default:
          raw_default = int64_t(parse_input_impl(val, int64_t{}));
          break;
      }
      inp.def = parse_input_impl(val, int64_t{});
    }
    else if(k == "MIN")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
        inp.min = val.get_integer_value();
      else if(val.get_type() == sajson::TYPE_DOUBLE)
        inp.min = static_cast<int64_t>(val.get_double_value());
    }
    else if(k == "MAX")
    {
      auto val = v.get_object_value(i);
      if(val.get_type() == sajson::TYPE_INTEGER)
        inp.max = val.get_integer_value();
      else if(val.get_type() == sajson::TYPE_DOUBLE)
        inp.max = static_cast<int64_t>(val.get_double_value());
    }
  }

  // If we have VALUES/LABELS (enum mode), resolve DEFAULT and clamp the index
  if(!inp.values.empty())
  {
    if(has_default)
    {
      if(auto idx = index_of_value(inp.values, raw_default))
        inp.def = *idx;
      // Otherwise DEFAULT names nothing in VALUES: shaders in the wild do
      // write a position there, so keep reading it as one rather than
      // dropping what the author asked for.
    }
    inp.def = std::min((int64_t)inp.def, (int64_t)(inp.values.size()) - 1);
    auto min_size = std::min(inp.labels.size(), inp.values.size());
    if(min_size > 0)
      inp.def = std::min(inp.def, min_size - 1);
    if(inp.labels.size() < min_size)
      inp.labels.resize(min_size);
    if(inp.values.size() < min_size)
      inp.values.resize(min_size);
  }
}

static auto make_value(std::optional<double>& res, double f, auto op)
{
  f = op(f);
  res = f;
}
static auto make_value(double& res, double f, auto op)
{
  f = op(f);
  res = f;
}

static auto make_value(std::optional<std::array<double, 2>>& res, double f, auto op)
{
  f = op(f);
  res = std::array<double, 2>{f, f};
}

static auto
make_value(std::optional<std::array<double, 2>>& res, std::array<double, 2> f, auto op)
{
  res = std::array<double, 2>{op(f[0]), op(f[1])};
}

static auto make_value(std::optional<std::array<double, 3>>& res, double f, auto op)
{
  f = op(f);
  res = std::array<double, 3>{f, f, f};
}

static auto
make_value(std::optional<std::array<double, 3>>& res, std::array<double, 3> f, auto op)
{
  res = std::array<double, 3>{op(f[0]), op(f[1]), op(f[2])};
}

static auto make_value(std::optional<std::array<double, 4>>& res, double f, auto op)
{
  f = op(f);
  res = std::array<double, 4>{f, f, f, f};
}

static auto
make_value(std::optional<std::array<double, 4>>& res, std::array<double, 4> f, auto op)
{
  res = std::array<double, 4>{op(f[0]), op(f[1]), op(f[2]), op(f[3])};
}

template <typename T>
static auto make_value(std::optional<T>& res, std::optional<T> f, auto op)
{
  assert(f);
  make_value(res, *f, op);
  assert(res);
}

static auto check_value_greater(double& min, double& max)
{
  if(min > max)
    std::swap(min, max);
}

template <std::size_t N>
static auto check_value_greater(std::array<double, N>& min, std::array<double, N>& max)
{
  for(int i = 0; i < N; i++)
    if(min[i] > max[i])
      std::swap(min[i], max[i]);
}
template <typename T>
static auto check_value_greater(std::optional<T>& min, std::optional<T>& max)
{
  assert(min);
  assert(max);
  check_value_greater(*min, *max);
}

static void clamp_default(double& def, double min, double max)
{
  if(def < min)
    def = min;
  if(def > max)
    def = max;
}

template <std::size_t N>
static void clamp_default(
    std::array<double, N>& def, const std::array<double, N>& min,
    const std::array<double, N>& max)
{
  for(std::size_t i = 0; i < N; i++)
    clamp_default(def[i], min[i], max[i]);
}

template <typename T>
static void clamp_default(
    std::optional<T>& def, const std::optional<T>& min, const std::optional<T>& max)
{
  if(!def)
    def = min;
  else
    clamp_default(*def, *min, *max);
}

template <typename Input_T>
  requires Input_T::has_minmax::value
static void parse_input(Input_T& inp, const sajson::value& v)
{
  using value_type = typename Input_T::value_type;
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "MIN")
    {
      auto val = v.get_object_value(i);
      inp.min = parse_input_impl(val, value_type{});
    }
    else if(k == "MAX")
    {
      auto val = v.get_object_value(i);
      inp.max = parse_input_impl(val, value_type{});
    }
    else if(k == "DEFAULT")
    {
      auto val = v.get_object_value(i);
      inp.def = parse_input_impl(val, value_type{});
    }
    else if(k == "AS_COLOR")
    {
      if constexpr(requires { inp.as_color; })
      {
        inp.as_color = v.get_object_value(i).get_type() == sajson::TYPE_TRUE;
      }
    }
  }

  // Handle shaders without min / max

  if(!inp.min && !inp.max)
  {
    if(!inp.def)
    {
      make_value(inp.min, 0., std::identity{});
      make_value(inp.max, 1., std::identity{});
    }
    else
    {
      make_value(inp.min, inp.def, [](double v) { return v != 0 ? -std::abs(v) : -1.; });
      make_value(
          inp.max, inp.def, [](double v) { return v != 0 ? 2. * std::abs(v) : 1.; });
    }
  }
  else if(!inp.min)
  {
    if(!inp.def)
    {
      make_value(inp.min, inp.max, [](double v) {
        if(v == 0.)
          return -1.;
        return v - std::abs(v);
      });
    }
    else
    {
      make_value(inp.min, inp.def, [](double v) {
        if(v == 0.)
          return -1.;
        return v - std::abs(v);
      });
    }
  }
  else if(!inp.max)
  {
    make_value(inp.max, inp.min, [](double v) {
      if(v < 0)
        return -v;
      else
        return v + std::abs(v);
    });
  }

  if constexpr(requires { inp.min.reset(); })
  {
    assert(inp.min);
    assert(inp.max);
  }

  // Some ISF shaders have e.g. "MIN": 0, "MAX": -5 to show them reversed in the ISF editor gui...
  check_value_greater(inp.min, inp.max);

  if(inp.min == inp.max)
  {
    if((inp.def == inp.min && inp.def == inp.max) || !inp.def)
    {
      make_value(inp.max, inp.min, [](double v) {
        if(v < 0.)
          return 0.;
        else if(v == 0.)
          return 1.;
        else
          return 2. * v;
      });
    }
    else
    {
      make_value(inp.max, inp.def, [](double v) { return 2. * std::abs(v); });
    }
  }

  clamp_default(inp.def, inp.min, inp.max);
}

template <typename Input_T>
  requires Input_T::has_default::value
static void parse_input(Input_T& inp, const sajson::value& v)
{
  std::size_t N = v.get_length();

  for(std::size_t i = 0; i < N; i++)
  {
    auto k = header_key(v.get_object_key(i));
    if(k == "DEFAULT")
    {
      auto val = v.get_object_value(i);
      inp.def = parse_input_impl(val, typename Input_T::value_type{});
    }
  }
}

template <typename T>
input parse(const sajson::value& v)
{
  input i;
  parse_input_base(i, v);
  T inp;
  parse_input(inp, v);
  i.data = inp;
  return i;
}

// TYPE "texture", a sampled texture: the one spelling of one in a compute
// shader's RESOURCES, where "image" is a storage image (shader board C07).
static input parse_texture(const sajson::value& v)
{
  return parse<texture_input>(v);
}

// --- PIPELINE_STATE / MULTIVIEW parsing helpers ---------------------------

static bool get_bool(const sajson::value& v, bool& out)
{
  if(v.get_type() == sajson::TYPE_TRUE) { out = true;  return true; }
  if(v.get_type() == sajson::TYPE_FALSE){ out = false; return true; }
  return false;
}
static bool get_float(const sajson::value& v, float& out)
{
  if(v.get_type() == sajson::TYPE_DOUBLE)  { out = (float)v.get_double_value();  return true; }
  if(v.get_type() == sajson::TYPE_INTEGER) { out = (float)v.get_integer_value(); return true; }
  return false;
}
static bool get_int(const sajson::value& v, int& out)
{
  if(v.get_type() == sajson::TYPE_INTEGER) { out = v.get_integer_value(); return true; }
  if(v.get_type() == sajson::TYPE_DOUBLE)  { out = (int)v.get_double_value(); return true; }
  return false;
}
// A PIPELINE_STATE count or mask: a non-negative integer. A negative or
// fractional number is an error rather than wrapped or truncated (shader
// board R12); a string is left to the caller (count expressions).
static bool get_uint(const sajson::value& v, uint32_t& out, std::string_view key)
{
  double x{};
  if(v.get_type() == sajson::TYPE_INTEGER)
    x = v.get_integer_value();
  else if(v.get_type() == sajson::TYPE_DOUBLE)
    x = v.get_double_value();
  else
    return false;
  if(!(x >= 0.) || x != std::floor(x) || x > (double)std::numeric_limits<uint32_t>::max())
    throw invalid_file{
        "PIPELINE_STATE " + std::string{key} + " must be a non-negative integer, got "
        + fmt::format("{}", x) + "."};
  out = (uint32_t)x;
  return true;
}
static bool get_str(const sajson::value& v, std::string& out)
{
  if(v.get_type() == sajson::TYPE_STRING) { out = v.as_string(); return true; }
  return false;
}

// A pass WIDTH / HEIGHT: an expression string, or a number kept as its literal.
static void get_size_expression(const sajson::value& v, std::string& out)
{
  switch(v.get_type())
  {
    case sajson::TYPE_STRING:
      out = v.as_string();
      break;
    case sajson::TYPE_DOUBLE:
      out = std::to_string(v.get_double_value());
      break;
    case sajson::TYPE_INTEGER:
      out = std::to_string(v.get_integer_value());
      break;
    default:
      break;
  }
}

static void parse_blend_attachment(
    const sajson::value& v, blend_attachment& out, const std::string& where)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    return;
  std::size_t n = v.get_length();
  for(std::size_t i = 0; i < n; i++)
  {
    auto k = header_key(v.get_object_key(i));
    auto val = v.get_object_value(i);
    bool b{};
    if     (k == "ENABLE"     ) { get_bool(val, b); out.enable = b; }
    else if(k == "SRC_COLOR"  ) get_str(val, out.src_color);
    else if(k == "DST_COLOR"  ) get_str(val, out.dst_color);
    else if(k == "OP_COLOR"   ) get_str(val, out.op_color);
    else if(k == "SRC_ALPHA"  ) get_str(val, out.src_alpha);
    else if(k == "DST_ALPHA"  ) get_str(val, out.dst_alpha);
    else if(k == "OP_ALPHA"   ) get_str(val, out.op_alpha);
    else if(k == "COLOR_WRITE") get_str(val, out.color_write);
    // One spelling per field: the SRC / DST / OP shorthand for both colour and
    // alpha is removed (shader board R14), and an unknown key is refused
    // rather than ignored.
    else if(k == "SRC" || k == "DST" || k == "OP")
      throw invalid_file{
          where + ": " + k + " is not a blend key; set " + k + "_COLOR and " + k
          + "_ALPHA."};
    else
      throw invalid_file{
          where + ": unknown key " + k
          + " (ENABLE, SRC_COLOR, DST_COLOR, OP_COLOR, SRC_ALPHA, DST_ALPHA, OP_ALPHA, "
            "COLOR_WRITE)"};
  }
}

static void parse_stencil_op_state(const sajson::value& v, stencil_op_state& out)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    return;
  std::size_t n = v.get_length();
  for(std::size_t i = 0; i < n; i++)
  {
    auto k = header_key(v.get_object_key(i));
    auto val = v.get_object_value(i);
    if     (k == "FAIL_OP"      ) get_str(val, out.fail_op);
    else if(k == "DEPTH_FAIL_OP") get_str(val, out.depth_fail_op);
    else if(k == "PASS_OP"      ) get_str(val, out.pass_op);
    else if(k == "COMPARE_OP"   ) get_str(val, out.compare_op);
    else if(k == "COMPARE"      ) get_str(val, out.compare_op);
  }
}

static void parse_pipeline_state(const sajson::value& v, pipeline_state& out)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    return;
  std::size_t n = v.get_length();
  for(std::size_t i = 0; i < n; i++)
  {
    auto k = header_key(v.get_object_key(i));
    auto val = v.get_object_value(i);
    bool b{};
    float f{};
    uint32_t u{};
    std::string s;

    if     (k == "DEPTH_TEST" )             { if(get_bool(val, b)) out.depth_test  = b; }
    else if(k == "DEPTH_WRITE")             { if(get_bool(val, b)) out.depth_write = b; }
    else if(k == "DEPTH_COMPARE")           { if(get_str(val, s))  out.depth_compare = s; }
    else if(k == "DEPTH_BIAS")
    {
      // QRhiGraphicsPipeline::setDepthBias takes an int: a fractional
      // constant bias cannot be honoured (SLOPE_SCALED_DEPTH_BIAS is a float).
      if(get_float(val, f))
      {
        if(f != std::floor(f))
          throw invalid_file{
              "PIPELINE_STATE DEPTH_BIAS is a whole number of depth units, got "
              + std::to_string(f) + ". Use SLOPE_SCALED_DEPTH_BIAS for a fractional bias."};
        out.depth_bias = f;
      }
    }
    else if(k == "SLOPE_SCALED_DEPTH_BIAS") { if(get_float(val, f)) out.slope_scaled_depth_bias = f; }
    else if(k == "CULL_MODE")               { if(get_str(val, s))  out.cull_mode = s; }
    else if(k == "FRONT_FACE")              { if(get_str(val, s))  out.front_face = s; }
    else if(k == "POLYGON_MODE")            { if(get_str(val, s))  out.polygon_mode = s; }
    else if(k == "LINE_WIDTH")              { if(get_float(val, f)) out.line_width = f; }
    else if(k == "VERTEX_COUNT")
    {
      if(get_uint(val, u, "VERTEX_COUNT")) out.vertex_count = u;
      else if(get_str(val, s)) out.vertex_count_expression = s;
    }
    else if(k == "INSTANCE_COUNT")
    {
      if(get_uint(val, u, "INSTANCE_COUNT")) out.instance_count = u;
      else if(get_str(val, s)) out.instance_count_expression = s;
    }
    else if(k == "TOPOLOGY")                { if(get_str(val, s))  out.topology = s; }
    else if(k == "COLOR_WRITE")             { if(get_str(val, s))  out.color_write = s; }
    else if(k == "BLEND")
    {
      // Shortcut: "BLEND": true/false turns on the default alpha-blend.
      if(val.get_type() == sajson::TYPE_TRUE || val.get_type() == sajson::TYPE_FALSE)
      {
        blend_attachment a{};
        a.enable = val.get_type() == sajson::TYPE_TRUE;
        out.blend_all = a;
      }
      else if(val.get_type() == sajson::TYPE_OBJECT)
      {
        blend_attachment a{};
        a.enable = true;
        parse_blend_attachment(val, a, "BLEND");
        out.blend_all = a;
      }
    }
    else if(k == "BLEND_PER_ATTACHMENT")
    {
      if(val.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t m = val.get_length();
        out.blend_per_attachment.clear();
        out.blend_per_attachment.reserve(m);
        for(std::size_t j = 0; j < m; j++)
        {
          blend_attachment a{};
          a.enable = true;
          parse_blend_attachment(
              val.get_array_element(j), a, "BLEND_PER_ATTACHMENT[" + std::to_string(j) + "]");
          out.blend_per_attachment.push_back(a);
        }
      }
    }
    else if(k == "STENCIL_TEST")       { if(get_bool(val, b)) out.stencil_test = b; }
    else if(k == "STENCIL_READ_MASK")  { if(get_uint(val, u, "STENCIL_READ_MASK")) out.stencil_read_mask = u; }
    else if(k == "STENCIL_WRITE_MASK") { if(get_uint(val, u, "STENCIL_WRITE_MASK")) out.stencil_write_mask = u; }
    else if(k == "STENCIL_FRONT")
    {
      stencil_op_state st{};
      parse_stencil_op_state(val, st);
      out.stencil_front = st;
    }
    else if(k == "STENCIL_BACK")
    {
      stencil_op_state st{};
      parse_stencil_op_state(val, st);
      out.stencil_back = st;
    }
    else if(k == "SHADING_RATE")
    {
      if(val.get_type() == sajson::TYPE_ARRAY && val.get_length() >= 2)
      {
        int w{}, h{};
        if(get_int(val.get_array_element(0), w)
           && get_int(val.get_array_element(1), h)
           && w >= 1 && h >= 1)
        {
          out.shading_rate = std::array<int, 2>{w, h};
        }
      }
    }
  }
}

static std::string layer_key(const sajson::value& obj, std::size_t i)
{
  std::string key = obj.get_object_key(i).as_string();
  for(char& c : key)
    c = (char)toupper((unsigned char)c);
  return key;
}

static bool is_glsl_identifier(std::string_view s)
{
  if(s.empty() || std::isdigit((unsigned char)s[0]))
    return false;
  return std::all_of(s.begin(), s.end(), [](char c) {
    return std::isalnum((unsigned char)c) || c == '_';
  });
}

static bool is_layer_format(const std::string& f)
{
  static constexpr std::string_view formats[]{
      "rgba8", "rgba16f", "rgba32f", "r8", "rg8", "r16", "rg16", "r16f", "r32f"};
  return std::find(std::begin(formats), std::end(formats), f) != std::end(formats);
}

static std::optional<blend_attachment> parse_layer_blend(const sajson::value& v, const std::string& what)
{
  blend_attachment b{};
  if(v.get_type() == sajson::TYPE_TRUE || v.get_type() == sajson::TYPE_FALSE)
  {
    b.enable = v.get_type() == sajson::TYPE_TRUE;
    return b;
  }
  if(v.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{what + ".BLEND must be a boolean or an object"};
  b.enable = true;
  parse_blend_attachment(v, b, what + ".BLEND");
  return b;
}

static void parse_layer_target(const sajson::value& v, layer_target& t)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{"LAYER.TARGETS entries must be objects"};
  for(std::size_t i = 0, n = v.get_length(); i < n; i++)
  {
    const std::string key = layer_key(v, i);
    const auto val = v.get_object_value(i);
    if(key == "NAME")
    {
      if(!get_str(val, t.name) || !is_glsl_identifier(t.name))
        throw invalid_file{"LAYER.TARGETS.NAME must be a GLSL identifier"};
    }
    else if(key == "FORMAT")
    {
      if(!get_str(val, t.format))
        throw invalid_file{"LAYER.TARGETS.FORMAT must be a string"};
      for(char& c : t.format)
        c = (char)tolower((unsigned char)c);
      if(!is_layer_format(t.format))
        throw invalid_file{
            "LAYER.TARGETS.FORMAT must be rgba8, rgba16f, rgba32f, r8, rg8, r16, rg16, "
            "r16f or r32f"};
    }
    else if(key == "CLEAR")
    {
      if(val.get_type() != sajson::TYPE_ARRAY || val.get_length() < 1
         || val.get_length() > 4)
        throw invalid_file{"LAYER.TARGETS.CLEAR must be an array of 1 to 4 numbers"};
      t.clear = {0.f, 0.f, 0.f, 0.f};
      for(std::size_t j = 0; j < val.get_length(); j++)
        if(!get_float(val.get_array_element(j), t.clear[j]))
          throw invalid_file{"LAYER.TARGETS.CLEAR must be an array of 1 to 4 numbers"};
    }
    else if(key == "BLEND")
    {
      t.blend = parse_layer_blend(val, "LAYER.TARGETS");
    }
    else if(key == "COMPOSITE")
    {
      t.composite = parse_composite_mode(val);
    }
    else
    {
      throw invalid_file{"LAYER.TARGETS: unknown key " + key};
    }
  }
  if(t.name.empty())
    throw invalid_file{"LAYER.TARGETS entries need a NAME"};
  if(t.blend && t.composite != composite_mode::unspecified)
    throw invalid_file{"LAYER.TARGETS: BLEND and COMPOSITE are exclusive"};
}

static void parse_layer_resolve(const sajson::value& v, layer_resolve& r)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{"LAYER.RESOLVE must be an object"};
  r = layer_resolve{};
  r.declared = true;
  for(std::size_t i = 0, n = v.get_length(); i < n; i++)
  {
    const std::string key = layer_key(v, i);
    const auto val = v.get_object_value(i);
    if(key == "OUTPUT")
    {
      if(!get_str(val, r.output) || !is_glsl_identifier(r.output))
        throw invalid_file{"LAYER.RESOLVE.OUTPUT must be a GLSL identifier"};
    }
    else if(key == "BLEND")
    {
      r.blend = parse_layer_blend(val, "LAYER.RESOLVE");
    }
    else if(key == "COMPOSITE")
    {
      r.composite = parse_composite_mode(val);
    }
    else if(key == "DEPTH_WRITE")
    {
      if(!get_bool(val, r.depth_write))
        throw invalid_file{"LAYER.RESOLVE.DEPTH_WRITE must be a boolean"};
    }
    else if(key == "DEPTH_INPUT")
    {
      if(!get_str(val, r.depth_input) || !is_glsl_identifier(r.depth_input))
        throw invalid_file{"LAYER.RESOLVE.DEPTH_INPUT must be a GLSL identifier"};
    }
    else
    {
      throw invalid_file{"LAYER.RESOLVE: unknown key " + key};
    }
  }
  if(r.blend && r.composite != composite_mode::unspecified)
    throw invalid_file{"LAYER.RESOLVE: BLEND and COMPOSITE are exclusive"};
  if(r.depth_write && !r.depth_input.empty())
    throw invalid_file{"LAYER.RESOLVE: DEPTH_WRITE and DEPTH_INPUT are exclusive"};
}

static void parse_layer(const sajson::value& v, layer_state& l)
{
  if(v.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{"LAYER must be an object"};

  l = layer_state{};
  l.declared = true;
  for(std::size_t i = 0, n = v.get_length(); i < n; i++)
  {
    const std::string key = layer_key(v, i);
    const auto val = v.get_object_value(i);
    if(key == "TARGETS")
    {
      if(val.get_type() != sajson::TYPE_ARRAY || val.get_length() == 0)
        throw invalid_file{"LAYER.TARGETS must be a non-empty array"};
      for(std::size_t j = 0; j < val.get_length(); j++)
        parse_layer_target(val.get_array_element(j), l.targets.emplace_back());
    }
    else if(key == "DEPTH_TEST")
    {
      if(!get_bool(val, l.depth_test))
        throw invalid_file{"LAYER.DEPTH_TEST must be a boolean"};
    }
    else if(key == "RESOLVE")
    {
      parse_layer_resolve(val, l.resolve);
    }
    else
    {
      throw invalid_file{"LAYER: unknown key " + key};
    }
  }
}

static render_queue parse_render_queue(const sajson::value& v)
{
  std::string s;
  if(get_str(v, s))
  {
    for(char& c : s)
      c = (char)tolower((unsigned char)c);
    if(s == "opaque")
      return render_queue::opaque;
    if(s == "transparent")
      return render_queue::transparent;
  }
  throw invalid_file{"QUEUE must be \"opaque\" or \"transparent\""};
}

static void validate_layer(descriptor& d, std::string_view fragment_source)
{
  auto& l = d.layer;
  if(!l.enabled())
    return;
  if(d.mode != descriptor::RawRaster)
    throw invalid_file{"LAYER is only supported by RAW_RASTER_PIPELINE shaders"};
  if(!d.outputs.empty())
    throw invalid_file{"LAYER does not support OUTPUTS"};
  if(d.multiview_count >= 2)
    throw invalid_file{"LAYER does not support MULTIVIEW"};
  std::string em = d.execution_model.type;
  for(char& c : em)
    c = (char)toupper((unsigned char)c);
  if(!em.empty() && em != "SINGLE")
    throw invalid_file{"LAYER needs EXECUTION_MODEL SINGLE"};

  if(l.targets.empty())
  {
    if(d.fragment_outputs.empty())
      throw invalid_file{"LAYER needs TARGETS or FRAGMENT_OUTPUTS"};
    for(const auto& fo : d.fragment_outputs)
      l.targets.push_back(layer_target{.name = fo.name});
  }
  if(l.targets.size() > 8)
    throw invalid_file{"LAYER supports at most 8 TARGETS"};
  for(std::size_t i = 0; i < l.targets.size(); i++)
    for(std::size_t j = i + 1; j < l.targets.size(); j++)
      if(l.targets[i].name == l.targets[j].name)
        throw invalid_file{"LAYER.TARGETS: duplicate NAME " + l.targets[i].name};

  if(d.fragment_outputs.empty())
  {
    for(std::size_t i = 0; i < l.targets.size(); i++)
    {
      fragment_output fo{};
      fo.location = (int)i;
      fo.type = attribute_type::Vec4;
      fo.name = l.targets[i].name;
      d.fragment_outputs.push_back(std::move(fo));
    }
  }
  if(d.fragment_outputs.size() != l.targets.size())
    throw invalid_file{"LAYER.TARGETS and FRAGMENT_OUTPUTS must match one to one"};
  for(std::size_t i = 0; i < l.targets.size(); i++)
    if(d.fragment_outputs[i].name != l.targets[i].name
       || d.fragment_outputs[i].location != (int)i)
      throw invalid_file{
          "LAYER.TARGETS[" + std::to_string(i) + "] must be FRAGMENT_OUTPUTS["
          + std::to_string(i) + "] at location " + std::to_string(i)};

  const auto& r = l.resolve;
  if(r.declared)
  {
    auto collides = [&](const std::string& name) {
      return std::any_of(l.targets.begin(), l.targets.end(), [&](const layer_target& t) {
        return t.name == name;
      });
    };
    if(collides(r.output))
      throw invalid_file{"LAYER.RESOLVE.OUTPUT names a target"};
    if(!r.depth_input.empty() && (collides(r.depth_input) || r.depth_input == r.output))
      throw invalid_file{"LAYER.RESOLVE.DEPTH_INPUT names a target or the OUTPUT"};
    if(fragment_source.find("ISF_RESOLVE_PASS") == std::string_view::npos)
      throw invalid_file{
          "LAYER.RESOLVE needs an `#if defined(ISF_RESOLVE_PASS)` section in the "
          "fragment shader"};
  }
}

bool depth_nearer_is_greater(const descriptor& d) noexcept
{
  const auto& cmp = d.default_state.depth_compare;
  if(!cmp)
    return true;
  char s[16]{};
  std::size_t n = 0;
  for(char c : *cmp)
  {
    if(c == '_' || c == '-' || c == ' ')
      continue;
    if(n == sizeof(s))
      return false;
    s[n++] = (char)tolower((unsigned char)c);
  }
  const std::string_view v{s, n};
  return v == "greater" || v == "g" || v == "gt" || v == "greaterorequal"
         || v == "greaterequal" || v == "gequal";
}

bool draws_transparent(const descriptor& d) noexcept
{
  if(d.queue != render_queue::unspecified)
    return d.queue == render_queue::transparent;
  return d.layer.enabled();
}

bool renders_cube_faces(const descriptor& d) noexcept
{
  return std::any_of(d.outputs.begin(), d.outputs.end(), [](const output_declaration& o) {
    return o.is_cubemap;
  });
}

bool raw_raster_point_quads(const descriptor& d) noexcept
{
  if(d.mode != isf::descriptor::RawRaster || d.multiview_count >= 2)
    return false;
  if(!d.default_state.topology)
    return false;
  std::string t = *d.default_state.topology;
  for(auto& c : t)
    c = (char)std::tolower((unsigned char)c);
  return t == "points";
}

static std::string isf_depth_convention(const descriptor& d)
{
  const bool greater = depth_nearer_is_greater(d);
  return fmt::format(
      "#define ISF_DEPTH_NEARER_IS_GREATER {0}\n"
      "#define ISF_DEPTH_FAR {1}\n"
      "#define ISF_DEPTH_NEAR {2}\n"
      "bool isf_depth_nearer(float a, float b) {{ return a {3} b; }}\n"
      "float isf_depth_nearness(float z) {{ return {4}; }}\n",
      greater ? 1 : 0, greater ? "0.0" : "1.0", greater ? "1.0" : "0.0",
      greater ? ">" : "<", greater ? "z" : "1.0 - z");
}

// --- RAW_RAYTRACE_PIPELINE header keys --------------------------------------

// A value of the wrong JSON type is an error, not a key that was not given:
// "CLOSEST_HIT": 3 would otherwise be a hit group without closest-hit stage.
static const char* raytrace_json_type(const sajson::value& v)
{
  switch(v.get_type())
  {
    case sajson::TYPE_INTEGER:
    case sajson::TYPE_DOUBLE:
      return "a number";
    case sajson::TYPE_NULL:
      return "null";
    case sajson::TYPE_FALSE:
    case sajson::TYPE_TRUE:
      return "a boolean";
    case sajson::TYPE_STRING:
      return "a string";
    case sajson::TYPE_ARRAY:
      return "an array";
    case sajson::TYPE_OBJECT:
      return "an object";
  }
  return "something else";
}

static void raytrace_get_string(
    const sajson::value& v, std::string& out, const std::string& where,
    std::string_view key)
{
  if(v.get_type() != sajson::TYPE_STRING)
    throw invalid_file{
        where + ": " + std::string{key} + " must be a string, not "
        + raytrace_json_type(v) + "."};
  out = v.as_string();
}

// A whole number in [min, INT_MAX]: 1.7 is not truncated to 1.
static void raytrace_get_int(
    const sajson::value& v, int& out, int min, const std::string& what)
{
  double x{};
  if(v.get_type() == sajson::TYPE_INTEGER)
    x = v.get_integer_value();
  else if(v.get_type() == sajson::TYPE_DOUBLE)
    x = v.get_double_value();
  else
    throw invalid_file{
        what + " must be an integer >= " + std::to_string(min) + ", not "
        + raytrace_json_type(v) + "."};
  if(!(x >= min) || x != std::floor(x) || x > (double)std::numeric_limits<int>::max())
    throw invalid_file{
        what + " must be an integer >= " + std::to_string(min) + ", got "
        + fmt::format("{}", x) + "."};
  out = (int)x;
}

// A list every generated stage repeats, entry by entry (see raytrace_limits),
// is refused by its length, before it is read.
static void raytrace_check_count(
    const sajson::value& list, std::size_t max, const std::string& section,
    std::string_view what, std::string_view repeated)
{
  if(list.get_type() == sajson::TYPE_ARRAY && list.get_length() > max)
    throw invalid_file{fmt::format(
        "{} declares {} {}; a pipeline can have at most {}: every stage of the "
        "generated code {} per entry.",
        section, list.get_length(), what, max, repeated)};
}

// EXECUTION_MODEL is read leniently for the modes that had it first, where a
// value of the wrong type is a key that was not given. Here it is an error:
// "COUNT": true would otherwise be reported as a MANUAL model without COUNT.
static void raytrace_check_execution_model(const sajson::value& v)
{
  const std::string where = "EXECUTION_MODEL";
  if(v.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{
        where + " must be an object, { \"TYPE\": \"MANUAL\", \"COUNT\": ... }, not "
        + raytrace_json_type(v) + "."};
  std::string ignored;
  if(auto k = v.find_object_key_insensitive(sajson::literal("TYPE")); k != v.get_length())
    raytrace_get_string(v.get_object_value(k), ignored, where, "TYPE");
  if(auto k = v.find_object_key_insensitive(sajson::literal("TARGET")); k != v.get_length())
    raytrace_get_string(v.get_object_value(k), ignored, where, "TARGET");
  if(auto k = v.find_object_key_insensitive(sajson::literal("COUNT")); k != v.get_length())
  {
    const auto cv = v.get_object_value(k);
    const std::string what = where + ": COUNT must be an integer or an expression (a string)";
    if(cv.get_type() == sajson::TYPE_DOUBLE)
    {
      const double number = cv.get_double_value();
      if(number != std::floor(number)
         || !(std::abs(number) <= (double)std::numeric_limits<int>::max()))
        throw invalid_file{what + ", got " + fmt::format("{}", number) + "."};
    }
    else if(cv.get_type() != sajson::TYPE_STRING && cv.get_type() != sajson::TYPE_INTEGER)
      throw invalid_file{what + ", not " + raytrace_json_type(cv) + "."};
  }
}

// PAYLOADS, HIT_ATTRIBUTES, CALLABLE_DATA: [ { "NAME", "TYPE"[, "SIZE"] } ],
// of at most `max` entries.
static void parse_raytrace_variables(
    const sajson::value& v, std::vector<raytrace_variable>& out, const std::string& section,
    std::size_t max)
{
  if(v.get_type() != sajson::TYPE_ARRAY)
    throw invalid_file{
        section + " must be an array of { \"NAME\": ..., \"TYPE\": ... } objects."};
  raytrace_check_count(v, max, section, "entries", "can declare one variable");
  // The names seen so far: a list of any length is read in linear time.
  ossia::hash_set<std::string> seen;
  for(std::size_t i = 0; i < v.get_length(); i++)
  {
    const std::string where = section + "[" + std::to_string(i) + "]";
    auto obj = v.get_array_element(i);
    if(obj.get_type() != sajson::TYPE_OBJECT)
      throw invalid_file{where + " must be an object with a NAME and a TYPE."};

    raytrace_variable var;
    for(std::size_t k = 0; k < obj.get_length(); k++)
    {
      const auto key = header_key(obj.get_object_key(k));
      const auto val = obj.get_object_value(k);
      if(key == "NAME")
        raytrace_get_string(val, var.name, where, "NAME");
      else if(key == "TYPE")
        raytrace_get_string(val, var.type, where, "TYPE");
      else if(key == "SIZE")
        raytrace_get_int(val, var.size, 1, where + ": SIZE (in bytes)");
      else
        throw invalid_file{
            where + ": unknown key \"" + obj.get_object_key(k).as_string()
            + "\" (NAME, TYPE, SIZE)."};
    }
    if(!is_glsl_identifier(var.name))
      throw invalid_file{where + ": NAME must be a GLSL identifier."};
    if(var.type.empty())
      throw invalid_file{
          where + " \"" + var.name
          + "\": TYPE is missing (a GLSL type, or the NAME of a TYPES struct)."};
    if(!seen.insert(var.name).second)
      throw invalid_file{where + " \"" + var.name + "\" is declared twice."};
    out.push_back(std::move(var));
  }
}

// MISS, CALLABLES: [ "name" | { "NAME", <variable_key> } ].
static void parse_raytrace_named_stages(
    const sajson::value& v, std::vector<raytrace_named_stage>& out,
    const std::string& section, const char* variable_key)
{
  if(v.get_type() != sajson::TYPE_ARRAY)
    throw invalid_file{
        section + " must be an array of stage names, or of { \"NAME\": ..., \""
        + variable_key + "\": ... } objects."};
  // The names seen so far, in lower case: two names that differ by case
  // only define the same index macro.
  ossia::hash_set<std::string> seen;
  for(std::size_t i = 0; i < v.get_length(); i++)
  {
    const std::string where = section + "[" + std::to_string(i) + "]";
    auto e = v.get_array_element(i);
    raytrace_named_stage st;
    if(e.get_type() == sajson::TYPE_STRING)
      st.name = e.as_string();
    else if(e.get_type() == sajson::TYPE_OBJECT)
    {
      for(std::size_t k = 0; k < e.get_length(); k++)
      {
        const auto key = header_key(e.get_object_key(k));
        const auto val = e.get_object_value(k);
        if(key == "NAME")
          raytrace_get_string(val, st.name, where, "NAME");
        else if(key == variable_key)
          raytrace_get_string(val, st.variable, where, variable_key);
        else
          throw invalid_file{
              where + ": unknown key \"" + e.get_object_key(k).as_string()
              + "\" (NAME, " + variable_key + ")."};
      }
    }
    else
      throw invalid_file{where + " must be a stage name or an object with a NAME."};
    if(!is_glsl_identifier(st.name))
      throw invalid_file{where + ": NAME must be a GLSL identifier."};
    if(!seen.insert(boost::algorithm::to_lower_copy(st.name)).second)
      throw invalid_file{where + " \"" + st.name + "\" is declared twice."};
    out.push_back(std::move(st));
  }
}

// RAY_TYPES: [ "name" | { "NAME", "PAYLOAD" } ].
static void parse_raytrace_ray_types(const sajson::value& v, raytrace_pipeline& rt)
{
  // The count first: a list that is too long is refused before it is read.
  if(v.get_type() == sajson::TYPE_ARRAY)
    if(auto err = raytrace_count_error(v.get_length(), 0, 0); !err.empty())
      throw invalid_file{err};
  std::vector<raytrace_named_stage> entries;
  parse_raytrace_named_stages(v, entries, "RAY_TYPES", "PAYLOAD");
  if(entries.empty())
    throw invalid_file{
        "RAY_TYPES is empty: name at least one ray type, or leave the key out for "
        "the single ray type \"primary\"."};
  rt.ray_types.clear();
  for(auto& e : entries)
    rt.ray_types.push_back(
        raytrace_ray_type{.name = std::move(e.name), .payload_name = std::move(e.variable)});
}

// HIT_GROUPS: [ { "NAME", "CLOSEST_HIT", "ANY_HIT", "INTERSECTION",
//                 "HIT_ATTRIBUTE", "RAYS": { "<ray type>": { "CLOSEST_HIT", "ANY_HIT" } },
//                 "MATERIAL": { "WITH": [ "<feature>" ], "WITHOUT": [ "<feature>" ] } } ].
static void parse_raytrace_material_features(
    const sajson::value& v, std::vector<std::string>& out, const std::string& where,
    const char* key)
{
  if(v.get_type() != sajson::TYPE_ARRAY)
    throw invalid_file{
        where + ": MATERIAL \"" + key + "\" must be an array of feature names."};
  for(std::size_t i = 0; i < v.get_length(); i++)
  {
    const auto e = v.get_array_element(i);
    if(e.get_type() != sajson::TYPE_STRING || !is_glsl_identifier(e.as_string()))
      throw invalid_file{
          where + ": MATERIAL \"" + key + "\" must hold feature names (identifiers)."};
    out.push_back(e.as_string());
  }
}

static void parse_raytrace_hit_groups(const sajson::value& v, raytrace_pipeline& rt)
{
  if(v.get_type() != sajson::TYPE_ARRAY)
    throw invalid_file{
        "HIT_GROUPS must be an array of { \"NAME\": ..., \"CLOSEST_HIT\": ... } objects."};
  // The count first: a list that is too long is refused before it is read.
  if(auto err = raytrace_count_error(1, 0, v.get_length()); !err.empty())
    throw invalid_file{err};
  // The names seen so far, in lower case (they define index macros), and
  // the group of each BOXES buffer.
  ossia::hash_set<std::string> seen;
  ossia::string_map<std::string> boxes_of;
  rt.hit_groups.clear();
  for(std::size_t i = 0; i < v.get_length(); i++)
  {
    const std::string where = "HIT_GROUPS[" + std::to_string(i) + "]";
    auto obj = v.get_array_element(i);
    if(obj.get_type() != sajson::TYPE_OBJECT)
      throw invalid_file{where + " must be an object with a NAME."};

    raytrace_hit_group g;
    for(std::size_t k = 0; k < obj.get_length(); k++)
    {
      const auto key = header_key(obj.get_object_key(k));
      const auto val = obj.get_object_value(k);
      if(key == "NAME")
        raytrace_get_string(val, g.name, where, "NAME");
      else if(key == "CLOSEST_HIT")
        raytrace_get_string(val, g.closest_hit, where, "CLOSEST_HIT");
      else if(key == "ANY_HIT")
        raytrace_get_string(val, g.any_hit, where, "ANY_HIT");
      else if(key == "INTERSECTION")
        raytrace_get_string(val, g.intersection, where, "INTERSECTION");
      else if(key == "HIT_ATTRIBUTE")
        raytrace_get_string(val, g.hit_attribute, where, "HIT_ATTRIBUTE");
      else if(key == "BOXES")
        raytrace_get_string(val, g.boxes, where, "BOXES");
      else if(key == "RAYS")
      {
        if(val.get_type() != sajson::TYPE_OBJECT)
          throw invalid_file{
              where + ": RAYS must be an object, one key per ray type: "
                      "{ \"shadow\": { \"ANY_HIT\": ... } }."};
        // One key per ray type: an object with more of them is refused
        // before its keys are compared with each other.
        if(val.get_length() > raytrace_limits::max_ray_types)
          throw invalid_file{
              where + ": RAYS has " + std::to_string(val.get_length())
              + " keys; there is one per ray type, at most "
              + std::to_string(raytrace_limits::max_ray_types) + "."};
        for(std::size_t r = 0; r < val.get_length(); r++)
        {
          raytrace_hit_group::ray_override ov;
          ov.ray_type = val.get_object_key(r).as_string();
          // JSON lets a key come twice; which of the two would win is not
          // something to leave to the reader.
          for(const auto& other : g.rays)
            if(other.ray_type == ov.ray_type)
              throw invalid_file{
                  where + ": RAYS \"" + ov.ray_type + "\" is given twice."};
          const auto rv = val.get_object_value(r);
          if(rv.get_type() != sajson::TYPE_OBJECT)
            throw invalid_file{
                where + ": RAYS \"" + ov.ray_type
                + "\" must be an object with CLOSEST_HIT and / or ANY_HIT (or {} for "
                  "no hit stage)."};
          for(std::size_t rk = 0; rk < rv.get_length(); rk++)
          {
            const auto rkey = header_key(rv.get_object_key(rk));
            const std::string rwhere = where + ": RAYS \"" + ov.ray_type + "\"";
            if(rkey == "CLOSEST_HIT")
              raytrace_get_string(
                  rv.get_object_value(rk), ov.closest_hit, rwhere, "CLOSEST_HIT");
            else if(rkey == "ANY_HIT")
              raytrace_get_string(rv.get_object_value(rk), ov.any_hit, rwhere, "ANY_HIT");
            else
              throw invalid_file{
                  where + ": RAYS \"" + ov.ray_type + "\": unknown key \""
                  + rv.get_object_key(rk).as_string()
                  + "\" (CLOSEST_HIT, ANY_HIT; INTERSECTION belongs to the group)."};
          }
          g.rays.push_back(std::move(ov));
        }
      }
      else if(key == "MATERIAL")
      {
        if(val.get_type() != sajson::TYPE_OBJECT)
          throw invalid_file{
              where + ": MATERIAL must be an object: { \"WITH\": [...], \"WITHOUT\": [...] }."};
        g.material_rule = true;
        for(std::size_t m = 0; m < val.get_length(); m++)
        {
          const auto mkey = header_key(val.get_object_key(m));
          if(mkey == "WITH")
            parse_raytrace_material_features(
                val.get_object_value(m), g.material_with, where, "WITH");
          else if(mkey == "WITHOUT")
            parse_raytrace_material_features(
                val.get_object_value(m), g.material_without, where, "WITHOUT");
          else
            throw invalid_file{
                where + ": MATERIAL: unknown key \"" + val.get_object_key(m).as_string()
                + "\" (WITH, WITHOUT)."};
        }
        const ossia::hash_set<std::string_view> without(
            g.material_without.begin(), g.material_without.end());
        for(const auto& feature : g.material_with)
          if(without.contains(feature))
            throw invalid_file{
                where + ": MATERIAL has \"" + feature
                + "\" in both WITH and WITHOUT: no material matches."};
      }
      else
        throw invalid_file{
            where + ": unknown key \"" + obj.get_object_key(k).as_string()
            + "\" (NAME, CLOSEST_HIT, ANY_HIT, INTERSECTION, HIT_ATTRIBUTE, BOXES, "
              "RAYS, MATERIAL)."};
    }
    if(!is_glsl_identifier(g.name))
      throw invalid_file{where + ": NAME must be a GLSL identifier."};
    if(!g.boxes.empty())
    {
      if(g.intersection.empty())
        throw invalid_file{
            where + ": BOXES needs an INTERSECTION stage: it decides what a ray "
                    "meets inside a box."};
      if(!is_glsl_identifier(g.boxes))
        throw invalid_file{where + ": BOXES must be the name of an auxiliary buffer."};
      if(const auto [other, inserted] = boxes_of.emplace(g.boxes, g.name); !inserted)
        throw invalid_file{
            where + ": BOXES \"" + g.boxes + "\" is already the boxes of \""
            + other->second + "\"."};
    }
    if(!seen.insert(boost::algorithm::to_lower_copy(g.name)).second)
      throw invalid_file{where + " \"" + g.name + "\" is declared twice."};
    rt.hit_groups.push_back(std::move(g));
  }
}

using root_fun = void (*)(descriptor&, const sajson::value&);
using input_fun = input (*)(const sajson::value&);
static alpha_mode parse_alpha_mode(const sajson::value& v)
{
  if(v.get_type() == sajson::TYPE_STRING)
  {
    std::string s = v.as_string();
    for(char& c : s)
      c = (char)tolower((unsigned char)c);
    if(s == "straight")
      return alpha_mode::straight;
    if(s == "premultiplied")
      return alpha_mode::premultiplied;
  }
  throw invalid_file{"ALPHA must be \"straight\" or \"premultiplied\""};
}

alpha_mode resolve_alpha(const descriptor& d, const output_declaration* out) noexcept
{
  if(out && out->alpha != alpha_mode::unspecified)
    return out->alpha;
  if(d.alpha != alpha_mode::unspecified)
    return d.alpha;
  return d.mode == descriptor::ISF ? alpha_mode::straight : alpha_mode::premultiplied;
}

composite_mode resolve_composite(const descriptor& d, const output_declaration* out) noexcept
{
  if(out && out->composite != composite_mode::unspecified)
    return out->composite;
  if(d.composite != composite_mode::unspecified)
    return d.composite;
  return composite_mode::over;
}

composite_mode resolve_composite(const descriptor& d, const csf_image_input& img) noexcept
{
  if(img.composite != composite_mode::unspecified)
    return img.composite;
  if(d.composite != composite_mode::unspecified)
    return d.composite;
  return composite_mode::over;
}

bool declares_blend(const pipeline_state& s) noexcept
{
  return s.blend_all.has_value() || !s.blend_per_attachment.empty();
}

bool premultiplied_by_engine(alpha_mode alpha, composite_mode composite) noexcept
{
  return alpha == alpha_mode::straight
         && (composite == composite_mode::multiply || composite == composite_mode::screen);
}

bool passes_draw_layers(const descriptor& d) noexcept
{
  if(d.mode != descriptor::ISF || d.passes.empty() || d.outputs.size() != 1
     || d.outputs[0].type == "depth" || d.outputs[0].layers <= 1
     || d.multiview_count >= 2)
    return false;
  return std::all_of(d.passes.begin(), d.passes.end(), [&](const pass& p) {
    return (p.target.empty() || p.target == d.outputs[0].name) && !p.persistent
           && p.width_expression.empty() && p.height_expression.empty();
  });
}

static std::vector<std::string> isf_engine_premultiplied_outputs(
    const descriptor& d, std::string_view single_output)
{
  std::vector<std::string> names;
  if(d.outputs.empty())
  {
    if(!single_output.empty()
       && premultiplied_by_engine(resolve_alpha(d), resolve_composite(d)))
      names.emplace_back(single_output);
    return names;
  }
  for(const auto& out : d.outputs)
    if(out.type != "depth"
       && premultiplied_by_engine(resolve_alpha(d, &out), resolve_composite(d, &out)))
      names.push_back(out.name);
  return names;
}

static std::string isf_premultiply_statements(const std::vector<std::string>& names)
{
  std::string out;
  for(const auto& name : names)
  {
    out += "  ";
    out += name;
    out += ".rgb *= ";
    out += name;
    out += ".a;\n";
  }
  return out;
}

static const ossia::string_map<root_fun>& root_parse{[] {
  static ossia::string_map<root_fun> p;
  p.insert({"DESCRIPTION", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_STRING)
      d.description = v.as_string();
  }});
  p.insert({"CREDIT", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_STRING)
      d.credits = v.as_string();
  }});
  p.insert({"CATEGORIES", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto elem = v.get_array_element(i);
        if(elem.get_type() == sajson::TYPE_STRING)
          d.categories.push_back(elem.as_string());
      }
    }
  }});

  // An input of a TYPE the parser does not know was dropped silently, its
  // port and its declaration with it (shader board U38).
  static constexpr auto throw_unknown_input_type
      = [](std::string_view section, std::size_t index, const sajson::value& obj,
           const std::string& type) {
    std::string name;
    if(auto nk = obj.find_object_key_insensitive(sajson::literal("NAME"));
       nk != obj.get_length())
      get_str(obj.get_object_value(nk), name);
    throw invalid_file{
        std::string{section} + "[" + std::to_string(index) + "]"
        + (name.empty() ? std::string{} : " \"" + name + "\"") + ": unknown TYPE \""
        + type
        + "\". Known types: float, long, bool, event, color, point2D, point3D, point4D, "
          "image, cubemap, audio, audioFFT, audioHistogram, storage, uniform, texture, "
          "geometry, image_cube (RESOURCES)."};
  };

  static const ossia::hash_map<std::string, input_fun>& input_parse{[] {
    static ossia::hash_map<std::string, input_fun> i;
    i.insert({"float", [](const auto& s) { return parse<float_input>(s); }});
    i.insert({"long", [](const auto& s) { return parse<long_input>(s); }});
    i.insert({"bool", [](const auto& s) { return parse<bool_input>(s); }});
    i.insert({"event", [](const auto& s) { return parse<event_input>(s); }});
    i.insert({"image", [](const auto& s) { return parse<image_input>(s); }});
    i.insert({"cubemap", [](const auto& s) { return parse<cubemap_input>(s); }});
    i.insert({"point2d", [](const auto& s) { return parse<point2d_input>(s); }});
    i.insert({"point3d", [](const auto& s) { return parse<point3d_input>(s); }});
    i.insert({"point4d", [](const auto& s) { return parse<point4d_input>(s); }});
    i.insert({"color", [](const auto& s) { return parse<color_input>(s); }});
    i.insert({"audio", [](const auto& s) { return parse<audio_input>(s); }});
    i.insert({"audiofft", [](const auto& s) { return parse<audioFFT_input>(s); }});
    i.insert(
        {"audiohistogram", [](const auto& s) { return parse<audioHist_input>(s); }});
    i.insert({"audiofloathistogram", [](const auto& s) {
      return parse<audioHist_input>(s);
    }});

    // CSF-specific types - note: 'image' in CSF context is csf_image_input, not image_input
    i.insert({"storage", [](const auto& s) { return parse<storage_input>(s); }});
    i.insert({"uniform", [](const auto& s) { return parse<uniform_input>(s); }});
    i.insert({"texture", [](const auto& s) { return parse_texture(s); }});
    i.insert({"geometry", [](const auto& s) { return parse<geometry_input>(s); }});

    return i;
  }()};

  p.insert({"INPUTS", [](descriptor& d, const sajson::value& v) {
    using namespace std::literals;
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto obj = v.get_array_element(i);
        if(obj.get_type() == sajson::TYPE_OBJECT)
        {
          entry_scope scope{"INPUTS", i, {}};
          if(auto nk = obj.find_object_key_insensitive(sajson::literal("NAME"));
             nk != obj.get_length())
            get_str(obj.get_object_value(nk), scope.name);
          auto k = obj.find_object_key_insensitive(sajson::literal("TYPE"));
          if(k != obj.get_length())
          {
            std::string type_str;
            if(!get_str(obj.get_object_value(k), type_str))
              throw invalid_file{
                  "INPUTS[" + std::to_string(i) + "]: TYPE must be a string."};
            boost::algorithm::to_lower(type_str);

            // "image" with ACCESS or FORMAT → storage image (csf_image_input),
            // same as the RESOURCES section. This lets users declare storage
            // images in INPUTS without having to move them to RESOURCES.
            if(type_str == "image"
               && (obj.find_object_key_insensitive(sajson::literal("ACCESS")) != obj.get_length()
                || obj.find_object_key_insensitive(sajson::literal("FORMAT")) != obj.get_length()))
            {
              input inp;
              parse_input_base(inp, obj);
              csf_image_input ci;
              parse_input(ci, obj);
              inp.data = ci;
              d.inputs.push_back(inp);
            }
            else
            {
              auto inp = input_parse.find(type_str);
              if(inp == input_parse.end())
                throw_unknown_input_type("INPUTS", i, obj, type_str);
              d.inputs.push_back((inp->second)(obj));
            }
          }
          else
          {
            // No TYPE specified — default to storage (SSBO). Matches the
            // nested-AUXILIARY default (`aux_entry_kind`, ~L820) so the
            // top-level INPUTS dispatcher behaves the same as nested
            // declarations. This is the right default because:
            //   - The dual-bind UBO/SSBO design (scene_counts etc.) is
            //     SSBO-only after the cross-backend cleanup; readers
            //     declare `TYPE: "storage", ACCESS: "read_only"`.
            //   - Authors who omit TYPE on a buffer-shaped declaration
            //     almost always mean storage, not uniform — uniforms
            //     have a much smaller addressable subset (no runtime
            //     arrays, std140 padding) and writers always need
            //     storage anyway.
            d.inputs.push_back(parse<storage_input>(obj));
          }
        }
      }
    }
  }});

  // How many GLSL interface-block input/output locations a given type
  // consumes, per GLSL 4.50 spec §4.4.1 "A matrix of sizes matM or matMxN
  // takes M locations (one per column)". Non-matrix types consume one
  // location.
  static constexpr auto locations_consumed = [](attribute_type t) noexcept -> int {
    using A = attribute_type;
    switch(t)
    {
      case A::Mat2:    case A::Mat2x3:  case A::Mat2x4:
      case A::DMat2:   case A::DMat2x3: case A::DMat2x4:
        return 2;
      case A::Mat3:    case A::Mat3x2:  case A::Mat3x4:
      case A::DMat3:   case A::DMat3x2: case A::DMat3x4:
        return 3;
      case A::Mat4:    case A::Mat4x2:  case A::Mat4x3:
      case A::DMat4:   case A::DMat4x2: case A::DMat4x3:
        return 4;
      default:
        return 1;
    }
  };

  static constexpr auto parse_attributes
      = []<typename T, auto member>(descriptor& d, const sajson::value& v) {
    using namespace std::literals;
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto obj = v.get_array_element(i);
        if(obj.get_type() == sajson::TYPE_OBJECT)
        {
          T ip{};
          ip.location = -1;

          if(auto k = obj.find_object_key_insensitive(sajson::literal("LOCATION"));
             k != obj.get_length())
          {
            const auto& loc_obj = obj.get_object_value(k);
            if(loc_obj.get_type() == sajson::TYPE_INTEGER)
            {
              ip.location = loc_obj.get_integer_value();
            }
            else if(loc_obj.get_type() == sajson::TYPE_STRING)
            {
              // Parse as integer, e.g. "LOCATION": "3". std::stoi throws
              // std::invalid_argument (a logic_error, not runtime_error)
              // on non-numeric input — catch it locally and surface a
              // useful invalid_file message instead. The previous
              // unguarded call escaped through the parser's outer
              // catch(const std::runtime_error&) and either terminated
              // (when the parser was invoked from a noexcept context;
              // see ProcessDropHandler.cpp) or surfaced as the generic
              // "Unknown error" via the catch(...) fallback at
              // ShaderProgram.cpp.
              // FIXME parse standard locations from ossia::geometry_port
              try
              {
                ip.location = std::stoi(loc_obj.as_string());
              }
              catch(const std::exception&)
              {
                throw invalid_file{
                  std::string("LOCATION must be integer or numeric "
                              "string, got: \"")
                  + std::string(loc_obj.as_string()) + "\""};
              }
            }
          }

          if(auto k = obj.find_object_key_insensitive(sajson::literal("TYPE"));
             k != obj.get_length())
          {
            std::string type_str;
            if(get_str(obj.get_object_value(k), type_str))
            {
              boost::algorithm::to_lower(type_str);
              auto inp = attribute_type_parse.find(type_str);
              if(inp != attribute_type_parse.end())
                ip.type = inp->second;
            }
          }

          if(auto k = obj.find_object_key_insensitive(sajson::literal("NAME"));
             k != obj.get_length())
          {
            get_str(obj.get_object_value(k), ip.name);
          }

          // SEMANTIC (only meaningful on vertex_input): explicit ossia
          // attribute semantic name to use for upstream-buffer matching.
          // When omitted, name is used as the semantic key. When set to
          // "custom" the runtime falls back to NAME-based matching.
          if(auto k = obj.find_object_key_insensitive(sajson::literal("SEMANTIC"));
             k != obj.get_length())
          {
            auto val = obj.get_object_value(k);
            if(val.get_type() == sajson::TYPE_STRING)
              ip.semantic = val.as_string();
          }

          // Interpolation qualifier: "smooth" (default, not emitted), "flat",
          // "noperspective", "centroid", "sample". Applies to vertex outputs
          // and fragment inputs (no effect on vertex inputs / fragment outputs).
          if(auto k = obj.find_object_key_insensitive(sajson::literal("INTERPOLATION"));
             k != obj.get_length())
          {
            auto val = obj.get_object_value(k);
            if(val.get_type() == sajson::TYPE_STRING)
              ip.interpolation = val.as_string();
          }

          // REQUIRED / DEFAULT: only meaningful on vertex_input (raw raster
          // pipeline's strictness-vs-fallback control). Silently ignored on
          // vertex_output / fragment_input / fragment_output — their matching
          // rules are author-owned, not upstream-dependent.
          if constexpr (std::is_same_v<T, vertex_input>)
          {
            if(auto k = obj.find_object_key_insensitive(sajson::literal("REQUIRED"));
               k != obj.get_length())
            {
              const auto& rv = obj.get_object_value(k);
              if(rv.get_type() == sajson::TYPE_FALSE)
                ip.required = false;
              else if(rv.get_type() == sajson::TYPE_TRUE)
                ip.required = true;
              // Other JSON types left at default (true). No error here —
              // strict JSON typing is already enforced upstream by sajson.
            }

            if(auto k = obj.find_object_key_insensitive(sajson::literal("DEFAULT"));
               k != obj.get_length())
            {
              const auto& dv = obj.get_object_value(k);
              if(dv.get_type() == sajson::TYPE_ARRAY)
              {
                const std::size_t len = dv.get_length();
                ip.default_val.reserve(len);
                for(std::size_t j = 0; j < len; ++j)
                {
                  const auto& e = dv.get_array_element(j);
                  if(e.get_type() == sajson::TYPE_INTEGER)
                    ip.default_val.push_back((double)e.get_integer_value());
                  else if(e.get_type() == sajson::TYPE_DOUBLE)
                    ip.default_val.push_back(e.get_double_value());
                  // Non-numeric entries silently skipped — the runtime's
                  // component-pad rule will fill missing slots with zero.
                }
              }
              else if(dv.get_type() == sajson::TYPE_INTEGER)
              {
                // Allow a bare scalar for 1-wide types: "DEFAULT": 1
                ip.default_val.push_back((double)dv.get_integer_value());
              }
              else if(dv.get_type() == sajson::TYPE_DOUBLE)
              {
                ip.default_val.push_back(dv.get_double_value());
              }
            }
          }

          // If LOCATION was not specified, assign sequentially with
          // per-type location counts so mat3/mat4 and their rectangular
          // cousins claim the right number of slots (matMxN consumes M
          // consecutive locations under GLSL 4.50 §4.4.1).
          //
          // For mixed explicit / auto layouts the cumulative-sum above
          // can collide with a user-pinned LOCATION.
          if(ip.location < 0 && !ip.name.empty())
          {
            int next_loc = 0;
            for(const auto& prev : d.*member)
              next_loc += locations_consumed(prev.type);
            ip.location = next_loc;
          }

          if(ip.type != attribute_type::Unknown && ip.location >= 0 && !ip.name.empty())
          {
            (d.*member).push_back(ip);
          }
        }
      }
    }
  };

  p.insert({"VERTEX_INPUTS", [](descriptor& d, const sajson::value& v) {
    parse_attributes.operator()<vertex_input, &descriptor::vertex_inputs>(d, v);
  }});

  p.insert({"VERTEX_OUTPUTS", [](descriptor& d, const sajson::value& v) {
    parse_attributes.operator()<vertex_output, &descriptor::vertex_outputs>(d, v);
  }});

  p.insert({"FRAGMENT_INPUTS", [](descriptor& d, const sajson::value& v) {
    parse_attributes.operator()<fragment_input, &descriptor::fragment_inputs>(d, v);
  }});

  p.insert({"FRAGMENT_OUTPUTS", [](descriptor& d, const sajson::value& v) {
    parse_attributes.operator()<fragment_output, &descriptor::fragment_outputs>(d, v);
  }});

  // Top-level AUXILIARY for RAW_RASTER_PIPELINE: SSBOs AND textures travelling
  // bundled with the upstream geometry. Buffer entries (default / TYPE:
  // "storage") land in d.auxiliary; texture entries (TYPE: "image" /
  // "texture" / "cubemap" / "image_cube") land in d.auxiliary_textures.
  p.insert({"AUXILIARY", [](descriptor& d, const sajson::value& v) {
    parse_auxiliary_array(
        v, d.auxiliary, d.auxiliary_textures, &d.raytrace.acceleration_structures);
    isf_group_auxiliary_texture_ladders(d.auxiliary_textures);
  }});

  // Add RESOURCES parsing for CSF (which can contain both inputs and resources)
  p.insert({"RESOURCES", [](descriptor& d, const sajson::value& v) {
    using namespace std::literals;
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto obj = v.get_array_element(i);
        if(obj.get_type() == sajson::TYPE_OBJECT)
        {
          entry_scope scope{"RESOURCES", i, {}};
          if(auto nk = obj.find_object_key_insensitive(sajson::literal("NAME"));
             nk != obj.get_length())
            get_str(obj.get_object_value(nk), scope.name);
          auto k = obj.find_object_key_insensitive(sajson::literal("TYPE"));
          if(k != obj.get_length())
          {
            std::string type_str;
            if(!get_str(obj.get_object_value(k), type_str))
              throw invalid_file{
                  "RESOURCES[" + std::to_string(i) + "]: TYPE must be a string."};

            boost::algorithm::to_lower(type_str);
            // Handle special cases for CSF image types
            //   "image"      → 2D / 3D storage image (image2D / image3D)
            //   "image_cube" → writable cubemap storage image (imageCube)
            // A sampled texture is "texture" or "cubemap" here; "image" means
            // a sampled texture only in INPUTS, the ISF list (shader board
            // C07).
            if(type_str == "image" || type_str == "image_cube")
            {
              input inp;
              parse_input_base(inp, obj);
              csf_image_input ci;
              // Before parse_input, whose shape checks need to know it is a cube.
              if(type_str == "image_cube")
                ci.cubemap = true;
              parse_input(ci, obj);
              inp.data = ci;
              d.inputs.push_back(inp);
            }
            else
            {
              // Try to parse as regular input type
              auto inp_parser = input_parse.find(type_str);
              if(inp_parser == input_parse.end())
                throw_unknown_input_type("RESOURCES", i, obj, type_str);
              d.inputs.push_back((inp_parser->second)(obj));
            }
          }
          else
          {
            throw invalid_file{
                "RESOURCES[" + std::to_string(i) + "] has no TYPE."};
          }
        }
      }
    }
  }});

  p.insert({"RUN_ONCE", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() != sajson::TYPE_TRUE && v.get_type() != sajson::TYPE_FALSE)
      throw invalid_file{"RUN_ONCE must be true or false."};
    d.run_once = v.get_type() == sajson::TYPE_TRUE;
  }});

  // Add DISPATCH parsing for CSF (backward compatibility)
  p.insert({"DISPATCH", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_OBJECT)
    {
      d.mode = descriptor::CSF;

      descriptor::dispatch_info dispatch;

      // Parse LOCAL_SIZE
      if(auto ls_k = v.find_object_key_insensitive(sajson::literal("LOCAL_SIZE"));
         ls_k != v.get_length())
      {
        auto ls_val = v.get_object_value(ls_k);
        if(ls_val.get_type() == sajson::TYPE_ARRAY && ls_val.get_length() >= 3)
        {
          for(int i = 0; i < 3; i++)
          {
            auto elem = ls_val.get_array_element(i);
            if(elem.get_type() == sajson::TYPE_INTEGER)
              dispatch.local_size[i] = elem.get_integer_value();
          }
        }
      }

      // Parse EXECUTION_MODEL
      if(auto em_k = v.find_object_key_insensitive(sajson::literal("EXECUTION_MODEL"));
         em_k != v.get_length())
      {
        auto em_val = v.get_object_value(em_k);
        if(em_val.get_type() == sajson::TYPE_OBJECT)
        {
          // Parse TYPE
          if(auto type_k = em_val.find_object_key_insensitive(sajson::literal("TYPE"));
             type_k != em_val.get_length())
          {
            auto type_val = em_val.get_object_value(type_k);
            if(type_val.get_type() == sajson::TYPE_STRING)
              dispatch.execution_type = upper_value(type_val);
          }

          // Parse TARGET
          if(auto target_k
             = em_val.find_object_key_insensitive(sajson::literal("TARGET"));
             target_k != em_val.get_length())
          {
            auto target_val = em_val.get_object_value(target_k);
            if(target_val.get_type() == sajson::TYPE_STRING)
              dispatch.target_resource = target_val.as_string();
          }

          // Parse STRIDE (legacy, sets X only) and STRIDE_X/Y/Z (per-axis, supports formulas)
          if(auto stride_k
             = em_val.find_object_key_insensitive(sajson::literal("STRIDE"));
             stride_k != em_val.get_length())
          {
            auto stride_val = em_val.get_object_value(stride_k);
            if(stride_val.get_type() == sajson::TYPE_INTEGER)
              dispatch.stride[0] = std::to_string(stride_val.get_integer_value());
            else if(stride_val.get_type() == sajson::TYPE_STRING)
              dispatch.stride[0] = stride_val.as_string();
          }
          {
            auto parse_stride_axis = [&](const sajson::string& key, int axis) {
              if(auto sk = em_val.find_object_key_insensitive(key);
                 sk != em_val.get_length())
              {
                auto sv = em_val.get_object_value(sk);
                if(sv.get_type() == sajson::TYPE_INTEGER)
                  dispatch.stride[axis] = std::to_string(sv.get_integer_value());
                else if(sv.get_type() == sajson::TYPE_STRING)
                  dispatch.stride[axis] = sv.as_string();
              }
            };
            parse_stride_axis(sajson::literal("STRIDE_X"), 0);
            parse_stride_axis(sajson::literal("STRIDE_Y"), 1);
            parse_stride_axis(sajson::literal("STRIDE_Z"), 2);
          }

          // Parse WORKGROUPS
          if(auto wg_k
             = em_val.find_object_key_insensitive(sajson::literal("WORKGROUPS"));
             wg_k != em_val.get_length())
          {
            parse_workgroups(em_val.get_object_value(wg_k), dispatch.workgroups);
          }
          if(auto off_k
             = em_val.find_object_key_insensitive(sajson::literal("OFFSET"));
             off_k != em_val.get_length())
          {
            auto off_val = em_val.get_object_value(off_k);
            if(off_val.get_type() == sajson::TYPE_INTEGER)
              dispatch.indirect_byte_offset = off_val.get_integer_value();
          }
        }
      }

      // Add single dispatch as first pass for backward compatibility
      d.csf_passes.push_back(dispatch);
    }
  }});

  p.insert({"PASSES", [](descriptor& d, const sajson::value& v) {
    using namespace std::literals;
    // A REPEAT group's passes are read in place, as the leaves they are;
    // `group` is the innermost group being read, -1 at the top level.
    auto read_passes = [&](auto& self, const sajson::value& list, int group) -> void {
      if(list.get_type() == sajson::TYPE_ARRAY)
      {
        std::size_t n = list.get_length();
        for(std::size_t i = 0; i < n; i++)
        {
          auto obj = list.get_array_element(i);
          if(obj.get_type() == sajson::TYPE_OBJECT)
          {
            if(const auto repeat_k = obj.find_object_key_insensitive(sajson::literal("REPEAT"));
               repeat_k != obj.get_length())
            {
              const auto count = obj.get_object_value(repeat_k);
              const auto passes_k = obj.find_object_key_insensitive(sajson::literal("PASSES"));
              if(passes_k == obj.get_length()
                 || obj.get_object_value(passes_k).get_type() != sajson::TYPE_ARRAY
                 || obj.get_object_value(passes_k).get_length() == 0)
                throw invalid_file{"A REPEAT group needs a non-empty PASSES array."};
              descriptor::pass_repeat r;
              r.parent = group;
              r.first = d.csf_pass_candidates.size();
              if(count.get_type() == sajson::TYPE_INTEGER && count.get_integer_value() >= 0)
                r.count = std::to_string(count.get_integer_value());
              else if(count.get_type() == sajson::TYPE_STRING && !count.as_string().empty())
                r.count = count.as_string();
              else
                throw invalid_file{
                    "REPEAT is a count: an integer of at least 0 or an expression."};
              const int index = d.csf_repeats.size();
              d.csf_repeats.push_back(std::move(r));
              self(self, obj.get_object_value(passes_k), index);
              d.csf_repeats[index].end = d.csf_pass_candidates.size();
              if(d.csf_repeats[index].end == d.csf_repeats[index].first)
                throw invalid_file{"A REPEAT group needs a non-empty PASSES array."};
              continue;
            }
            if(group >= 0 && obj.find_object_key_insensitive(sajson::literal("LOCAL_SIZE"))
                                 == obj.get_length())
              throw invalid_file{"The passes of a REPEAT group are compute passes: give them a LOCAL_SIZE."};

            // A pass with LOCAL_SIZE is a CSF dispatch pass. Every pass is also
            // read as one, in authored order, into csf_pass_candidates: in a
            // COMPUTE_SHADER (whose MODE may come after PASSES) parse_csf takes
            // that list, so a pass without LOCAL_SIZE is a compute pass there
            // too, with the default local size.
            const auto ls_k = obj.find_object_key_insensitive(sajson::literal("LOCAL_SIZE"));
            const bool has_local_size = ls_k != obj.get_length();
            {
              descriptor::dispatch_info dispatch;

              // Parse LOCAL_SIZE
              if(has_local_size)
              {
                auto ls_val = obj.get_object_value(ls_k);
                if(ls_val.get_type() == sajson::TYPE_ARRAY && ls_val.get_length() >= 3)
                {
                  for(int idx = 0; idx < 3; idx++)
                  {
                    auto elem = ls_val.get_array_element(idx);
                    if(elem.get_type() == sajson::TYPE_INTEGER)
                      dispatch.local_size[idx] = elem.get_integer_value();
                  }
                }
              }

              // Parse EXECUTION_MODEL
              if(auto em_k
                 = obj.find_object_key_insensitive(sajson::literal("EXECUTION_MODEL"));
                 em_k != obj.get_length())
              {
                auto em_val = obj.get_object_value(em_k);
                if(em_val.get_type() == sajson::TYPE_OBJECT)
                {
                  // Parse TYPE
                  if(auto type_k
                     = em_val.find_object_key_insensitive(sajson::literal("TYPE"));
                     type_k != em_val.get_length())
                  {
                    auto type_val = em_val.get_object_value(type_k);
                    if(type_val.get_type() == sajson::TYPE_STRING)
                      dispatch.execution_type = upper_value(type_val);
                  }

                  // Parse TARGET
                  if(auto target_k
                     = em_val.find_object_key_insensitive(sajson::literal("TARGET"));
                     target_k != em_val.get_length())
                  {
                    auto target_val = em_val.get_object_value(target_k);
                    if(target_val.get_type() == sajson::TYPE_STRING)
                      dispatch.target_resource = target_val.as_string();
                  }

                  // Parse STRIDE (legacy, sets X only) and STRIDE_X/Y/Z (per-axis, supports formulas)
                  if(auto stride_k
                     = em_val.find_object_key_insensitive(sajson::literal("STRIDE"));
                     stride_k != em_val.get_length())
                  {
                    auto stride_val = em_val.get_object_value(stride_k);
                    if(stride_val.get_type() == sajson::TYPE_INTEGER)
                      dispatch.stride[0] = std::to_string(stride_val.get_integer_value());
                    else if(stride_val.get_type() == sajson::TYPE_STRING)
                      dispatch.stride[0] = stride_val.as_string();
                  }
                  {
                    auto parse_stride_axis = [&](const sajson::string& key, int axis) {
                      if(auto sk = em_val.find_object_key_insensitive(key);
                         sk != em_val.get_length())
                      {
                        auto sv = em_val.get_object_value(sk);
                        if(sv.get_type() == sajson::TYPE_INTEGER)
                          dispatch.stride[axis] = std::to_string(sv.get_integer_value());
                        else if(sv.get_type() == sajson::TYPE_STRING)
                          dispatch.stride[axis] = sv.as_string();
                      }
                    };
                    parse_stride_axis(sajson::literal("STRIDE_X"), 0);
                    parse_stride_axis(sajson::literal("STRIDE_Y"), 1);
                    parse_stride_axis(sajson::literal("STRIDE_Z"), 2);
                  }

                  // Parse WORKGROUPS
                  if(auto wg_k
                     = em_val.find_object_key_insensitive(sajson::literal("WORKGROUPS"));
                     wg_k != em_val.get_length())
                  {
                    parse_workgroups(em_val.get_object_value(wg_k), dispatch.workgroups);
                  }
                  if(auto off_k
                     = em_val.find_object_key_insensitive(sajson::literal("OFFSET"));
                     off_k != em_val.get_length())
                  {
                    auto off_val = em_val.get_object_value(off_k);
                    if(off_val.get_type() == sajson::TYPE_INTEGER)
                      dispatch.indirect_byte_offset = off_val.get_integer_value();
                  }
                }
              }

              d.csf_pass_candidates.push_back(dispatch);
              if(has_local_size)
              {
                d.mode = descriptor::CSF;
                d.csf_passes.push_back(std::move(dispatch));
              }
            }
            if(!has_local_size)
            {
              // This is an ISF pass
              pass p;
              if(auto target_k
                 = obj.find_object_key_insensitive(sajson::literal("TARGET"));
                 target_k != obj.get_length())
              {
                if(get_str(obj.get_object_value(target_k), p.target)
                   && !p.target.empty())
                {
                  d.pass_targets.push_back(p.target);
                }
              }

              if(auto persistent_k
                 = obj.find_object_key_insensitive(sajson::literal("PERSISTENT"));
                 persistent_k != obj.get_length())
              {
                p.persistent
                    = obj.get_object_value(persistent_k).get_type() == sajson::TYPE_TRUE;
              }

              if(auto float_k = obj.find_object_key_insensitive(sajson::literal("FLOAT"));
                 float_k != obj.get_length())
              {
                p.float_storage
                    = obj.get_object_value(float_k).get_type() == sajson::TYPE_TRUE;
              }

              if(auto float_k = obj.find_object_key_insensitive(sajson::literal("FILTER"));
                 float_k != obj.get_length())
              {
                const auto& val = obj.get_object_value(float_k);
                p.nearest_filter = val.get_type() == sajson::TYPE_STRING
                                   && boost::algorithm::iequals(val.as_string(), "nearest");
              }

              if(auto width_k = obj.find_object_key_insensitive(sajson::literal("WIDTH"));
                 width_k != obj.get_length())
                get_size_expression(obj.get_object_value(width_k), p.width_expression);

              if(auto height_k
                 = obj.find_object_key_insensitive(sajson::literal("HEIGHT"));
                 height_k != obj.get_length())
                get_size_expression(obj.get_object_value(height_k), p.height_expression);

              // LAYER: render to a specific layer of a texture-array output.
              if(auto layer_k
                 = obj.find_object_key_insensitive(sajson::literal("LAYER"));
                 layer_k != obj.get_length())
              {
                int lyr{};
                if(get_int(obj.get_object_value(layer_k), lyr))
                  p.layer = lyr;
              }

              // Z: render to a specific Z-slice of a 3D target. Stored as an
              // expression so it can reference $USER or input sizes; resolved
              // at render time.
              if(auto z_k = obj.find_object_key_insensitive(sajson::literal("Z"));
                 z_k != obj.get_length())
              {
                auto t = obj.get_object_value(z_k).get_type();
                if(t == sajson::TYPE_STRING)
                  p.z_expression = obj.get_object_value(z_k).as_string();
                else if(t == sajson::TYPE_INTEGER)
                  p.z_expression
                      = std::to_string(obj.get_object_value(z_k).get_integer_value());
                else if(t == sajson::TYPE_DOUBLE)
                  p.z_expression
                      = std::to_string((int)obj.get_object_value(z_k).get_double_value());
              }

              // FORMAT: override the intermediate-render-target format for
              // this pass only. Useful for separable-filter chains where one
              // intermediate wants extra precision (rgba16f) but the final
              // output is RGBA8.
              if(auto fmt_k
                 = obj.find_object_key_insensitive(sajson::literal("FORMAT"));
                 fmt_k != obj.get_length())
              {
                auto v2 = obj.get_object_value(fmt_k);
                if(v2.get_type() == sajson::TYPE_STRING)
                  p.format = lower_value(v2);
              }

              // PIPELINE_STATE: per-pass pipeline state overrides.
              if(auto ps_k
                 = obj.find_object_key_insensitive(sajson::literal("PIPELINE_STATE"));
                 ps_k != obj.get_length())
              {
                parse_pipeline_state(obj.get_object_value(ps_k), p.override_state);
              }

              d.passes.push_back(std::move(p));
            }
          }
        }
      }
    };
    read_passes(read_passes, v, -1);
  }});

  p.insert({"OUTPUTS", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto obj = v.get_array_element(i);
        if(obj.get_type() == sajson::TYPE_OBJECT)
        {
          output_declaration out;

          if(auto name_k = obj.find_object_key_insensitive(sajson::literal("NAME"));
             name_k != obj.get_length())
          {
            get_str(obj.get_object_value(name_k), out.name);
          }

          if(auto type_k = obj.find_object_key_insensitive(sajson::literal("TYPE"));
             type_k != obj.get_length())
          {
            get_str(obj.get_object_value(type_k), out.type);
          }

          // Default type to "color" if not specified
          if(out.type.empty())
            out.type = "color";

          // LAYERS: >1 allocates a texture array with this many layers.
          if(auto layers_k = obj.find_object_key_insensitive(sajson::literal("LAYERS"));
             layers_k != obj.get_length())
          {
            int l{};
            if(get_int(obj.get_object_value(layers_k), l) && l > 0)
              out.layers = l;
          }

          // DEPTH: >1 allocates a 3D texture with this depth. Passes targeting
          // this output can specify Z to write into a specific slice.
          if(auto depth_k = obj.find_object_key_insensitive(sajson::literal("DEPTH"));
             depth_k != obj.get_length())
          {
            int d_val{};
            if(get_int(obj.get_object_value(depth_k), d_val) && d_val > 0)
              out.depth = d_val;
          }

          // FORMAT: optional explicit texture format (e.g. "rgba16f", "r32f", "d32f").
          if(auto fmt_k = obj.find_object_key_insensitive(sajson::literal("FORMAT"));
             fmt_k != obj.get_length())
          {
            auto v2 = obj.get_object_value(fmt_k);
            if(v2.get_type() == sajson::TYPE_STRING)
              out.format = lower_value(v2);
          }

          // SAMPLES: MSAA sample count (1, 2, 4, 8, 16, ...).
          if(auto s_k = obj.find_object_key_insensitive(sajson::literal("SAMPLES"));
             s_k != obj.get_length())
          {
            int s{};
            if(get_int(obj.get_object_value(s_k), s) && s >= 1)
              out.samples = s;
          }

          // CUBEMAP: when true the layered output is allocated as a cubemap
          // (six faces sampled via samplerCube downstream) rather than a
          // plain 2D array. Combines with `LAYERS: 6` + `MULTIVIEW: 6` for
          // the IBL precompute case (one draw writes all six faces of the
          // target cube). Consumer shaders declare a matching
          // `TYPE: "cubemap"` INPUT to read it.
          if(auto cube_k = obj.find_object_key_insensitive(sajson::literal("CUBEMAP"));
             cube_k != obj.get_length())
          {
            auto v2 = obj.get_object_value(cube_k);
            if(v2.get_type() == sajson::TYPE_TRUE)
              out.is_cubemap = true;
            else if(v2.get_type() == sajson::TYPE_INTEGER)
              out.is_cubemap = (v2.get_integer_value() != 0);
          }

          // GENERATE_MIPS: post-pass mip-chain auto-fill. Implies the
          // MipMapped + UsedWithGenerateMips allocator flags. Runtime
          // issues a QRhiResourceUpdateBatch::generateMips after the
          // render loop (and after any CUBEMAP+MULTIVIEW cube-copy).
          if(auto gm_k = obj.find_object_key_insensitive(sajson::literal("GENERATE_MIPS"));
             gm_k != obj.get_length())
          {
            auto v2 = obj.get_object_value(gm_k);
            if(v2.get_type() == sajson::TYPE_TRUE)
              out.generate_mips = true;
            else if(v2.get_type() == sajson::TYPE_INTEGER)
              out.generate_mips = (v2.get_integer_value() != 0);
          }

          // WIDTH / HEIGHT: explicit offscreen target size. Integer
          // literal (fast path) or string expression (evaluated at
          // init time against input-image sizes / scalar ports,
          // mirroring CSF dispatch-expression semantics). Zero /
          // unset → fall back to renderer.state.renderSize.
          if(auto w_k = obj.find_object_key_insensitive(sajson::literal("WIDTH"));
             w_k != obj.get_length())
          {
            auto v2 = obj.get_object_value(w_k);
            if(v2.get_type() == sajson::TYPE_INTEGER)
              out.width = v2.get_integer_value();
            else if(v2.get_type() == sajson::TYPE_DOUBLE)
              out.width = (int)v2.get_double_value();
            else if(v2.get_type() == sajson::TYPE_STRING)
              out.width_expression = v2.as_string();
          }
          if(auto h_k = obj.find_object_key_insensitive(sajson::literal("HEIGHT"));
             h_k != obj.get_length())
          {
            auto v2 = obj.get_object_value(h_k);
            if(v2.get_type() == sajson::TYPE_INTEGER)
              out.height = v2.get_integer_value();
            else if(v2.get_type() == sajson::TYPE_DOUBLE)
              out.height = (int)v2.get_double_value();
            else if(v2.get_type() == sajson::TYPE_STRING)
              out.height_expression = v2.as_string();
          }

          if(auto a_k = obj.find_object_key_insensitive(sajson::literal("ALPHA"));
             a_k != obj.get_length())
          {
            out.alpha = parse_alpha_mode(obj.get_object_value(a_k));
          }

          if(auto c_k = obj.find_object_key_insensitive(sajson::literal("COMPOSITE"));
             c_k != obj.get_length())
          {
            out.composite = parse_composite_mode(obj.get_object_value(c_k));
          }

          d.outputs.push_back(std::move(out));
        }
      }
    }
  }});

  p.insert({"ALPHA", [](descriptor& d, const sajson::value& v) {
    d.alpha = parse_alpha_mode(v);
  }});

  p.insert({"COMPOSITE", [](descriptor& d, const sajson::value& v) {
    d.composite = parse_composite_mode(v);
  }});

  p.insert({"LAYER", [](descriptor& d, const sajson::value& v) {
    parse_layer(v, d.layer);
  }});

  p.insert({"QUEUE", [](descriptor& d, const sajson::value& v) {
    d.queue = parse_render_queue(v);
  }});

  p.insert({"PIPELINE_STATE", [](descriptor& d, const sajson::value& v) {
    parse_pipeline_state(v, d.default_state);
  }});

  p.insert({"SCENE_GEOMETRY", [](descriptor& d, const sajson::value& v) {
    d.scene_geometry = v.get_type() == sajson::TYPE_TRUE;
  }});

  p.insert({"SCENE_EMITTERS", [](descriptor& d, const sajson::value& v) {
    d.scene_emitters = v.get_type() == sajson::TYPE_TRUE;
  }});

  p.insert({"MULTIVIEW", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_INTEGER)
      d.multiview_count = v.get_integer_value();
    else if(v.get_type() == sajson::TYPE_DOUBLE)
      d.multiview_count = (int)v.get_double_value();
    else if(v.get_type() == sajson::TYPE_TRUE)
      d.multiview_count = 2; // "MULTIVIEW": true => 2 views by default
  }});

  // EXECUTION_MODEL (top-level, RAW_RASTER_PIPELINE). Shape:
  //   "EXECUTION_MODEL": {
  //     "TYPE":   "SINGLE" | "PER_MIP" | "PER_CUBE_FACE" | "PER_LAYER" | "MANUAL",
  //     "TARGET": "<output name>",    // PER_MIP / PER_CUBE_FACE / PER_LAYER
  //     "COUNT":  "<expression>"      // MANUAL; PER_LAYER: this many layers, at least 1
  //   }
  // Distinct from the per-pass EXECUTION_MODEL inside DISPATCH / PASSES
  // (CSF compute), which lives in `dispatch_info::execution_type`.
  p.insert({"EXECUTION_MODEL", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() != sajson::TYPE_OBJECT)
      return;
    if(auto type_k
       = v.find_object_key_insensitive(sajson::literal("TYPE"));
       type_k != v.get_length())
    {
      auto tv = v.get_object_value(type_k);
      if(tv.get_type() == sajson::TYPE_STRING)
        d.execution_model.type = tv.as_string();
    }
    if(auto target_k
       = v.find_object_key_insensitive(sajson::literal("TARGET"));
       target_k != v.get_length())
    {
      auto tv = v.get_object_value(target_k);
      if(tv.get_type() == sajson::TYPE_STRING)
        d.execution_model.target = tv.as_string();
    }
    if(auto count_k
       = v.find_object_key_insensitive(sajson::literal("COUNT"));
       count_k != v.get_length())
    {
      auto tv = v.get_object_value(count_k);
      if(tv.get_type() == sajson::TYPE_STRING)
        d.execution_model.count_expression = tv.as_string();
      else if(tv.get_type() == sajson::TYPE_INTEGER)
        d.execution_model.count_expression
            = std::to_string(tv.get_integer_value());
      // A whole number, however it is written: 4.0 is 4.
      else if(tv.get_type() == sajson::TYPE_DOUBLE)
        if(const double number = tv.get_double_value();
           number == std::floor(number)
           && std::abs(number) <= (double)std::numeric_limits<int>::max())
          d.execution_model.count_expression = std::to_string((int)number);
    }
    // "LAUNCH_SIZES": [ [w, h], ... ], one entry per invocation; w and h are
    // integers or expressions. RAW_RAYTRACE_PIPELINE only.
    if(auto sizes_k
       = v.find_object_key_insensitive(sajson::literal("LAUNCH_SIZES"));
       sizes_k != v.get_length())
    {
      auto& em = d.execution_model;
      const auto sv = v.get_object_value(sizes_k);
      if(sv.get_type() != sajson::TYPE_ARRAY)
        em.launch_sizes_malformed = true;
      else
        for(std::size_t i = 0; i < sv.get_length(); i++)
        {
          const auto e = sv.get_array_element(i);
          std::array<std::string, 2> size;
          if(e.get_type() != sajson::TYPE_ARRAY
             || (e.get_length() != 2 && e.get_length() != 0))
          {
            em.launch_sizes_malformed = true;
            break;
          }
          for(std::size_t k = 0; k < e.get_length(); k++)
          {
            const auto c = e.get_array_element(k);
            // A whole number that is not negative, however it is written:
            // 512.0 is 512.
            const double number = c.get_type() == sajson::TYPE_INTEGER
                                      ? (double)c.get_integer_value()
                                  : c.get_type() == sajson::TYPE_DOUBLE
                                      ? c.get_double_value()
                                      : -1.;
            if(c.get_type() == sajson::TYPE_STRING)
              size[k] = c.as_string();
            else if(number >= 0. && number == std::floor(number)
                    && number <= (double)std::numeric_limits<int>::max())
              size[k] = std::to_string((int)number);
            else
              em.launch_sizes_malformed = true;
          }
          em.launch_sizes.push_back(std::move(size));
        }
    }
  }});

  p.insert({"CLIP_DISTANCES", [](descriptor& d, const sajson::value& v) {
    int n{};
    if(get_int(v, n) && n > 0 && n <= 8)
      d.clip_distances = n;
  }});

  p.insert({"PRIMITIVE_DATA", [](descriptor& d, const sajson::value& v) {
    d.primitive_data = v.get_type() == sajson::TYPE_TRUE;
  }});

  p.insert({"CULL_DISTANCES", [](descriptor& d, const sajson::value& v) {
    int n{};
    if(get_int(v, n) && n > 0 && n <= 8)
      d.cull_distances = n;
  }});

  // A conservative-depth promise: one of greater / less / unchanged / any
  // (case-insensitive). Anything else was emitted as nothing (shader board R49).
  p.insert({"DEPTH_LAYOUT", [](descriptor& d, const sajson::value& v) {
    std::string dl;
    if(v.get_type() == sajson::TYPE_STRING)
      dl = v.as_string();
    for(auto& c : dl)
      c = (char)tolower((unsigned char)c);
    if(dl != "greater" && dl != "less" && dl != "unchanged" && dl != "any")
      throw invalid_file{
          "DEPTH_LAYOUT must be \"greater\", \"less\", \"unchanged\" or \"any\"."};
    d.depth_layout = dl;
  }});

  // EXTENSIONS: GLSL extension names, each emitted as `#extension <name> :
  // require` (shader board B14: anything was emitted verbatim, blanks and
  // duplicates included).
  p.insert({"EXTENSIONS", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() != sajson::TYPE_ARRAY)
      throw invalid_file{"EXTENSIONS must be an array of extension names."};
    std::size_t n = v.get_length();
    d.extensions.reserve(d.extensions.size() + n);
    for(std::size_t i = 0; i < n; i++)
    {
      auto e = v.get_array_element(i);
      std::string name;
      if(e.get_type() == sajson::TYPE_STRING)
        name = e.as_string();
      const bool valid
          = !name.empty() && !std::isdigit((unsigned char)name[0])
            && std::all_of(name.begin(), name.end(), [](char c) {
                 return std::isalnum((unsigned char)c) || c == '_';
               });
      if(!valid)
        throw invalid_file{
            "EXTENSIONS[" + std::to_string(i)
            + "] is not a GLSL extension name (e.g. \"GL_KHR_shader_subgroup_basic\")."};
      if(std::find(d.extensions.begin(), d.extensions.end(), name) == d.extensions.end())
        d.extensions.push_back(std::move(name));
    }
  }});

  p.insert({"POINT_COUNT", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_INTEGER)
      d.point_count = v.get_integer_value();
  }});

  p.insert({"PRIMITIVE_MODE", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_STRING)
      d.primitive_mode = v.as_string();
  }});

  p.insert({"LINE_SIZE", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_STRING)
      d.line_size = v.as_string();
  }});

  p.insert({"BACKGROUND_COLOR", [](descriptor& d, const sajson::value& v) {
    if(v.get_type() == sajson::TYPE_ARRAY && v.get_length() == 4)
    {
      if(auto e = v.get_array_element(0);
         e.get_type() == sajson::TYPE_DOUBLE || e.get_type() == sajson::TYPE_INTEGER)
        d.background_color[0] = e.get_number_value();
      if(auto e = v.get_array_element(1);
         e.get_type() == sajson::TYPE_DOUBLE || e.get_type() == sajson::TYPE_INTEGER)
        d.background_color[1] = e.get_number_value();
      if(auto e = v.get_array_element(2);
         e.get_type() == sajson::TYPE_DOUBLE || e.get_type() == sajson::TYPE_INTEGER)
        d.background_color[2] = e.get_number_value();
      if(auto e = v.get_array_element(3);
         e.get_type() == sajson::TYPE_DOUBLE || e.get_type() == sajson::TYPE_INTEGER)
        d.background_color[3] = e.get_number_value();
    }
  }});

  p.insert({"TYPES", [](descriptor& d, const sajson::value& v) {
    using namespace std::literals;
    if(v.get_type() == sajson::TYPE_ARRAY)
    {
      std::size_t n = v.get_length();
      for(std::size_t i = 0; i < n; i++)
      {
        auto obj = v.get_array_element(i);
        if(obj.get_type() == sajson::TYPE_OBJECT)
        {
          descriptor::type_definition type_def;

          // Parse NAME field
          auto name_key = obj.find_object_key_insensitive(sajson::literal("NAME"));
          if(name_key != obj.get_length())
          {
            get_str(obj.get_object_value(name_key), type_def.name);
          }

          // Parse LAYOUT field
          auto layout_key = obj.find_object_key_insensitive(sajson::literal("LAYOUT"));
          if(layout_key != obj.get_length())
          {
            auto layout_array = obj.get_object_value(layout_key);
            if(layout_array.get_type() == sajson::TYPE_ARRAY)
            {
              std::size_t layout_count = layout_array.get_length();
              for(std::size_t j = 0; j < layout_count; j++)
              {
                auto field_obj = layout_array.get_array_element(j);
                if(field_obj.get_type() == sajson::TYPE_OBJECT)
                {
                  storage_input::layout_field field;

                  // Parse field NAME
                  auto field_name_key
                      = field_obj.find_object_key_insensitive(sajson::literal("NAME"));
                  if(field_name_key != field_obj.get_length())
                  {
                    get_str(field_obj.get_object_value(field_name_key), field.name);
                  }

                  // Parse field TYPE
                  auto field_type_key
                      = field_obj.find_object_key_insensitive(sajson::literal("TYPE"));
                  if(field_type_key != field_obj.get_length())
                  {
                    get_str(field_obj.get_object_value(field_type_key), field.type);
                  }

                  type_def.layout.push_back(field);
                }
              }
            }
          }

          d.types.push_back(type_def);
        }
      }
    }
  }});

  return p;
}()};

// The root keys only a RAW_RAYTRACE_PIPELINE header has. They are read, and
// can reject the file, in that mode only: every other mode ignores them, as
// it ignores any key it does not know.
static const ossia::string_map<root_fun>& raytrace_root_parse{[] {
  static ossia::string_map<root_fun> p;

  // RAW_RAYTRACE_PIPELINE: see raytrace_pipeline in isf.hpp. Stored as
  // written; parse_raw_raytrace_pipeline resolves the names once every key
  // has been read.
  p.insert({"MAX_RECURSION_DEPTH", [](descriptor& d, const sajson::value& v) {
    // 1: the ray generation stage traces, the stages it reaches do not.
    raytrace_get_int(v, d.raytrace.max_recursion_depth, 0, "MAX_RECURSION_DEPTH");
  }});
  p.insert({"PAYLOADS", [](descriptor& d, const sajson::value& v) {
    d.raytrace.payloads.clear();
    parse_raytrace_variables(
        v, d.raytrace.payloads, "PAYLOADS", raytrace_limits::max_payloads);
  }});
  p.insert({"HIT_ATTRIBUTES", [](descriptor& d, const sajson::value& v) {
    d.raytrace.hit_attributes.clear();
    parse_raytrace_variables(
        v, d.raytrace.hit_attributes, "HIT_ATTRIBUTES",
        raytrace_limits::max_hit_attributes);
  }});
  p.insert({"CALLABLE_DATA", [](descriptor& d, const sajson::value& v) {
    d.raytrace.callable_data.clear();
    parse_raytrace_variables(
        v, d.raytrace.callable_data, "CALLABLE_DATA",
        raytrace_limits::max_callable_data);
  }});
  p.insert({"RAY_TYPES", [](descriptor& d, const sajson::value& v) {
    parse_raytrace_ray_types(v, d.raytrace);
  }});
  p.insert({"MISS", [](descriptor& d, const sajson::value& v) {
    d.raytrace.miss.clear();
    // The count first: a list that is too long is refused before it is read.
    if(v.get_type() == sajson::TYPE_ARRAY)
      if(auto err = raytrace_count_error(1, v.get_length(), 0); !err.empty())
        throw invalid_file{err};
    parse_raytrace_named_stages(v, d.raytrace.miss, "MISS", "PAYLOAD");
  }});
  p.insert({"HIT_GROUPS", [](descriptor& d, const sajson::value& v) {
    parse_raytrace_hit_groups(v, d.raytrace);
  }});
  p.insert({"CALLABLES", [](descriptor& d, const sajson::value& v) {
    d.raytrace.callables.clear();
    raytrace_check_count(
        v, raytrace_limits::max_callables, "CALLABLES", "stages",
        "defines one index macro");
    parse_raytrace_named_stages(v, d.raytrace.callables, "CALLABLES", "DATA");
  }});

  return p;
}()};

// Whether the header says "MODE": "RAW_RAYTRACE_PIPELINE" (key and value in
// any case, as every header key).
static bool header_mode_is(const sajson::value& root, std::string_view mode)
{
  if(root.get_type() != sajson::TYPE_OBJECT)
    return false;
  const auto k = root.find_object_key_insensitive(sajson::literal("MODE"));
  if(k == root.get_length())
    return false;
  const auto v = root.get_object_value(k);
  return v.get_type() == sajson::TYPE_STRING
         && boost::algorithm::iequals(v.as_string(), mode);
}
static bool header_mode_is_raytrace(const sajson::value& root)
{
  return header_mode_is(root, "RAW_RAYTRACE_PIPELINE");
}

// Root keys that say how a raster pipeline draws. A ray tracing pipeline has
// no use for them: read and dropped, they would look like they took effect.
static const ossia::flat_set<std::string_view> raytrace_raster_root_keys{
    "PIPELINE_STATE", "LAYER",          "QUEUE",          "CLIP_DISTANCES",
    "CULL_DISTANCES", "DEPTH_LAYOUT",   "PRIMITIVE_DATA", "PRIMITIVE_MODE",
    "POINT_COUNT",    "LINE_SIZE"};
// Root keys no table reads and a header may still have: the mode, the format
// version, what an importer or an author left as a note.
static const ossia::flat_set<std::string_view> plain_root_keys{
    "MODE", "ISFVSN", "VSN", "IMPORTED", "NOTES", "PERSISTENT_BUFFERS"};

// A non-empty compare op different from "never" turns the sampler into a
// shadow/comparison sampler. Mirrors QRhiSampler::CompareOp interpretation.
static bool isf_is_comparison_sampler(const sampler_config& s)
{
  if(s.compare.empty())
    return false;
  std::string c = s.compare;
  for(auto& ch : c) ch = (char)tolower(ch);
  return c != "never";
}


struct create_val_visitor_450
{
  struct return_type
  {
    std::string text;
    bool sampler;
  };
  return_type operator()(const float_input&) { return {"float", false}; }
  return_type operator()(const long_input&) { return {"int", false}; }
  return_type operator()(const event_input&) { return {"bool", false}; }
  return_type operator()(const bool_input&) { return {"bool", false}; }
  return_type operator()(const point2d_input&) { return {"vec2", false}; }
  return_type operator()(const point3d_input&) { return {"vec3", false}; }
  return_type operator()(const point4d_input&) { return {"vec4", false}; }
  return_type operator()(const color_input&) { return {"vec4", false}; }
  return_type operator()(const image_input& i)
  {
    const bool cmp = isf_is_comparison_sampler(i.sampler);
    if(i.dimensions == 3)
      return {"uniform sampler3D", true}; // 3D shadow samplers not commonly used
    if(i.is_array)
      return {cmp ? "uniform sampler2DArrayShadow" : "uniform sampler2DArray", true};
    return {cmp ? "uniform sampler2DShadow" : "uniform sampler2D", true};
  }
  return_type operator()(const cubemap_input& c)
  {
    return {isf_is_comparison_sampler(c.sampler) ? "uniform samplerCubeShadow"
                                                 : "uniform samplerCube",
            true};
  }
  return_type operator()(const audio_input&) { return {"uniform sampler2D", true}; }
  return_type operator()(const audioFFT_input&) { return {"uniform sampler2D", true}; }
  return_type operator()(const audioHist_input&) { return {"uniform sampler2D", true}; }
  return_type operator()(const storage_input&) { return {"buffer", true}; }
  return_type operator()(const uniform_input&) { return {"uniform", true}; }
  return_type operator()(const texture_input& i)
  {
    const bool cmp = isf_is_comparison_sampler(i.sampler);
    if(i.dimensions == 3)
      return {"uniform sampler3D", true};
    if(i.cube)
      return {cmp ? "uniform samplerCubeShadow" : "uniform samplerCube", true};
    if(i.is_array)
      return {cmp ? "uniform sampler2DArrayShadow" : "uniform sampler2DArray", true};
    return {cmp ? "uniform sampler2DShadow" : "uniform sampler2D", true};
  }
  return_type operator()(const csf_image_input& i)
  {
    if(i.isCube())
      return {"uniform imageCube", true};
    if(i.is3D())
      return {"uniform image3D", true};
    if(i.is_array)
      return {"uniform image2DArray", true};
    return {"uniform image2D", true};
  }
  return_type operator()(const geometry_input&) { return {"buffer", true}; }
};

// ISF v1 declares persistence at the top level: "PERSISTENT_BUFFERS" is an
// array of buffer names, or an object mapping each name to
// { "WIDTH", "HEIGHT", "FLOAT" }. A pass renders into a buffer by naming it as
// its TARGET, so the v2 equivalent is PERSISTENT: true on those passes, with
// the buffer's size and format where the pass does not set its own.
static void upgrade_v1_persistent_buffers(descriptor& d, const sajson::value& v)
{
  const auto apply = [&](const std::string& name, const sajson::value* buffer) {
    bool targeted = false;
    for(pass& p : d.passes)
    {
      if(p.target != name)
        continue;
      targeted = true;
      p.persistent = true;
      if(!buffer)
        continue;
      if(p.width_expression.empty())
        if(auto k = buffer->find_object_key_insensitive(sajson::literal("WIDTH"));
           k != buffer->get_length())
          get_size_expression(buffer->get_object_value(k), p.width_expression);
      if(p.height_expression.empty())
        if(auto k = buffer->find_object_key_insensitive(sajson::literal("HEIGHT"));
           k != buffer->get_length())
          get_size_expression(buffer->get_object_value(k), p.height_expression);
      if(auto k = buffer->find_object_key_insensitive(sajson::literal("FLOAT"));
         k != buffer->get_length())
      {
        const auto f = buffer->get_object_value(k);
        p.float_storage |= f.get_type() == sajson::TYPE_TRUE
                           || (f.get_type() == sajson::TYPE_INTEGER
                               && f.get_integer_value() != 0)
                           || (f.get_type() == sajson::TYPE_DOUBLE
                               && f.get_double_value() != 0.);
      }
    }
    if(!targeted)
      fprintf(
          stderr,
          "[isf] PERSISTENT_BUFFERS: \"%s\" is the TARGET of no pass, ignored\n",
          name.c_str());
  };

  if(v.get_type() == sajson::TYPE_ARRAY)
  {
    for(std::size_t i = 0, n = v.get_length(); i < n; i++)
    {
      std::string name;
      if(get_str(v.get_array_element(i), name) && !name.empty())
        apply(name, nullptr);
    }
  }
  else if(v.get_type() == sajson::TYPE_OBJECT)
  {
    for(std::size_t i = 0, n = v.get_length(); i < n; i++)
    {
      const auto buffer = v.get_object_value(i);
      apply(
          v.get_object_key(i).as_string(),
          buffer.get_type() == sajson::TYPE_OBJECT ? &buffer : nullptr);
    }
  }
}

// Which mode the header is read for: the ray tracing root keys exist in one.
enum class header_mode
{
  from_header, // RAW_RAYTRACE_PIPELINE when the header's MODE says so
  raytrace,
  compute, // a compute shader: ray queries may read an acceleration structure
  other
};
static std::pair<int, descriptor>
parse_header(std::string_view source, header_mode mode);

std::pair<int, descriptor> parser::parse_isf_header(std::string_view source)
{
  return parse_header(source, header_mode::from_header);
}

static std::pair<int, descriptor>
parse_header(std::string_view source, header_mode mode)
{
  using namespace std::literals;
  const auto [start, end] = find_isf_header(source);
  if(start == std::string::npos)
    throw invalid_file{"Missing start comment"};
  if(end == std::string::npos)
    throw invalid_file{"Unfinished comment"};

  // First comes the json part
  std::string json = relax_isf_json(source.substr(start + 2, end - start - 2));
  auto doc = sajson::parse(
      sajson::dynamic_allocation(), sajson::mutable_string_view(json.size(), json.data()));
  if(!doc.is_valid())
  {
    std::stringstream err;
    err << "JSON error: '" << doc.get_error_message() << "' at L" << doc.get_error_line()
        << ":" << doc.get_error_column();
    throw invalid_file{err.str()};
  }

  // Read the parameters
  auto root = doc.get_root();
  if(root.get_type() != sajson::TYPE_OBJECT)
    throw invalid_file{"Not a JSON object"};

  const bool raytrace = mode == header_mode::raytrace
                        || (mode == header_mode::from_header
                            && header_mode_is_raytrace(root));

  descriptor d;
  struct warnings_scope
  {
    std::vector<std::string>* previous;
    ~warnings_scope() { t_header_warnings = previous; }
  } warnings{std::exchange(t_header_warnings, &d.warnings)};
  for(std::size_t i = 0; i < root.get_length(); i++)
  {
    std::string key = root.get_object_key(i).as_string();
    for(char& c : key)
      c = toupper((unsigned char)c);

    const root_fun* fun = nullptr;
    if(auto it = root_parse.find(key); it != root_parse.end())
      fun = &it->second;
    else if(raytrace)
      if(auto rt = raytrace_root_parse.find(key); rt != raytrace_root_parse.end())
        fun = &rt->second;
    // The ray tracing header is the strict one: its sections refuse a key
    // they do not know, and so does its root, as far as a header that other
    // tools also read allows.
    if(raytrace)
    {
      const auto type = root.get_object_value(i).get_type();
      if((key == "SCENE_GEOMETRY" || key == "SCENE_EMITTERS")
         && type != sajson::TYPE_TRUE && type != sajson::TYPE_FALSE)
        throw invalid_file{"\"" + key + "\" must be true or false."};
      if(key == "EXECUTION_MODEL")
        raytrace_check_execution_model(root.get_object_value(i));
      if(raytrace_raster_root_keys.contains(std::string_view{key}))
        throw invalid_file{
            key + " describes how a raster pipeline draws, and does nothing in a "
                  "RAW_RAYTRACE_PIPELINE. Remove it."};
      if(key == "PASSES" || key == "DISPATCH")
        throw invalid_file{
            key + " describes the passes of an ISF or compute shader, and does "
                  "nothing in a RAW_RAYTRACE_PIPELINE, which traces once per "
                  "invocation of its EXECUTION_MODEL. Remove it."};
      if(!fun && !plain_root_keys.contains(std::string_view{key}))
        header_warning(
            "\"" + root.get_object_key(i).as_string()
            + "\" is not a key of a RAW_RAYTRACE_PIPELINE header and is ignored");
    }
    if(fun)
    {
      t_failed_entry.clear();
      try
      {
        (*fun)(d, root.get_object_value(i));
      }
      catch(const invalid_file& e)
      {
        // Name the INPUTS / RESOURCES entry the error is about, unless the
        // message already does.
        const std::string what = e.what();
        std::string entry = std::exchange(t_failed_entry, {});
        const auto quoted = entry.find('"');
        if(entry.empty() || what.starts_with(entry.substr(0, entry.find('[')) + "[")
           || (quoted != std::string::npos
               && what.find(entry.substr(quoted)) != std::string::npos))
          throw;
        throw invalid_file{entry + ": " + what};
      }
    }
  }

  // A compute shader declares its controls and resources in RESOURCES.
  // INPUTS is still read, with its ISF meaning (shader board C07).
  if(d.mode == descriptor::CSF)
    if(auto k = root.find_object_key_insensitive(sajson::literal("INPUTS"));
       k != root.get_length()
       && root.get_object_value(k).get_type() == sajson::TYPE_ARRAY
       && root.get_object_value(k).get_length() > 0)
      header_warning(
          "INPUTS is deprecated in a COMPUTE_SHADER: declare its entries in "
          "RESOURCES, where \"image\" is a storage image and \"texture\" a "
          "sampled one");

  // After the loop: PASSES may come after PERSISTENT_BUFFERS in the object.
  if(auto k = root.find_object_key_insensitive(sajson::literal("PERSISTENT_BUFFERS"));
     k != root.get_length())
    upgrade_v1_persistent_buffers(d, root.get_object_value(k));

  if(d.layer.enabled()
     && boost::algorithm::ifind_first(source, "\"RAW_RASTER_PIPELINE\"").empty())
    throw invalid_file{"LAYER is only supported by RAW_RASTER_PIPELINE shaders"};

  // A ray tracing pipeline traces an acceleration structure, a compute
  // shader reads one through ray queries; fragment shaders do not yet.
  // A header read on its own (the library browser) is a compute shader's
  // when its MODE or its passes say so.
  const bool compute
      = mode == header_mode::compute
        || (mode == header_mode::from_header
            && (d.mode == descriptor::CSF || header_mode_is(root, "COMPUTE_SHADER")));
  if(!d.raytrace.acceleration_structures.empty() && !raytrace && !compute)
    throw invalid_file{
        "AUXILIARY \"" + d.raytrace.acceleration_structures.front().name
        + "\": acceleration_structure is only supported by RAW_RAYTRACE_PIPELINE "
          "and compute shaders"};
  // A structure of boxes is built from the BOXES of the hit groups, which
  // only a ray tracing pipeline has.
  if(compute && !raytrace)
    for(const auto& as : d.raytrace.acceleration_structures)
      if(as.boxes_only)
        throw invalid_file{
            "AUXILIARY \"" + as.name
            + "\": CONTENT \"boxes\" is only supported by RAW_RAYTRACE_PIPELINE "
              "shaders; the acceleration structure of a compute shader holds "
              "geometry."};

  // The launch size of each trace of a ray tracing pipeline.
  if(!raytrace
     && (!d.execution_model.launch_sizes.empty()
         || d.execution_model.launch_sizes_malformed))
    d.warnings.push_back(
        "EXECUTION_MODEL \"LAUNCH_SIZES\" is only implemented for "
        "RAW_RAYTRACE_PIPELINE shaders and is ignored");

  // The helpers are generated for the stages of a ray tracing pipeline.
  if(d.scene_geometry && !raytrace)
  {
    d.scene_geometry = false;
    d.warnings.push_back(
        "\"SCENE_GEOMETRY\" at the root of the header is for RAW_RAYTRACE_PIPELINE "
        "shaders and is ignored. A compute shader sets it on the geometry input "
        "that is the scene");
  }
  // The emitter helpers read the scene's vertices through the others.
  if(d.scene_emitters && !d.scene_geometry)
  {
    if(raytrace)
      throw invalid_file{
          "\"SCENE_EMITTERS\": true needs \"SCENE_GEOMETRY\": true: the emitter "
          "tables refer to the scene's draws and vertices"};
    d.scene_emitters = false;
    d.warnings.push_back(
        "\"SCENE_EMITTERS\" is only implemented for RAW_RAYTRACE_PIPELINE shaders "
        "and is ignored");
  }

  // Sampler keys QRhiSampler has no setting for: kept, and warned about
  // (shader board U36).
  {
    auto warn_sampler = [&d](const std::string& who, const sampler_config& s) {
      auto warn = [&](const std::string& key) {
        d.warnings.push_back(
            "\"" + who + "\": " + key
            + " is not supported by the renderer (QRhi has no such sampler "
              "setting) and is ignored");
      };
      if(s.anisotropy)
        warn("ANISOTROPY");
      if(!s.border_color.empty())
        warn("BORDER_COLOR");
      if(s.lod_bias)
        warn("LOD_BIAS");
      if(s.min_lod)
        warn("MIN_LOD");
      if(s.max_lod)
        warn("MAX_LOD");
      for(const std::string* w : {&s.wrap, &s.wrap_s, &s.wrap_t, &s.wrap_r})
      {
        std::string v = *w;
        for(char& c : v)
          c = (char)std::tolower((unsigned char)c);
        if(v == "mirror_once" || v == "mirror-once" || v == "mirror_clamp_to_edge")
        {
          warn("WRAP " + *w);
          break;
        }
      }
    };
    for(const auto& in : d.inputs)
    {
      if(auto* img = ossia::get_if<image_input>(&in.data))
        warn_sampler(in.name, img->sampler);
      else if(auto* cube = ossia::get_if<cubemap_input>(&in.data))
        warn_sampler(in.name, cube->sampler);
      else if(auto* tex = ossia::get_if<texture_input>(&in.data))
        warn_sampler(in.name, tex->sampler);
      else if(auto* geo = ossia::get_if<geometry_input>(&in.data))
        for(const auto& t : geo->auxiliary_textures)
          warn_sampler(in.name + "." + t.name, t.sampler);
    }
    for(const auto& t : d.auxiliary_textures)
      warn_sampler(t.name, t.sampler);
    for(const auto& w : d.warnings)
      fprintf(stderr, "[isf] %s\n", w.c_str());
  }

  bool composite = d.composite != composite_mode::unspecified;
  for(const auto& out : d.outputs)
    composite |= out.composite != composite_mode::unspecified;
  for(const auto& in : d.inputs)
    if(auto* img = ossia::get_if<csf_image_input>(&in.data))
      composite |= img->composite != composite_mode::unspecified;
  bool blend = declares_blend(d.default_state);
  for(const auto& pass : d.passes)
    blend |= declares_blend(pass.override_state);
  if(composite && blend)
    fprintf(
        stderr, "[isf] COMPOSITE is ignored: PIPELINE_STATE.BLEND / "
                "BLEND_PER_ATTACHMENT is declared and wins\n");
  return {end, std::move(d)};
}

static ossia::flat_set<std::string>
extract_glsl_function_definitions(std::string_view str)
{
  struct glsl_parse_context context;

  glsl_parse_context_init(&context);

  // :upside-down-face:
  ossia::flat_set<std::string> defs;
  bool error = glsl_parse_string(&context, str.data());
  if(!error && context.root
     && context.root->code == (int)glsl_tokentype::TRANSLATION_UNIT)
  {
    for(int trans_i = 0; trans_i < context.root->child_count; trans_i++)
    {
      if(context.root->children[trans_i]->code
         == (int)glsl_tokentype::FUNCTION_DEFINITION)
      {
        auto fdef = context.root->children[trans_i];
        for(int fdef_i = 0; fdef_i < fdef->child_count; fdef_i++)
        {
          if(fdef->children[fdef_i]->code == (int)glsl_tokentype::FUNCTION_DECLARATION)
          {
            auto fdecl = fdef->children[fdef_i];
            for(int fdecl_i = 0; fdecl_i < fdecl->child_count; fdecl_i++)
            {
              if(fdecl->children[fdecl_i]->code == (int)glsl_tokentype::FUNCTION_HEADER)
              {
                auto fhead = fdecl->children[fdecl_i];
                for(int fhead_i = 0; fhead_i < fhead->child_count; fhead_i++)
                {
                  if(fhead->children[fhead_i]->code == (int)glsl_tokentype::IDENTIFIER)
                  {
                    auto identifier = fhead->children[fhead_i];
                    defs.insert(identifier->data.str);
                    break;
                  }
                }
                break;
              }
            }
            break;
          }
        }
      }
    }
  }
  glsl_parse_context_destroy(&context);

  return defs;
}


// An input name the generated GLSL already uses, or that GLSL reserves, made a
// shader that did not compile, or one whose engine value silently replaced the
// user's (shader board U05). Such a name is refused, never renamed: the author
// reads the name back in their own code.
//
// Why `n` cannot be a name of the generated code, null when it can.
static const char* reserved_name_reason(std::string_view n)
{
  static const ossia::flat_set<std::string_view> glsl_reserved{
      // GLSL 4.60 keywords
      "const", "uniform", "buffer", "shared", "attribute", "varying", "coherent",
      "volatile", "restrict", "readonly", "writeonly", "atomic_uint", "layout",
      "centroid", "flat", "smooth", "noperspective", "patch", "sample", "invariant",
      "precise", "break", "continue", "do", "for", "while", "switch", "case", "default",
      "if", "else", "subroutine", "in", "out", "inout", "int", "void", "bool", "true",
      "false", "float", "double", "discard", "return", "uint", "lowp", "mediump", "highp",
      "precision", "struct",
      // reserved for future use
      "common", "partition", "active", "asm", "class", "union", "enum", "typedef",
      "template", "this", "resource", "goto", "inline", "noinline", "public", "static",
      "extern", "external", "interface", "long", "short", "half", "fixed", "unsigned",
      "superp", "input", "output", "filter", "sizeof", "cast", "namespace", "using"};
  // Built-in uniforms and macros of the generated preludes.
  static const ossia::flat_set<std::string_view> engine_names{
      "TIME", "TIMEDELTA", "PROGRESS", "SAMPLERATE", "PASSINDEX", "FRAMEINDEX",
      "ITERATIONINDEX",
      "RENDERSIZE", "DATE", "MSAA_SAMPLES", "NUM_VIEWS", "VIEW_INDEX", "LAYER_INDEX",
      "MODEL_MATRIX", "VIEW_MATRIX", "PROJECTION_MATRIX", "VIEWPROJECTION_MATRIX",
      "CAMERA_POSITION", "PRIMITIVE_ID", "BARYCENTRIC", "TEX_DIMENSIONS",
      "TEX_DIMENSIONS_2D", "TEX_DIMENSIONS_3D", "LAYER_TEXEL", "main"};
  // vec4, dmat2x3, usampler2DArray, image3D, textureCube, subpassInputMS...
  const auto glsl_type = [](std::string_view n) -> bool {
    // Keep the alternatives separate so CTRE stays within MSVC's template depth.
    return ctre::match<"[iubd]?vec[234]|d?mat[234](x[234])?">(n)
           || ctre::match<
               "[iu]?(sampler|image|texture)(1D|2D|3D|Cube|2DRect|Buffer|2DMS)(Array)?(Shadow)?">(n)
           || ctre::match<"samplerShadow|sampler|[iu]?subpassInput(MS)?">(n);
  };

  // The name is pasted into declarations as it is.
  if(!is_glsl_identifier(n))
    return "not a GLSL identifier";
  if(glsl_reserved.contains(n) || glsl_type(n))
    return "a GLSL reserved word";
  if(n.starts_with("gl_"))
    return "reserved by GLSL (gl_ prefix)";
  if(n.find("__") != std::string_view::npos)
    return "reserved by GLSL (two consecutive underscores)";
  if(n.starts_with("isf_") || n.starts_with("ISF_") || n.starts_with("IMG_"))
    return "reserved for the generated code (isf_ / ISF_ / IMG_ prefix)";
  if(engine_names.contains(n))
    return "a built-in name of the generated code";
  return nullptr;
}

static void check_input_names(const descriptor& d)
{
  ossia::flat_set<std::string_view> seen;
  for(const auto& in : d.inputs)
  {
    const std::string_view n = in.name;
    const char* why = reserved_name_reason(n);
    if(!why && !seen.insert(n).second)
      why = "declared twice (or the name of a control the engine adds)";
    if(why)
      throw invalid_file{
          "input \"" + in.name + "\": the name is " + why + "; rename it."};
  }
}

void parser::parse_geometry_filter()
{
  using namespace std::literals;

  auto [end, desc] = parse_header(m_source_geometry_filter, header_mode::other);
  default_image_visibility(desc, "fragment");
  m_desc = std::move(desc);
  check_input_names(m_desc);

  std::string& geomWithoutISF = m_source_geometry_filter;
  geomWithoutISF.erase(0, end + 2);

  // There is always one pass at least
  if(m_desc.passes.empty())
  {
    m_desc.passes.push_back(isf::pass{});
  }

  boost::algorithm::trim(geomWithoutISF);
  auto funcs = extract_glsl_function_definitions("\n" + geomWithoutISF + "\n");
  // Technically not necessary but will save us in case there's
  // a parser bug in glsl_parser.c (of which there are many) and we just
  // want to have *one* geometry filter
  funcs.insert("process_vertex");

  boost::algorithm::replace_all(geomWithoutISF, "this_filter", "filter_%node%");

  for(auto& func : funcs)
    boost::algorithm::replace_all(geomWithoutISF, func, func + "_%node%");

  std::string filter_ubo;
  if(!m_desc.inputs.empty())
  {
    std::string globalvars;
    filter_ubo += "layout(std140, binding = %next%) uniform filter_%node%_t {\n";
    for(const isf::input& val : m_desc.inputs)
    {
      auto [type, isSampler] = ossia::visit(create_val_visitor_450{}, val.data);

      {
        filter_ubo += "  ";
        filter_ubo += type;
        filter_ubo += ' ';
        filter_ubo += val.name;
        filter_ubo += ";\n";

        // // See comment above regarding little dance to make spirv-cross happy
        // globalvars += type;
        // globalvars += ' ';
        // globalvars += val.name;
        // globalvars += " = filter_%node%.";
        // globalvars += val.name;
        // globalvars += ";\n";
      }
    }

    filter_ubo += "} filter_%node%;\n";
    filter_ubo += "\n";
    // filter_ubo += globalvars;
    // filter_ubo += "\n";
  }
  m_geometry_filter = filter_ubo + geomWithoutISF + "\n";
}

// --- GLSL helpers for graphics-visible storage resources ----------------
//
// Derive GLSL image/sampler prefix from a format string.
// Unsigned integer formats (R32UI, RGBA16UI, ...) → "u"
// Signed integer formats (R32I, RGBA16I, ...) → "i"
// Float/unorm formats (R32F, RGBA8, ...) → ""
static std::string isf_glsl_type_prefix(const std::string& format)
{
  if(format.empty())
    return "";
  std::string fmt = format;
  for(auto& c : fmt) c = (char)toupper((unsigned char)c);
  if(fmt.find("UI") != std::string::npos)
    return "u";
  if(fmt.size() >= 2 && fmt.back() == 'I' && fmt[fmt.size() - 2] != 'U')
    return "i";
  return "";
}

// Returns true when the visibility string indicates this resource should be
// declared in a graphics pipeline (vertex or fragment stage).
static bool is_graphics_visibility(std::string_view vis)
{
  return vis == "fragment" || vis == "vertex" || vis == "vertex+fragment";
}

// The stage a piece of GLSL is generated for: Every when the same text goes to
// all of them (ray tracing).
enum class stage_text
{
  Every,
  Vertex,
  Fragment
};

// Whether that stage declares a buffer of this VISIBILITY (empty: none in the
// header). A buffer the stage leaves out still takes its binding, so that the
// numbers are the same in both stages.
static bool declared_in_stage(std::string_view vis, stage_text stage)
{
  switch(stage)
  {
    case stage_text::Vertex:
      return vis != "fragment";
    case stage_text::Fragment:
      return vis != "vertex";
    case stage_text::Every:
      break;
  }
  return true;
}

// Emit GLSL `struct <name> { <fields...> };` declarations from the TYPES
// section. Must be injected BEFORE any SSBO/UBO body that references the
// struct, in BOTH vertex and fragment stages — otherwise scene shaders that
// declare e.g. `Light` and use `readonly buffer { Light entries[]; }` fail
// VS compilation when the SSBO leaks into a vertex pipeline that never
// included the struct. The compute path has its own copy of this logic at
// parse_compute_shader; this helper is shared by parse_isf and
// parse_raw_raster_pipeline.
static std::string isf_emit_types_struct(const std::vector<descriptor::type_definition>& types)
{
  if(types.empty())
    return {};

  std::string out;
  out += "// Struct definitions from TYPES section\n";
  for(const auto& type_def : types)
  {
    out += "struct " + type_def.name + " {\n";
    for(const auto& field : type_def.layout)
    {
      auto bracket = field.type.find('[');
      if(bracket != std::string::npos)
        out += "    " + field.type.substr(0, bracket) + " " + field.name
               + field.type.substr(bracket) + ";\n";
      else
        out += "    " + field.type + " " + field.name + ";\n";
    }
    out += "};\n\n";
  }
  return out;
}

static std::string isf_emit_ssbo_decl(
    int binding, std::string_view name, const storage_input& s, bool alias_prev)
{
  std::string out;
  out += "layout(binding = ";
  out += std::to_string(binding);
  out += ", std430) ";
  if(alias_prev || s.access == "read_only")
    out += "readonly ";
  else if(s.access == "write_only")
    out += "writeonly ";
  else
    out += "restrict ";
  out += "buffer ";
  out += name;
  out += "_buf {\n";
  for(const auto& field : s.layout)
  {
    auto bracket = field.type.find('[');
    if(bracket != std::string::npos)
      out += "    " + field.type.substr(0, bracket) + " " + field.name
             + field.type.substr(bracket) + ";\n";
    else
      out += "    " + field.type + " " + field.name + ";\n";
  }
  out += "} ";
  out += name;
  out += ";\n\n";
  return out;
}

static std::string isf_emit_ubo_decl(
    int binding, std::string_view name, const uniform_input& u)
{
  std::string out;
  out += "layout(binding = ";
  out += std::to_string(binding);
  out += ", std140) uniform ";
  out += name;
  out += "_t {\n";
  for(const auto& field : u.layout)
  {
    auto bracket = field.type.find('[');
    if(bracket != std::string::npos)
      out += "    " + field.type.substr(0, bracket) + " " + field.name
             + field.type.substr(bracket) + ";\n";
    else
      out += "    " + field.type + " " + field.name + ";\n";
  }
  out += "} ";
  out += name;
  out += ";\n\n";
  return out;
}

/**
 * @brief Declare a writable cube storage image, as a 2D-array VIEW on HLSL.
 *
 * Direct3D has no writable cube texture type: HLSL's UAV types stop at
 * RWTexture2DArray / RWTexture3D, there is no RWTextureCube. SPIRV-Cross does
 * not paper over that — its HLSL backend aborts the entire bake with
 *
 *     Shader baking failed: RWTextureCube does not exist in HLSL.
 *
 * so ANY shader declaring `imageCube` fails to translate for D3D11 and D3D12
 * alike, while OpenGL, Vulkan and Metal translate it fine. (Reproduced with
 * this project's own qsb 6.13 and with qsb 6.4; the message comes from
 * SPIRV-Cross's image_type_hlsl, not from fxc/dxc, so it is a code-generation
 * failure, not a driver one.)
 *
 * The fix is to declare the SAME texture through the view Direct3D can express.
 * Nothing on the runtime side has to move: Qt's D3D backends already create the
 * UAV over a QRhiTexture::CubeMap as D3D11_UAV_DIMENSION_TEXTURE2DARRAY /
 * D3D12_UAV_DIMENSION_TEXTURE2DARRAY with ArraySize 6 (qrhid3d11.cpp
 * QD3D11Texture::unorderedAccessViewForLevel, qrhid3d12.cpp
 * QD3D12ShaderResourceBindings UAV setup). The 2D-array view is what the engine
 * was binding all along; only the shader's spelling of it was untranslatable.
 *
 * This is invisible to the shader author, which is the whole point:
 *  - the ISF declaration stays `"TYPE": "image_cube"`;
 *  - imageStore / imageLoad take the same ivec3 (x, y, face) coordinate for an
 *    imageCube and for an image2DArray, so IMG_STORE_CUBE and raw builtin calls
 *    are byte-identical source on both paths;
 *  - the texture allocated is still a QRhiTexture::CubeMap, so every downstream
 *    consumer still binds it as a samplerCube.
 *
 * The one spelling that is NOT identical between the two GLSL types is
 * imageSize(): ivec2 for a cube, ivec3 for a 2D array. Author code that wants
 * the face size on every backend must write `imageSize(img).xy` — which is what
 * IMG_SIZE_CUBE() in the ISF prelude expands to, and what the corpus already
 * does. There is no way to hide that one, because GLSL has no typedef and the
 * preprocessor cannot dispatch on an argument's type.
 *
 * QSHADER_HLSL is defined by QShaderBaker for the HLSL target when per-target
 * compilation is enabled; ShaderCache::Baker enables it unconditionally
 * (setPerTargetCompilation(true)), and it is the same mechanism the prelude's
 * QSHADER_SPIRV orientation macros already rely on.
 *
 * @param head everything up to and including the type prefix, e.g.
 *             "layout(binding = 3, rgba8) writeonly uniform "
 */
static std::string
isf_emit_cube_image_decl(std::string_view head, std::string_view name)
{
  std::string out;
  out += "#if defined(QSHADER_HLSL)\n";
  out += head;
  out += "image2DArray ";
  out += name;
  out += ";\n";
  out += "#else\n";
  out += head;
  out += "imageCube ";
  out += name;
  out += ";\n";
  out += "#endif\n";
  return out;
}

static std::string isf_emit_image_decl(
    int binding, std::string_view name, const csf_image_input& img,
    bool alias_prev = false)
{
  std::string out;
  out += "layout(binding = ";
  out += std::to_string(binding);
  std::string fmt = img.format.empty() ? "rgba8" : img.format;
  boost::algorithm::to_lower(fmt);
  out += ", ";
  out += fmt;
  out += ") ";
  if(alias_prev || img.access == "read_only")
    out += "readonly ";
  else if(img.access == "write_only")
    out += "writeonly ";
  else
    out += "restrict ";
  auto prefix = isf_glsl_type_prefix(img.format);
  out += "uniform ";
  out += prefix;
  // Shape dispatch must mirror the compute-stage emit at isf_emit_compute_-
  // image_decl below: parser admits CUBEMAP / IS_ARRAY / 3D shapes; the
  // bound texture's QRhi flags must agree with the GLSL declaration, or
  // Vulkan rejects the pipeline with
  // VUID-VkGraphicsPipelineCreateInfo-layout-07990.
  // Priority: cubemap > 3D > array > 2D (matches the parser's own reject
  // table at isf.cpp:1446-1463 which forbids cube+array and array+3D).
  //
  // Cubes go through isf_emit_cube_image_decl, which declares them as a
  // 2D-array view on HLSL because Direct3D has no writable cube type — see
  // that function for why the runtime needs no matching change.
  if(img.isCube())
    return isf_emit_cube_image_decl(out, name);
  const char* shape = "image2D ";
  if(img.is3D())        shape = "image3D ";
  else if(img.is_array) shape = "image2DArray ";
  out += shape;
  out += name;
  out += ";\n";
  return out;
}

static int isf_emit_graphics_images(
    std::string& out, int binding, const std::vector<input>& inputs,
    bool (*visible)(std::string_view) = is_graphics_visibility)
{
  for(const auto& inp : inputs)
  {
    if(auto* img = ossia::get_if<csf_image_input>(&inp.data))
    {
      if(!visible(img->visibility))
        continue;
      out += isf_emit_image_decl(binding, inp.name, *img, /*alias_prev=*/false);
      binding++;
      if(img->persistent)
      {
        out += isf_emit_image_decl(
            binding, inp.name + "_prev", *img, /*alias_prev=*/true);
        binding++;
      }
    }
  }
  return binding;
}

// Emit declarations for storage_input / csf_image_input inputs for a graphics
// shader (ISF or RawRaster). Starts at `binding`, returns the next free binding.
// Also emits `name_prev` readonly declarations for persistent SSBOs.
// `stage`: the buffers its VISIBILITY keeps from that stage are left out.
static int isf_emit_graphics_storage(
    std::string& out, int binding, const std::vector<input>& inputs, stage_text stage,
    bool with_images = true,
    bool (*visible)(std::string_view) = is_graphics_visibility)
{
  for(const auto& inp : inputs)
  {
    if(auto* s = ossia::get_if<storage_input>(&inp.data))
    {
      if(!visible(s->visibility))
        continue;
      // Indirect-draw buffers don't need shader visibility.
      if(!s->buffer_usage.empty())
        continue;
      const bool declared = !s->visibility_declared || declared_in_stage(s->visibility, stage);
      if(declared)
        out += isf_emit_ssbo_decl(binding, inp.name, *s, /*alias_prev=*/false);
      binding++;
      if(s->persistent)
      {
        if(declared)
          out += isf_emit_ssbo_decl(
              binding, inp.name + "_prev", *s, /*alias_prev=*/true);
        binding++;
      }
    }
    else if(auto* img = ossia::get_if<csf_image_input>(&inp.data))
    {
      if(!with_images || !visible(img->visibility))
        continue;
      out += isf_emit_image_decl(binding, inp.name, *img, /*alias_prev=*/false);
      binding++;
      if(img->persistent)
      {
        out += isf_emit_image_decl(
            binding, inp.name + "_prev", *img, /*alias_prev=*/true);
        binding++;
      }
    }
    else if(auto* u = ossia::get_if<uniform_input>(&inp.data))
    {
      if(!visible(u->visibility))
        continue;
      if(declared_in_stage(u->visibility, stage))
        out += isf_emit_ubo_decl(binding, inp.name, *u);
      binding++;
    }
  }
  return binding;
}

// The #extension pragma must come BEFORE any declarations — emit it separately
// so it can be prepended right after #version.
static std::string isf_emit_multiview_extension(int view_count)
{
  std::string out;
  out += "#extension GL_EXT_multiview : require\n";
  // On OpenGL gl_ViewIndex bakes to GL_OVR_multiview's uint gl_ViewID_OVR; the
  // uint() bitcast survives SPIRV-Cross and makes the int() a real conversion.
  out += "#define VIEW_INDEX int(uint(gl_ViewIndex))\n";
  out += "#define NUM_VIEWS ";
  out += std::to_string(view_count);
  out += "\n";
  return out;
}

// User-declared EXTENSIONS from the descriptor. Emitted alongside the
// multiview extension, each as `#extension <name> : require`. Advanced
// effects (subgroup ops, atomic floats, ray queries, …) go through here.
// `stage` is the stage's text so far: an extension the engine already
// requires there is not required twice.
static std::string isf_emit_user_extensions(
    const std::vector<std::string>& exts, std::string_view stage = {})
{
  std::string out;
  for(const auto& e : exts)
  {
    if(e.empty())
      continue;
    const std::string line = "#extension " + e + " : require\n";
    if(stage.find(line) != std::string_view::npos || out.find(line) != std::string::npos)
      continue;
    out += line;
  }
  return out;
}

bool is_premultiplied_render_target(const input& in) noexcept
{
  if(auto* img = ossia::get_if<image_input>(&in.data))
    return img->dimensions == 2 && !img->is_array && !img->is_static;
  if(auto* tex = ossia::get_if<texture_input>(&in.data))
    return tex->dimensions == 2 && !tex->is_array && !tex->is_static && !tex->cube;
  return false;
}

static bool isf_is_ident_char(char c) noexcept
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
         || c == '_';
}

// An INPUTS "image" with ACCESS or FORMAT is a storage image (an image2D read
// with imageLoad), see the INPUTS parse. Sampling one -- the IMG_* macros,
// texture(), texelFetch() -- would fail in the GLSL compiler with "no matching
// overloaded function", which says nothing of the cause: refuse it here, by
// name, with the fix.
static void isf_refuse_sampled_storage_images(const std::string& src, const descriptor& d)
{
  static constexpr std::string_view reads[]
      = {"IMG_THIS_NORM_PIXEL", "IMG_THIS_PIXEL", "IMG_NORM_PIXEL", "IMG_PIXEL",
         "IMG_TEXEL", "IMG_NORM_PIXEL_PREMULTIPLIED", "IMG_PIXEL_PREMULTIPLIED",
         "IMG_NORM_PIXEL_LOD", "IMG_NORM_PIXEL_LOD_PREMULTIPLIED", "IMG_CUBE",
         "IMG_CUBE_LOD",
         "texture", "textureLod", "textureGrad", "textureOffset", "texelFetch",
         "textureSize", "textureProj"};
  auto ident = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '_';
  };
  for(const auto& in : d.inputs)
  {
    if(!ossia::get_if<csf_image_input>(&in.data) || in.name.empty())
      continue;
    const std::size_t n = src.size();
    for(std::size_t p = src.find('('); p != std::string::npos; p = src.find('(', p + 1))
    {
      // The function name before the parenthesis.
      std::size_t e = p;
      while(e > 0 && std::isspace((unsigned char)src[e - 1]))
        e--;
      std::size_t b = e;
      while(b > 0 && ident(src[b - 1]))
        b--;
      const std::string_view fun(src.data() + b, e - b);
      if(std::find(std::begin(reads), std::end(reads), fun) == std::end(reads))
        continue;
      // Its first argument.
      std::size_t a = p + 1;
      while(a < n && std::isspace((unsigned char)src[a]))
        a++;
      std::size_t z = a;
      while(z < n && ident(src[z]))
        z++;
      if(std::string_view(src.data() + a, z - a) != in.name)
        continue;
      throw invalid_file{
          "INPUTS \"" + in.name + "\" is a storage image because it declares ACCESS or "
          "FORMAT, and " + std::string(fun) + "() samples it. A storage image is read "
          "with IMG_LOAD(" + in.name + ", pixel) or imageLoad(" + in.name
          + ", ivec2 pixel). To sample it instead (" + std::string(fun)
          + ", IMG_NORM_PIXEL, ...), remove ACCESS and FORMAT from its INPUTS entry."};
    }
  }
}

static void isf_rewrite_straight_sampling(std::string& src, const descriptor& d)
{
  std::vector<std::string_view> names;
  for(const auto& in : d.inputs)
    if(is_premultiplied_render_target(in))
      names.push_back(in.name);
  if(names.empty())
    return;

  static constexpr std::string_view macros[]
      = {"THIS_NORM_PIXEL", "THIS_PIXEL", "NORM_PIXEL", "PIXEL", "TEXEL"};
  static constexpr std::string_view prefix = "IMG_";
  static constexpr std::string_view straight = "ISF_STRAIGHT_";

  std::string out;
  out.reserve(src.size() + 256);
  const std::size_t n = src.size();
  std::size_t copied = 0;
  for(std::size_t p = src.find(prefix); p != std::string::npos; p = src.find(prefix, p + 1))
  {
    if(p > 0 && isf_is_ident_char(src[p - 1]))
      continue;
    std::size_t e = p + prefix.size();
    while(e < n && isf_is_ident_char(src[e]))
      e++;
    const std::string_view macro(src.data() + p + prefix.size(), e - p - prefix.size());
    if(std::find(std::begin(macros), std::end(macros), macro) == std::end(macros))
      continue;
    std::size_t a = e;
    while(a < n && std::isspace((unsigned char)src[a]))
      a++;
    if(a >= n || src[a] != '(')
      continue;
    a++;
    while(a < n && std::isspace((unsigned char)src[a]))
      a++;
    std::size_t b = a;
    while(b < n && isf_is_ident_char(src[b]))
      b++;
    const std::string_view arg(src.data() + a, b - a);
    if(std::find(names.begin(), names.end(), arg) == names.end())
      continue;
    out.append(src, copied, p - copied);
    out += straight;
    copied = p + prefix.size();
  }
  if(copied == 0)
    return;
  out.append(src, copied, std::string::npos);
  src = std::move(out);
}

// A GLSL source with its comments blanked out by spaces, newlines kept: what
// the compiler reads, for the scans that decide how to wrap the source.
static std::string isf_glsl_without_comments(std::string_view src)
{
  std::string out{src};
  const std::size_t n = out.size();
  for(std::size_t i = 0; i + 1 < n; i++)
  {
    if(out[i] != '/')
      continue;
    if(out[i + 1] == '/')
    {
      for(; i < n && out[i] != '\n'; i++)
        out[i] = ' ';
    }
    else if(out[i + 1] == '*')
    {
      out[i] = out[i + 1] = ' ';
      for(i += 2; i < n; i++)
      {
        if(out[i] == '*' && i + 1 < n && out[i + 1] == '/')
        {
          out[i] = out[i + 1] = ' ';
          i++;
          break;
        }
        if(out[i] != '\n')
          out[i] = ' ';
      }
    }
  }
  return out;
}

// Where `name` occurs in `code` as a whole identifier, from `from`; npos if
// it does not.
static std::size_t
isf_glsl_find_identifier(std::string_view code, std::string_view name, std::size_t from = 0)
{
  for(std::size_t p = code.find(name, from); p != std::string_view::npos;
      p = code.find(name, p + 1))
  {
    const std::size_t e = p + name.size();
    if((p == 0 || !isf_is_ident_char(code[p - 1]))
       && (e == code.size() || !isf_is_ident_char(code[e])))
      return p;
  }
  return std::string_view::npos;
}

// True when `code` calls the function `name`.
static bool isf_glsl_calls(std::string_view code, std::string_view name)
{
  for(std::size_t p = isf_glsl_find_identifier(code, name); p != std::string_view::npos;
      p = isf_glsl_find_identifier(code, name, p + 1))
  {
    std::size_t a = p + name.size();
    while(a < code.size() && std::isspace((unsigned char)code[a]))
      a++;
    if(a < code.size() && code[a] == '(')
      return true;
  }
  return false;
}

// Locations one varying of a GLSL type takes.
static int isf_glsl_type_slots(std::string_view type) noexcept
{
  if(type.starts_with("dmat") || type.starts_with("mat"))
  {
    // matN and matCxR take one location per column, twice for doubles with
    // three or four rows.
    const bool dbl = type.front() == 'd';
    const auto dims = type.substr(dbl ? 4 : 3);
    if(dims.empty())
      return 1;
    const int cols = dims[0] - '0';
    const int rows = dims.size() >= 3 ? dims[2] - '0' : cols;
    return std::max(1, cols) * (dbl && rows > 2 ? 2 : 1);
  }
  if(type == "dvec3" || type == "dvec4")
    return 2;
  return 1;
}

// The locations taken by `[qualifiers] type name [N] (, name [N])*`: a
// varying declaration, or an interface block member.
static int isf_glsl_declaration_slots(std::string_view decl)
{
  static constexpr std::string_view qualifiers[]
      = {"in", "out", "varying", "flat", "smooth", "noperspective", "centroid",
         "sample", "patch", "highp", "mediump", "lowp", "invariant", "precise"};
  const auto is_qualifier = [](std::string_view w) {
    return std::find(std::begin(qualifiers), std::end(qualifiers), w)
           != std::end(qualifiers);
  };
  std::vector<std::string_view> words;
  std::vector<int> counts;
  for(std::size_t a = 0; a < decl.size();)
  {
    if(isf_is_ident_char(decl[a]))
    {
      std::size_t b = a;
      while(b < decl.size() && isf_is_ident_char(decl[b]))
        b++;
      words.push_back(decl.substr(a, b - a));
      counts.push_back(1);
      a = b;
    }
    else if(decl[a] == '[' && !counts.empty())
    {
      // The array size belongs to the name before it.
      std::size_t b = a + 1;
      while(b < decl.size() && std::isspace((unsigned char)decl[b]))
        b++;
      int n = 1;
      std::from_chars(decl.data() + b, decl.data() + decl.size(), n);
      counts.back() *= std::max(1, n);
      while(a < decl.size() && decl[a] != ']')
        a++;
    }
    else
      a++;
  }
  std::size_t t = 0;
  while(t < words.size() && is_qualifier(words[t]))
    t++;
  int slots = 0;
  if(t < words.size())
  {
    const int per = isf_glsl_type_slots(words[t]);
    for(std::size_t n = t + 1; n < words.size(); n++)
      if(!is_qualifier(words[n]))
        slots += per * counts[t] * counts[n];
  }
  return slots;
}

// The locations taken by the interface block whose `{` is at `brace` in
// `code`: its members, times its instance array size. `end` is set to the
// `;` closing the declaration; npos when it is not closed.
static int isf_glsl_block_slots(std::string_view code, std::size_t brace, std::size_t& end)
{
  end = std::string_view::npos;
  std::size_t close = brace + 1;
  for(int d = 1; close < code.size(); close++)
  {
    if(code[close] == '{')
      d++;
    else if(code[close] == '}' && --d == 0)
      break;
  }
  if(close >= code.size())
    return 0;
  end = code.find(';', close);
  if(end == std::string_view::npos)
    return 0;
  int members = 0;
  const std::string_view body = code.substr(brace + 1, close - brace - 1);
  for(std::size_t m = 0; m < body.size();)
  {
    std::size_t me = body.find(';', m);
    if(me == std::string_view::npos)
      me = body.size();
    members += isf_glsl_declaration_slots(body.substr(m, me - m));
    m = me + 1;
  }
  // An instance array repeats the block: `} v[3];`.
  int instances = 1;
  const std::string_view tail = code.substr(close + 1, end - close - 1);
  if(const auto lb = tail.find('['); lb != std::string_view::npos)
  {
    std::size_t c = lb + 1;
    while(c < tail.size() && std::isspace((unsigned char)tail[c]))
      c++;
    int n = 1;
    std::from_chars(tail.data() + c, tail.data() + tail.size(), n);
    instances = std::max(1, n);
  }
  return members * instances;
}

// One past the last location a `layout(location = N)` declaration of `code`
// takes (N plus the locations of its type, of every member for a block); 0
// if there is none.
static int isf_glsl_location_end(std::string_view code)
{
  int max = 0;
  for(std::size_t p = isf_glsl_find_identifier(code, "location");
      p != std::string_view::npos;
      p = isf_glsl_find_identifier(code, "location", p + 1))
  {
    std::size_t a = p + 8;
    while(a < code.size() && std::isspace((unsigned char)code[a]))
      a++;
    if(a >= code.size() || code[a] != '=')
      continue;
    a++;
    while(a < code.size() && std::isspace((unsigned char)code[a]))
      a++;
    int v = 0;
    const auto [ptr, ec] = std::from_chars(code.data() + a, code.data() + code.size(), v);
    if(ec != std::errc{})
      continue;
    // The declaration after the layout qualifier.
    int slots = 1;
    const std::size_t paren = code.find(')', a);
    if(paren != std::string_view::npos)
    {
      const std::size_t semi = code.find(';', paren);
      const std::size_t brace = code.find('{', paren);
      if(brace != std::string_view::npos && (semi == std::string_view::npos || brace < semi))
      {
        std::size_t end{};
        slots = isf_glsl_block_slots(code, brace, end);
      }
      else if(semi != std::string_view::npos)
        slots = isf_glsl_declaration_slots(code.substr(paren + 1, semi - paren - 1));
    }
    max = std::max(max, v + std::max(1, slots));
  }
  return max;
}

// The locations taken by the top-level `keyword` declarations of `code` that
// have no layout qualifier: the varyings the shader compiler numbers itself.
static int isf_glsl_unqualified_slots(
    std::string_view code, std::initializer_list<std::string_view> keywords)
{
  const auto is_keyword = [&](std::string_view w) {
    return std::find(keywords.begin(), keywords.end(), w) != keywords.end();
  };

  int slots = 0;
  int depth = 0;
  std::size_t statement = 0;
  for(std::size_t i = 0; i < code.size();)
  {
    const char c = code[i];
    if(c == '{' || c == '(')
    {
      depth++;
      i++;
      continue;
    }
    if(c == '}' || c == ')')
    {
      depth = std::max(0, depth - 1);
      if(c == '}' && depth == 0)
        statement = i + 1;
      i++;
      continue;
    }
    if(c == ';' || c == '#')
    {
      if(c == '#')
        while(i < code.size() && code[i] != '\n')
          i++;
      if(depth == 0)
        statement = i + 1;
      i++;
      continue;
    }
    if(!isf_is_ident_char(c) || (i > 0 && isf_is_ident_char(code[i - 1])))
    {
      i++;
      continue;
    }
    std::size_t e = i;
    while(e < code.size() && isf_is_ident_char(code[e]))
      e++;
    const std::string_view word = code.substr(i, e - i);
    if(depth != 0 || !is_keyword(word)
       || isf_glsl_find_identifier(code.substr(statement, i - statement), "layout")
              != std::string_view::npos)
    {
      i = e;
      continue;
    }

    // `keyword [qualifiers] type name [N] (, name [N])* ;`, or an interface
    // block: `keyword Block { member; ... } [instance [N]] ;`.
    const std::size_t semi = code.find(';', e);
    const std::size_t brace = code.find('{', e);
    if(brace != std::string_view::npos && (semi == std::string_view::npos || brace < semi))
    {
      std::size_t end{};
      slots += isf_glsl_block_slots(code, brace, end);
      if(end == std::string_view::npos)
        break;
      i = end + 1;
      statement = i;
      continue;
    }
    const std::size_t end = semi;
    if(end == std::string_view::npos)
      break;
    slots += isf_glsl_declaration_slots(code.substr(e, end - e));
    i = end + 1;
    statement = i;
  }
  return slots;
}

// True when `code` assigns to `name` or one of its components.
static bool isf_glsl_writes(std::string_view code, std::string_view name)
{
  for(std::size_t p = isf_glsl_find_identifier(code, name); p != std::string_view::npos;
      p = isf_glsl_find_identifier(code, name, p + 1))
  {
    // Skip a swizzle or an index: name.xy, name[0].
    std::size_t a = p + name.size();
    for(;;)
    {
      while(a < code.size() && std::isspace((unsigned char)code[a]))
        a++;
      if(a < code.size() && code[a] == '.')
      {
        a++;
        while(a < code.size() && isf_is_ident_char(code[a]))
          a++;
      }
      else if(a < code.size() && code[a] == '[')
      {
        int depth = 0;
        for(; a < code.size(); a++)
        {
          if(code[a] == '[')
            depth++;
          else if(code[a] == ']' && --depth == 0)
          {
            a++;
            break;
          }
        }
      }
      else
        break;
    }
    if(a >= code.size())
      continue;
    const char c = code[a];
    const char n = a + 1 < code.size() ? code[a + 1] : '\0';
    if(c == '=' && n != '=')
      return true;
    if((c == '+' || c == '-') && n == c)
      return true;
    if(std::string_view{"+-*/%&|^"}.find(c) != std::string_view::npos && n == '=')
      return true;
    // ++name / --name, and the name passed as an out argument is not seen.
    if(p >= 2 && (code.substr(p - 2, 2) == "++" || code.substr(p - 2, 2) == "--"))
      return true;
  }
  return false;
}

void parser::parse_isf()
{
  using namespace std::literals;

  auto [end, desc] = parse_header(m_sourceFragment, header_mode::other);
  default_image_visibility(desc, "fragment");
  m_desc = std::move(desc);
  check_input_names(m_desc);

  std::string& fragWithoutISF = m_sourceFragment;
  fragWithoutISF.erase(0, end + 2);

  boost::replace_all(fragWithoutISF, "gl_FragCoord", "isf_FragCoord");

  // There is always one pass at least
  if(m_desc.passes.empty())
  {
    m_desc.passes.push_back(isf::pass{});
  }

  // Fragment-mode ISF cannot drive PASSES that target a 3D / Z-sliced
  // OUTPUT: that requires per-Z-slice color attachments / 3D image
  // storage plumbing through the pass-target allocator and the
  // beginPass site, which the RenderedISFNode renderer does not yet
  // wire end-to-end. Authors should use a CSF compute shader
  // (EXECUTION_MODEL: 3D_IMAGE) for true volumetric writes; refusing
  // to load here is loud and prevents a silent 2D downgrade that
  // would make every imageStore / fragment write target the wrong
  // memory.
  for(const auto& pass : m_desc.passes)
  {
    bool target_is_3d = false;
    for(const auto& out : m_desc.outputs)
    {
      if(out.name == pass.target && out.depth > 1)
      {
        target_is_3d = true;
        break;
      }
    }
    if(!pass.z_expression.empty() || target_is_3d)
    {
      throw invalid_file{
          "fragment-mode ISF with PASSES targeting Z / 3D OUTPUTS is not "
          "yet supported in this engine — use CSF compute "
          "(EXECUTION_MODEL: 3D_IMAGE) for volumetric writes."};
    }
  }

  if(passes_draw_layers(m_desc))
  {
    const auto& out = m_desc.outputs[0];
    for(std::size_t i = 0; i < m_desc.passes.size(); i++)
      if(m_desc.passes[i].layer >= out.layers)
        throw invalid_file{
            "PASSES[" + std::to_string(i) + "] LAYER "
            + std::to_string(m_desc.passes[i].layer) + ": \"" + out.name + "\" has "
            + std::to_string(out.layers) + " LAYERS."};
  }
  else if(m_desc.passes.size() > 1)
  {
    for(const auto& out : m_desc.outputs)
      if(out.layers > 1)
      {
        m_desc.warnings.push_back(
            "OUTPUTS \"" + out.name
            + "\" is not drawn: with several PASSES, LAYERS needs one colour OUTPUT "
              "that every pass draws into, without PERSISTENT, WIDTH or HEIGHT.");
        fprintf(stderr, "[isf] %s\n", m_desc.warnings.back().c_str());
      }
  }

  // The classic renderers draw their fullscreen mesh: a draw count was parsed
  // and silently ignored, 64 requested points drawing 4 (shader board F16).
  {
    auto refuse_counts = [](const pipeline_state& ps, const std::string& where) {
      const char* key = (ps.vertex_count || !ps.vertex_count_expression.empty())
                            ? "VERTEX_COUNT"
                        : (ps.instance_count || !ps.instance_count_expression.empty())
                            ? "INSTANCE_COUNT"
                            : nullptr;
      if(key)
        throw invalid_file{
            where + "PIPELINE_STATE " + key
            + " is not drawn by classic ISF, which always draws its fullscreen "
              "mesh. Use RAW_RASTER_PIPELINE (or VERTEX_SHADER_ART) to choose the "
              "draw counts."};
    };
    refuse_counts(m_desc.default_state, "");
    for(std::size_t i = 0; i < m_desc.passes.size(); i++)
      refuse_counts(m_desc.passes[i].override_state, "PASSES[" + std::to_string(i) + "] ");
  }

  // The classic renderers allocate every OUTPUT as a 2D (or layered) target:
  // a volume, cubemap or GENERATE_MIPS output was accepted, whether a pass
  // targets it or not, and drawn as a plain 2D image (shader board F15).
  // Rejected until they implement them; RAW_RASTER_PIPELINE does.
  for(const auto& out : m_desc.outputs)
  {
    const char* what = out.depth > 1 ? "a 3D (DEPTH > 1)"
                       : out.is_cubemap ? "a CUBEMAP"
                       : out.generate_mips ? "a GENERATE_MIPS"
                                           : nullptr;
    if(what)
      throw invalid_file{
          "OUTPUTS \"" + out.name + "\" is " + what
          + " output, which classic ISF does not render. Use RAW_RASTER_PIPELINE "
            "(or a CSF for volumes)."};
  }

  auto& d = m_desc;

  // We start from empty strings.

  bool simpleVS = false;
  m_vertex.clear();
  m_fragment.clear();

  // How the shader's own vertex code is wrapped, decided on what the compiler
  // reads: a mention in a comment is no call.
  //  - one calling isf_vertShaderInit gets the quad prelude and works in
  //    OpenGL's clip space, which the generated entry point maps to the
  //    backend's after the shader's main;
  //  - one that also multiplies by clipSpaceCorrMatrix has done most of that
  //    mapping itself: the entry point only adds the framebuffer Y flip of
  //    Metal and D3D, which a second clipSpaceCorrMatrix would otherwise turn
  //    into a flip on Vulkan and a squeezed depth range;
  //  - one that also writes isf_FragNormCoord gets the quad position init
  //    wrote into a varying of its own, which IMG_THIS_PIXEL reads, as VVISF's
  //    per-image texture coordinates are computed in init. Its location is
  //    past every location the shader's varyings can take: the explicit ones
  //    and, after them, those the shader compiler numbers itself.
  const std::string vertexCode = isf_glsl_without_comments(m_sourceVertex);
  const bool callsVertInit = isf_glsl_calls(vertexCode, "isf_vertShaderInit");
  const bool ownsClipSpace
      = callsVertInit
        && isf_glsl_find_identifier(vertexCode, "clipSpaceCorrMatrix") != std::string::npos;
  const bool movesNormCoord
      = callsVertInit && isf_glsl_writes(vertexCode, "isf_FragNormCoord");
  int thisPixelLocation = -1;
  if(movesNormCoord)
  {
    const std::string fragmentCode = isf_glsl_without_comments(fragWithoutISF);
    thisPixelLocation
        = std::max(
              {1, isf_glsl_location_end(vertexCode), isf_glsl_location_end(fragmentCode)})
          + std::max(
              isf_glsl_unqualified_slots(vertexCode, {"out", "varying"}),
              isf_glsl_unqualified_slots(fragmentCode, {"in", "varying"}));
  }
  if(ownsClipSpace)
  {
    std::string w
        = "the vertex shader calls isf_vertShaderInit and multiplies by "
          "clipSpaceCorrMatrix: isf_vertShaderInit's quad is in OpenGL clip space "
          "and the engine maps the result to the backend's after main, so "
          "clipSpaceCorrMatrix is not needed. It is honoured: only the Metal and "
          "D3D framebuffer flip is added.";
    static std::mutex warned_mutex;
    static std::unordered_set<std::size_t> warned;
    bool first{};
    {
      std::lock_guard lock{warned_mutex};
      first = warned.insert(std::hash<std::string>{}(m_sourceVertex)).second;
    }
    if(first)
      fprintf(stderr, "[isf] %s\n", w.c_str());
    m_desc.warnings.push_back(std::move(w));
  }

  // Create the GLSL prelude
  switch(m_version)
  {
    case 450: {
      // Extensions pragma block — must come right after #version, before
      // any layout/uniform/in/out declarations.
      std::string extensions_prelude;
      if(d.multiview_count >= 2)
        extensions_prelude += isf_emit_multiview_extension(d.multiview_count);
      extensions_prelude += isf_emit_user_extensions(d.extensions, extensions_prelude);

      // Setup vertex shader
      {
        m_vertex = GLSL45.versionPrelude;
        m_vertex += extensions_prelude;

        if(m_sourceVertex.empty())
        {
          m_vertex += GLSL45.vertexPrelude;
          simpleVS = true;
        }
        else if(callsVertInit)
        {
          m_vertex += GLSL45.vertexPrelude;
          if(thisPixelLocation > 0)
            m_vertex += "layout(location = " + std::to_string(thisPixelLocation)
                        + ") out vec2 isf_ThisPixelNormCoord;\n"
                          "#define ISF_THIS_PIXEL_VARYING 1\n";
        }
      }

      {
        // Setup fragment shader
        m_fragment = GLSL45.versionPrelude;
        m_fragment += extensions_prelude;

        // LAYER_INDEX for layered / multi-layer outputs: the vertex shader writes
        // to gl_Layer and the fragment shader receives it via a flat varying.
        bool has_layered_output = (d.multiview_count >= 2);
        for(const auto& out : d.outputs)
          if(out.layers > 1)
            has_layered_output = true;
        if(has_layered_output)
        {
          m_fragment += "#define LAYER_INDEX gl_Layer\n";
        }

        if(d.outputs.empty())
        {
          m_fragment += GLSL45.fragmentPrelude;
        }
        else
        {
          // MRT: generate per-output declarations
          m_fragment += "\nlayout(location = 0) in vec2 isf_FragNormCoord;\n";
          int color_location = 0;
          for(const auto& out : d.outputs)
          {
            if(out.type == "depth")
            {
              // depth is written via gl_FragDepth; provide a #define alias
              m_fragment += "#define ";
              m_fragment += out.name;
              m_fragment += " gl_FragDepth\n";
            }
            else
            {
              m_fragment += "layout(location = ";
              m_fragment += std::to_string(color_location);
              m_fragment += ") out vec4 ";
              m_fragment += out.name;
              m_fragment += ";\n";
              // Alias the first color output as isf_FragColor for backward compat
              if(color_location == 0)
              {
                m_fragment += "#define isf_FragColor ";
                m_fragment += out.name;
                m_fragment += "\n";
              }
              color_location++;
            }
          }
        }

        // Conservative-depth qualifier on gl_FragDepth (ISF path).
        if(!d.depth_layout.empty())
        {
          std::string dl = d.depth_layout;
          for(auto& c : dl) c = (char)tolower((unsigned char)c);
          const char* q = nullptr;
          if(dl == "greater")        q = "depth_greater";
          else if(dl == "less")      q = "depth_less";
          else if(dl == "unchanged") q = "depth_unchanged";
          else if(dl == "any")       q = "depth_any";
          if(q)
          {
            m_fragment += "layout(";
            m_fragment += q;
            m_fragment += ") out float gl_FragDepth;\n";
          }
        }
      }

      // Setup the parameters UBOs
      std::string material_ubos = GLSL45.defaultUniforms;
      std::string vertex_buffers, fragment_buffers;

      // TYPES section structs must be visible in BOTH stages because SSBO
      // declarations referencing them (e.g. `Light entries[]`) are appended
      // to material_ubos, which is in turn injected into both VS and FS.
      material_ubos += isf_emit_types_struct(d.types);

      int sampler_binding = 3;

      if(!d.inputs.empty() || !d.pass_targets.empty())
      {
        std::string uniforms;
        std::string samplers;
        std::string globalvars;
        int num_uniform = 0;
        sampler_binding = isf_emit_graphics_images(samplers, 3, d.inputs);
        uniforms += "layout(std140, binding = 2) uniform material_t {\n";
        for(const isf::input& val : d.inputs)
        {
          // Storage images are declared before the samplers, storage buffers
          // after them — skip them here to avoid emitting invalid GLSL.
          if(ossia::get_if<isf::storage_input>(&val.data)
             || ossia::get_if<isf::csf_image_input>(&val.data)
             || ossia::get_if<isf::geometry_input>(&val.data)
             || ossia::get_if<isf::uniform_input>(&val.data))
            continue;

          auto [type, isSampler] = ossia::visit(create_val_visitor_450{}, val.data);

          if(isSampler)
          {
            samplers += "layout(binding = ";
            samplers += std::to_string(sampler_binding);
            samplers += ") ";
            samplers += type;
            samplers += ' ';
            samplers += val.name;
            samplers += ";\n";

            sampler_binding++;

            if(auto* img = ossia::get_if<isf::image_input>(&val.data))
            {
              if(img->depth)
              {
                samplers += "layout(binding = ";
                samplers += std::to_string(sampler_binding);
                samplers += ") uniform sampler2D ";
                samplers += val.name;
                samplers += "_depth;\n";
                sampler_binding++;
              }
            }
            else if(auto* cube = ossia::get_if<isf::cubemap_input>(&val.data))
            {
              if(cube->depth)
              {
                samplers += "layout(binding = ";
                samplers += std::to_string(sampler_binding);
                samplers += ") uniform samplerCube ";
                samplers += val.name;
                samplers += "_depth;\n";
                sampler_binding++;
              }
            }
          }
          else
          {
            num_uniform++;
            uniforms += type;
            uniforms += ' ';
            uniforms += val.name;
            uniforms += ";\n";

            // See comment above regarding little dance to make spirv-cross happy
            globalvars += type;
            globalvars += ' ';
            globalvars += val.name;
            globalvars += " = isf_material_uniforms.";
            globalvars += val.name;
            globalvars += ";\n";
          }
        }

        // Pass targets are bound as sampler2D for cross-pass reads. Two
        // independent dedup checks:
        //   1) the same TARGET can appear in multiple PASSES entries (e.g.
        //      LAYERS where each layer is a pass writing to the same target)
        //      — we must only emit one sampler per distinct name.
        //   2) a TARGET may also appear as a FRAGMENT_OUTPUT for the current
        //      pass (typical for OUTPUTS with LAYERS) — those collide with
        //      the `out vec4 <name>;` declaration emitted above and would
        //      cause "redefinition" at GLSL compile time.
        std::set<std::string> output_names;
        for(const auto& out : d.outputs)
          output_names.insert(out.name);
        std::set<std::string> emitted_targets;
        for(const std::string& target : d.pass_targets)
        {
          if(output_names.count(target))
            continue;
          if(!emitted_targets.insert(target).second)
            continue;
          samplers += "layout(binding = ";
          samplers += std::to_string(sampler_binding);
          samplers += ") uniform sampler2D ";
          samplers += target;
          samplers += ";\n";
          sampler_binding++;
        }

        // empty uniform blocks are not allowed
        if(num_uniform > 0)
        {
          uniforms += "} isf_material_uniforms;\n";
          uniforms += "\n";
          uniforms += globalvars;
          uniforms += "\n";

          material_ubos += uniforms;
        }

        material_ubos += samplers;

        // Storage buffers (SSBOs) and uniform_input UBOs visible to the
        // graphics pipeline. Bindings continue after samplers; the storage
        // images took the lowest bindings, from 3.
        isf_emit_graphics_storage(
            vertex_buffers, sampler_binding, d.inputs, stage_text::Vertex, false);
        sampler_binding = isf_emit_graphics_storage(
            fragment_buffers, sampler_binding, d.inputs, stage_text::Fragment, false);
      }

      m_vertex += material_ubos;
      m_vertex += vertex_buffers;
      if(!simpleVS)
      {
        m_vertex += GLSL45.vertexInitFunc;
      }
      else
      {
        m_vertex += GLSL45.vertexInitFunc;
        m_vertex += GLSL45.vertexDefaultMain;
      }

      m_fragment += material_ubos;
      m_fragment += fragment_buffers;
      // isf_vertShaderInit writes isf_FragNormCoord from the quad; IMG_THIS_PIXEL
      // reads through it so that the image follows the shader's vertex warp.
      if(thisPixelLocation > 0)
        m_fragment += "layout(location = " + std::to_string(thisPixelLocation)
                      + ") in vec2 isf_ThisPixelNormCoord;\n"
                        "#define ISF_THIS_PIXEL_VARYING 1\n";
      else if(simpleVS || callsVertInit)
        m_fragment += "#define ISF_THIS_PIXEL_FROM_NORM_COORD 1\n";
      m_fragment += GLSL45.defaultFunctions;
      break;
    }
  }

  // Add the actual vert / frag code
  if(!simpleVS)
  {
    // A shader built on isf_vertShaderInit writes gl_Position in OpenGL's clip
    // space; the generated entry point maps it to the backend's after the
    // shader's main has returned.
    if(callsVertInit)
      m_vertex += GLSL45.vertexUserMainRename;
    m_vertex += m_sourceVertex;
    if(callsVertInit)
      m_vertex += ownsClipSpace ? GLSL45.vertexUserMainWrapperOwnClipSpace
                                : GLSL45.vertexUserMainWrapper;
  }
  isf_refuse_sampled_storage_images(fragWithoutISF, m_desc);
  if(!simpleVS)
    isf_refuse_sampled_storage_images(m_sourceVertex, m_desc);
  isf_rewrite_straight_sampling(fragWithoutISF, m_desc);

  std::vector<std::string> premultiplied;
  if(!declares_blend(d.default_state) && !declares_blend(d.passes.back().override_state)
     && !d.passes.back().persistent)
    premultiplied = isf_engine_premultiplied_outputs(d, "isf_FragColor");
  if(premultiplied.empty())
  {
    m_fragment += fragWithoutISF;
  }
  else
  {
    m_fragment += "#define main isf_user_main\n";
    m_fragment += fragWithoutISF;
    // Every pass drawing a layer is an output; of others, only the last is.
    m_fragment += "\n#undef main\nvoid main()\n{\n  isf_user_main();\n  if(";
    m_fragment += passes_draw_layers(d)
                      ? std::string{"true"}
                      : "PASSINDEX == " + std::to_string(d.passes.size() - 1);
    m_fragment += ")\n  {\n";
    m_fragment += isf_premultiply_statements(premultiplied);
    m_fragment += "  }\n}\n";
  }

  // Replace the special ISF stuff
  boost::replace_all(m_fragment, "gl_FragColor", "isf_FragColor");
  boost::replace_all(m_fragment, "vv_Frag", "isf_Frag");
}

// Declares the scene camera for a raw pipeline, unless the shader does it
// itself. Returns whether it did, i.e. whether the typed accessors
// (isf_camera_accessors) apply.
static bool isf_inject_camera_auxiliary(descriptor& d)
{
  // Camera block. The prelude has no view or projection built-in, so declare
  // the ScenePreprocessor's `camera` auxiliary (the 240-byte std140
  // CameraUBOData) for every raw-raster shader, with typed accessors below.
  //
  // It goes in `auxiliary`, NOT in `inputs`: a uniform_input creates a
  // TextureInlet (ISFProcess.hpp), so injecting one there would add a port to
  // every raw-raster process and shift the inlet indices every saved document
  // resolves its cables against. An auxiliary creates no port -- the renderer
  // name-matches it against the incoming geometry.
  //
  // Skipped when the shader already speaks for itself, under either spelling,
  // so a hand-written camera block keeps its own layout.
  const bool has_own_camera
      = std::any_of(
            d.auxiliary.begin(), d.auxiliary.end(),
            [](const auto& aux) { return aux.name == "camera"; })
        || std::any_of(
            d.inputs.begin(), d.inputs.end(),
            [](const auto& inp) { return inp.name == "camera"; });
  if(!has_own_camera)
  {
    // Mirrors score::gfx::CameraUBOData field for field; std140 puts each mat4
    // and vec4 on its own 16-byte boundary, so the block is 240 B per entry
    // exactly as the C++ struct is.
    isf::descriptor::type_definition cam_t;
    cam_t.name = "isf_camera_t";
    cam_t.layout = {
        {"view_", "mat4"},          {"projection_", "mat4"},
        {"viewProjection_", "mat4"}, {"cameraPosition_", "vec4"},
        {"cameraRenderSize_", "vec4"}, {"cameraParams_", "vec4"}};
    d.types.push_back(std::move(cam_t));

    // Fixed count, not multiview_count: the binding is the scene's own camera
    // buffer, and a block declaring more entries than the bound range is a
    // descriptor-size error. ScenePreprocessorNode pre-allocates that buffer
    // to at least this many entries.
    isf::geometry_input::auxiliary_request cam;
    cam.name = "camera";
    cam.access = "read_only";
    cam.is_uniform = true;
    cam.layout = {{"data", "isf_camera_t[16]"}};
    d.auxiliary.push_back(std::move(cam));
  }
  return !has_own_camera;
}

// Whether the shader declares `name` itself: an auxiliary or an input.
static bool isf_declares_resource(const descriptor& d, std::string_view name)
{
  const auto named = [&](const auto& r) { return r.name == name; };
  return std::any_of(d.auxiliary.begin(), d.auxiliary.end(), named)
         || std::any_of(d.auxiliary_textures.begin(), d.auxiliary_textures.end(), named)
         || std::any_of(d.inputs.begin(), d.inputs.end(), named);
}

// The helpers of the scene, reading the transforms where the shader has them:
// per_draws is its own when it declares it, and the transform of a draw is
// then the `model` of whichever array its layout has.
static std::string isf_with_per_draws_field(
    std::string helpers,
    const std::vector<geometry_input::auxiliary_request>& auxiliaries)
{
  std::string field = "data";
  for(const auto& aux : auxiliaries)
    if(aux.name == "per_draws")
      for(const auto& f : aux.layout)
        if(f.type.ends_with("[]"))
          field = f.name;
  static constexpr std::string_view token = "@PER_DRAWS_FIELD@";
  // The search goes on after what was put in: a field name may hold the token
  // itself.
  for(auto at = helpers.find(token); at != std::string::npos;
      at = helpers.find(token, at + field.size()))
    helpers.replace(at, token.size(), field);
  return helpers;
}

// Whether `code` has the identifier `name`, a comment included.
static bool isf_names_identifier(std::string_view code, std::string_view name)
{
  const auto ident = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
  for(auto p = code.find(name); p != std::string_view::npos; p = code.find(name, p + 1))
  {
    const auto after = p + name.size();
    if((p == 0 || !ident(code[p - 1])) && (after >= code.size() || !ident(code[after])))
      return true;
  }
  return false;
}

// SCENE_GEOMETRY: declares what the helpers below read, as AUXILIARY buffers
// matched by name against the geometry the Scene Preprocessor publishes.
// Throws when the shader declares one of them itself: the helpers are written
// against these layouts. `into` is where they go: the auxiliaries of a ray
// tracing pipeline, or those of a compute shader's geometry input.
static void isf_inject_scene_geometry_auxiliaries(
    descriptor& d, std::vector<geometry_input::auxiliary_request>& into)
{
  using field = storage_input::layout_field;
  const auto declared
      = [&](std::string_view name) {
    return isf_declares_resource(d, name)
           || std::any_of(into.begin(), into.end(), [&](const auto& aux) {
                return aux.name == name;
              });
  };
  const auto type_declared = [&](std::string_view name) {
    return std::any_of(
        d.types.begin(), d.types.end(), [&](const auto& t) { return t.name == name; });
  };
  const auto add = [&](const char* name, const char* field_type) {
    if(declared(name))
      throw invalid_file{
          std::string{"\""} + name
          + "\" is declared by \"SCENE_GEOMETRY\": true, with the layout its "
            "helpers read ("
          + field_type + " data). Remove the shader's own declaration."};
    geometry_input::auxiliary_request aux;
    aux.name = name;
    aux.access = "read_only";
    aux.layout = {field{"data", field_type}};
    into.push_back(std::move(aux));
  };

  // One row per draw command: score::gfx::SceneRtDrawGPU, twelve uint.
  if(type_declared("RtDraw"))
    throw invalid_file{
        "TYPES \"RtDraw\" is declared by \"SCENE_GEOMETRY\": true (a row of "
        "scene_rt_draws). Rename the shader's own type."};
  isf::descriptor::type_definition draw_t;
  draw_t.name = "RtDraw";
  draw_t.layout = {
      {"first_index", "uint"},        {"base_vertex", "uint"},
      {"index_count", "uint"},        {"vertex_count", "uint"},
      {"material_index", "uint"},     {"flags", "uint"},
      {"deformed_vertex", "uint"},    {"deformed_vertex_prev", "uint"},
      {"inst_slot_base", "uint"},     {"tlas_instance_base", "uint"},
      {"transform_slot", "uint"},     {"emitter_index", "uint"}};
  d.types.push_back(std::move(draw_t));

  add("scene_rt_draws", "RtDraw[]");
  add("scene_indices", "uint[]");
  add("scene_vtx_position", "vec4[]");
  add("scene_vtx_normal", "vec4[]");
  add("scene_vtx_texcoord0", "vec2[]");
  add("scene_vtx_tangent", "vec4[]");
  add("scene_vtx_color0", "vec4[]");
  add("scene_vtx_texcoord1", "vec2[]");
  // The vertices of the draws whose flags say ISF_RT_DRAW_DEFORMED (skinned
  // meshes), in their pose of this frame and, for the positions, of the
  // previous one: a vertex is at RtDraw.deformed_vertex + its index.
  add("scene_vtx_position_deformed", "vec4[]");
  add("scene_vtx_normal_deformed", "vec4[]");
  add("scene_vtx_tangent_deformed", "vec4[]");
  add("scene_vtx_position_deformed_prev", "vec4[]");
  // The per-instance attributes of the instance groups (Instancer), this
  // frame's and the previous frame's, as rows of vec4: a slot is two rows
  // (translation, colour) or, when RtDraw.flags has ISF_RT_DRAW_INSTANCE_WIDE,
  // six (three linear columns, translation, colour, custom). The slot of an
  // instance is RtDraw.inst_slot_base + its index in the group, in both.
  add("scene_instance_attribs", "vec4[]");
  add("scene_instance_attribs_prev", "vec4[]");

  // per_draws is the shader's when it declares it (raster presets do, with
  // their own PerDraw type); otherwise it is declared here, 144 bytes a row
  // as score::gfx::PerDrawGPU.
  if(!declared("per_draws") && !type_declared("isf_per_draw_t"))
  {
    isf::descriptor::type_definition pd_t;
    pd_t.name = "isf_per_draw_t";
    pd_t.layout = {{"model", "mat4"},          {"normal", "mat4"},
                   {"material_index", "uint"}, {"tag_hash", "uint"},
                   {"transform_slot", "uint"}, {"skeleton_offset", "uint"}};
    d.types.push_back(std::move(pd_t));
    geometry_input::auxiliary_request aux;
    aux.name = "per_draws";
    aux.access = "read_only";
    aux.layout = {field{"data", "isf_per_draw_t[]"}};
    into.push_back(std::move(aux));
  }
}

// SCENE_EMITTERS: declares the tables of the scene's emissive geometry
// (score::gfx::SceneEmitterHeaderGPU, SceneEmitterGPU, SceneEmitterAliasGPU),
// matched by name against the geometry the Scene Preprocessor publishes.
static void isf_inject_scene_emitter_auxiliaries(
    descriptor& d, std::vector<geometry_input::auxiliary_request>& into)
{
  using field = storage_input::layout_field;
  const auto declared
      = [&](std::string_view name) {
    return isf_declares_resource(d, name)
           || std::any_of(into.begin(), into.end(), [&](const auto& aux) {
                return aux.name == name;
              });
  };
  for(const char* name : {"scene_emitters", "scene_emitter_alias", "scene_emitter_tri_cdf"})
    if(declared(name))
      throw invalid_file{
          std::string{"\""} + name
          + "\" is declared by \"SCENE_EMITTERS\": true, with the layout its "
            "helpers read. Remove the shader's own declaration."};
  for(const char* name : {"RtEmitter", "RtEmitterAlias"})
    if(std::any_of(d.types.begin(), d.types.end(), [&](const auto& t) {
         return t.name == name;
       }))
      throw invalid_file{
          std::string{"TYPES \""} + name
          + "\" is declared by \"SCENE_EMITTERS\": true. Rename the shader's own "
            "type."};

  isf::descriptor::type_definition emitter_t;
  emitter_t.name = "RtEmitter";
  emitter_t.layout = {{"draw", "uint"},
                      {"tri_count", "uint"},
                      {"cdf_offset", "uint"},
                      {"probability", "float"},
                      {"instance_count", "uint"},
                      {"reserved", "uint"}};
  d.types.push_back(std::move(emitter_t));
  isf::descriptor::type_definition alias_t;
  alias_t.name = "RtEmitterAlias";
  alias_t.layout = {{"q", "float"}, {"alias", "uint"}};
  d.types.push_back(std::move(alias_t));

  {
    geometry_input::auxiliary_request aux;
    aux.name = "scene_emitters";
    aux.access = "read_only";
    aux.layout = {field{"count", "uint"}, field{"cdf_count", "uint"},
                  field{"total_weight", "float"}, field{"reserved", "uint"},
                  field{"reserved1", "uint"},     field{"reserved2", "uint"},
                  field{"data", "RtEmitter[]"}};
    into.push_back(std::move(aux));
  }
  {
    geometry_input::auxiliary_request aux;
    aux.name = "scene_emitter_alias";
    aux.access = "read_only";
    aux.layout = {field{"data", "RtEmitterAlias[]"}};
    into.push_back(std::move(aux));
  }
  {
    geometry_input::auxiliary_request aux;
    aux.name = "scene_emitter_tri_cdf";
    aux.access = "read_only";
    aux.layout = {field{"data", "float[]"}};
    into.push_back(std::move(aux));
  }
}

// What "SCENE_EMITTERS": true adds to every stage, after the helpers of
// SCENE_GEOMETRY.
//
// An emitter is a draw whose material emits. Picking a point to light from
// goes in three steps: an emitter, in proportion to its weight (its area
// times the luminance of what it emits: the alias table); a triangle of it,
// in proportion to its area in the mesh's own space (the triangle table);
// a point of that triangle, uniformly. The density of the result is given
// per unit of area in world space, computed from the triangle as it is in
// the world, so it is exact whatever the transform. What the sample is
// worth (the emitted radiance, visibility, the estimator) is the shader's.
//
// The instances of an instance group (an Instancer) are one emitter, with
// one more step after it is picked: one of its instances, each as likely as
// another (RtEmitter.instance_count of them; RtEmitter.probability is then
// the probability of one instance). The triangle is the instance's, under
// the transform the per-instance array has for it in this frame.
static constexpr const char* isf_scene_emitters_common = R"_(
#define ISF_SCENE_EMITTERS 1
// RtDraw.emitter_index of a draw that is not an emitter.
#define ISF_RT_NO_EMITTER 0xFFFFFFFFu

struct IsfEmitterSample
{
  uint emitter;   // row of scene_emitters
  uint draw;      // its draw command
  uint prim;      // the triangle of the draw's mesh
  vec3 bary;      // weights of its three vertices
  vec3 position;  // world space
  vec3 normal;    // world space, towards the triangle's front side: isf_hit_geometric_normal
  float area;     // of the triangle, world space
  float pdf;      // density of `position`, per unit of area; 0: no sample
};

// How many emitters the scene has.
uint isf_emitter_count() { return scene_emitters.count; }

// An emitter picked with probability scene_emitters.data[i].probability,
// from a uniform number in [0, 1). The scene must have one.
uint isf_emitter_pick(float u)
{
  uint n = scene_emitters.count;
  float x = u * float(n);
  uint i = min(uint(x), n - 1u);
  if(x - float(i) >= scene_emitter_alias.data[i].q)
    i = scene_emitter_alias.data[i].alias;
  return i;
}

// The probability that the triangle table of `e` picks triangle `prim`.
float isf_emitter_triangle_probability(RtEmitter e, uint prim)
{
  if(prim >= e.tri_count)
    return 0.0;
  if(e.cdf_offset == 0xFFFFFFFFu)
    return 1.0 / float(e.tri_count);
  float hi = scene_emitter_tri_cdf.data[e.cdf_offset + prim];
  float lo = prim == 0u ? 0.0 : scene_emitter_tri_cdf.data[e.cdf_offset + prim - 1u];
  return hi - lo;
}

// A triangle of `e` from a uniform number in [0, 1).
uint isf_emitter_triangle_pick(RtEmitter e, float u)
{
  if(e.cdf_offset == 0xFFFFFFFFu)
    return min(uint(u * float(e.tri_count)), e.tri_count - 1u);
  // The first triangle whose running share is above u.
  uint lo = 0u;
  uint hi = e.tri_count - 1u;
  while(lo < hi)
  {
    uint mid = (lo + hi) / 2u;
    if(scene_emitter_tri_cdf.data[e.cdf_offset + mid] > u)
      hi = mid;
    else
      lo = mid + 1u;
  }
  return lo;
}

// The three vertices of triangle `prim` of draw `draw`, in world space.
void isf_scene_triangle_world(uint draw, uint prim, out vec3 p0, out vec3 p1, out vec3 p2)
{
  RtDraw d = scene_rt_draws.data[draw];
  uvec3 t = isf_scene_triangle(d, prim);
  mat4 m = per_draws.@PER_DRAWS_FIELD@[draw].model;
  p0 = (m * vec4(isf_scene_position_object(d, t, vec3(1.0, 0.0, 0.0)), 1.0)).xyz;
  p1 = (m * vec4(isf_scene_position_object(d, t, vec3(0.0, 1.0, 0.0)), 1.0)).xyz;
  p2 = (m * vec4(isf_scene_position_object(d, t, vec3(0.0, 0.0, 1.0)), 1.0)).xyz;
}

uint isf_emitter_hash(uint v)
{
  v = v * 747796405u + 2891336453u;
  uint w = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
  return (w >> 22u) ^ w;
}

// A point of the scene's emissive geometry from four uniform numbers in
// [0, 1): u.x picks the emitter, u.y the triangle, u.zw the point. False,
// with pdf 0, when the scene has no emitter or the triangle has no area.
// For an instance group the instance and the triangle both come from u.x
// and u.y scrambled together: one of 100,000 instances would leave u.y
// seven bits to pick the triangle with.
bool isf_sample_emitter(vec4 u, out IsfEmitterSample s)
{
  s.emitter = ISF_RT_NO_EMITTER;
  s.draw = 0u;
  s.prim = 0u;
  s.bary = vec3(0.0);
  s.position = vec3(0.0);
  s.normal = vec3(0.0, 0.0, 1.0);
  s.area = 0.0;
  s.pdf = 0.0;
  if(scene_emitters.count == 0u)
    return false;
  s.emitter = isf_emitter_pick(u.x);
  RtEmitter e = scene_emitters.data[s.emitter];
  if(e.tri_count == 0u)
    return false;
  s.draw = e.draw;
  uint instance = 0u;
  if(e.instance_count > 0u)
  {
    uint ux = floatBitsToUint(u.x), uy = floatBitsToUint(u.y);
    uint low;
    umulExtended(isf_emitter_hash(ux ^ isf_emitter_hash(uy)), e.instance_count, instance, low);
    u.y = float(isf_emitter_hash(uy ^ isf_emitter_hash(ux + 0x9E3779B9u)) >> 8)
          * (1.0 / 16777216.0);
  }
  s.prim = isf_emitter_triangle_pick(e, u.y);
  // The triangle in world space: isf_scene_triangle_world, with, for an
  // instance group, the instance's own transform before the draw's, as the
  // top level has it: model * (linear * p + translation).
  RtDraw d = scene_rt_draws.data[s.draw];
  uvec3 t = isf_scene_triangle(d, s.prim);
  vec3 p0 = isf_scene_position_object(d, t, vec3(1.0, 0.0, 0.0));
  vec3 p1 = isf_scene_position_object(d, t, vec3(0.0, 1.0, 0.0));
  vec3 p2 = isf_scene_position_object(d, t, vec3(0.0, 0.0, 1.0));
  // The front of a triangle is decided in the space of its mesh, as a hit
  // reports it (isf_hit_front_facing, isf_hit_geometric_normal): a transform
  // that mirrors turns the winding of the triangle in the world, not its
  // front. `side` is negative for such a transform.
  float side = 1.0;
  if(e.instance_count > 0u)
  {
    uint r = isf_scene_instance_row(d, d.inst_slot_base + instance);
    if((d.flags & ISF_RT_DRAW_INSTANCE_MATRIX) != 0u)
    {
      mat3 l = mat3(
          scene_instance_attribs.data[r].xyz, scene_instance_attribs.data[r + 1u].xyz,
          scene_instance_attribs.data[r + 2u].xyz);
      side = determinant(l);
      p0 = l * p0;
      p1 = l * p1;
      p2 = l * p2;
      r += 3u;
    }
    vec3 at = scene_instance_attribs.data[r].xyz;
    p0 += at;
    p1 += at;
    p2 += at;
  }
  mat4 m = per_draws.@PER_DRAWS_FIELD@[s.draw].model;
  side *= determinant(mat3(m));
  p0 = (m * vec4(p0, 1.0)).xyz;
  p1 = (m * vec4(p1, 1.0)).xyz;
  p2 = (m * vec4(p2, 1.0)).xyz;
  vec3 n = cross(p1 - p0, p2 - p0);
  float twice = length(n);
  if(!(twice > 0.0))
    return false;
  s.area = 0.5 * twice;
  s.normal = (side < 0.0 ? -n : n) / twice;
  // Uniform over the triangle.
  float r = sqrt(u.z);
  s.bary = vec3(1.0 - r, r * (1.0 - u.w), r * u.w);
  s.position = s.bary.x * p0 + s.bary.y * p1 + s.bary.z * p2;
  s.pdf = e.probability * isf_emitter_triangle_probability(e, s.prim) / s.area;
  return s.pdf > 0.0;
}

// The density, per unit of area, with which isf_sample_emitter picks a point
// of triangle `prim` of draw `draw`, whose area in world space is `area`:
// what a path that found the triangle by other means weighs itself against.
// 0 for a draw that is not an emitter. For an instance group, `area` is the
// triangle's under the transform of the instance that was found.
float isf_emitter_pdf(uint draw, uint prim, float area)
{
  uint i = scene_rt_draws.data[draw].emitter_index;
  if(i == ISF_RT_NO_EMITTER || !(area > 0.0))
    return 0.0;
  RtEmitter e = scene_emitters.data[i];
  return e.probability * isf_emitter_triangle_probability(e, prim) / area;
}

// The same for the committed intersection of a ray query.
float isf_rq_emitter_pdf(rayQueryEXT q)
{
  vec3 p[3];
  rayQueryGetIntersectionTriangleVertexPositionsEXT(q, true, p);
  mat4x3 m = rayQueryGetIntersectionObjectToWorldEXT(q, true);
  vec3 p0 = m * vec4(p[0], 1.0);
  float area = 0.5 * length(cross(m * vec4(p[1], 1.0) - p0, m * vec4(p[2], 1.0) - p0));
  return isf_emitter_pdf(
      isf_rq_draw(q), uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true)), area);
}
)_";

// In the closest-hit and any-hit stages of a triangle hit group.
static constexpr const char* isf_scene_emitters_hit = R"_(
// The emitter the hit draw is, ISF_RT_NO_EMITTER when it is none.
uint isf_hit_emitter() { return scene_rt_draws.data[gl_InstanceCustomIndexEXT].emitter_index; }
// The area of the hit triangle, world space.
float isf_hit_triangle_area()
{
  vec3 p0 = gl_ObjectToWorldEXT * vec4(gl_HitTriangleVertexPositionsEXT[0], 1.0);
  vec3 p1 = gl_ObjectToWorldEXT * vec4(gl_HitTriangleVertexPositionsEXT[1], 1.0);
  vec3 p2 = gl_ObjectToWorldEXT * vec4(gl_HitTriangleVertexPositionsEXT[2], 1.0);
  return 0.5 * length(cross(p1 - p0, p2 - p0));
}
// The density, per unit of area, with which isf_sample_emitter picks a point
// of the hit triangle; 0 when the hit draw is not an emitter.
float isf_hit_emitter_pdf()
{
  return isf_emitter_pdf(
      uint(gl_InstanceCustomIndexEXT), uint(gl_PrimitiveID), isf_hit_triangle_area());
}
)_";

// What "SCENE_GEOMETRY": true adds to every stage, after the resources.
//
// A hit on a triangle of the scene gives: the draw (the instance's custom
// index), the triangle (gl_PrimitiveID) and where in it (the barycentrics).
// The draw's row of scene_rt_draws says where its mesh is in the vertex and
// index streams; the helpers go from there to interpolated attributes.
// Spaces: *_object is the mesh's own space; the others are world space, for
// the instance that was hit.
static constexpr const char* isf_scene_geometry_common = R"_(
#define ISF_SCENE_GEOMETRY 1

// Bits of an instance's mask: what a ray's cull mask selects.
#define ISF_RT_MASK_VISIBLE 0x01
#define ISF_RT_MASK_SHADOW_CASTER 0x02
#define ISF_RT_MASK_REFLECTION_CASTER 0x04
#define ISF_RT_MASK_ALPHA_BLEND 0x08
#define ISF_RT_MASK_EMISSIVE 0x10
#define ISF_RT_MASK_DEFORMING 0x20
#define ISF_RT_MASK_USER0 0x40
#define ISF_RT_MASK_USER1 0x80
#define ISF_RT_MASK_ALL 0xFF

// Bits of RtDraw.flags.
#define ISF_RT_DRAW_DEFORMED 0x001u
#define ISF_RT_DRAW_INSTANCE_GROUP 0x002u
#define ISF_RT_DRAW_INSTANCE_MATRIX 0x004u
#define ISF_RT_DRAW_INSTANCE_COLOR 0x008u
#define ISF_RT_DRAW_INSTANCE_CUSTOM 0x010u
#define ISF_RT_DRAW_DOUBLE_SIDED 0x020u
#define ISF_RT_DRAW_ALPHA_MASK 0x040u
#define ISF_RT_DRAW_ALPHA_BLEND 0x080u
#define ISF_RT_DRAW_SKINNED_BIND_POSE 0x100u
#define ISF_RT_DRAW_INSTANCE_WIDE 0x200u
// RtDraw.tlas_instance_base of a draw that has no instance to hit.
#define ISF_RT_NO_INSTANCE 0xFFFFFFFFu

// The row of draw command `draw`.
RtDraw isf_scene_draw(uint draw) { return scene_rt_draws.data[draw]; }

// The three vertices of triangle `prim` of a draw, as indices into the
// scene_vtx_* streams.
uvec3 isf_scene_triangle(RtDraw d, uint prim)
{
  uint i = d.first_index + 3u * prim;
  return uvec3(scene_indices.data[i], scene_indices.data[i + 1u], scene_indices.data[i + 2u])
         + d.base_vertex;
}

// Weights of the three vertices from the two barycentrics of a hit.
vec3 isf_bary3(vec2 b) { return vec3(1.0 - b.x - b.y, b.x, b.y); }

// A deformed draw (a skinned mesh) is traced in its pose of this frame: its
// positions, normals and tangents are those of the scene_vtx_*_deformed
// streams, where the vertices of triangle `t` are at these indices. The
// other attributes of a vertex do not move.
uvec3 isf_scene_triangle_deformed(RtDraw d, uvec3 t)
{
  return t - d.base_vertex + d.deformed_vertex;
}

// Attributes of the triangle `t` (isf_scene_triangle) at weights `b`
// (isf_bary3), in the space of the mesh. Not normalized.
vec3 isf_scene_position_object(RtDraw d, uvec3 t, vec3 b)
{
  if((d.flags & ISF_RT_DRAW_DEFORMED) != 0u)
  {
    uvec3 k = isf_scene_triangle_deformed(d, t);
    return b.x * scene_vtx_position_deformed.data[k.x].xyz
           + b.y * scene_vtx_position_deformed.data[k.y].xyz
           + b.z * scene_vtx_position_deformed.data[k.z].xyz;
  }
  return b.x * scene_vtx_position.data[t.x].xyz + b.y * scene_vtx_position.data[t.y].xyz
         + b.z * scene_vtx_position.data[t.z].xyz;
}
// Where that point of the mesh was one frame before, in the space of the
// mesh: elsewhere for a deformed draw whose pose changed. (The instance may
// have moved too: its previous transform is world_transforms_prev's.)
vec3 isf_scene_position_object_prev(RtDraw d, uvec3 t, vec3 b)
{
  if((d.flags & ISF_RT_DRAW_DEFORMED) != 0u)
  {
    uvec3 k = t - d.base_vertex + d.deformed_vertex_prev;
    return b.x * scene_vtx_position_deformed_prev.data[k.x].xyz
           + b.y * scene_vtx_position_deformed_prev.data[k.y].xyz
           + b.z * scene_vtx_position_deformed_prev.data[k.z].xyz;
  }
  return b.x * scene_vtx_position.data[t.x].xyz + b.y * scene_vtx_position.data[t.y].xyz
         + b.z * scene_vtx_position.data[t.z].xyz;
}
vec3 isf_scene_normal_object(RtDraw d, uvec3 t, vec3 b)
{
  if((d.flags & ISF_RT_DRAW_DEFORMED) != 0u)
  {
    uvec3 k = isf_scene_triangle_deformed(d, t);
    return b.x * scene_vtx_normal_deformed.data[k.x].xyz
           + b.y * scene_vtx_normal_deformed.data[k.y].xyz
           + b.z * scene_vtx_normal_deformed.data[k.z].xyz;
  }
  return b.x * scene_vtx_normal.data[t.x].xyz + b.y * scene_vtx_normal.data[t.y].xyz
         + b.z * scene_vtx_normal.data[t.z].xyz;
}
// xyz: the tangent; w: the sign of the bitangent, taken from the first vertex.
vec4 isf_scene_tangent_object(RtDraw d, uvec3 t, vec3 b)
{
  if((d.flags & ISF_RT_DRAW_DEFORMED) != 0u)
  {
    uvec3 k = isf_scene_triangle_deformed(d, t);
    vec4 k0 = scene_vtx_tangent_deformed.data[k.x];
    return vec4(
        b.x * k0.xyz + b.y * scene_vtx_tangent_deformed.data[k.y].xyz
            + b.z * scene_vtx_tangent_deformed.data[k.z].xyz,
        k0.w);
  }
  vec4 t0 = scene_vtx_tangent.data[t.x];
  return vec4(
      b.x * t0.xyz + b.y * scene_vtx_tangent.data[t.y].xyz
          + b.z * scene_vtx_tangent.data[t.z].xyz,
      t0.w);
}
// set 0 or 1.
vec2 isf_scene_uv(RtDraw d, uvec3 t, vec3 b, int set)
{
  if(set == 1)
    return b.x * scene_vtx_texcoord1.data[t.x] + b.y * scene_vtx_texcoord1.data[t.y]
           + b.z * scene_vtx_texcoord1.data[t.z];
  return b.x * scene_vtx_texcoord0.data[t.x] + b.y * scene_vtx_texcoord0.data[t.y]
         + b.z * scene_vtx_texcoord0.data[t.z];
}
vec4 isf_scene_color(RtDraw d, uvec3 t, vec3 b)
{
  return b.x * scene_vtx_color0.data[t.x] + b.y * scene_vtx_color0.data[t.y]
         + b.z * scene_vtx_color0.data[t.z];
}

// Instance groups (ISF_RT_DRAW_INSTANCE_GROUP: the instances of an
// Instancer). `slot` is the instance's slot in the per-instance arrays:
// RtDraw.inst_slot_base + its index in the group (isf_hit_instance_slot,
// isf_rq_instance_slot).
#define ISF_SCENE_INSTANCE_ATTRIBS 1
// The first row of a slot in scene_instance_attribs(_prev).
uint isf_scene_instance_row(RtDraw d, uint slot)
{
  return slot * ((d.flags & ISF_RT_DRAW_INSTANCE_WIDE) != 0u ? 6u : 2u);
}
// The colour of the instance: what the rasterizer multiplies the base colour
// and the alpha by. White for a draw that is not an instance group and for a
// group without colours.
vec4 isf_scene_instance_color(RtDraw d, uint slot)
{
  if((d.flags & ISF_RT_DRAW_INSTANCE_COLOR) == 0u)
    return vec4(1.0);
  return scene_instance_attribs
      .data[(d.flags & ISF_RT_DRAW_INSTANCE_WIDE) != 0u ? slot * 6u + 4u : slot * 2u + 1u];
}
// The custom vec4 of the instance; zero where the group has none.
vec4 isf_scene_instance_custom(RtDraw d, uint slot)
{
  if((d.flags & ISF_RT_DRAW_INSTANCE_CUSTOM) == 0u)
    return vec4(0.0);
  return scene_instance_attribs.data[slot * 6u + 5u];
}
// The transform of the instance within its group, this frame's and the
// previous frame's: a point p of the mesh is at linear * p + translation in
// the space of the group, which the draw's model matrix takes to the world.
// The two are equal, bit for bit, when the instance did not move, and in the
// first frame of a group or of another number of instances.
mat4x3 isf_scene_instance_transform(RtDraw d, uint slot)
{
  uint r = isf_scene_instance_row(d, slot);
  if((d.flags & ISF_RT_DRAW_INSTANCE_MATRIX) == 0u)
    return mat4x3(
        vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0),
        scene_instance_attribs.data[r].xyz);
  return mat4x3(
      scene_instance_attribs.data[r].xyz, scene_instance_attribs.data[r + 1u].xyz,
      scene_instance_attribs.data[r + 2u].xyz, scene_instance_attribs.data[r + 3u].xyz);
}
mat4x3 isf_scene_instance_transform_prev(RtDraw d, uint slot)
{
  uint r = isf_scene_instance_row(d, slot);
  if((d.flags & ISF_RT_DRAW_INSTANCE_MATRIX) == 0u)
    return mat4x3(
        vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0),
        scene_instance_attribs_prev.data[r].xyz);
  return mat4x3(
      scene_instance_attribs_prev.data[r].xyz, scene_instance_attribs_prev.data[r + 1u].xyz,
      scene_instance_attribs_prev.data[r + 2u].xyz,
      scene_instance_attribs_prev.data[r + 3u].xyz);
}
// Where the point `p` of the mesh of draw command `draw` (an instance
// group) was one frame before, for the instance in `slot`: in world space,
// under the group's transform of this frame (world_transforms_prev has what
// that one was). Returns false, and leaves `world` alone, when the instance
// did not move within its group.
bool isf_scene_instance_position_prev(uint draw, uint slot, vec3 p, inout vec3 world)
{
  RtDraw d = scene_rt_draws.data[draw];
  mat4x3 before = isf_scene_instance_transform_prev(d, slot);
  if(before == isf_scene_instance_transform(d, slot))
    return false;
  world = (per_draws.@PER_DRAWS_FIELD@[draw].model * vec4(before * vec4(p, 1.0), 1.0)).xyz;
  return true;
}

// The same for the committed intersection of a ray query, in any stage.
uint isf_rq_draw(rayQueryEXT q)
{
  return uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true));
}
RtDraw isf_rq_draw_info(rayQueryEXT q) { return scene_rt_draws.data[isf_rq_draw(q)]; }
uint isf_rq_material_index(rayQueryEXT q)
{
  return scene_rt_draws.data[isf_rq_draw(q)].material_index;
}
uvec3 isf_rq_triangle(rayQueryEXT q)
{
  return isf_scene_triangle(
      isf_rq_draw_info(q), uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true)));
}
vec3 isf_rq_barycentrics(rayQueryEXT q)
{
  return isf_bary3(rayQueryGetIntersectionBarycentricsEXT(q, true));
}
vec3 isf_rq_position_object(rayQueryEXT q)
{
  vec3 p[3];
  rayQueryGetIntersectionTriangleVertexPositionsEXT(q, true, p);
  vec3 b = isf_rq_barycentrics(q);
  return b.x * p[0] + b.y * p[1] + b.z * p[2];
}
vec3 isf_rq_position_object_prev(rayQueryEXT q)
{
  RtDraw d = isf_rq_draw_info(q);
  if((d.flags & ISF_RT_DRAW_DEFORMED) == 0u)
    return isf_rq_position_object(q);
  return isf_scene_position_object_prev(d, isf_rq_triangle(q), isf_rq_barycentrics(q));
}
vec3 isf_rq_position(rayQueryEXT q)
{
  return rayQueryGetIntersectionObjectToWorldEXT(q, true)
         * vec4(isf_rq_position_object(q), 1.0);
}
// Towards the side the triangle is counter-clockwise from.
vec3 isf_rq_geometric_normal(rayQueryEXT q)
{
  vec3 p[3];
  rayQueryGetIntersectionTriangleVertexPositionsEXT(q, true, p);
  return normalize(
      transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(q, true)))
      * cross(p[1] - p[0], p[2] - p[0]));
}
// The interpolated normal; the geometric one for a mesh without normals.
vec3 isf_rq_normal(rayQueryEXT q)
{
  vec3 n = isf_scene_normal_object(isf_rq_draw_info(q), isf_rq_triangle(q), isf_rq_barycentrics(q));
  if(dot(n, n) < 1e-12)
    return isf_rq_geometric_normal(q);
  return normalize(transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(q, true))) * n);
}
vec4 isf_rq_tangent(rayQueryEXT q)
{
  vec4 t = isf_scene_tangent_object(isf_rq_draw_info(q), isf_rq_triangle(q), isf_rq_barycentrics(q));
  mat3 m = mat3(rayQueryGetIntersectionObjectToWorldEXT(q, true));
  return vec4(normalize(m * t.xyz), determinant(m) < 0.0 ? -t.w : t.w);
}
vec2 isf_rq_uv(rayQueryEXT q, int set)
{
  return isf_scene_uv(isf_rq_draw_info(q), isf_rq_triangle(q), isf_rq_barycentrics(q), set);
}
vec4 isf_rq_color(rayQueryEXT q)
{
  return isf_scene_color(isf_rq_draw_info(q), isf_rq_triangle(q), isf_rq_barycentrics(q));
}
bool isf_rq_front_facing(rayQueryEXT q)
{
  return rayQueryGetIntersectionFrontFaceEXT(q, true);
}
// The slot of the instance in the per-instance arrays of its draw.
uint isf_rq_instance_slot(rayQueryEXT q)
{
  RtDraw d = isf_rq_draw_info(q);
  return d.inst_slot_base + uint(rayQueryGetIntersectionInstanceIdEXT(q, true))
         - d.tlas_instance_base;
}
vec4 isf_rq_instance_color(rayQueryEXT q)
{
  RtDraw d = isf_rq_draw_info(q);
  if((d.flags & ISF_RT_DRAW_INSTANCE_COLOR) == 0u)
    return vec4(1.0);
  return isf_scene_instance_color(d, isf_rq_instance_slot(q));
}
vec4 isf_rq_instance_custom(rayQueryEXT q)
{
  RtDraw d = isf_rq_draw_info(q);
  if((d.flags & ISF_RT_DRAW_INSTANCE_CUSTOM) == 0u)
    return vec4(0.0);
  return isf_scene_instance_custom(d, isf_rq_instance_slot(q));
}
)_";

// In the closest-hit and any-hit stages of a triangle hit group: the hit
// this invocation is for.
static constexpr const char* isf_scene_geometry_hit = R"_(
uint isf_hit_draw() { return uint(gl_InstanceCustomIndexEXT); }
RtDraw isf_hit_draw_info() { return scene_rt_draws.data[gl_InstanceCustomIndexEXT]; }
uint isf_hit_material_index()
{
  return scene_rt_draws.data[gl_InstanceCustomIndexEXT].material_index;
}
uvec3 isf_hit_triangle()
{
  return isf_scene_triangle(isf_hit_draw_info(), uint(gl_PrimitiveID));
}
vec3 isf_hit_barycentrics() { return isf_bary3(isf_HitBarycentrics); }
vec3 isf_hit_position_object()
{
  vec3 b = isf_bary3(isf_HitBarycentrics);
  return b.x * gl_HitTriangleVertexPositionsEXT[0] + b.y * gl_HitTriangleVertexPositionsEXT[1]
         + b.z * gl_HitTriangleVertexPositionsEXT[2];
}
vec3 isf_hit_position() { return gl_ObjectToWorldEXT * vec4(isf_hit_position_object(), 1.0); }
// Where the point that was hit was one frame before, in the space of the
// mesh (isf_scene_position_object_prev).
vec3 isf_hit_position_object_prev()
{
  RtDraw d = isf_hit_draw_info();
  if((d.flags & ISF_RT_DRAW_DEFORMED) == 0u)
    return isf_hit_position_object();
  return isf_scene_position_object_prev(d, isf_hit_triangle(), isf_hit_barycentrics());
}
// Towards the side the triangle is counter-clockwise from: its front.
vec3 isf_hit_geometric_normal()
{
  return normalize(
      transpose(mat3(gl_WorldToObjectEXT))
      * cross(
          gl_HitTriangleVertexPositionsEXT[1] - gl_HitTriangleVertexPositionsEXT[0],
          gl_HitTriangleVertexPositionsEXT[2] - gl_HitTriangleVertexPositionsEXT[0]));
}
// The interpolated normal; the geometric one for a mesh without normals.
vec3 isf_hit_normal()
{
  vec3 n = isf_scene_normal_object(isf_hit_draw_info(), isf_hit_triangle(), isf_hit_barycentrics());
  if(dot(n, n) < 1e-12)
    return isf_hit_geometric_normal();
  return normalize(transpose(mat3(gl_WorldToObjectEXT)) * n);
}
vec4 isf_hit_tangent()
{
  vec4 t = isf_scene_tangent_object(isf_hit_draw_info(), isf_hit_triangle(), isf_hit_barycentrics());
  mat3 m = mat3(gl_ObjectToWorldEXT);
  return vec4(normalize(m * t.xyz), determinant(m) < 0.0 ? -t.w : t.w);
}
vec2 isf_hit_uv(int set)
{
  return isf_scene_uv(isf_hit_draw_info(), isf_hit_triangle(), isf_hit_barycentrics(), set);
}
vec4 isf_hit_color()
{
  return isf_scene_color(isf_hit_draw_info(), isf_hit_triangle(), isf_hit_barycentrics());
}
bool isf_hit_front_facing() { return gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT; }
// The slot of the instance in the per-instance arrays of its draw.
uint isf_hit_instance_slot()
{
  RtDraw d = isf_hit_draw_info();
  return d.inst_slot_base + uint(gl_InstanceID) - d.tlas_instance_base;
}
// The colour and the custom vec4 of the instance that was hit
// (isf_scene_instance_color, isf_scene_instance_custom): white and zero for
// a draw that is not an instance group, after one test of its flags.
vec4 isf_hit_instance_color()
{
  RtDraw d = isf_hit_draw_info();
  if((d.flags & ISF_RT_DRAW_INSTANCE_COLOR) == 0u)
    return vec4(1.0);
  return isf_scene_instance_color(
      d, d.inst_slot_base + uint(gl_InstanceID) - d.tlas_instance_base);
}
vec4 isf_hit_instance_custom()
{
  RtDraw d = isf_hit_draw_info();
  if((d.flags & ISF_RT_DRAW_INSTANCE_CUSTOM) == 0u)
    return vec4(0.0);
  return isf_scene_instance_custom(
      d, d.inst_slot_base + uint(gl_InstanceID) - d.tlas_instance_base);
}
// For a hit on an instance of an instance group that moved within its group
// since the previous frame: true, and `world` is where the point `p` of the
// mesh was then (isf_scene_instance_position_prev). False, `world` left
// alone, for any other hit.
bool isf_hit_instance_position_prev(vec3 p, inout vec3 world)
{
  if((scene_rt_draws.data[gl_InstanceCustomIndexEXT].flags & ISF_RT_DRAW_INSTANCE_GROUP) == 0u)
    return false;
  return isf_scene_instance_position_prev(
      uint(gl_InstanceCustomIndexEXT), isf_hit_instance_slot(), p, world);
}
)_";

// The field of `scene_materials` that is an array of the shader's `Material`
// type, when the shader declares both: isf_hit_material() / isf_rq_material()
// then return the hit draw's entry.
static std::string isf_scene_material_field(
    const descriptor& d,
    const std::vector<geometry_input::auxiliary_request>& auxiliaries)
{
  const bool has_type = std::any_of(
      d.types.begin(), d.types.end(), [](const auto& t) { return t.name == "Material"; });
  if(!has_type)
    return {};
  for(const auto& aux : auxiliaries)
    if(aux.name == "scene_materials")
      for(const auto& f : aux.layout)
        if(f.type.starts_with("Material["))
          return f.name;
  return {};
}

static std::string isf_rq_material_helper(const std::string& field)
{
  return "Material isf_rq_material(rayQueryEXT q)\n{\n  return scene_materials." + field
         + "[isf_rq_material_index(q)];\n}\n";
}

// The same scene tables and helpers in a compute shader, for the geometry
// input that asks for them. Declares the tables among the auxiliaries of the
// input; the return value goes before the shader's own code.
static std::string isf_compute_scene_helpers(descriptor& d)
{
  geometry_input* scene{};
  for(auto& inp : d.inputs)
  {
    auto* geo = ossia::get_if<geometry_input>(&inp.data);
    if(!geo || (!geo->scene_geometry && !geo->scene_emitters))
      continue;
    const std::string who = "geometry \"" + inp.name + "\"";
    if(!geo->scene_geometry)
      throw invalid_file{
          who + ": \"SCENE_EMITTERS\": true needs \"SCENE_GEOMETRY\": true: the emitter "
          "tables refer to the scene's draws and vertices."};
    if(scene)
      throw invalid_file{who + ": only one geometry input can have SCENE_GEOMETRY."};
    scene = geo;
  }
  if(!scene)
    return {};
  const auto& structures = d.raytrace.acceleration_structures;
  if(std::none_of(structures.begin(), structures.end(), [](const auto& as) {
       return as.name == "scene_tlas";
     }))
    throw invalid_file{
        "\"SCENE_GEOMETRY\": true is for a shader that traces the scene: declare "
        "{ \"NAME\": \"scene_tlas\", \"TYPE\": \"acceleration_structure\" } in AUXILIARY."};

  const std::size_t own_auxiliaries = scene->auxiliary.size();
  isf_inject_scene_geometry_auxiliaries(d, scene->auxiliary);
  std::string helpers
      = isf_with_per_draws_field(isf_scene_geometry_common, scene->auxiliary);
  const std::string materials = isf_scene_material_field(d, scene->auxiliary);
  if(!materials.empty())
    helpers += isf_rq_material_helper(materials);
  if(scene->scene_emitters)
  {
    isf_inject_scene_emitter_auxiliaries(d, scene->auxiliary);
    helpers += isf_with_per_draws_field(isf_scene_emitters_common, scene->auxiliary);
  }

  for(std::size_t i = own_auxiliaries; i < scene->auxiliary.size(); i++)
    scene->auxiliary[i].generated = true;

  // A table that two geometry inputs declare is renamed after each of them,
  // and the helpers read it under its own name.
  for(const auto& inp : d.inputs)
    if(auto* geo = ossia::get_if<geometry_input>(&inp.data); geo && geo != scene)
      for(const auto& aux : geo->auxiliary)
        if((aux.name != "scene_materials" || !materials.empty())
           && helpers.find(aux.name + ".") != std::string::npos)
          throw invalid_file{
              "geometry \"" + inp.name + "\": AUXILIARY \"" + aux.name
              + "\" is also a table of the input that has SCENE_GEOMETRY, whose "
                "helpers read it. Remove one of the two."};

  d.scene_geometry = true;
  d.scene_emitters = scene->scene_emitters;
  return helpers;
}

// Typed accessors over the synthesised camera block. Indexing through
// VIEW_INDEX is what keeps MULTIVIEW honest: face i must read camera i,
// and a scalar accessor resolving to camera 0 would paint all six cubemap
// faces identically. VIEW_INDEX is 0 outside multiview.
static constexpr const char* isf_camera_accessors = R"_(
#define VIEW_MATRIX camera.data[VIEW_INDEX].view_
#define PROJECTION_MATRIX camera.data[VIEW_INDEX].projection_
#define VIEWPROJECTION_MATRIX camera.data[VIEW_INDEX].viewProjection_
#define CAMERA_POSITION camera.data[VIEW_INDEX].cameraPosition_.xyz
)_";

// The resource declarations every stage of a raw pipeline starts with, and
// the binding each one gets: the renderer and process blocks (0, 1), the
// material block (2), then from 3 the storage images of INPUTS, the storage
// images of AUXILIARY, the samplers of INPUTS, the storage buffers and uniform
// blocks of INPUTS, the buffers of AUXILIARY and its textures. One function
// for RAW_RASTER_PIPELINE and RAW_RAYTRACE_PIPELINE: the renderer binds both
// with the same code, in this order. `visible` says which VISIBILITY values
// the pipeline's stages see. What comes after next_binding is each
// pipeline's own.
// The ints the host packs into the material block of a raw pipeline for an
// input that is not itself a member of it: the size of a writable storage
// buffer's runtime array, and the counts and sizes of a geometry that the
// user sets ($USER).
static std::vector<std::string> isf_raw_pipeline_size_members(const isf::input& val)
{
  std::vector<std::string> names;
  if(auto* storage = ossia::get_if<isf::storage_input>(&val.data))
  {
    if(storage->access.find("write") != std::string::npos && !storage->layout.empty()
       && storage->layout.back().type.find("[]") != std::string::npos)
      names.push_back(val.name + "_size");
  }
  else if(auto* geo = ossia::get_if<isf::geometry_input>(&val.data))
  {
    if(geo->vertex_count.find("$USER") != std::string::npos)
      names.push_back(val.name + "_vertex_count");
    if(geo->instance_count.find("$USER") != std::string::npos)
      names.push_back(val.name + "_instance_count");
    for(const auto& aux : geo->auxiliary)
      if(aux.size.find("$USER") != std::string::npos)
        names.push_back(val.name + "_" + aux.name + "_size");
  }
  return names;
}

struct raw_pipeline_resources
{
  std::string glsl;
  std::string material_block;
  int next_binding{};
};

static raw_pipeline_resources isf_emit_raw_pipeline_resources(
    const descriptor& d, bool (*visible)(std::string_view), stage_text stage)
{
  raw_pipeline_resources res;
  std::string& material_block = res.material_block;
  {
    // Setup the parameters UBOs
    std::string material_ubos = GLSL45.defaultUniforms;

    // TYPES section structs visible in BOTH stages — see the matching emit
    // in parse_isf for the rationale (SSBO bodies referencing user structs
    // leak into VS via material_ubos).
    material_ubos += isf_emit_types_struct(d.types);

    // Storage image: imageLoad/Store target. FORMAT layout qualifier
    // is mandatory on writable images; defaults to rgba8.
    // Cube-arrays are parser-rejected so no imageCubeArray branch.
    auto emit_aux_image = [](const auto& atx, int binding) {
      const char* image_type = "image2D";
      if(atx.is_cubemap)                 image_type = "imageCube";
      else if(atx.dimensions == 3)       image_type = "image3D";
      else if(atx.is_array)              image_type = "image2DArray";

      const char* access_q =
          (atx.access == "read_only") ? "readonly " :
          (atx.access == "write_only") ? "writeonly " : "";

      // Integer formats (r32ui, r32i, rgba32ui, …) require the
      // `uimage*` / `iimage*` GLSL variants — the bare `image*` type
      // paired with an integer layout qualifier is a compile error.
      // Reuses the same prefix helper csf_image_input declarations
      // already use, so float / int / uint emission stays consistent
      // across the rasterizer-aux and csf-input code paths.
      std::string scalar_prefix = isf_glsl_type_prefix(atx.format);

      const std::string aux_head = "layout(binding = "
                                   + std::to_string(binding) + ", "
                                   + atx.format + ") uniform " + access_q
                                   + scalar_prefix;
      // Cube storage images become a 2D-array view on HLSL: Direct3D has no
      // writable cube type at all (isf_emit_cube_image_decl).
      if(atx.is_cubemap)
        return isf_emit_cube_image_decl(aux_head, atx.name);
      return aux_head + image_type + " " + atx.name + ";\n";
    };

    int sampler_binding = isf_emit_graphics_images(material_ubos, 3, d.inputs, visible);
    for(const auto& atx : d.auxiliary_textures)
    {
      if(atx.is_storage)
      {
        material_ubos += emit_aux_image(atx, sampler_binding);
        sampler_binding++;
      }
    }

    if(!d.inputs.empty())
    {
      std::string uniforms;
      std::string samplers;
      std::string globalvars;
      int num_uniform = 0;
      uniforms += "layout(std140, binding = 2) uniform material_t {\n";
      for(const isf::input& val : d.inputs)
      {
        // Storage buffers / storage images / geometry inputs / UBOs are declared
        // separately after samplers. BUT their synthesized host-side size ints
        // (storage flex-array size, geometry $USER counts) ARE packed into this
        // material blob, so they must be declared here too — otherwise every
        // uniform after them reads shifted. Mirrors the CSF Params block.
        if(ossia::get_if<isf::storage_input>(&val.data)
           || ossia::get_if<isf::geometry_input>(&val.data))
        {
          for(const std::string& nm : isf_raw_pipeline_size_members(val))
          {
            num_uniform++;
            uniforms += "int " + nm + ";\n";
            globalvars += "int " + nm + " = isf_material_uniforms." + nm + ";\n";
          }
          continue;
        }
        if(ossia::get_if<isf::csf_image_input>(&val.data)
           || ossia::get_if<isf::uniform_input>(&val.data))
          continue;

        auto [type, isSampler] = ossia::visit(create_val_visitor_450{}, val.data);

        if(isSampler)
        {
          samplers += "layout(binding = ";
          samplers += std::to_string(sampler_binding);
          samplers += ") ";
          samplers += type;
          samplers += ' ';
          samplers += val.name;
          samplers += ";\n";

          sampler_binding++;

          if(auto* img = ossia::get_if<isf::image_input>(&val.data))
          {
            if(img->depth)
            {
              samplers += "layout(binding = ";
              samplers += std::to_string(sampler_binding);
              samplers += ") uniform sampler2D ";
              samplers += val.name;
              samplers += "_depth;\n";
              sampler_binding++;
            }
          }
          else if(auto* cube = ossia::get_if<isf::cubemap_input>(&val.data))
          {
            if(cube->depth)
            {
              samplers += "layout(binding = ";
              samplers += std::to_string(sampler_binding);
              samplers += ") uniform samplerCube ";
              samplers += val.name;
              samplers += "_depth;\n";
              sampler_binding++;
            }
          }
        }
        else
        {
          num_uniform++;
          uniforms += type;
          uniforms += ' ';
          uniforms += val.name;
          uniforms += ";\n";

          // See comment above regarding little dance to make spirv-cross happy
          globalvars += type;
          globalvars += ' ';
          globalvars += val.name;
          globalvars += " = isf_material_uniforms.";
          globalvars += val.name;
          globalvars += ";\n";
        }
      }

      // no pass target

      // empty uniform blocks are not allowed
      if(num_uniform > 0)
      {
        uniforms += "} isf_material_uniforms;\n";
        uniforms += "\n";
        uniforms += globalvars;
        uniforms += "\n";

        material_ubos += uniforms;
        material_block = uniforms;
      }

      material_ubos += samplers;
    }

    // Storage buffers (SSBOs) and storage images declared via INPUTS with
    // TYPE=storage or TYPE=image (visible to graphics stages).
    sampler_binding = isf_emit_graphics_storage(
        material_ubos, sampler_binding, d.inputs, stage, false, visible);

    // Auxiliary SSBOs (from top-level AUXILIARY key)
    std::string ssbo_decls;

    // Emit a single buffer block for an auxiliary. `qualifier` is the std430
    // access qualifier ("readonly" / "writeonly" / "restrict") and `var` is
    // the variable name (differs from `aux.name` for the _prev ping-pong
    // slot).
    auto emit_aux_block
        = [&](const geometry_input::auxiliary_request& aux, int binding,
              const char* qualifier, const std::string& var) {
      if(!declared_in_stage(aux.visibility, stage))
        return;
      if(aux.is_uniform)
      {
        // std140 UBO: no access qualifier (UBOs are inherently read-only
        // from GLSL), `uniform` instead of `buffer`.
        ssbo_decls += "layout(std140, binding = " + std::to_string(binding) + ") uniform ";
      }
      else
      {
        ssbo_decls += "layout(binding = " + std::to_string(binding) + ", std430) ";
        ssbo_decls += qualifier;
        ssbo_decls += " buffer ";
      }
      ssbo_decls += var;
      ssbo_decls += "_buf {\n";
      for(const auto& field : aux.layout)
      {
        auto bracket = field.type.find('[');
        if(bracket != std::string::npos)
          ssbo_decls += "    " + field.type.substr(0, bracket) + " " + field.name
                        + field.type.substr(bracket) + ";\n";
        else
          ssbo_decls += "    " + field.type + " " + field.name + ";\n";
      }
      ssbo_decls += "} ";
      ssbo_decls += var;
      ssbo_decls += ";\n\n";
    };

    for(const auto& aux : d.auxiliary)
    {
      if(stage != stage_text::Every && !aux.visibility.empty()
         && !is_graphics_visibility(aux.visibility))
        continue;
      const char* access_qualifier
          = (aux.access == "read_only")  ? "readonly"
          : (aux.access == "write_only") ? "writeonly"
                                         : "restrict";

      // Persistent ping-pong only makes sense for writable SSBOs. UBOs
      // declared persistent silently fall back to a single-block decl
      // (the flag is ignored by the runtime allocator on the UBO path).
      if(aux.persistent && !aux.is_uniform)
      {
        // Ping-pong pair: _prev is the previous frame's read-only snapshot,
        // <name> is the current frame's writable buffer. Runtime swaps
        // the two buffer pointers each frame.
        emit_aux_block(aux, sampler_binding, "readonly", aux.name + "_prev");
        sampler_binding++;
        emit_aux_block(aux, sampler_binding, access_qualifier, aux.name);
        sampler_binding++;
      }
      else
      {
        emit_aux_block(aux, sampler_binding, access_qualifier, aux.name);
        sampler_binding++;
      }
    }
    material_ubos += ssbo_decls;

    // Auxiliary textures (from top-level AUXILIARY with TYPE: image /
    // texture / cubemap / image_cube / storage_*). No input port; the
    // renderer resolves them from ossia::geometry::auxiliary_textures
    // by name. Sampled textures emit `sampler*` decls with texture()
    // semantics; storage images emit `image*` decls with imageLoad /
    // imageStore semantics.
    std::string aux_tex_decls;
    for(const auto& atx : d.auxiliary_textures)
    {
      if(!atx.is_storage)
      {
        const bool cmp = isf_is_comparison_sampler(atx.sampler);
        const char* sampler_type = "sampler2D";
        // Precedence: cubemap > 3D > array > 2D. sampler3D does not nest
        // with array in core GLSL, so is_array is ignored when dimensions==3.
        // Cube-arrays (samplerCubeArray) are parser-rejected — no backend
        // plumbs CubeMap|TextureArray views correctly.
        if(atx.is_cubemap)
          sampler_type = cmp ? "samplerCubeShadow" : "samplerCube";
        else if(atx.dimensions == 3)
          sampler_type = "sampler3D";
        else if(atx.is_array)
          sampler_type = cmp ? "sampler2DArrayShadow" : "sampler2DArray";
        else
          sampler_type = cmp ? "sampler2DShadow" : "sampler2D";

        // A ladder collapses into a `texture<shape> <base>_tex[N]` array plus
        // one shared `sampler <base>_smp`: two bindings for N rungs instead of
        // N, and -- because Metal charges a sampler slot per ARRAY ELEMENT of a
        // combined binding (qrhimetal.mm, samplerBinding + elem) -- one sampler
        // slot instead of N.
        //
        // No per-rung alias is emitted. The combined value can only be rebuilt
        // with sampler<shape>(tex, smp) AT THE POINT OF USE -- glslang rejects
        // a sampler constructor passed as a call argument -- so a rung handed
        // to a helper has to travel as the pair, and a macro hiding that would
        // have to expand differently per call shape. Shaders name the two
        // halves directly; a ladder shader that has not been updated fails to
        // compile on the rung name, which is the intended loud failure.
        if(atx.in_ladder())
        {
          if(atx.owns_ladder())
          {
            const char* texture_type = "texture2D";
            if(atx.is_cubemap)           texture_type = "textureCube";
            else if(atx.dimensions == 3) texture_type = "texture3D";
            else if(atx.is_array)        texture_type = "texture2DArray";

            aux_tex_decls += "layout(binding = " + std::to_string(sampler_binding)
                             + ") uniform " + texture_type + " " + atx.ladder_base
                             + "_tex[" + std::to_string(atx.ladder_size) + "];\n";
            sampler_binding++;
            aux_tex_decls += "layout(binding = " + std::to_string(sampler_binding)
                             + ") uniform sampler " + atx.ladder_base + "_smp;\n";
            sampler_binding++;
          }
          continue;
        }

        // One binding, DEPTH:true included: an auxiliary texture is a single
        // handle on the geometry, so there is no <name>_depth companion to bind
        // (unlike a top-level image input's depth attachment).
        aux_tex_decls += "layout(binding = " + std::to_string(sampler_binding)
                         + ") uniform " + sampler_type + " " + atx.name + ";\n";
        sampler_binding++;
      }
    }
    material_ubos += aux_tex_decls;

    res.glsl = std::move(material_ubos);
    res.next_binding = sampler_binding;
  }
  return res;
}

// What a geometry input only has in a compute shader: COLUMNS, the DEFAULT of
// an attribute, RUNTIME. `instead` is what to use in place of COLUMNS, if
// anything.
static void refuse_compute_geometry_features(const descriptor& d, std::string_view instead)
{
  for(const auto& inp : d.inputs)
  {
    auto* geo = ossia::get_if<geometry_input>(&inp.data);
    if(!geo)
      continue;
    if(!geo->columns.empty())
      throw invalid_file{
          "geometry \"" + inp.name + "\": COLUMNS are read by compute shaders."
          + std::string{instead}};
    for(const auto& attr : geo->attributes)
      if(!attr.default_value.empty())
        throw invalid_file{
            "geometry \"" + inp.name + "\" attribute \"" + attr.name
            + "\": DEFAULT is only supported in compute shaders."};
    if(geo->runtime)
      throw invalid_file{
          "geometry \"" + inp.name + "\": RUNTIME is only supported in compute shaders."};
    if(geo->scene_geometry || geo->scene_emitters)
      throw invalid_file{
          "geometry \"" + inp.name
          + "\": SCENE_GEOMETRY and SCENE_EMITTERS on a geometry input are for "
            "compute shaders."};
  }
}

void parser::parse_raw_raster_pipeline()
{
  using namespace std::literals;

  auto [end, desc] = parse_header(m_sourceFragment, header_mode::other);
  default_image_visibility(desc, "fragment");
  m_desc = std::move(desc);

  // A vertex stage reads interleaved attributes in place through its vertex
  // inputs: ATTRIBUTES already do what COLUMNS do in a compute shader.
  refuse_compute_geometry_features(
      m_desc, " A render pipeline reads the same attributes in place as vertex "
              "inputs: declare them in ATTRIBUTES.");

  std::string& fragWithoutISF = m_sourceFragment;
  fragWithoutISF.erase(0, end + 2);

  boost::replace_all(fragWithoutISF, "gl_FragCoord", "isf_FragCoord");

  // Raw raster cannot support multi-pass as the further passes would
  // require different input attributes so it does not really make sense...
  m_desc.passes.clear();
  m_desc.pass_targets.clear();
  m_desc.passes.push_back(isf::pass{});

  m_desc.mode = isf::descriptor::RawRaster;

  // The scene camera, as the `camera` auxiliary with typed accessors.
  m_injected_camera_aux = isf_inject_camera_auxiliary(m_desc);

  // If FRAGMENT_OUTPUTS declares multiple outputs but OUTPUTS was not
  // explicitly provided, auto-populate desc.outputs so the node graph
  // creates the right number of output ports (one per attachment). A MANUAL
  // shader needs this even with one output: its invocation loop runs on the
  // multi-target path, which renders only declared outputs.
  std::string em_type = m_desc.execution_model.type;
  for(auto& c : em_type)
    c = (char)std::toupper((unsigned char)c);
  if(m_desc.outputs.empty() && !m_desc.layer.enabled()
     && (m_desc.fragment_outputs.size() > 1
         || (m_desc.fragment_outputs.size() == 1 && em_type == "MANUAL")))
  {
    for(const auto& fo : m_desc.fragment_outputs)
    {
      m_desc.outputs.push_back(output_declaration{.name = fo.name, .type = "color"});
    }
  }
  validate_layer(m_desc, fragWithoutISF);

  // One BLEND_PER_ATTACHMENT entry per colour output: a short list repeated its
  // last entry for the remaining outputs, a long one dropped the extra entries
  // (shader board R18 / R31).
  // MULTIVIEW N draws into N layers of every colour output: one with fewer was
  // rendered as a single 2D view, or looped over the layers it had (shader
  // board R39). A cubemap has 6 layers.
  if(m_desc.multiview_count >= 2)
    for(const auto& out : m_desc.outputs)
    {
      if(out.type == "depth")
        continue;
      const int layers = out.is_cubemap ? 6 : out.layers;
      if(layers < m_desc.multiview_count)
        throw invalid_file{
            "OUTPUTS \"" + out.name + "\" has " + std::to_string(layers)
            + " layer(s) for MULTIVIEW " + std::to_string(m_desc.multiview_count)
            + ": give it \"LAYERS\": " + std::to_string(m_desc.multiview_count)
            + " or more."};
    }

  // VERTEX_COUNT draws that many vertices from gl_VertexIndex, without the
  // mesh: next to VERTEX_INPUTS it was clamped to the mesh's vertex count and
  // drew the mesh without its index buffer (shader board R21).
  if((m_desc.default_state.vertex_count
      || !m_desc.default_state.vertex_count_expression.empty())
     && !m_desc.vertex_inputs.empty())
    throw invalid_file{
        "PIPELINE_STATE VERTEX_COUNT makes a procedural draw (positions from "
        "gl_VertexIndex), which reads no mesh: declare \"VERTEX_INPUTS\": [], or drop "
        "VERTEX_COUNT to draw the mesh (INSTANCE_COUNT multiplies its draws)."};

  // Depth has no portable mip generation: Qt's Vulkan blit uses colour aspects
  // and D3D refuses it (shader board R32).
  for(const auto& out : m_desc.outputs)
    if(out.generate_mips && out.type == "depth")
      throw invalid_file{
          "OUTPUTS \"" + out.name
          + "\" is a depth output with GENERATE_MIPS, which no backend can generate. "
            "Write the levels with PER_MIP passes, or generate mips on a colour output."};

  // Raw raster has the one pass set above, so the header's PIPELINE_STATE is
  // the whole pipeline state. Without FRAGMENT_OUTPUTS the shader writes its
  // own single colour output.
  if(const auto& blends = m_desc.default_state.blend_per_attachment; !blends.empty())
  {
    const std::size_t colourOutputs = std::max<std::size_t>(1, m_desc.fragment_outputs.size());
    if(blends.size() != colourOutputs)
      throw invalid_file{
          "PIPELINE_STATE BLEND_PER_ATTACHMENT has " + std::to_string(blends.size())
          + " entries for " + std::to_string(colourOutputs)
          + " fragment outputs: give one entry per FRAGMENT_OUTPUTS entry, or use BLEND "
            "for all of them."};
  }

  // Add the raw raster uniforms
  {
    static const auto default_ins = [] {
      std::vector<input> default_inputs;
      /*
      default_inputs.push_back(
          input{.name = "Position", .label = "Position", .data = point3d_input{}});
      default_inputs.push_back(
          input{.name = "Center", .label = "Center", .data = point3d_input{}});
      default_inputs.push_back(
          input{.name = "FOV", .label = "FOV", .data = float_input{}});
      default_inputs.push_back(
          input{.name = "Near", .label = "Near", .data = float_input{}});
      default_inputs.push_back(
          input{.name = "Far", .label = "Far", .data = float_input{}});
*/
      auto long_enum = [](int index, auto&&... args) {
        long_input l;
        l.def = index;
        int64_t n = 0;
        auto add = [&l, &n](const auto& arg) {
          l.values.push_back(n++);
          l.labels.push_back(arg);
        };
        (add(args), ...);
        return l;
      };
      default_inputs.push_back(
          input{
              .name = "Mode",
              .label = "Mode",
              .data = long_enum(0, "Triangles", "Points", "Lines", "Geometry")});

      static const auto blend_factors = long_enum(
          1, "Zero", "One", "SrcColor", "OneMinusSrcColor", "DstColor",
          "OneMinusDstColor", "SrcAlpha", "OneMinusSrcAlpha", "DstAlpha",
          "OneMinusDstAlpha", "ConstantColor", "OneMinusConstantColor", "ConstantAlpha",
          "OneMinusConstantAlpha", "SrcAlphaSaturate");
      static const auto blend_ops
          = long_enum(0, "Add", "Subtract", "Reverse Subtract", "Min", "Max");

      // Default blend: standard alpha blending
      // SrcColor=SrcAlpha(6), DstColor=OneMinusSrcAlpha(7), OpColor=Add(0)
      // SrcAlpha=One(1), DstAlpha=OneMinusSrcAlpha(7), OpAlpha=Add(0)
      auto blend_factors_src_color = blend_factors;
      blend_factors_src_color.def = 6; // SrcAlpha
      auto blend_factors_dst_color = blend_factors;
      blend_factors_dst_color.def = 7; // OneMinusSrcAlpha
      auto blend_factors_src_alpha = blend_factors;
      blend_factors_src_alpha.def = 1; // One
      auto blend_factors_dst_alpha = blend_factors;
      blend_factors_dst_alpha.def = 7; // OneMinusSrcAlpha

      default_inputs.push_back(
          input{.name = "EnableBlend", .label = "Enable blend", .data = bool_input{}});
      default_inputs.push_back(
          input{.name = "SrcColor", .label = "Src Color", .data = blend_factors_src_color});
      default_inputs.push_back(
          input{.name = "DstColor", .label = "Dst Color", .data = blend_factors_dst_color});
      default_inputs.push_back(
          input{.name = "OpColor", .label = "Op Color", .data = blend_ops});
      default_inputs.push_back(
          input{.name = "SrcAlpha", .label = "Src Alpha", .data = blend_factors_src_alpha});
      default_inputs.push_back(
          input{.name = "DstAlpha", .label = "Dst Alpha", .data = blend_factors_dst_alpha});
      default_inputs.push_back(
          input{.name = "OpAlpha", .label = "Op Alpha", .data = blend_ops});
      return default_inputs;
    }();
    m_desc.inputs.insert(m_desc.inputs.begin(), default_ins.begin(), default_ins.end());
    check_input_names(m_desc);
  }

  auto& d = m_desc;

  // We start from empty strings.
  m_vertex.clear();
  m_fragment.clear();

  m_vertex = GLSL45.versionPrelude;
  m_fragment = GLSL45.versionPrelude;

  // Extensions pragma block — must come right after #version.
  // GL_ARB_shader_draw_parameters exposes gl_BaseInstance / gl_BaseVertex /
  // gl_DrawIDARB in the vertex shader. Required by MDI shaders that index
  // per-draw data (per_draws[gl_BaseInstance], etc.). Harmless when unused.
  m_vertex += "#extension GL_ARB_shader_draw_parameters : require\n";

  // Multiview: the two stages need DIFFERENT plumbing. gl_ViewIndex only
  // translates to the GLSL target in the VERTEX stage — Qt bakes
  // ovr_multiview_view_count for vertex shaders alone (qtshadertools
  // qspirvshader.cpp gates on stage == VertexStage), so a fragment shader
  // reading gl_ViewIndex fails to bake on OpenGL with
  // "ovr_multiview_view_count must be non-zero when using
  // GL_OVR_multiview2". The vertex stage therefore forwards the view index
  // through an injected flat varying (written by a wrapper main emitted at
  // the end of this function), and the fragment's VIEW_INDEX macro reads
  // that varying — portable across every backend. The OpenGL bake reads
  // gl_ViewIndex as GL_OVR_multiview's uint gl_ViewID_OVR, which GLSL does not
  // convert to int implicitly: the varying is a uint written through an
  // explicit uint(), a bitcast SPIRV-Cross keeps as a cast, and VIEW_INDEX
  // converts back to int in both stages.
  const bool mv_fragment_plumbing = m_desc.multiview_count >= 2;
  if(mv_fragment_plumbing)
  {
    m_vertex += "#extension GL_EXT_multiview : require\n";
    m_vertex += "#define gl_ViewIndex int(uint(gl_ViewIndex))\n";
  }

  {
    m_vertex += isf_emit_user_extensions(m_desc.extensions, m_vertex);
    m_fragment += isf_emit_user_extensions(m_desc.extensions, m_fragment);
  }

  int mv_varying_location = 0;
  if(mv_fragment_plumbing)
  {
    // First location free of user varyings (VERTEX_OUTPUTS and
    // FRAGMENT_INPUTS both count — they describe the same interface).
    for(const auto& attr : m_desc.vertex_outputs)
      mv_varying_location = std::max(mv_varying_location, attr.location + 1);
    for(const auto& attr : m_desc.fragment_inputs)
      mv_varying_location = std::max(mv_varying_location, attr.location + 1);

    const auto nv = std::to_string(m_desc.multiview_count);
    m_vertex += "#define VIEW_INDEX int(uint(gl_ViewIndex))\n";
    m_vertex += "#define NUM_VIEWS " + nv + "\n";
    m_vertex += fmt::format(
        "layout(location = {}) flat out uint isf_ViewIndexVarying;\n",
        mv_varying_location);

    m_fragment += "#define NUM_VIEWS " + nv + "\n";
    m_fragment += fmt::format(
        "layout(location = {}) flat in uint isf_ViewIndexVarying;\n",
        mv_varying_location);
    m_fragment += "#define VIEW_INDEX int(isf_ViewIndexVarying)\n";
  }

  if(m_desc.primitive_data)
  {
    int location = mv_fragment_plumbing ? mv_varying_location + 1 : 0;
    for(const auto& attr : m_desc.vertex_outputs)
      location = std::max(location, attr.location + 1);
    for(const auto& attr : m_desc.fragment_inputs)
      location = std::max(location, attr.location + 1);

    m_vertex += fmt::format(
        "layout(location = {}) flat out int isf_PrimitiveIDVarying;\n"
        "layout(location = {}) out vec3 isf_BarycentricVarying;\n",
        location, location + 1);
    m_fragment += fmt::format(
        "layout(location = {}) flat in int isf_PrimitiveIDVarying;\n"
        "layout(location = {}) in vec3 isf_BarycentricVarying;\n"
        "#define PRIMITIVE_ID isf_PrimitiveIDVarying\n"
        "#define BARYCENTRIC isf_BarycentricVarying\n",
        location, location + 1);
  }

  // Point sprites on Direct3D, see raw_raster_point_quads(). The vertex stage
  // runs once per quad corner with one instance per point, so the shader's
  // point index is the instance index there; ISF_POINT_VERTEX_INDEX /
  // ISF_POINT_INSTANCE_INDEX / ISF_POINT_COORD stand in for gl_VertexIndex /
  // gl_InstanceIndex / gl_PointCoord in the user's code (rewritten below) and
  // are those builtins on every other target.
  const bool point_quads = raw_raster_point_quads(m_desc);
  if(point_quads)
  {
    // First location past the user varyings, the multiview view index and
    // the two primitive-data varyings, which take the same first free slot.
    int location = mv_fragment_plumbing ? mv_varying_location + 1 : 0;
    for(const auto& attr : m_desc.vertex_outputs)
      location = std::max(location, attr.location + 1);
    for(const auto& attr : m_desc.fragment_inputs)
      location = std::max(location, attr.location + 1);
    if(m_desc.primitive_data)
      location += 2;

    m_vertex += fmt::format(
        "#if defined(QSHADER_HLSL)\n"
        "layout(location = {}) out vec2 isf_PointCoordVarying;\n"
        "int isf_PointVertexIndex;\n"
        "#define ISF_POINT_VERTEX_INDEX isf_PointVertexIndex\n"
        "#define ISF_POINT_INSTANCE_INDEX 0\n"
        "#else\n"
        "#define ISF_POINT_VERTEX_INDEX gl_VertexIndex\n"
        "#define ISF_POINT_INSTANCE_INDEX gl_InstanceIndex\n"
        "#endif\n",
        location);
    m_fragment += fmt::format(
        "#if defined(QSHADER_HLSL)\n"
        "layout(location = {}) in vec2 isf_PointCoordVarying;\n"
        "#define ISF_POINT_COORD isf_PointCoordVarying\n"
        "#else\n"
        "#define ISF_POINT_COORD gl_PointCoord\n"
        "#endif\n",
        location);
  }

  // LAYER_INDEX for layered outputs.
  {
    bool has_layered_output = (m_desc.multiview_count >= 2);
    for(const auto& out : m_desc.outputs)
      if(out.layers > 1)
        has_layered_output = true;
    if(has_layered_output)
      m_fragment += "#define LAYER_INDEX gl_Layer\n";
  }

  // Write down the inputs / outputs
  {
    // Integer / boolean types require the `flat` interpolation qualifier on
    // varyings (VERTEX_OUTPUTS → FRAGMENT_INPUTS). Without it, Vulkan GLSL
    // compilation fails: "'uint' : must be qualified as flat in".
    auto needs_flat = [](attribute_type t) {
      return (t >= attribute_type::Int && t <= attribute_type::Uint4)
          || (t >= attribute_type::Bool && t <= attribute_type::Bool4);
    };

    // Interpolation qualifier for a varying: user-specified (if valid) wins
    // over the auto "flat" promotion for integer/bool types.
    auto interp_qualifier = [&](const vertex_attribute& a) -> const char* {
      if(a.interpolation == "flat") return "flat";
      if(a.interpolation == "noperspective") return "noperspective";
      if(a.interpolation == "centroid") return "centroid";
      if(a.interpolation == "sample") return "sample";
      if(a.interpolation == "smooth") return ""; // default, no keyword needed
      return needs_flat(a.type) ? "flat" : "";
    };

    // Vertex
    for(auto& attr : m_desc.vertex_inputs)
      m_vertex += fmt::format(
          "layout(location = {}) in {} {};\n", attr.location,
          attribute_type_map.at((int)attr.type), attr.name);
    for(auto& attr : m_desc.vertex_outputs)
      m_vertex += fmt::format(
          "layout(location = {}) {} out {} {};\n", attr.location,
          interp_qualifier(attr),
          attribute_type_map.at((int)attr.type), attr.name);

    for(auto& attr : m_desc.fragment_inputs)
      m_fragment += fmt::format(
          "layout(location = {}) {} in {} {};\n", attr.location,
          interp_qualifier(attr),
          attribute_type_map.at((int)attr.type), attr.name);
    for(auto& attr : m_desc.fragment_outputs)
      m_fragment += fmt::format(
          "layout(location = {}) out {} {};\n", attr.location,
          attribute_type_map.at((int)attr.type), attr.name);

    // Clip / cull distances: the user-declared count sizes the gl_ClipDistance /
    // gl_CullDistance arrays, which must be explicit on Vulkan GLSL.
    //
    // They have to be redeclared INSIDE gl_PerVertex, not as bare globals. Both
    // are built-ins already declared in that block, so
    //     out float gl_ClipDistance[2];
    // is a redeclaration that changes their qualification, and the compiler says
    // exactly that: "cannot change qualification of gl_ClipDistance". Redeclaring
    // the block instead is the form the spec provides for resizing them, and it
    // has to carry gl_Position and gl_PointSize too since redeclaring a built-in
    // block replaces it, and the generated main() below writes gl_PointSize.
    if(m_desc.clip_distances > 0 || m_desc.cull_distances > 0)
    {
      m_vertex += "out gl_PerVertex {\n  vec4 gl_Position;\n  float gl_PointSize;\n";
      if(m_desc.clip_distances > 0)
        m_vertex += fmt::format(
            "  float gl_ClipDistance[{}];\n", m_desc.clip_distances);
      if(m_desc.cull_distances > 0)
        m_vertex += fmt::format(
            "  float gl_CullDistance[{}];\n", m_desc.cull_distances);
      m_vertex += "};\n";
    }

    // Conservative-depth qualifier on gl_FragDepth. Allowed values map to
    // GLSL layout qualifiers: greater/less/unchanged/any.
    if(!m_desc.depth_layout.empty())
    {
      std::string dl = m_desc.depth_layout;
      for(auto& c : dl) c = (char)tolower((unsigned char)c);
      const char* q = nullptr;
      if(dl == "greater")        q = "depth_greater";
      else if(dl == "less")      q = "depth_less";
      else if(dl == "unchanged") q = "depth_unchanged";
      else if(dl == "any")       q = "depth_any";
      if(q)
        m_fragment += fmt::format(
            "layout({}) out float gl_FragDepth;\n", q);
    }
  }
  std::string material_block;
  {
    auto vertex
        = isf_emit_raw_pipeline_resources(d, is_graphics_visibility, stage_text::Vertex);
    auto fragment = isf_emit_raw_pipeline_resources(
        d, is_graphics_visibility, stage_text::Fragment);
    material_block = std::move(fragment.material_block);

    int model_ubo_binding = fragment.next_binding;
    std::string both = fmt::format(
        R"_(layout(std140, binding = {}) uniform model_material_t {{
  mat4 MODEL_;
}} isf_model_uniforms;

#define MODEL_MATRIX isf_model_uniforms.MODEL_
)_",
        model_ubo_binding);

    // VIEW_INDEX is defined below.
    if(m_injected_camera_aux)
      both += isf_camera_accessors;

    m_vertex += vertex.glsl + both;
    m_fragment += fragment.glsl + both;
  }

  // Every IMG_* accessor -- IMG_NORM_PIXEL, IMG_PIXEL, IMG_THIS_PIXEL, the
  // depth and cube variants, TEX_DIMENSIONS -- lives in defaultFunctions, which
  // parse_isf, parse_shadertoy and parse_shadertoy_json all emit.
  m_fragment += GLSL45.defaultFunctions;

  // defaultFunctions carries the ONE definition of isf_FragCoord (and of the
  // whole IMG_* family) that every generated fragment stage gets. It has to
  // stay the only one.
  //
  // The raw-raster path replaces gl_FragCoord → isf_FragCoord and, back when
  // its FS prelude did not include defaultFunctions, appended a second
  // definition of the macro here so that a shader using gl_FragCoord would not
  // hit "isf_FragCoord : undeclared identifier". The line above then started
  // emitting defaultFunctions and the appended copy became a redefinition —
  // silently, because the two guards do not agree: defaultFunctions branches on
  // QSHADER_SPIRV alone, the appended copy branched on
  // QSHADER_SPIRV || QSHADER_HLSL || QSHADER_MSL.
  //
  // ShaderCache sets setPerTargetCompilation(true), so the source is
  // preprocessed once per target with that target's QSHADER_* macro defined:
  //
  //   SPIR-V target  both branches take the flipped form   -> same text, legal
  //   GLSL target    both branches take gl_FragCoord       -> same text, legal
  //   HLSL / MSL     defaultFunctions gives gl_FragCoord,
  //                  the copy gives the flipped form       -> DIFFERENT text
  //
  // and glslang rejects a redefinition with different substitutions. So every
  // raw-raster fragment stage failed to bake on Direct3D and on Metal, while
  // baking fine on the two backends CI covers. That was 101 of the 105 shader
  // bake failures in a full d3d11 test run, and the single cause behind 21 of
  // the 23 tests that fail on both D3D backends and pass on Vulkan and OpenGL.
  //
  // Reproduced with Qt 6.4.2's qsb -p on the generated shader captured from the
  // failing run: --hlsl 50 and --msl 12 fail with exactly
  //   ERROR: :123: '#define' : Macro redefined; different substitutions: isf_FragCoord
  // while SPIR-V and --glsl 460 bake; with this block gone all four bake.

  // Prologue / epilogue hooks. The shader calls these itself -- first and last
  // statement of its main -- exactly as an ISF vertex shader does. The
  // generated entry point must NOT call them too: isf_vertShaderFinish()
  // negates gl_Position.y, so running it twice cancels it and mirrors the
  // picture back on Metal and D3D.
  // The camera accessors index through VIEW_INDEX, which the multiview
  // plumbing only defines when MULTIVIEW >= 2. Give the single-view case the
  // same spelling so one macro is correct in both.
  if(m_desc.multiview_count < 2)
  {
    m_vertex += "#define VIEW_INDEX 0\n";
    m_fragment += "#define VIEW_INDEX 0\n";
  }

  const std::string depth_convention = isf_depth_convention(m_desc);
  m_vertex += depth_convention;
  m_fragment += depth_convention;

  m_vertex += "void isf_vertShaderInit()\n{\n";
  if(mv_fragment_plumbing)
    m_vertex += "  isf_ViewIndexVarying = uint(gl_ViewIndex);\n";
  m_vertex += "}\n";
  m_vertex += "void isf_vertShaderFinish()\n{\n";
  if(renders_cube_faces(m_desc))
    m_vertex += "#if defined(QSHADER_HLSL) || defined(QSHADER_MSL) || defined(QSHADER_SPIRV)\n";
  else
    m_vertex += "#if defined(QSHADER_HLSL) || defined(QSHADER_MSL)\n";
  m_vertex += "  gl_Position.y = -gl_Position.y;\n";
  m_vertex += "#endif\n";
  m_vertex += "}\n";

  // Add the actual vert / frag code
  // Every RAW_RASTER shader writes its own main(), so rename it and run it
  // from a generated wrapper (below) that owns the real entry point.
  m_vertex += "#define main isf_rawraster_user_main\n";
  if(point_quads)
  {
    std::string vs = m_sourceVertex;
    boost::replace_all(vs, "gl_VertexIndex", "ISF_POINT_VERTEX_INDEX");
    boost::replace_all(vs, "gl_InstanceIndex", "ISF_POINT_INSTANCE_INDEX");
    m_vertex += vs;
  }
  else
  {
    m_vertex += m_sourceVertex;
  }
  m_vertex += '\n';
  isf_refuse_sampled_storage_images(fragWithoutISF, m_desc);
  isf_refuse_sampled_storage_images(m_sourceVertex, m_desc);
  isf_rewrite_straight_sampling(fragWithoutISF, m_desc);
  if(point_quads)
    boost::replace_all(fragWithoutISF, "gl_PointCoord", "ISF_POINT_COORD");
  std::vector<std::string> premultiplied;
  if(m_desc.layer.enabled())
  {
    for(const auto& t : m_desc.layer.targets)
      if(!t.blend && premultiplied_by_engine(resolve_alpha(m_desc), t.composite))
        premultiplied.push_back(t.name);
  }
  else if(!declares_blend(m_desc.default_state))
  {
    std::string single;
    for(const auto& fo : m_desc.fragment_outputs)
    {
      single = fo.name;
      break;
    }
    premultiplied = isf_engine_premultiplied_outputs(m_desc, single);
  }
  if(premultiplied.empty())
  {
    m_fragment += fragWithoutISF;
  }
  else
  {
    m_fragment += "#define main isf_rawraster_user_fragment_main\n";
    m_fragment += fragWithoutISF;
    m_fragment += "\n#undef main\nvoid main()\n{\n  isf_rawraster_user_fragment_main();\n";
    m_fragment += isf_premultiply_statements(premultiplied);
    m_fragment += "}\n";
  }

  if(m_desc.layer.resolve.declared)
  {
    auto& r = m_desc.layer.resolve;
    std::string fs = GLSL45.versionPrelude;
    fs += isf_emit_user_extensions(m_desc.extensions, fs);
    fs += "#define ISF_RESOLVE_PASS 1\n";
    if(point_quads)
      fs += "#define ISF_POINT_COORD vec2(0.5)\n";
    fs += fmt::format("layout(location = 0) out vec4 {};\n", r.output);
    fs += GLSL45.defaultUniforms;
    fs += isf_emit_types_struct(d.types);
    fs += material_block;
    int binding = 3;
    for(const auto& t : m_desc.layer.targets)
      fs += fmt::format("layout(binding = {}) uniform sampler2D {};\n", binding++, t.name);
    if(!r.depth_input.empty())
      fs += fmt::format(
          "layout(binding = {}) uniform sampler2D {};\n", binding++, r.depth_input);
    fs += GLSL45.defaultFunctions;
    fs += "#define VIEW_INDEX 0\n";
    fs += depth_convention;
    fs += "#define LAYER_TEXEL(tex) texelFetch(tex, ivec2(gl_FragCoord.xy), 0)\n";

    const auto composite = r.composite != composite_mode::unspecified ? r.composite
                                                                      : resolve_composite(d);
    if(!r.blend && premultiplied_by_engine(resolve_alpha(d), composite))
    {
      fs += "#define main isf_rawraster_user_resolve_main\n";
      fs += fragWithoutISF;
      fs += "\n#undef main\nvoid main()\n{\n  isf_rawraster_user_resolve_main();\n";
      fs += isf_premultiply_statements({r.output});
      fs += "}\n";
    }
    else
    {
      fs += fragWithoutISF;
    }
    boost::replace_all(fs, "gl_FragColor", "isf_FragColor");
    boost::replace_all(fs, "vv_Frag", "isf_Frag");
    r.fragment = std::move(fs);
  }

  // Multiview wrapper main: writes the injected view-index varying, then
  // runs the user's (renamed) main. See the VIEW_INDEX plumbing note above.
  // Generated entry point for every raw-raster vertex shader: it runs the
  // shader's (renamed) main, publishes gl_ViewIndex to the fragment stage for
  // multiview, gives points their default size and, on D3D, grows them into
  // quads. It applies no clip-space correction. A raw-raster shader multiplies
  // by clipSpaceCorrMatrix itself, which covers Vulkan (ccmY = -1); the Metal
  // and D3D Y flip, which ISF mode gets from isf_vertShaderApplyClipSpace, is
  // the shader's own call to the isf_vertShaderFinish() defined above. Every
  // node class lands its picture in the same memory order that way.
  m_vertex += "#undef main\n";
  m_vertex += "void main()\n{\n";
  if(point_quads)
  {
    m_vertex += "  gl_PointSize = 1.0;\n";
    m_vertex += "#if defined(QSHADER_HLSL)\n";
    m_vertex += "  isf_PointVertexIndex = gl_InstanceIndex;\n";
    m_vertex += "#endif\n";
  }
  else if(m_desc.multiview_count < 2 || m_desc.default_state.topology == "points")
  {
    m_vertex += "#if !defined(QSHADER_HLSL)\n";
    m_vertex += "  gl_PointSize = 1.0;\n";
    m_vertex += "#endif\n";
  }
  m_vertex += "  isf_rawraster_user_main();\n";
  if(point_quads)
  {
    // Grow the point into a quad of gl_PointSize pixels around its centre, in
    // the final clip space (after the user's isf_vertShaderFinish), so the
    // offset is the same number of pixels on every axis. Corner (s, t) is the
    // gl_PointCoord of that corner: s grows to the right, t towards the next
    // row in memory, as on the backends that rasterize points themselves. A
    // point the shader collapses with w = 0 stays degenerate.
    m_vertex += "#if defined(QSHADER_HLSL)\n";
    m_vertex += "  {\n";
    m_vertex += "    const vec2 isf_corners[6] = vec2[6](vec2(-1.0, -1.0), vec2(1.0, -1.0), "
                "vec2(-1.0, 1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, 1.0));\n";
    m_vertex += "    vec2 isf_corner = isf_corners[gl_VertexIndex % 6];\n";
    m_vertex += "    float isf_point_size = max(gl_PointSize, 1.0);\n";
    m_vertex += "    gl_Position.xy += isf_corner * (isf_point_size / RENDERSIZE.xy) * gl_Position.w;\n";
    m_vertex += "    isf_PointCoordVarying = vec2(0.5 + 0.5 * isf_corner.x, 0.5 - 0.5 * isf_corner.y);\n";
    m_vertex += "  }\n";
    m_vertex += "#endif\n";
  }
  if(m_desc.multiview_count < 2 || m_desc.default_state.topology == "points")
  {
    // Vulkan and GL clamp the point size to their minimum, 1 pixel. Metal does
    // not: a point smaller than a pixel rasterizes nothing. A shader that
    // scales gl_PointSize with a sub-unit factor would draw a cloud everywhere
    // but on Metal, so give Metal the size the other backends draw.
    m_vertex += "#if defined(QSHADER_MSL)\n";
    m_vertex += "  gl_PointSize = max(gl_PointSize, 1.0);\n";
    m_vertex += "#endif\n";
  }
  if(m_desc.primitive_data)
  {
    std::string topology = m_desc.default_state.topology.value_or("triangles");
    for(auto& c : topology)
      c = (char)std::tolower((unsigned char)c);
    const char* id = "gl_VertexIndex / 3";
    const char* corner = "gl_VertexIndex % 3";
    if(topology == "triangle_strip")
    {
      id = "gl_VertexIndex";
    }
    else if(topology == "triangle_fan")
    {
      id = "max(gl_VertexIndex - 1, 0)";
      corner = "(gl_VertexIndex == 0 ? 0 : 1 + (gl_VertexIndex - 1) % 2)";
    }
    else if(topology == "lines" || topology == "line_list")
    {
      id = "gl_VertexIndex / 2";
      corner = "gl_VertexIndex % 2";
    }
    else if(topology == "line_strip")
    {
      id = "gl_VertexIndex";
      corner = "gl_VertexIndex % 2";
    }
    else if(topology == "points")
    {
      id = point_quads ? "ISF_POINT_VERTEX_INDEX" : "gl_VertexIndex";
      corner = "0";
    }
    m_vertex += fmt::format(
        "  isf_PrimitiveIDVarying = {};\n"
        "  int isf_corner = {};\n"
        "  isf_BarycentricVarying = vec3(isf_corner == 0, isf_corner == 1, isf_corner == 2);\n",
        id, corner);
  }
  m_vertex += "}\n";

  // Replace the special ISF stuff
  boost::replace_all(m_fragment, "gl_FragColor", "isf_FragColor");
  boost::replace_all(m_fragment, "vv_Frag", "isf_Frag");

  // Sanity-check ATTRIBUTES.TYPE references — see helper above.
  validate_attribute_types(m_desc);
}

// --- RAW_RAYTRACE_PIPELINE ---------------------------------------------------

std::string raytrace_capability_defines(const raytrace_capabilities& caps)
{
  std::string out;
  if(caps.invocation_reorder)
    out += "#define ISF_RT_INVOCATION_REORDER 1\n";
  if(caps.opacity_micromap)
    out += "#define ISF_RT_OPACITY_MICROMAP 1\n";
  out += "#define ISF_RT_MAX_RECURSION_DEPTH " + std::to_string(caps.max_recursion_depth)
         + "\n";
  return out;
}

bool raytrace_visibility(std::string_view vis)
{
  return vis != "none";
}

std::string
raytrace_count_error(std::size_t ray_types, std::size_t miss, std::size_t hit_groups)
{
  if(ray_types > raytrace_limits::max_ray_types)
    return fmt::format(
        "RAY_TYPES declares {} ray types; a pipeline can have at most {}. The ray "
        "type and the number of ray types are the sbtRecordOffset and "
        "sbtRecordStride of traceRayEXT, which only reads 4 bits of each: with 16 "
        "the stride would be read as 0.",
        ray_types, raytrace_limits::max_ray_types);
  if(miss > raytrace_limits::max_miss)
    return fmt::format(
        "MISS declares {} stages; a pipeline can have at most {}: every stage of "
        "the generated code defines one index macro per entry.",
        miss, raytrace_limits::max_miss);
  if(hit_groups > raytrace_limits::max_hit_groups)
    return fmt::format(
        "HIT_GROUPS declares {} hit groups; a pipeline can have at most {}: every "
        "stage of the generated code defines one index macro per entry.",
        hit_groups, raytrace_limits::max_hit_groups);
  return {};
}

const std::vector<std::string>& parser::raytrace_stages() const
{
  return m_raytrace_stages;
}

namespace
{
constexpr std::string_view raytrace_stage_keyword(raytrace_stage_kind k) noexcept
{
  switch(k)
  {
    case raytrace_stage_kind::raygen:
      return "raygen";
    case raytrace_stage_kind::miss:
      return "miss";
    case raytrace_stage_kind::closest_hit:
      return "closest_hit";
    case raytrace_stage_kind::any_hit:
      return "any_hit";
    case raytrace_stage_kind::intersection:
      return "intersection";
    case raytrace_stage_kind::callable:
      return "callable";
  }
  return "";
}

std::optional<raytrace_stage_kind> raytrace_stage_from_keyword(std::string k)
{
  boost::algorithm::to_lower(k);
  if(k == "raygen" || k == "rgen")
    return raytrace_stage_kind::raygen;
  if(k == "miss" || k == "rmiss")
    return raytrace_stage_kind::miss;
  if(k == "closest_hit" || k == "closesthit" || k == "rchit")
    return raytrace_stage_kind::closest_hit;
  if(k == "any_hit" || k == "anyhit" || k == "rahit")
    return raytrace_stage_kind::any_hit;
  if(k == "intersection" || k == "rint")
    return raytrace_stage_kind::intersection;
  if(k == "callable" || k == "rcall")
    return raytrace_stage_kind::callable;
  return std::nullopt;
}

std::string raytrace_upper(std::string s)
{
  for(char& c : s)
    c = (char)std::toupper((unsigned char)c);
  return s;
}

// Byte size of a payload / hit attribute / callable data TYPE: 4 per float,
// int, uint or bool component, 8 per double, through arrays and TYPES structs.
// 0 when the type is not one the header describes, or when what it describes
// is not a size: 2^30 bytes or more, a struct that contains itself, structs
// nested more than 64 deep.
//
// Each TYPES struct is sized once, whatever the number of fields that use it.
class raytrace_type_sizer
{
public:
  explicit raytrace_type_sizer(const std::vector<descriptor::type_definition>& types)
      : m_types{types}
      , m_sizes(types.size(), unknown)
  {
    // Of two types of the same name, the first.
    m_index.reserve(types.size());
    for(std::size_t t = 0; t < types.size(); t++)
      m_index.emplace(types[t].name, t);
  }

  int size(std::string_view type, int depth = 0)
  {
    const array_type at = parse_array_type(type);
    int64_t count = 1;
    for(int64_t e : at.extents)
    {
      if(e <= 0 || e >= limit)
        return 0;
      count *= e; // both below 2^30
      if(count >= limit)
        return 0;
    }

    const int64_t base = base_size(at.base, depth);
    if(base <= 0)
      return 0;
    const int64_t total = base * count; // both below 2^30
    return total < limit ? (int)total : 0;
  }

private:
  static constexpr int64_t limit = int64_t(1) << 30;
  static constexpr int max_depth = 64;
  static constexpr int unknown = -1;
  static constexpr int in_progress = -2;

  int64_t base_size(std::string_view b, int depth)
  {
    if(b == "float" || b == "int" || b == "uint" || b == "bool")
      return 4;
    if(b == "double")
      return 8;
    if(auto m = ctre::match<"([iubd]?)vec([234])">(b))
      return (m.get<1>().to_view() == "d" ? 8 : 4) * (m.get<2>().to_view()[0] - '0');
    if(auto m = ctre::match<"(d?)mat([234])(x([234]))?">(b))
    {
      const int cols = m.get<2>().to_view()[0] - '0';
      const int rows = m.get<4>() ? m.get<4>().to_view()[0] - '0' : cols;
      return (m.get<1>().to_view() == "d" ? 8 : 4) * cols * rows;
    }

    const auto it = m_index.find(b);
    if(it == m_index.end())
      return 0;
    const std::size_t t = it->second;
    if(m_sizes[t] != unknown)
      return m_sizes[t] == in_progress ? 0 : m_sizes[t];
    if(depth >= max_depth)
      return 0;
    m_sizes[t] = in_progress;
    int64_t sum = 0;
    for(const auto& f : m_types[t].layout)
    {
      const int fs = size(f.type, depth + 1);
      if(fs == 0 || (sum += fs) >= limit)
      {
        sum = 0;
        break;
      }
    }
    m_sizes[t] = (int)sum;
    return sum;
  }

  const std::vector<descriptor::type_definition>& m_types;
  // The index of each type by its name: a struct of many fields looks the
  // type of each one up.
  ossia::hash_map<std::string_view, std::size_t> m_index;
  std::vector<int> m_sizes;
};

// A PAYLOADS / HIT_ATTRIBUTES / CALLABLE_DATA TYPE is pasted into a variable
// declaration: it has to be the name of a type, optionally followed by array
// sizes. A name the header does not know is taken to be a struct the shader
// declares in its GLSL.
void validate_raytrace_type(
    const std::string& who, const std::string& type,
    const std::vector<descriptor::type_definition>& types)
{
  static const ossia::flat_set<std::string_view> not_a_data_type{
      // GLSL 4.60 keywords that are no type
      "const", "uniform", "buffer", "shared", "attribute", "varying", "coherent",
      "volatile", "restrict", "readonly", "writeonly", "layout", "centroid", "flat",
      "smooth", "noperspective", "patch", "sample", "invariant", "precise", "break",
      "continue", "do", "for", "while", "switch", "case", "default", "if", "else",
      "subroutine", "in", "out", "inout", "true", "false", "discard", "return", "lowp",
      "mediump", "highp", "precision", "struct", "void",
      // reserved for future use
      "common", "partition", "active", "asm", "class", "union", "enum", "typedef",
      "template", "this", "resource", "goto", "inline", "noinline", "public", "static",
      "extern", "external", "interface", "long", "short", "half", "fixed", "unsigned",
      "superp", "input", "output", "filter", "sizeof", "cast", "namespace", "using",
      // types that are handles, not data
      "atomic_uint", "accelerationStructureEXT", "rayQueryEXT", "hitObjectEXT",
      "hitObjectNV"};

  const array_type at = parse_array_type(type);
  const std::string base{at.base};
  const auto fail = [&](const std::string& why) {
    throw invalid_file{
        who + ": TYPE \"" + type + "\" " + why
        + " Give a GLSL type (float, vec3, mat4...), the NAME of a TYPES entry, or "
          "the name of a struct the shader declares, optionally with array sizes "
          "(vec4[3])."};
  };

  if(!is_glsl_identifier(base))
    fail("is not the name of a type.");
  for(int64_t e : at.extents)
    if(e <= 0)
      fail("has an array size that is not a positive integer constant.");

  for(const auto& t : types)
    if(t.name == base)
      return;
  if(not_a_data_type.contains(base)
     || ctre::match<
         "[iu]?(sampler|image|texture)(1D|2D|3D|Cube|2DRect|Buffer|2DMS)(Array)?(Shadow)?">(
         base)
     // Two expressions, not one alternation: MSVC runs out of template depth on it.
     || ctre::match<"samplerShadow|sampler|[iu]?subpassInput(MS)?">(base))
    fail("is not a type a ray can carry.");
  if(base.starts_with("gl_") || base.find("__") != std::string::npos)
    fail("is a name GLSL reserves.");
}

// Whether a line of code (comments removed) calls something that runs a miss
// stage: traceRayEXT, hitObjectTraceRay*, hitObjectRecordMiss*.
bool raytrace_line_traces(std::string_view code)
{
  const auto ident = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
  static constexpr std::string_view whole[] = {"traceRayEXT"};
  static constexpr std::string_view prefixes[] = {"hitObjectTraceRay", "hitObjectRecordMiss"};
  const auto find = [&](std::string_view needle, bool is_prefix) {
    for(auto p = code.find(needle); p != std::string_view::npos;
        p = code.find(needle, p + 1))
    {
      if(p > 0 && ident(code[p - 1]))
        continue;
      const auto after = p + needle.size();
      if(!is_prefix && after < code.size() && ident(code[after]))
        continue;
      return true;
    }
    return false;
  };
  for(auto n : whole)
    if(find(n, false))
      return true;
  for(auto n : prefixes)
    if(find(n, true))
      return true;
  return false;
}

// One `#pragma stage <kind> [name]` section of the source.
struct raytrace_section
{
  raytrace_stage_kind kind{};
  std::string name;
  std::string code; // starts with the #line that maps it back to the source
  // The #line directive of the #pragma line itself: what the stage's payload,
  // hit attribute and callable data declarations are reported on.
  std::string pragma_directive;
  int line{};       // of the #pragma line
  int trace_line{}; // of its first call that runs a miss stage, 0 without one
  bool used{false};
};

struct raytrace_sections
{
  std::string common;
  int common_trace_line{};
  std::vector<raytrace_section> stages;
};

// Splits what follows the header. `first_line` is the source line the body
// starts on. Lines are counted as the GLSL compiler will count them: a #line
// directive in the body (the engine frames #include'd files with them) sets
// the number of the line after it, so the #line put in front of each section
// points at the file and line the author wrote.
//
// Comments are followed across lines: a `#pragma stage` inside a block
// comment opens nothing. Conditional compilation is not: one inside an
// `#if 0` region does open a section (telling would take a preprocessor).
raytrace_sections raytrace_split_sections(std::string_view body, int first_line)
{
  raytrace_sections res;
  std::string* current = &res.common;
  int* current_trace_line = &res.common_trace_line;
  bool in_comment = false;
  std::string code; // the current line without its comments

  int line = first_line;
  std::string file; // the "file" operand of the last #line, quotes included

  const auto line_directive = [&](int n) {
    std::string l = "#line " + std::to_string(n);
    if(!file.empty())
      l += " " + file;
    l += "\n";
    return l;
  };
  *current += line_directive(line);

  std::size_t pos = 0;
  while(pos < body.size())
  {
    std::size_t eol = body.find('\n', pos);
    const bool has_eol = eol != std::string_view::npos;
    if(!has_eol)
      eol = body.size();
    const std::string_view text = body.substr(pos, eol - pos);
    pos = has_eol ? eol + 1 : eol;

    // The line as the GLSL preprocessor sees it: a comment is a blank. A
    // quoted string (the file of a #line) is kept whole, slashes included.
    code.clear();
    for(std::size_t i = 0; i < text.size();)
    {
      if(in_comment)
      {
        const auto close = text.find("*/", i);
        if(close == std::string_view::npos)
          break;
        in_comment = false;
        code.push_back(' ');
        i = close + 2;
      }
      else if(text.compare(i, 2, "//") == 0)
        break;
      else if(text.compare(i, 2, "/*") == 0)
      {
        in_comment = true;
        i += 2;
      }
      else if(text[i] == '"')
      {
        auto close = text.find('"', i + 1);
        if(close == std::string_view::npos)
          close = text.size() - 1;
        code.append(text.substr(i, close - i + 1));
        i = close + 1;
      }
      else
        code.push_back(text[i++]);
    }

    // Tokens of a preprocessor line.
    std::vector<std::string_view> tok;
    if(const auto first = code.find_first_not_of(" \t\r\f\v");
       first != std::string::npos && code[first] == '#')
    {
      const std::string_view c{code};
      std::size_t i = 0;
      while(i < c.size())
      {
        while(i < c.size() && std::isspace((unsigned char)c[i]))
          i++;
        std::size_t j = i;
        while(j < c.size() && !std::isspace((unsigned char)c[j]))
          j++;
        if(j > i)
          tok.push_back(c.substr(i, j - i));
        i = j;
      }
    }
    if(*current_trace_line == 0 && raytrace_line_traces(code))
      *current_trace_line = line;
    // "# pragma" is the same directive as "#pragma".
    if(!tok.empty() && tok[0] == "#" && tok.size() > 1)
    {
      tok.erase(tok.begin());
      static constexpr std::string_view names[] = {"#pragma", "#line"};
      if(tok[0] == "pragma")
        tok[0] = names[0];
      else if(tok[0] == "line")
        tok[0] = names[1];
    }

    if(tok.size() >= 2 && tok[0] == "#pragma" && tok[1] == "stage")
    {
      const std::string where = "line " + std::to_string(line) + ": ";
      if(tok.size() < 3)
        throw invalid_file{
            where
            + "\"#pragma stage\" needs a stage kind: raygen, miss, closest_hit, "
              "any_hit, intersection or callable."};
      const auto kind = raytrace_stage_from_keyword(std::string{tok[2]});
      if(!kind)
        throw invalid_file{
            where + "\"#pragma stage " + std::string{tok[2]}
            + "\": unknown stage kind. Use raygen, miss, closest_hit, any_hit, "
              "intersection or callable."};

      raytrace_section s;
      s.kind = *kind;
      s.line = line;
      if(tok.size() >= 4)
        s.name = tok[3];
      if(tok.size() >= 5)
        throw invalid_file{
            where + "\"#pragma stage\" takes a kind and one name; found \""
            + std::string{tok[4]} + "\" after the name."};
      if(s.name.empty() && s.kind == raytrace_stage_kind::raygen)
        s.name = "raygen";
      if(s.name.empty())
        throw invalid_file{
            where + "\"#pragma stage " + std::string{raytrace_stage_keyword(s.kind)}
            + "\" needs a name, the one MISS / HIT_GROUPS / CALLABLES refer to it by."};
      if(!is_glsl_identifier(s.name))
        throw invalid_file{
            where + "stage name \"" + s.name + "\" must be a GLSL identifier."};
      for(const auto& other : res.stages)
        if(other.kind == s.kind && other.name == s.name)
          throw invalid_file{
              where + "stage \"" + std::string{raytrace_stage_keyword(s.kind)} + " "
              + s.name + "\" is already defined at line " + std::to_string(other.line)
              + "."};
      // Every compiled stage is a copy of the common code and of the
      // declarations of the header: their number is what bounds the size of
      // the generated code.
      if(res.stages.size() >= raytrace_limits::max_stages)
        throw invalid_file{
            where + "the file has more than "
            + std::to_string(raytrace_limits::max_stages)
            + " \"#pragma stage\" sections; a pipeline can have at most "
            + std::to_string(raytrace_limits::max_stages) + "."};

      s.pragma_directive = line_directive(line);
      line++;
      s.code = line_directive(line);
      res.stages.push_back(std::move(s));
      current = &res.stages.back().code;
      current_trace_line = &res.stages.back().trace_line;
      continue;
    }

    current->append(text);
    current->push_back('\n');

    if(tok.size() >= 2 && tok[0] == "#line")
    {
      int n = 0;
      const auto [p, ec] = std::from_chars(tok[1].data(), tok[1].data() + tok[1].size(), n);
      // A line number the counting below can go on from: a negative one is
      // no #line operand, and one near INT_MAX would overflow on the lines
      // that follow. Such a directive is left to the compiler to refuse.
      if(ec == std::errc{} && p == tok[1].data() + tok[1].size() && n >= 0
         && n <= (std::numeric_limits<int>::max() >> 1))
      {
        line = n;
        // The operand after the number: a quoted file name, which may hold
        // blanks ("my shaders/common.glsl"), or a source string number.
        // Anything else is not a #line operand and is not repeated.
        std::string_view rest
            = std::string_view{code}.substr((tok[1].data() + tok[1].size()) - code.data());
        while(!rest.empty() && std::isspace((unsigned char)rest.front()))
          rest.remove_prefix(1);
        if(!rest.empty() && rest.front() == '"')
        {
          if(const auto close = rest.find('"', 1); close != std::string_view::npos)
            file = rest.substr(0, close + 1);
        }
        else if(!rest.empty())
        {
          std::size_t digits = 0;
          while(digits < rest.size() && std::isdigit((unsigned char)rest[digits]))
            digits++;
          if(digits > 0
             && (digits == rest.size() || std::isspace((unsigned char)rest[digits])
                 || rest[digits] == '/'))
            file = rest.substr(0, digits);
        }
        continue;
      }
    }
    line++;
  }
  return res;
}

}

void parser::parse_raw_raytrace_pipeline()
{
  using namespace std::literals;

  auto [end, desc] = parse_header(m_sourceFragment, header_mode::raytrace);
  // Every stage sees every resource: any VISIBILITY but "none" binds it.
  default_image_visibility(desc, "fragment");
  m_desc = std::move(desc);
  m_desc.mode = isf::descriptor::RawRaytrace;
  m_raytrace_stages.clear();
  m_vertex.clear();
  m_fragment.clear();

  auto& d = m_desc;
  auto& rt = d.raytrace;

  // One trace per invocation of the execution model; no ISF passes.
  d.passes.clear();
  d.pass_targets.clear();
  d.passes.push_back(isf::pass{});

  // --- What belongs to a raster pipeline ---
  if(!d.vertex_inputs.empty() || !d.vertex_outputs.empty() || !d.fragment_inputs.empty()
     || !d.fragment_outputs.empty())
    throw invalid_file{
        "VERTEX_INPUTS, VERTEX_OUTPUTS, FRAGMENT_INPUTS and FRAGMENT_OUTPUTS describe "
        "a raster pipeline. A RAW_RAYTRACE_PIPELINE reads geometry through its "
        "acceleration structure and the scene buffers, and writes its OUTPUTS with "
        "imageStore()."};
  if(d.multiview_count >= 2)
    throw invalid_file{
        "MULTIVIEW is a raster feature. A ray generation stage writes every layer of "
        "its OUTPUTS itself: give the output LAYERS and index the cameras in the "
        "shader."};
  refuse_compute_geometry_features(d, "");

  // What the header itself declares, as opposed to what is added below.
  const std::size_t own_auxiliaries = d.auxiliary.size();
  const std::size_t own_types = d.types.size();

  // --- Camera, as in raw raster ---
  m_injected_camera_aux = isf_inject_camera_auxiliary(d);

  // --- The scene's vertex streams and per-draw table ---
  if(d.scene_geometry)
    isf_inject_scene_geometry_auxiliaries(d, d.auxiliary);
  if(d.scene_emitters)
    isf_inject_scene_emitter_auxiliaries(d, d.auxiliary);

  // --- Acceleration structures ---
  const bool default_tlas = rt.acceleration_structures.empty();
  if(default_tlas)
    rt.acceleration_structures.push_back({.name = "scene_tlas", .binding = -1});
  for(const auto& as : rt.acceleration_structures)
  {
    if(!as.boxes_only)
      continue;
    if(std::none_of(rt.hit_groups.begin(), rt.hit_groups.end(), [](const auto& g) {
         return !g.boxes.empty();
       }))
      throw invalid_file{
          "AUXILIARY \"" + as.name
          + "\": CONTENT is \"boxes\", and no hit group declares BOXES."};
  }

  check_input_names(d);

  // --- Outputs: storage images the stages write ---
  const bool default_output = d.outputs.empty();
  if(default_output)
    d.outputs.push_back(output_declaration{.name = "outputImage", .type = "color"});
  ossia::hash_set<std::string_view> output_names;
  for(std::size_t i = 0; i < d.outputs.size(); i++)
  {
    auto& out = d.outputs[i];
    const std::string where = "OUTPUTS[" + std::to_string(i) + "]";
    if(!is_glsl_identifier(out.name))
      throw invalid_file{
          where + ": NAME must be a GLSL identifier: it is the storage image the "
                  "stages write."};
    if(!output_names.insert(out.name).second)
      throw invalid_file{where + " \"" + out.name + "\" is declared twice."};
    if(boost::algorithm::iequals(out.type, "depth"))
      throw invalid_file{
          where + " \"" + out.name
          + "\": a ray tracing pipeline has no depth attachment. Write depth to a "
            "colour output, e.g. \"FORMAT\": \"r32f\"."};
    if(out.samples > 1)
      throw invalid_file{
          where + " \"" + out.name
          + "\": SAMPLES does not apply, a storage image has one sample. Trace "
            "several rays per pixel instead."};
    if(!out.format.empty() && !isf_is_known_image_format(out.format))
      throw invalid_file{
          where + " \"" + out.name + "\": FORMAT \"" + out.format
          + "\" is not a storage image format (rgba8, rgba16f, rgba32f, r32f, r16f, "
            "r8, rg8, r16, rg16, rgb10_a2, r8ui, r32ui, rg32ui, rgba32ui, r8i, r32i, "
            "rg32i, rgba32i)."};
    if(out.layers > 1 && out.depth > 1)
      throw invalid_file{
          where + " \"" + out.name + "\": LAYERS and DEPTH are mutually exclusive."};
    if(out.generate_mips)
      throw invalid_file{
          where + " \"" + out.name
          + "\": GENERATE_MIPS does not apply, the image a trace writes has one mip "
            "level. Remove it, and build the mips in a pass that reads the output."};
  }

  // --- Execution model ---
  {
    std::string type = raytrace_upper(d.execution_model.type);
    if(type.empty())
      type = "SINGLE";
    // The node has no render target to iterate: refused here, where the
    // author reads it, with what the node would only log.
    if(type == "PER_MIP" || type == "PER_CUBE_FACE" || type == "PER_LAYER")
      throw invalid_file{
          "EXECUTION_MODEL " + type
          + " iterates the mips, faces or layers of a render target, which a trace "
            "does not have; use MANUAL with a COUNT and branch on PASSINDEX."};
    if(type != "SINGLE" && type != "MANUAL")
      throw invalid_file{
          "EXECUTION_MODEL TYPE \"" + d.execution_model.type
          + "\" is not one of SINGLE, MANUAL."};
    if(type == "MANUAL" && d.execution_model.count_expression.empty())
      throw invalid_file{
          "EXECUTION_MODEL MANUAL needs a COUNT: the number of traces per frame "
          "(an integer or an expression), each with its PASSINDEX."};
    if(d.execution_model.launch_sizes_malformed)
      throw invalid_file{
          "EXECUTION_MODEL LAUNCH_SIZES is a list of [width, height] pairs "
          "(integers or expressions), one per invocation; [] keeps the size "
          "of the outputs."};
    if(!d.execution_model.launch_sizes.empty() && type != "MANUAL")
      throw invalid_file{
          "EXECUTION_MODEL LAUNCH_SIZES needs TYPE MANUAL: it gives the launch "
          "size of each of the COUNT traces."};
    d.execution_model.type = type;
  }

  // --- Payloads, hit attributes, callable data ---
  const auto find_variable
      = [](const std::vector<raytrace_variable>& vars, std::string_view name) {
    for(std::size_t i = 0; i < vars.size(); i++)
      if(vars[i].name == name)
        return (int)i;
    return -1;
  };
  const auto names_of = [](const std::vector<raytrace_variable>& vars) {
    std::string s;
    for(const auto& v : vars)
      s += (s.empty() ? "\"" : ", \"") + v.name + "\"";
    return s.empty() ? "none"s : s;
  };
  {
    raytrace_type_sizer sizer{d.types};
    const std::pair<std::vector<raytrace_variable>*, const char*> lists[]{
        {&rt.payloads, "PAYLOADS"},
        {&rt.hit_attributes, "HIT_ATTRIBUTES"},
        {&rt.callable_data, "CALLABLE_DATA"}};
    for(const auto& [vars, section] : lists)
      for(auto& v : *vars)
      {
        validate_raytrace_type(
            std::string{section} + " \"" + v.name + "\"", v.type, d.types);
        if(v.size <= 0)
          v.size = sizer.size(v.type);
      }
  }
  rt.max_payload_size = 0;
  for(const auto& v : rt.payloads)
    rt.max_payload_size = std::max(rt.max_payload_size, v.size);
  // A triangle hit's attribute is its two barycentrics.
  rt.max_hit_attribute_size = 8;
  for(const auto& v : rt.hit_attributes)
    rt.max_hit_attribute_size = std::max(rt.max_hit_attribute_size, v.size);

  // What a named reference to a payload / callable data resolves to. An
  // entry that names none gets the only one there is.
  const auto resolve_variable
      = [&](const std::vector<raytrace_variable>& vars, const std::string& name,
            const std::string& who, const char* key, const char* section) -> int {
    if(!name.empty())
    {
      const int idx = find_variable(vars, name);
      if(idx < 0)
        throw invalid_file{
            who + ": " + key + " \"" + name + "\" is not in " + section + " ("
            + names_of(vars) + ")."};
      return idx;
    }
    if(vars.size() == 1)
      return 0;
    if(vars.empty())
      return -1;
    throw invalid_file{
        who + ": " + section + " declares " + std::to_string(vars.size())
        + " entries (" + names_of(vars) + "); say which one with \"" + key + "\"."};
  };

  // --- Ray types ---
  if(rt.ray_types.empty())
    rt.ray_types.push_back(raytrace_ray_type{.name = "primary"});
  // A ray type that names no payload gets the only one there is. With
  // several it stays unresolved, which only matters to its hit stages.
  for(auto& r : rt.ray_types)
    r.payload = r.payload_name.empty() && rt.payloads.size() > 1
                    ? -1
                    : resolve_variable(
                          rt.payloads, r.payload_name, "RAY_TYPES \"" + r.name + "\"",
                          "PAYLOAD", "PAYLOADS");
  // Before anything is sized by them.
  if(auto err
     = raytrace_count_error(rt.ray_types.size(), rt.miss.size(), rt.hit_groups.size());
     !err.empty())
    throw invalid_file{err};
  const int R = (int)rt.ray_types.size();
  const auto find_ray_type = [&](std::string_view name) {
    for(int i = 0; i < R; i++)
      if(rt.ray_types[i].name == name)
        return i;
    return -1;
  };

  // --- Names ---
  // Every name below becomes a global of the generated stages, or an index
  // macro; two declarations that end up with the same one are told apart
  // here, where both can be named, instead of by the GLSL compiler in code
  // the author did not write.
  {
    const auto entry = [](const char* section, const std::string& name) {
      return std::string{section} + " \"" + name + "\"";
    };
    const auto generated = [](const std::string& name) {
      return "\"" + name + "\" of the generated code";
    };

    // Globals: compared as GLSL does. By name, so that the lists may be as
    // long as the limits allow.
    ossia::string_map<std::string> globals;
    const auto add_global = [&](const std::string& name, std::string who) {
      const auto [other, inserted] = globals.emplace(name, who);
      if(!inserted)
        throw invalid_file{
            who + " and " + other->second + " are both declared as \"" + name
            + "\" in the generated stages; rename one of them."};
    };
    // A name the header gives: also not one GLSL or the generated code keeps
    // for itself. check_input_names knows the names every mode generates,
    // not the ones of these stages.
    static const ossia::flat_set<std::string_view> stage_names{
        "renderer_t", "process_t", "material_t", "clipSpaceCorrMatrix",
        "ACCUMULATION_INDEX", "IsfEmitterSample"};
    const auto add_named = [&](const std::string& name, std::string who) {
      const char* why = reserved_name_reason(name);
      if(!why && stage_names.contains(std::string_view{name}))
        why = "a built-in name of the generated code";
      if(why)
        throw invalid_file{who + ": the name is " + why + "; rename it."};
      add_global(name, std::move(who));
    };

    // The fields of a LAYOUT are pasted into a block or a struct, type then
    // name: each has to be what it is declared as.
    const auto check_layout = [](const std::string& who, const auto& layout) {
      for(const auto& f : layout)
      {
        if(!is_glsl_identifier(f.name))
          throw invalid_file{
              who + ": LAYOUT field \"" + f.name + "\": NAME must be a GLSL identifier."};
        const array_type at = parse_array_type(f.type);
        if(!is_glsl_identifier(at.base)
           || std::any_of(at.extents.begin(), at.extents.end(), [](int64_t e) {
                return e < 0;
              }))
          throw invalid_file{
              who + ": LAYOUT field \"" + f.name + "\" has TYPE \"" + f.type
              + "\": it must be the name of a type, optionally followed by array "
                "sizes (vec4[3], Light[])."};
      }
    };

    for(const auto& inp : d.inputs)
    {
      const std::string who = entry("INPUTS", inp.name);
      add_named(inp.name, who);
      if(auto* st = ossia::get_if<storage_input>(&inp.data))
        check_layout(who, st->layout);
      else if(auto* ubo = ossia::get_if<uniform_input>(&inp.data))
        check_layout(who, ubo->layout);
      else if(auto* geo = ossia::get_if<geometry_input>(&inp.data))
        for(const auto& aux : geo->auxiliary)
          check_layout(who + ": AUXILIARY \"" + aux.name + "\"", aux.layout);
      // What isf_emit_raw_pipeline_resources declares next to it.
      for(const std::string& member : isf_raw_pipeline_size_members(inp))
        add_global(member, "the \"" + member + "\" of " + who);
      if(auto* st = ossia::get_if<storage_input>(&inp.data))
      {
        if(raytrace_visibility(st->visibility) && st->buffer_usage.empty())
        {
          add_global(inp.name + "_buf", "the block of " + who);
          if(st->persistent)
          {
            add_global(inp.name + "_prev", "the previous frame of " + who);
            add_global(inp.name + "_prev_buf", "the previous frame's block of " + who);
          }
        }
      }
      else if(auto* img = ossia::get_if<csf_image_input>(&inp.data))
      {
        if(raytrace_visibility(img->visibility) && img->persistent)
          add_global(inp.name + "_prev", "the previous frame of " + who);
      }
      else if(auto* ubo = ossia::get_if<uniform_input>(&inp.data))
      {
        if(raytrace_visibility(ubo->visibility))
          add_global(inp.name + "_t", "the block of " + who);
      }
      else if(auto* tex = ossia::get_if<image_input>(&inp.data))
      {
        if(tex->depth)
          add_global(inp.name + "_depth", "the depth texture of " + who);
      }
      else if(auto* cube = ossia::get_if<cubemap_input>(&inp.data))
      {
        if(cube->depth)
          add_global(inp.name + "_depth", "the depth texture of " + who);
      }
    }
    for(const auto& out : d.outputs)
    {
      if(default_output)
        add_global(out.name, "the default output \"outputImage\"");
      else
        add_named(out.name, entry("OUTPUTS", out.name));
    }
    for(const auto& as : rt.acceleration_structures)
    {
      if(default_tlas)
        add_global(as.name, "the default acceleration structure \"scene_tlas\"");
      else
        add_named(as.name, entry("AUXILIARY", as.name));
    }
    for(const auto& v : rt.payloads)
      add_named(v.name, entry("PAYLOADS", v.name));
    for(const auto& v : rt.hit_attributes)
      add_named(v.name, entry("HIT_ATTRIBUTES", v.name));
    for(const auto& v : rt.callable_data)
      add_named(v.name, entry("CALLABLE_DATA", v.name));
    for(std::size_t i = 0; i < d.auxiliary.size(); i++)
    {
      const auto& aux = d.auxiliary[i];
      const bool own = i < own_auxiliaries;
      if(aux.name.empty() && !own)
        continue;
      const std::string who = own ? entry("AUXILIARY", aux.name) : generated(aux.name);
      if(own)
      {
        add_named(aux.name, who);
        check_layout(who, aux.layout);
      }
      else
        add_global(aux.name, who);
      add_global(aux.name + "_buf", "the block of " + who);
      if(aux.persistent && !aux.is_uniform)
      {
        add_global(aux.name + "_prev", "the previous frame of " + who);
        add_global(aux.name + "_prev_buf", "the previous frame's block of " + who);
      }
    }
    for(const auto& atx : d.auxiliary_textures)
    {
      const std::string who = entry("AUXILIARY", atx.name);
      if(atx.is_storage || !atx.in_ladder())
        add_named(atx.name, who);
      else if(atx.owns_ladder())
      {
        add_named(atx.ladder_base + "_tex", "the textures of " + who);
        add_named(atx.ladder_base + "_smp", "the sampler of " + who);
      }
    }
    for(std::size_t i = 0; i < d.types.size(); i++)
    {
      const auto& name = d.types[i].name;
      if(i < own_types)
      {
        add_named(name, entry("TYPES", name));
        check_layout(entry("TYPES", name), d.types[i].layout);
      }
      else if(!name.empty())
        add_global(name, "the type " + generated(name));
    }

    // Index macros: <PREFIX>_<NAME in upper case>, so compared without case.
    ossia::string_map<std::string> macros;
    const auto add_macro = [&](std::string macro, std::string who) {
      const auto [other, inserted] = macros.emplace(macro, who);
      if(!inserted)
        throw invalid_file{
            who + " and " + other->second + " both define the macro " + macro
            + " (index macros are the names in upper case); rename one of them."};
      // A macro replaces a global of the same spelling everywhere after it.
      if(const auto g = globals.find(macro); g != globals.end())
        throw invalid_file{
            g->second + " has the name of the macro " + macro + " that " + who
            + " defines; rename one of them."};
    };
    add_macro("RAY_TYPE_COUNT", "the number of ray types");
    add_macro("HIT_GROUP_COUNT", "the number of hit groups");
    add_macro("MAX_RECURSION_DEPTH", "the recursion depth");
    for(const auto& r : rt.ray_types)
      add_macro("RAY_TYPE_" + raytrace_upper(r.name), entry("RAY_TYPES", r.name));
    for(const auto& m : rt.miss)
      add_macro("MISS_" + raytrace_upper(m.name), entry("MISS", m.name));
    for(const auto& g : rt.hit_groups)
      add_macro("HIT_GROUP_" + raytrace_upper(g.name), entry("HIT_GROUPS", g.name));
    for(const auto& c : rt.callables)
      add_macro("CALLABLE_" + raytrace_upper(c.name), entry("CALLABLES", c.name));
    for(const auto& v : rt.payloads)
      add_macro("PAYLOAD_" + raytrace_upper(v.name), entry("PAYLOADS", v.name));
    for(const auto& v : rt.callable_data)
      add_macro(
          "CALLABLE_DATA_" + raytrace_upper(v.name), entry("CALLABLE_DATA", v.name));
  }

  // --- Sections ---
  const int first_line
      = 1 + (int)std::count(m_sourceFragment.begin(), m_sourceFragment.begin() + end + 2, '\n');
  raytrace_sections sections = raytrace_split_sections(
      std::string_view{m_sourceFragment}.substr(end + 2), first_line);

  rt.stages.clear();
  rt.groups.clear();
  std::vector<raytrace_section*> stage_sections;

  // The sections and the stages by kind and name: every hit group looks its
  // stages up once per ray type.
  const auto stage_key = [](raytrace_stage_kind kind, const std::string& name) {
    return std::string{raytrace_stage_keyword(kind)} + ' ' + name;
  };
  ossia::string_map<int> section_index, stage_index;
  section_index.reserve(sections.stages.size());
  // The first of two sections of the same kind and name is the one compiled.
  for(std::size_t i = 0; i < sections.stages.size(); i++)
    section_index.emplace(
        stage_key(sections.stages[i].kind, sections.stages[i].name), (int)i);

  // The stage of a section, created on first use.
  const auto stage_of = [&](raytrace_stage_kind kind, const std::string& name,
                            const std::string& who) -> int {
    const std::string key = stage_key(kind, name);
    if(const auto it = stage_index.find(key); it != stage_index.end())
      return it->second;
    if(const auto it = section_index.find(key); it != section_index.end())
    {
      auto& s = sections.stages[it->second];
      s.used = true;
      rt.stages.push_back(raytrace_stage{.kind = kind, .name = name, .line = s.line});
      stage_sections.push_back(&s);
      stage_index.emplace(key, (int)rt.stages.size() - 1);
      return (int)rt.stages.size() - 1;
    }
    std::string msg = who + ": there is no \"#pragma stage "
                      + std::string{raytrace_stage_keyword(kind)};
    if(kind != raytrace_stage_kind::raygen)
      msg += " " + name;
    msg += "\" section in the file.";
    // The usual slip: the right name under another kind.
    for(const auto& s : sections.stages)
      if(s.name == name && s.kind != kind)
        msg += " (\"" + name + "\" is a " + std::string{raytrace_stage_keyword(s.kind)}
               + " stage, line " + std::to_string(s.line) + ".)";
    throw invalid_file{msg};
  };

  // Group 0: ray generation.
  {
    int raygens = 0;
    std::string raygen_name = "raygen";
    for(const auto& s : sections.stages)
      if(s.kind == raytrace_stage_kind::raygen)
      {
        raygens++;
        raygen_name = s.name;
      }
    if(raygens > 1)
      throw invalid_file{
          "The file has " + std::to_string(raygens)
          + " \"#pragma stage raygen\" sections; a pipeline has one ray generation "
            "stage."};
    const int st
        = stage_of(raytrace_stage_kind::raygen, raygen_name, "RAW_RAYTRACE_PIPELINE");
    rt.groups.push_back(
        raytrace_shader_group{
            .type = raytrace_shader_group::general, .general_stage = st});
  }

  // Miss groups.
  rt.miss_group_offset = (int)rt.groups.size();
  for(const auto& m : rt.miss)
  {
    const std::string who = "MISS \"" + m.name + "\"";
    const int st = stage_of(raytrace_stage_kind::miss, m.name, who);
    rt.stages[st].payload
        = resolve_variable(rt.payloads, m.variable, who, "PAYLOAD", "PAYLOADS");
    if(rt.stages[st].payload < 0)
      throw invalid_file{
          who + ": a miss stage receives a payload; declare it in PAYLOADS."};
    rt.groups.push_back(
        raytrace_shader_group{
            .type = raytrace_shader_group::general, .general_stage = st});
  }

  // Hit groups: one shader group per (hit group, ray type).
  rt.hit_group_offset = (int)rt.groups.size();
  {
    // Who first used a hit stage, to explain a conflict.
    struct usage
    {
      std::string group;
      int ray_type{-1};
      bool procedural{};
      int hit_attribute{-1};
    };
    std::vector<std::optional<usage>> first_use;

    for(const auto& g : rt.hit_groups)
    {
      const std::string who = "HIT_GROUPS \"" + g.name + "\"";
      for(const auto& ov : g.rays)
        if(find_ray_type(ov.ray_type) < 0)
        {
          std::string known;
          for(const auto& r : rt.ray_types)
            known += (known.empty() ? "\"" : ", \"") + r.name + "\"";
          throw invalid_file{
              who + ": RAYS \"" + ov.ray_type + "\" is not a ray type (" + known + ")."};
        }

      int hit_attribute = -1;
      if(g.procedural())
      {
        hit_attribute = resolve_variable(
            rt.hit_attributes, g.hit_attribute, who, "HIT_ATTRIBUTE", "HIT_ATTRIBUTES");
      }
      else if(!g.hit_attribute.empty())
      {
        throw invalid_file{
            who + ": HIT_ATTRIBUTE is what an INTERSECTION stage reports. A "
                  "triangle hit group has none to declare: its hit stages read "
                  "BARYCENTRIC."};
      }

      int intersection = -1;
      if(g.procedural())
      {
        intersection = stage_of(raytrace_stage_kind::intersection, g.intersection, who);
        if(first_use.size() < rt.stages.size())
          first_use.resize(rt.stages.size());
        auto& st = rt.stages[intersection];
        if(first_use[intersection] && first_use[intersection]->hit_attribute != hit_attribute)
          throw invalid_file{
              who + ": intersection stage \"" + g.intersection
              + "\" reports another HIT_ATTRIBUTE in hit group \""
              + first_use[intersection]->group + "\". A stage has one hit attribute."};
        first_use[intersection] = usage{g.name, -1, true, hit_attribute};
        st.procedural = true;
        st.hit_attribute = hit_attribute;
      }

      for(int r = 0; r < R; r++)
      {
        const std::string* chit = &g.closest_hit;
        const std::string* ahit = &g.any_hit;
        for(const auto& ov : g.rays)
          if(ov.ray_type == rt.ray_types[r].name)
          {
            chit = &ov.closest_hit;
            ahit = &ov.any_hit;
          }

        raytrace_shader_group sg;
        sg.type = g.procedural() ? raytrace_shader_group::procedural_hit
                                 : raytrace_shader_group::triangles_hit;
        sg.intersection = intersection;

        const auto use = [&](raytrace_stage_kind kind, const std::string& name) -> int {
          if(name.empty())
            return -1;
          const int idx = stage_of(kind, name, who);
          if(first_use.size() < rt.stages.size())
            first_use.resize(rt.stages.size());
          auto& st = rt.stages[idx];
          const std::string what
              = std::string{raytrace_stage_keyword(kind)} + " stage \"" + name + "\"";
          const int payload = rt.ray_types[r].payload;
          if(payload < 0 && rt.payloads.empty())
            throw invalid_file{
                who + ": " + what
                + " receives the payload of its ray type; declare it in PAYLOADS."};
          if(payload < 0)
            throw invalid_file{
                who + ": " + what + " receives the payload of ray type \""
                + rt.ray_types[r].name + "\", and PAYLOADS declares "
                + std::to_string(rt.payloads.size()) + " entries (" + names_of(rt.payloads)
                + "); say which one with \"RAY_TYPES\": [ { \"NAME\": \""
                + rt.ray_types[r].name + "\", \"PAYLOAD\": ... } ]."};
          if(auto& fu = first_use[idx])
          {
            if(st.payload != payload)
              throw invalid_file{
                  who + ": " + what + " would receive payload \""
                  + rt.payloads[payload].name + "\" for ray type \""
                  + rt.ray_types[r].name + "\" and payload \""
                  + rt.payloads[st.payload].name + "\" for ray type \""
                  + rt.ray_types[fu->ray_type].name + "\" (hit group \"" + fu->group
                  + "\"). A stage receives one payload: give \"" + rt.ray_types[r].name
                  + "\" its own stage in RAYS, or {} for none."};
            if(fu->procedural != g.procedural())
              throw invalid_file{
                  who + ": " + what + " is also used by hit group \"" + fu->group
                  + "\", and only one of the two has an INTERSECTION stage. Triangle "
                    "and procedural hits have different hit attributes: write one "
                    "stage for each."};
            if(fu->hit_attribute != hit_attribute)
              throw invalid_file{
                  who + ": " + what + " is also used by hit group \"" + fu->group
                  + "\" with another HIT_ATTRIBUTE. A stage has one hit attribute."};
          }
          else
          {
            fu = usage{g.name, r, g.procedural(), hit_attribute};
            st.payload = payload;
            st.procedural = g.procedural();
            st.hit_attribute = hit_attribute;
          }
          return idx;
        };
        sg.closest_hit = use(raytrace_stage_kind::closest_hit, *chit);
        sg.any_hit = use(raytrace_stage_kind::any_hit, *ahit);
        rt.groups.push_back(sg);
      }
    }
  }

  // Callable groups.
  rt.callable_group_offset = (int)rt.groups.size();
  for(const auto& c : rt.callables)
  {
    const std::string who = "CALLABLES \"" + c.name + "\"";
    const int st = stage_of(raytrace_stage_kind::callable, c.name, who);
    rt.stages[st].callable_data = resolve_variable(
        rt.callable_data, c.variable, who, "DATA", "CALLABLE_DATA");
    if(rt.stages[st].callable_data < 0)
      throw invalid_file{
          who + ": a callable stage receives callable data; declare it in "
                "CALLABLE_DATA."};
    rt.groups.push_back(
        raytrace_shader_group{
            .type = raytrace_shader_group::general, .general_stage = st});
  }

  // A traced ray that hits nothing runs the miss stage at its missIndex:
  // without MISS the shader binding table has no record there to run.
  if(rt.miss.empty())
  {
    const auto no_miss = [](const std::string& where, int line) {
      return invalid_file{
          where + " traces rays (line " + std::to_string(line)
          + ") and MISS is empty: a ray that hits nothing runs the miss stage "
            "named by its missIndex. Declare one, \"MISS\": [ \"sky\" ], with its "
            "\"#pragma stage miss sky\" section."};
    };
    if(sections.common_trace_line > 0)
      throw no_miss(
          "The code before the first \"#pragma stage\"", sections.common_trace_line);
    for(const auto& s : sections.stages)
      if(s.used && s.trace_line > 0)
        throw no_miss(
            "Stage \"" + std::string{raytrace_stage_keyword(s.kind)} + " " + s.name
                + "\"",
            s.trace_line);
  }

  for(const auto& s : sections.stages)
    if(!s.used)
      d.warnings.push_back(
          "stage \"" + std::string{raytrace_stage_keyword(s.kind)} + " " + s.name
          + "\" (line " + std::to_string(s.line)
          + ") is not referenced by MISS, HIT_GROUPS or CALLABLES and is not compiled");

  // --- Generated code ---

  // What every stage declares, in the binding order of raw raster.
  std::string resources;
  {
    auto shared
        = isf_emit_raw_pipeline_resources(d, raytrace_visibility, stage_text::Every);
    resources = std::move(shared.glsl);

    int binding = shared.next_binding;
    rt.first_binding = binding;
    for(auto& as : rt.acceleration_structures)
    {
      as.binding = binding++;
      resources += fmt::format(
          "layout(binding = {}) uniform accelerationStructureEXT {};\n", as.binding,
          as.name);
    }

    rt.output_bindings.clear();
    for(const auto& out : d.outputs)
    {
      const char* shape = "image2D";
      if(out.is_cubemap)
        shape = "imageCube";
      else if(out.depth > 1)
        shape = "image3D";
      else if(out.layers > 1)
        shape = "image2DArray";

      // Without FORMAT the engine picks the texture format, and GLSL only
      // lets a storage image go without a format qualifier when it is
      // write-only.
      if(out.format.empty())
        resources += fmt::format(
            "layout(binding = {}) uniform writeonly {} {};\n", binding, shape, out.name);
      else
        resources += fmt::format(
            "layout(binding = {}, {}) uniform {}{} {};\n", binding, out.format,
            isf_glsl_type_prefix(out.format), shape, out.name);
      rt.output_bindings.push_back(binding++);
    }

    resources += "#define VIEW_INDEX 0\n";
    if(m_injected_camera_aux)
      resources += isf_camera_accessors;
    resources += GLSL45.computeImageMacros;

    // Index constants.
    resources += "\n";
    for(int i = 0; i < R; i++)
      resources += fmt::format(
          "#define RAY_TYPE_{} {}\n", raytrace_upper(rt.ray_types[i].name), i);
    resources += fmt::format("#define RAY_TYPE_COUNT {}\n", R);
    for(std::size_t i = 0; i < rt.miss.size(); i++)
      resources += fmt::format("#define MISS_{} {}\n", raytrace_upper(rt.miss[i].name), i);
    for(std::size_t i = 0; i < rt.hit_groups.size(); i++)
      resources += fmt::format(
          "#define HIT_GROUP_{} {}\n", raytrace_upper(rt.hit_groups[i].name), i);
    resources += fmt::format("#define HIT_GROUP_COUNT {}\n", rt.hit_groups.size());
    for(std::size_t i = 0; i < rt.callables.size(); i++)
      resources += fmt::format(
          "#define CALLABLE_{} {}\n", raytrace_upper(rt.callables[i].name), i);
    for(std::size_t i = 0; i < rt.payloads.size(); i++)
      resources += fmt::format(
          "#define PAYLOAD_{} {}\n", raytrace_upper(rt.payloads[i].name), i);
    for(std::size_t i = 0; i < rt.callable_data.size(); i++)
      resources += fmt::format(
          "#define CALLABLE_DATA_{} {}\n", raytrace_upper(rt.callable_data[i].name), i);
    // What the header asks for, or the device's limit when that is lower:
    // the pipeline is created with the lower of the two (rtRecursionDepth),
    // and a stage that bounds its traceRayEXT nesting with this must not go
    // past what the pipeline allows.
    resources += fmt::format(
        "#define MAX_RECURSION_DEPTH {0}\n"
        "#if defined(ISF_RT_MAX_RECURSION_DEPTH) && ISF_RT_MAX_RECURSION_DEPTH < {0}\n"
        "#undef MAX_RECURSION_DEPTH\n"
        "#define MAX_RECURSION_DEPTH ISF_RT_MAX_RECURSION_DEPTH\n"
        "#endif\n",
        rt.max_recursion_depth);
  }

  // SCENE_GEOMETRY: the helpers every stage gets, and the entry of
  // scene_materials for a hit when the shader declares that.
  std::string scene_common, scene_hit;
  if(d.scene_geometry)
  {
    scene_common = isf_with_per_draws_field(isf_scene_geometry_common, d.auxiliary);
    scene_hit = isf_scene_geometry_hit;
    if(const std::string field = isf_scene_material_field(d, d.auxiliary); !field.empty())
    {
      scene_common += isf_rq_material_helper(field);
      scene_hit += "Material isf_hit_material()\n{\n  return scene_materials." + field
                   + "[isf_hit_material_index()];\n}\n";
    }
    if(d.scene_emitters)
    {
      scene_common += isf_with_per_draws_field(isf_scene_emitters_common, d.auxiliary);
      scene_hit += isf_scene_emitters_hit;
    }
  }

  std::string head = GLSL45.versionPrelude;
  head += "#extension GL_EXT_ray_tracing : require\n"
          "#extension GL_EXT_ray_query : require\n"
          "#extension GL_EXT_ray_tracing_position_fetch : require\n"
          "#extension GL_EXT_nonuniform_qualifier : require\n"
          "#extension GL_EXT_scalar_block_layout : require\n"
          "#extension GL_EXT_buffer_reference : require\n"
          "#if defined(ISF_RT_INVOCATION_REORDER)\n"
          "#extension GL_EXT_shader_invocation_reorder : require\n"
          "#endif\n"
          "#if defined(ISF_RT_OPACITY_MICROMAP)\n"
          "#extension GL_EXT_opacity_micromap : require\n"
          "#endif\n";
  head += isf_emit_user_extensions(d.extensions, head);
  // The prelude's macros branch on the target language; these stages only
  // ever become SPIR-V.
  head += "#ifndef QSHADER_SPIRV\n#define QSHADER_SPIRV 1\n#endif\n"
          "#define ISF_RAYTRACE 1\n";
  const auto names = [&](std::string_view name) {
    return isf_names_identifier(sections.common, name)
           || std::any_of(
               stage_sections.begin(), stage_sections.end(), [&](const auto* section) {
                 return section && isf_names_identifier(section->code, name);
               });
  };
  // ACCUMULATION_INDEX: the number of frames the node traced since what the
  // picture depends on last changed, 0 in the frame of the change. A trace
  // has no work groups, so the node sends it in the first of the process
  // block's work group counts. Declared only for a shader that names it
  // (anywhere, a comment included): the stages of the others stay what they
  // were, and so does their precompiled SPIR-V.
  if(names("ACCUMULATION_INDEX"))
    head += "#define ACCUMULATION_INDEX int(isf_process_uniforms.NUMWORKGROUPS_.x)\n";
  // ISF_RT_HIT_STAGES, ISF_RT_HIT_STAGE_SHARE: how many distinct closest-hit
  // stages the instances of the traced structure run, and the fraction of the
  // instances that run the most used one: what a shader that can sort its
  // rays by stage (ISF_RT_INVOCATION_REORDER) decides with whether the sort
  // can pay. Sent like ACCUMULATION_INDEX, in the two other work group
  // counts (the share as the bits of a float), and declared only for a
  // shader that names them.
  if(names("ISF_RT_HIT_STAGES"))
    head += "#define ISF_RT_HIT_STAGES int(isf_process_uniforms.NUMWORKGROUPS_.y)\n";
  if(names("ISF_RT_HIT_STAGE_SHARE"))
    head += "#define ISF_RT_HIT_STAGE_SHARE "
            "uintBitsToFloat(uint(isf_process_uniforms.NUMWORKGROUPS_.z))\n";

  for(std::size_t i = 0; i < rt.stages.size(); i++)
  {
    const auto& st = rt.stages[i];
    const auto kind = st.kind;
    std::string src = head;
    src += "#define ISF_STAGE_" + raytrace_upper(std::string{raytrace_stage_keyword(kind)})
           + " 1\n";
    src += resources;

    const bool traces = kind == raytrace_stage_kind::raygen
                        || kind == raytrace_stage_kind::closest_hit
                        || kind == raytrace_stage_kind::miss;
    const bool calls = traces || kind == raytrace_stage_kind::callable;
    const bool hit = kind == raytrace_stage_kind::closest_hit
                     || kind == raytrace_stage_kind::any_hit;

    if(hit && !st.procedural)
    {
      src += "hitAttributeEXT vec2 isf_HitBarycentrics;\n"
             "#define BARYCENTRIC vec3(1.0 - isf_HitBarycentrics.x - "
             "isf_HitBarycentrics.y, isf_HitBarycentrics.x, isf_HitBarycentrics.y)\n";
    }
    if(hit || kind == raytrace_stage_kind::intersection)
      src += "#define PRIMITIVE_ID gl_PrimitiveID\n";

    // Before the common code, which may use them. The hit helpers read the
    // barycentrics and the positions of the triangle that was hit: not for
    // the stages of a procedural hit group.
    src += scene_common;
    if(hit && !st.procedural)
      src += scene_hit;

    src += sections.common;

    // The payload, hit attribute and callable data variables come after the
    // common code: their TYPE may be a struct the shader declares there. They
    // are written on one line, numbered as the stage's #pragma line, so that
    // a compile error in one of them (an unknown TYPE) is reported on the
    // stage it belongs to, and the stage's own #line follows.
    std::string variables;

    // Payloads: the one the stage receives, and in the stages that can trace
    // the others, to trace with.
    for(int p = 0; p < (int)rt.payloads.size(); p++)
    {
      const auto& v = rt.payloads[p];
      if(p == st.payload)
        variables += fmt::format(
            "layout(location = {}) rayPayloadInEXT {} {}; ", p, v.type, v.name);
      else if(traces)
        variables += fmt::format(
            "layout(location = {}) rayPayloadEXT {} {}; ", p, v.type, v.name);
    }

    if(calls)
      for(int c = 0; c < (int)rt.callable_data.size(); c++)
      {
        const auto& v = rt.callable_data[c];
        variables += fmt::format(
            "layout(location = {}) {} {} {}; ", c,
            c == st.callable_data ? "callableDataInEXT" : "callableDataEXT", v.type,
            v.name);
      }

    if((hit || kind == raytrace_stage_kind::intersection) && st.procedural
       && st.hit_attribute >= 0)
    {
      const auto& v = rt.hit_attributes[st.hit_attribute];
      variables += fmt::format("hitAttributeEXT {} {}; ", v.type, v.name);
    }

    if(!variables.empty())
    {
      variables.back() = '\n';
      src += stage_sections[i]->pragma_directive;
      src += variables;
    }
    src += stage_sections[i]->code;
    m_raytrace_stages.push_back(std::move(src));
  }
}

void parser::parse_shadertoy()
{
  /* Shadertoy uniforms mapping:
  uniform vec3 iResolution;           // viewport resolution (in pixels)
  uniform float iTime;                // shader playback time (in seconds)
  uniform float iTimeDelta;           // render time (in seconds)
  uniform int iFrame;                 // shader playback frame
  uniform float iChannelTime[4];      // channel playback time (in seconds)
  uniform vec3 iChannelResolution[4]; // channel resolution (in pixels)
  uniform vec4 iMouse;                // mouse pixel coords. xy: current (if MLB down), zw: click
  uniform samplerXX iChannel0..3;     // input channel. XX = 2D/Cube
  uniform vec4 iDate;                 // (year, month, day, time in seconds)
  uniform float iSampleRate;          // sound sample rate (i.e., 44100)
  */

  {
    m_fragment = GLSL45.versionPrelude;
    m_fragment += GLSL45.fragmentPrelude;
    m_fragment += GLSL45.defaultUniforms;
    m_fragment += GLSL45.defaultFunctions;

    // Add Shadertoy compatibility layer
    m_fragment += R"_(
// Shadertoy compatibility uniforms
#define iResolution vec3(RENDERSIZE, 1.0)
#define iTime TIME
#define iTimeDelta TIMEDELTA
#define iFrame FRAMEINDEX
#define iMouse vec2(0.0, 0.0) // fixme MOUSE
#define iDate DATE
#define iSampleRate SAMPLERATE

// For now, we'll use simple defines for channel time/resolution
#define iChannelTime vec4(TIME, TIME, TIME, TIME)
#define iChannelResolution mat4(vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0))

// Compatibility macros for older shaders
#define iGlobalTime iTime
#define iGlobalDelta iTimeDelta
#define iGlobalFrame iFrame
)_";
  }

  // Add the original Shadertoy code
  m_fragment += m_sourceFragment;

  // Add main function wrapper for mainImage
  {
    m_fragment += R"_(
void main(void)
{
    vec4 fragColor = vec4(0.0);
    mainImage(fragColor, isf_FragCoord.xy);
    isf_FragColor = fragColor;
}
)_";
  }

  // Generate vertex shader
  {
    m_vertex = GLSL45.versionPrelude;
    m_vertex += GLSL45.vertexPrelude;
    m_vertex += GLSL45.defaultUniforms;
    m_vertex += GLSL45.vertexInitFunc;
    m_vertex += GLSL45.vertexDefaultMain;
  }

  // Check if shader uses mainSound or mainVR and add descriptor info
  if(m_sourceFragment.find("vec2 mainSound(") != std::string::npos
     || m_sourceFragment.find("vec2 mainSound (") != std::string::npos)
  {
    // This is a sound shader
    m_desc.categories.push_back("Shadertoy Sound");
  }

  if(m_sourceFragment.find("void mainVR(") != std::string::npos
     || m_sourceFragment.find("void mainVR (") != std::string::npos)
  {
    // This is a VR shader
    m_desc.categories.push_back("Shadertoy VR");
  }

  // Add channel inputs to descriptor
  for(int i = 0; i < 4; ++i)
  {
    input channel_input;
    channel_input.name = "iChannel" + std::to_string(i);
    if(!m_sourceFragment.contains(channel_input.name))
      continue;
    channel_input.label = "Channel " + std::to_string(i);
    channel_input.data = image_input{};
    m_desc.inputs.push_back(channel_input);
  }
}

// Whole-identifier textual replacement: rewrites `from` into `to` only when
// the match is not part of a larger identifier, so e.g. replacing "time" does
// not mangle "lifetime" or "timestep".
static void replace_identifier(
    std::string& text, std::string_view from, std::string_view to)
{
  static constexpr auto is_ident_char = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '_';
  };

  std::string out;
  out.reserve(text.size());
  std::size_t pos = 0;
  for(;;)
  {
    const auto hit = text.find(from, pos);
    if(hit == std::string::npos)
    {
      out.append(text, pos, std::string::npos);
      break;
    }

    out.append(text, pos, hit - pos);
    const bool starts_word = hit == 0 || !is_ident_char(text[hit - 1]);
    const bool ends_word = hit + from.size() == text.size()
                           || !is_ident_char(text[hit + from.size()]);
    out.append(starts_word && ends_word ? to : from);
    pos = hit + from.size();
  }
  text = std::move(out);
}

void parser::parse_glsl_sandbox()
{
  // Rewrite the glslsandbox uniform names to their ISF equivalents first,
  // so we can tell which compatibility declarations the source already
  // provides (glslsandbox shaders declare their own uniforms).
  std::string src = m_sourceFragment;
  replace_identifier(src, "time", "TIME");
  replace_identifier(src, "resolution", "RENDERSIZE");
  replace_identifier(src, "mouse", "MOUSE");

  // Only add the compatibility declarations the source does not declare
  // itself, to avoid GLSL redeclaration errors.
  if(src.find("uniform float TIME;") == std::string::npos)
    m_fragment += "uniform float TIME;\n";
  if(src.find("uniform vec2 MOUSE;") == std::string::npos)
    m_fragment += "uniform vec2 MOUSE;\n";
  if(src.find("uniform vec2 RENDERSIZE;") == std::string::npos)
    m_fragment += "uniform vec2 RENDERSIZE;\n";
  m_fragment += "out vec2 isf_FragNormCoord;\n";

  m_fragment += src;

  m_vertex =
      R"_(
            in vec2 position;
            uniform vec2 RENDERSIZE;
            out vec2 isf_FragNormCoord;

            void main(void) {
            gl_Position = vec4( position, 0.0, 1.0 );
            isf_FragNormCoord = vec2((gl_Position.x+1.0)/2.0, (gl_Position.y+1.0)/2.0);
            }
   )_";
}

void parser::parse_shadertoy_json(const std::string& json)
{
  descriptor desc;

  // Parse the JSON
  auto doc = sajson::parse(
      sajson::dynamic_allocation(),
      sajson::mutable_string_view(json.length(), const_cast<char*>(json.data())));
  if(!doc.is_valid())
  {
    throw invalid_file{"Invalid JSON: " + std::string(doc.get_error_message())};
  }

  auto root = doc.get_root();
  if(root.get_type() != sajson::TYPE_ARRAY)
  {
    throw invalid_file{"Expected JSON array at root"};
  }

  if(root.get_length() == 0)
  {
    throw invalid_file{"Empty shader array"};
  }

  // Get the first shader
  auto shader = root.get_array_element(0);
  if(shader.get_type() != sajson::TYPE_OBJECT)
  {
    throw invalid_file{"Expected shader object"};
  }

  // Extract shader info
  if(auto info_k = shader.find_object_key(sajson::literal("info"));
     info_k != shader.get_length())
  {
    auto info = shader.get_object_value(info_k);
    if(info.get_type() == sajson::TYPE_OBJECT)
    {
      // Get shader name
      if(auto name_k = info.find_object_key(sajson::literal("name"));
         name_k != info.get_length())
      {
        auto name = info.get_object_value(name_k);
        if(name.get_type() == sajson::TYPE_STRING)
        {
          desc.description = "Shadertoy: " + std::string(name.as_string());
        }
      }

      // Get shader description
      if(auto desc_k = info.find_object_key(sajson::literal("description"));
         desc_k != info.get_length())
      {
        auto description = info.get_object_value(desc_k);
        if(description.get_type() == sajson::TYPE_STRING)
        {
          if(!desc.description.empty())
            desc.description += "\n";
          desc.description += description.as_string();
        }
      }

      // Get author info
      if(auto user_k = info.find_object_key(sajson::literal("username"));
         user_k != info.get_length())
      {
        auto username = info.get_object_value(user_k);
        if(username.get_type() == sajson::TYPE_STRING)
        {
          desc.credits = "By " + std::string(username.as_string()) + " on Shadertoy";
        }
      }

      // Add tags as categories
      if(auto tags_k = info.find_object_key(sajson::literal("tags"));
         tags_k != info.get_length())
      {
        auto tags = info.get_object_value(tags_k);
        if(tags.get_type() == sajson::TYPE_ARRAY)
        {
          for(std::size_t i = 0; i < tags.get_length(); i++)
          {
            auto tag = tags.get_array_element(i);
            if(tag.get_type() == sajson::TYPE_STRING)
            {
              desc.categories.push_back(tag.as_string());
            }
          }
        }
      }
    }
  }

  // Process render passes
  if(auto passes_k = shader.find_object_key(sajson::literal("renderpass"));
     passes_k != shader.get_length())
  {
    auto renderpasses = shader.get_object_value(passes_k);
    if(renderpasses.get_type() == sajson::TYPE_ARRAY)
    {
      // Count passes and check for special types
      int imagePassCount = 0;
      bool hasSound = false;
      bool hasCubemap = false;
      bool hasBuffer = false;

      for(std::size_t i = 0; i < renderpasses.get_length(); i++)
      {
        auto pass = renderpasses.get_array_element(i);
        if(pass.get_type() == sajson::TYPE_OBJECT)
        {
          if(auto type_k = pass.find_object_key(sajson::literal("type"));
             type_k != pass.get_length())
          {
            auto type = pass.get_object_value(type_k);
            if(type.get_type() == sajson::TYPE_STRING)
            {
              std::string typeStr = type.as_string();
              if(typeStr == "image")
                imagePassCount++;
              else if(typeStr == "sound")
                hasSound = true;
              else if(typeStr == "cubemap")
                hasCubemap = true;
              else if(typeStr == "buffer")
                hasBuffer = true;
            }
          }
        }
      }

      // Add appropriate categories
      if(hasSound)
        desc.categories.push_back("Shadertoy Sound");
      if(hasCubemap)
        desc.categories.push_back("Shadertoy Cubemap");
      if(hasBuffer || imagePassCount > 1)
        desc.categories.push_back("Shadertoy Multipass");

      // Process inputs from all passes
      ossia::flat_set<std::string> processedChannels;

      for(std::size_t pass_i = 0; pass_i < renderpasses.get_length(); pass_i++)
      {
        auto pass = renderpasses.get_array_element(pass_i);
        if(pass.get_type() == sajson::TYPE_OBJECT)
        {
          // Get inputs for this pass
          if(auto inputs_k = pass.find_object_key(sajson::literal("inputs"));
             inputs_k != pass.get_length())
          {
            auto inputs = pass.get_object_value(inputs_k);
            if(inputs.get_type() == sajson::TYPE_ARRAY)
            {
              for(std::size_t inp_i = 0; inp_i < inputs.get_length(); inp_i++)
              {
                auto input_obj = inputs.get_array_element(inp_i);
                if(input_obj.get_type() == sajson::TYPE_OBJECT)
                {
                  // Get channel number
                  int channel = -1;
                  if(auto chan_k = input_obj.find_object_key(sajson::literal("channel"));
                     chan_k != input_obj.get_length())
                  {
                    auto chan = input_obj.get_object_value(chan_k);
                    if(chan.get_type() == sajson::TYPE_INTEGER)
                    {
                      channel = chan.get_integer_value();
                    }
                  }

                  if(channel >= 0 && channel < 4)
                  {
                    std::string channelName = "iChannel" + std::to_string(channel);

                    // Only add if not already processed
                    if(processedChannels.find(channelName) == processedChannels.end())
                    {
                      processedChannels.insert(channelName);

                      // Get input type
                      std::string inputType = "texture";
                      if(auto type_k
                         = input_obj.find_object_key(sajson::literal("ctype"));
                         type_k != input_obj.get_length())
                      {
                        auto ctype = input_obj.get_object_value(type_k);
                        if(ctype.get_type() == sajson::TYPE_STRING)
                        {
                          inputType = ctype.as_string();
                        }
                      }

                      // Create appropriate input based on type
                      input inp;
                      inp.name = channelName;
                      inp.label = "Channel " + std::to_string(channel);

                      if(inputType == "texture" || inputType == "cubemap"
                         || inputType == "buffer" || inputType == "video")
                      {
                        inp.data = image_input{};
                      }
                      else if(inputType == "music" || inputType == "musicstream")
                      {
                        inp.data = audio_input{};
                      }
                      else if(inputType == "mic" || inputType == "webcam")
                      {
                        inp.data = image_input{}; // Treat as image input for now
                        inp.label += " (" + inputType + ")";
                      }
                      else
                      {
                        inp.data = image_input{}; // Default to image
                      }

                      desc.inputs.push_back(inp);
                    }
                  }
                }
              }
            }
          }
        }
      }

      // If no specific inputs were found, add the default 4 channels
      if(desc.inputs.empty())
      {
        if(json.contains("iChannel"))
          for(int i = 0; i < 4; ++i)
          {
            input channel_input;
            channel_input.name = "iChannel" + std::to_string(i);
            channel_input.label = "Channel " + std::to_string(i);
            channel_input.data = image_input{};
            desc.inputs.push_back(channel_input);
          }
      }
    }
  }

  // Mark as Shadertoy shader
  if(desc.categories.empty())
  {
    desc.categories.push_back("Shadertoy");
  }

  m_desc = desc;

  // Extract shader code from the first image pass
  std::string mainImageCode;
  if(auto passes_k = shader.find_object_key(sajson::literal("renderpass"));
     passes_k != shader.get_length())
  {
    auto renderpasses = shader.get_object_value(passes_k);
    if(renderpasses.get_type() == sajson::TYPE_ARRAY)
    {
      for(std::size_t i = 0; i < renderpasses.get_length(); i++)
      {
        auto pass = renderpasses.get_array_element(i);
        if(pass.get_type() == sajson::TYPE_OBJECT)
        {
          // Check if this is an image pass
          bool isImagePass = false;
          if(auto type_k = pass.find_object_key(sajson::literal("type"));
             type_k != pass.get_length())
          {
            auto type = pass.get_object_value(type_k);
            if(type.get_type() == sajson::TYPE_STRING
               && std::string(type.as_string()) == "image")
            {
              isImagePass = true;
            }
          }

          if(isImagePass)
          {
            // Extract the shader code
            if(auto code_k = pass.find_object_key(sajson::literal("code"));
               code_k != pass.get_length())
            {
              auto code = pass.get_object_value(code_k);
              if(code.get_type() == sajson::TYPE_STRING)
              {
                mainImageCode = code.as_string();
                break; // Take the first image pass
              }
            }
          }
        }
      }
    }
  }

  // Generate ISF-compatible shaders
  if(!mainImageCode.empty())
  {
    // Generate fragment shader with ISF compatibility
    {
      // Same preludes as parse_shadertoy(): the compat block below references
      // TIME / RENDERSIZE / isf_process_uniforms / isf_FragCoord /
      // isf_FragColor, which these declare.
      m_fragment = GLSL45.versionPrelude;
      m_fragment += GLSL45.fragmentPrelude;
      m_fragment += GLSL45.defaultUniforms;
      m_fragment += GLSL45.defaultFunctions;

      // Add Shadertoy compatibility layer
      m_fragment += R"_(
// Shadertoy compatibility uniforms
vec3 iResolution  = vec3(RENDERSIZE, 1.0);
float iTime = TIME;
float iTimeDelta = TIMEDELTA;
int iFrame = FRAMEINDEX;
vec4 iMouse = vec4(0.0, 0.0, 0.0, 0.0); // FIXME MOUSE
vec4 iDate = DATE;
float iSampleRate = isf_process_uniforms.SAMPLERATE_;

// For now, we'll use simple defines for channel time/resolution
vec4 iChannelTime = vec4(TIME, TIME, TIME, TIME);
mat4 iChannelResolution = mat4(vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0), vec4(RENDERSIZE, 1.0, 0.0));

// Compatibility macros for older shaders
float iGlobalTime = iTime;
float iGlobalDelta = iTimeDelta;
int iGlobalFrame = iFrame;
)_";

      // Add the main Shadertoy code
      m_fragment += mainImageCode;

      // Add main function wrapper
      m_fragment += R"_(

void main(void)
{
    vec4 fragColor = vec4(0.0);
    mainImage(fragColor, isf_FragCoord.xy);
    isf_FragColor = fragColor;
}
)_";

      // Generate vertex shader
      m_vertex = GLSL45.versionPrelude;
      m_vertex += GLSL45.vertexPrelude;
      m_vertex += GLSL45.defaultUniforms;
      m_vertex += GLSL45.vertexInitFunc;
      m_vertex += GLSL45.vertexDefaultMain;
    }
  }
  else
  {
    throw invalid_file{"No valid image shader code found in Shadertoy JSON"};
  }
}

// Helper function to escape JSON strings
// Serialize a sampler_config's non-empty fields as JSON key/value pairs
// onto `oss`, each prefixed with `", "`. Mirrors parse_sampler_config
// exactly so the JSON round-trip is lossless. Writes nothing when every
// field is at its default (empty strings, unset optionals).
static void emit_sampler_config(std::ostream& oss, const isf::sampler_config& s)
{
  auto esc = [](const std::string& x) {
    std::string out;
    out.reserve(x.size());
    for(char c : x)
    {
      if(c == '"' || c == '\\') { out += '\\'; out += c; }
      else out += c;
    }
    return out;
  };
  auto str_field = [&](const char* key, const std::string& val) {
    if(!val.empty())
      oss << ", \"" << key << "\": \"" << esc(val) << "\"";
  };
  auto float_field = [&](const char* key, const std::optional<float>& val) {
    if(val) oss << ", \"" << key << "\": " << *val;
  };

  str_field("WRAP",         s.wrap);
  str_field("WRAP_S",       s.wrap_s);
  str_field("WRAP_T",       s.wrap_t);
  str_field("WRAP_R",       s.wrap_r);
  str_field("FILTER",       s.filter);
  str_field("MIN_FILTER",   s.min_filter);
  str_field("MAG_FILTER",   s.mag_filter);
  str_field("MIPMAP_MODE",  s.mipmap_mode);
  str_field("BORDER_COLOR", s.border_color);
  str_field("COMPARE",      s.compare);
  float_field("ANISOTROPY", s.anisotropy);
  float_field("LOD_BIAS",   s.lod_bias);
  float_field("MIN_LOD",    s.min_lod);
  float_field("MAX_LOD",    s.max_lod);
}

static auto escape_json(const std::string& str) -> std::string
{
  std::string result;
  for(char c : str)
  {
    switch(c)
    {
      case '"':
        result += "\\\"";
        break;
      case '\\':
        result += "\\\\";
        break;
      case '\n':
        result += "\\n";
        break;
      case '\r':
        result += "\\r";
        break;
      case '\t':
        result += "\\t";
        break;
      default:
        result += c;
        break;
    }
  }
  return result;
};
std::string parser::write_isf() const
{
  std::ostringstream oss;

  // Generate ISF JSON header
  oss << "/*\n{\n";

  // Add description if present
  if(!m_desc.description.empty())
  {
    oss << "  \"DESCRIPTION\": \"" << escape_json(m_desc.description) << "\",\n";
  }

  // Add credits if present
  if(!m_desc.credits.empty())
  {
    oss << "  \"CREDIT\": \"" << escape_json(m_desc.credits) << "\",\n";
  }

  // Add categories if present
  if(!m_desc.categories.empty())
  {
    oss << "  \"CATEGORIES\": [\n";
    for(size_t i = 0; i < m_desc.categories.size(); ++i)
    {
      oss << "    \"" << escape_json(m_desc.categories[i]) << "\"";
      if(i < m_desc.categories.size() - 1)
        oss << ",";
      oss << "\n";
    }
    oss << "  ]";
    if(!m_desc.inputs.empty() || !m_desc.passes.empty()
       || !m_desc.extensions.empty())
      oss << ",";
    oss << "\n";
  }

  // Add extensions if present
  if(!m_desc.extensions.empty())
  {
    oss << "  \"EXTENSIONS\": [\n";
    for(size_t i = 0; i < m_desc.extensions.size(); ++i)
    {
      oss << "    \"" << escape_json(m_desc.extensions[i]) << "\"";
      if(i + 1 < m_desc.extensions.size())
        oss << ",";
      oss << "\n";
    }
    oss << "  ]";
    if(!m_desc.inputs.empty() || !m_desc.passes.empty())
      oss << ",";
    oss << "\n";
  }

  // Add inputs
  if(!m_desc.inputs.empty())
  {
    // A compute shader's list is RESOURCES, where a sampled image is a
    // "texture" (shader board C07).
    const bool compute = m_desc.mode == descriptor::CSF;
    oss << (compute ? "  \"RESOURCES\": [\n" : "  \"INPUTS\": [\n");

    for(size_t i = 0; i < m_desc.inputs.size(); ++i)
    {
      const auto& input = m_desc.inputs[i];
      oss << "    {\n";
      oss << "      \"NAME\": \"" << escape_json(input.name) << "\",\n";

      if(!input.label.empty())
      {
        oss << "      \"LABEL\": \"" << escape_json(input.label) << "\",\n";
      }

      // Handle different input types
      struct input_serializer
      {
        std::ostringstream& oss;
        bool compute{};

        void operator()(const float_input& f)
        {
          oss << "      \"TYPE\": \"float\",\n";
          oss << "      \"MIN\": " << f.min << ",\n";
          oss << "      \"MAX\": " << f.max << ",\n";
          oss << "      \"DEFAULT\": " << f.def << "\n";
        }

        //! One entry of VALUES as JSON: numbers bare, strings quoted.
        void write_value(const ossia::variant<int64_t, double, std::string>& v)
        {
          if(auto* i = ossia::get_if<int64_t>(&v))
            oss << *i;
          else if(auto* d = ossia::get_if<double>(&v))
            oss << *d;
          else if(auto* str = ossia::get_if<std::string>(&v))
            oss << "\"" << escape_json(*str) << "\"";
          else
            oss << 0;
        }

        void operator()(const long_input& l)
        {
          oss << "      \"TYPE\": \"long\",\n";
          if(!l.values.empty())
          {
            oss << "      \"VALUES\": [";
            for(size_t i = 0; i < l.values.size(); ++i)
            {
              write_value(l.values[i]);
              if(i < l.values.size() - 1)
                oss << ", ";
            }
            oss << "],\n";
          }
          if(!l.labels.empty())
          {
            oss << "      \"LABELS\": [";
            for(size_t i = 0; i < l.labels.size(); ++i)
            {
              oss << "\"" << escape_json(l.labels[i]) << "\"";
              if(i < l.labels.size() - 1)
                oss << ", ";
            }
            oss << "],\n";
          }
          if(l.min)
            oss << "      \"MIN\": " << *l.min << ",\n";
          if(l.max)
            oss << "      \"MAX\": " << *l.max << ",\n";
          // Enum mode: DEFAULT is one of VALUES, so write the entry `def`
          // points at rather than the position itself.
          if(!l.values.empty() && l.def < l.values.size())
          {
            oss << "      \"DEFAULT\": ";
            write_value(l.values[l.def]);
            oss << "\n";
          }
          else
          {
            oss << "      \"DEFAULT\": " << l.def << "\n";
          }
        }

        void operator()(const bool_input& b)
        {
          oss << "      \"TYPE\": \"bool\",\n";
          oss << "      \"DEFAULT\": " << (b.def ? "true" : "false") << "\n";
        }

        void operator()(const event_input&) { oss << "      \"TYPE\": \"event\"\n"; }

        void operator()(const point2d_input& p)
        {
          oss << "      \"TYPE\": \"point2D\"";
          if(p.min)
          {
            oss << ",\n      \"MIN\": [" << (*p.min)[0] << ", " << (*p.min)[1] << "]";
          }
          if(p.max)
          {
            oss << ",\n      \"MAX\": [" << (*p.max)[0] << ", " << (*p.max)[1] << "]";
          }
          if(p.def)
          {
            oss << ",\n      \"DEFAULT\": [" << (*p.def)[0] << ", " << (*p.def)[1]
                << "]";
          }
          oss << "\n";
        }

        void operator()(const point3d_input& p)
        {
          oss << "      \"TYPE\": \"point3D\"";
          if(p.min)
          {
            oss << ",\n      \"MIN\": [" << (*p.min)[0] << ", " << (*p.min)[1] << ", "
                << (*p.min)[2] << "]";
          }
          if(p.max)
          {
            oss << ",\n      \"MAX\": [" << (*p.max)[0] << ", " << (*p.max)[1] << ", "
                << (*p.max)[2] << "]";
          }
          if(p.def)
          {
            oss << ",\n      \"DEFAULT\": [" << (*p.def)[0] << ", " << (*p.def)[1]
                << ", " << (*p.def)[2] << "]";
          }
          if(p.as_color)
            oss << ",\n      \"AS_COLOR\": true";
          oss << "\n";
        }

        void operator()(const point4d_input& p)
        {
          oss << "      \"TYPE\": \"point4D\"";
          if(p.min)
          {
            oss << ",\n      \"MIN\": [" << (*p.min)[0] << ", " << (*p.min)[1] << ", "
                << (*p.min)[2] << ", " << (*p.min)[3] << "]";
          }
          if(p.max)
          {
            oss << ",\n      \"MAX\": [" << (*p.max)[0] << ", " << (*p.max)[1] << ", "
                << (*p.max)[2] << ", " << (*p.max)[3] << "]";
          }
          if(p.def)
          {
            oss << ",\n      \"DEFAULT\": [" << (*p.def)[0] << ", " << (*p.def)[1]
                << ", " << (*p.def)[2] << ", " << (*p.def)[3] << "]";
          }
          oss << "\n";
        }

        void operator()(const color_input& c)
        {
          oss << "      \"TYPE\": \"color\"";
          if(c.min)
          {
            oss << ",\n      \"MIN\": [" << (*c.min)[0] << ", " << (*c.min)[1] << ", "
                << (*c.min)[2] << ", " << (*c.min)[3] << "]";
          }
          if(c.max)
          {
            oss << ",\n      \"MAX\": [" << (*c.max)[0] << ", " << (*c.max)[1] << ", "
                << (*c.max)[2] << ", " << (*c.max)[3] << "]";
          }
          if(c.def)
          {
            oss << ",\n      \"DEFAULT\": [" << (*c.def)[0] << ", " << (*c.def)[1]
                << ", " << (*c.def)[2] << ", " << (*c.def)[3] << "]";
          }
          oss << "\n";
        }

        void operator()(const image_input& img) {
          oss << (compute ? "      \"TYPE\": \"texture\"" : "      \"TYPE\": \"image\"");
          if(img.is_static)
            oss << ",\n      \"STATIC\": true";
          if(img.depth)
            oss << ",\n      \"IS_DEPTH\": true";
          if(img.is_array)
            oss << ",\n      \"IS_ARRAY\": true";
          if(img.dimensions != 2)
            oss << ",\n      \"DIMENSIONS\": " << img.dimensions;
          oss << "\n";
        }
        void operator()(const cubemap_input& c)
        {
          oss << "      \"TYPE\": \"cubemap\"";
          if(c.depth)
            oss << ",\n      \"IS_DEPTH\": true";
          oss << "\n";
        }

        void operator()(const audio_input& a)
        {
          oss << "      \"TYPE\": \"audio\"";
          if(a.max > 0)
            oss << ",\n      \"MAX\": " << a.max;
          if(!a.sampler.filter.empty())
            oss << ",\n      \"FILTER\": \"" << escape_json(a.sampler.filter) << "\"";
          if(!a.sampler.wrap.empty())
            oss << ",\n      \"WRAP\": \"" << escape_json(a.sampler.wrap) << "\"";
          oss << "\n";
        }

        void operator()(const audioFFT_input& a)
        {
          oss << "      \"TYPE\": \"audioFFT\"";
          if(a.max > 0)
            oss << ",\n      \"MAX\": " << a.max;
          if(!a.sampler.filter.empty())
            oss << ",\n      \"FILTER\": \"" << escape_json(a.sampler.filter) << "\"";
          if(!a.sampler.wrap.empty())
            oss << ",\n      \"WRAP\": \"" << escape_json(a.sampler.wrap) << "\"";
          oss << "\n";
        }

        void operator()(const audioHist_input& a)
        {
          oss << "      \"TYPE\": \"audioHistogram\"";
          if(a.max > 0)
            oss << ",\n      \"MAX\": " << a.max;
          if(!a.sampler.filter.empty())
            oss << ",\n      \"FILTER\": \"" << escape_json(a.sampler.filter) << "\"";
          if(!a.sampler.wrap.empty())
            oss << ",\n      \"WRAP\": \"" << escape_json(a.sampler.wrap) << "\"";
          oss << "\n";
        }

        // CSF-specific input handlers
        void operator()(const storage_input& s)
        {
          oss << "      \"TYPE\": \"storage\",\n";
          oss << "      \"ACCESS\": \"" << s.access << "\"";
          if(!s.buffer_usage.empty())
            oss << ",\n      \"BUFFER_USAGE\": \"" << escape_json(s.buffer_usage) << "\"";
          if(s.persistent)
            oss << ",\n      \"PERSISTENT\": true";
          if(s.visibility_declared || (!s.visibility.empty() && s.visibility != "fragment"))
            oss << ",\n      \"VISIBILITY\": \"" << escape_json(s.visibility) << "\"";
          if(!s.layout.empty())
          {
            oss << ",\n      \"LAYOUT\": [\n";
            for(size_t i = 0; i < s.layout.size(); ++i)
            {
              const auto& field = s.layout[i];
              oss << "        {\"name\": \"" << escape_json(field.name)
                  << "\", \"type\": \"" << escape_json(field.type) << "\"}";
              if(i < s.layout.size() - 1)
                oss << ",";
              oss << "\n";
            }
            oss << "      ]";
          }
          oss << "\n";
        }

        void operator()(const uniform_input& u)
        {
          oss << "      \"TYPE\": \"uniform\",\n";
          oss << "      \"LAYOUT\": [\n";
          for(std::size_t k = 0; k < u.layout.size(); ++k)
          {
            const auto& f = u.layout[k];
            oss << "        { \"NAME\": \"" << escape_json(f.name)
                << "\", \"TYPE\": \"" << escape_json(f.type) << "\" }";
            if(k + 1 < u.layout.size())
              oss << ",";
            oss << "\n";
          }
          oss << "      ]";
          if(!u.visibility.empty() && u.visibility != "vertex+fragment")
            oss << ",\n      \"VISIBILITY\": \"" << escape_json(u.visibility) << "\"";
          oss << "\n";
        }

        void operator()(const texture_input& t)
        {
          oss << "      \"TYPE\": \"texture\"";
          if(t.dimensions != 2)
            oss << ",\n      \"DIMENSIONS\": " << t.dimensions;
          if(t.is_array)
            oss << ",\n      \"IS_ARRAY\": true";
          if(t.is_static)
            oss << ",\n      \"STATIC\": true";
          if(t.cube)
            oss << ",\n      \"CUBE\": true";
          oss << "\n";
        }

        void operator()(const csf_image_input& img)
        {
          oss << "      \"TYPE\": \"image\",\n";
          oss << "      \"ACCESS\": \"" << img.access << "\",\n";
          oss << "      \"FORMAT\": \"" << img.format << "\"";
          if(!img.visibility.empty() && img.visibility != "compute")
            oss << ",\n      \"VISIBILITY\": \"" << escape_json(img.visibility) << "\"";
          if(img.persistent)
            oss << ",\n      \"PERSISTENT\": true";
          if(img.is_array)
            oss << ",\n      \"IS_ARRAY\": true";
          if(!img.layers_expression.empty())
            oss << ",\n      \"LAYERS\": \"" << escape_json(img.layers_expression) << "\"";
          oss << "\n";
        }

        void operator()(const geometry_input& geo)
        {
          oss << "      \"TYPE\": \"geometry\"";
          if(!geo.vertex_count.empty())
          {
            // Try to emit as integer if possible, otherwise as string
            try { std::stoi(geo.vertex_count); oss << ",\n      \"VERTEX_COUNT\": " << geo.vertex_count; }
            catch(...) { oss << ",\n      \"VERTEX_COUNT\": \"" << escape_json(geo.vertex_count) << "\""; }
          }
          if(!geo.instance_count.empty())
          {
            try { std::stoi(geo.instance_count); oss << ",\n      \"INSTANCE_COUNT\": " << geo.instance_count; }
            catch(...) { oss << ",\n      \"INSTANCE_COUNT\": \"" << escape_json(geo.instance_count) << "\""; }
          }
          if(!geo.format_id.empty())
            oss << ",\n      \"FORMAT_ID\": \"" << escape_json(geo.format_id) << "\"";
          if(!geo.topology.empty())
            oss << ",\n      \"TOPOLOGY\": \"" << escape_json(geo.topology) << "\"";
          if(geo.persistent)
            oss << ",\n      \"PERSISTENT\": true";
          if(geo.runtime)
            oss << ",\n      \"RUNTIME\": true";
          if(geo.scene_geometry)
            oss << ",\n      \"SCENE_GEOMETRY\": true";
          if(geo.scene_emitters)
            oss << ",\n      \"SCENE_EMITTERS\": true";
          if(!geo.attributes.empty())
          {
            oss << ",\n      \"ATTRIBUTES\": [\n";
            for(size_t i = 0; i < geo.attributes.size(); ++i)
            {
              const auto& attr = geo.attributes[i];
              oss << "        {\"NAME\": \"" << escape_json(attr.name) << "\"";
              if(!attr.semantic.empty())
                oss << ", \"SEMANTIC\": \"" << escape_json(attr.semantic) << "\"";
              if(!attr.type.empty())
                oss << ", \"TYPE\": \"" << escape_json(attr.type) << "\"";
              if(!attr.access.empty())
                oss << ", \"ACCESS\": \"" << escape_json(attr.access) << "\"";
              if(!attr.rate.empty() && attr.rate != "vertex")
                oss << ", \"RATE\": \"" << escape_json(attr.rate) << "\"";
              if(!attr.required)
                oss << ", \"REQUIRED\": false";
              if(!attr.default_value.empty())
              {
                const char kind = attribute_default_shape(attr.type).first;
                oss << ", \"DEFAULT\": [";
                for(std::size_t c = 0; c < attr.default_value.size(); c++)
                {
                  const uint32_t w = attr.default_value[c];
                  if(c > 0)
                    oss << ", ";
                  if(kind == 'f')
                    oss << fmt::format("{}", std::bit_cast<float>(w));
                  else if(kind == 'i')
                    oss << std::bit_cast<int32_t>(w);
                  else
                    oss << w;
                }
                oss << "]";
              }
              oss << "}";
              if(i < geo.attributes.size() - 1)
                oss << ",";
              oss << "\n";
            }
            oss << "      ]";
          }
          if(!geo.columns.empty())
          {
            oss << ",\n      \"COLUMNS\": [";
            for(size_t i = 0; i < geo.columns.size(); ++i)
            {
              oss << (i == 0 ? "" : ", ") << "{\"NAME\": \""
                  << escape_json(geo.columns[i].name) << "\", \"TYPE\": \""
                  << escape_json(geo.columns[i].type) << "\"}";
            }
            oss << "]";
          }
          // The COLUMNS blocks are the parser's, last in the list.
          const size_t nb = std::count_if(
              geo.auxiliary.begin(), geo.auxiliary.end(),
              [](const auto& a) { return a.column_block == 0 && !a.generated; });
          if(nb > 0 || !geo.auxiliary_textures.empty())
          {
            oss << ",\n      \"AUXILIARY\": [\n";
            const size_t nt = geo.auxiliary_textures.size();
            for(size_t i = 0; i < nb; ++i)
            {
              const auto& aux = geo.auxiliary[i];
              oss << "        {\"NAME\": \"" << escape_json(aux.name) << "\"";
              // TYPE: "uniform" for UBO-kind aux. SSBO kind omits TYPE —
              // default parse dispatch lands there.
              if(aux.is_uniform)
                oss << ", \"TYPE\": \"uniform\"";
              if(!aux.access.empty() && !aux.is_uniform)
                oss << ", \"ACCESS\": \"" << escape_json(aux.access) << "\"";
              if(!aux.size.empty())
              {
                try { std::stoi(aux.size); oss << ", \"SIZE\": " << aux.size; }
                catch(...) { oss << ", \"SIZE\": \"" << escape_json(aux.size) << "\""; }
              }
              if(!aux.layout.empty())
              {
                oss << ", \"LAYOUT\": [";
                for(size_t j = 0; j < aux.layout.size(); ++j)
                {
                  const auto& field = aux.layout[j];
                  oss << "{\"NAME\": \"" << escape_json(field.name)
                      << "\", \"TYPE\": \"" << escape_json(field.type) << "\"}";
                  if(j < aux.layout.size() - 1)
                    oss << ", ";
                }
                oss << "]";
              }
              oss << "}";
              if(i < nb - 1 || nt > 0)
                oss << ",";
              oss << "\n";
            }
            // Texture auxiliaries — identifying TYPE field so parse round-
            // trips via aux_entry_is_texture. Full sampler_config fields
            // are emitted via emit_sampler_config so WRAP/FILTER/COMPARE
            // etc. round-trip losslessly.
            for(size_t i = 0; i < nt; ++i)
            {
              const auto& atx = geo.auxiliary_textures[i];
              oss << "        {\"NAME\": \"" << escape_json(atx.name) << "\"";
              // TYPE field — reuse the specific storage_* variants so
              // parse dispatch and re-emit stay symmetric.
              if(atx.is_storage)
              {
                if(atx.is_cubemap && atx.is_array)
                  oss << ", \"TYPE\": \"storage_cube\""; // Note: no array-cube storage variant in current vocabulary
                else if(atx.is_cubemap)
                  oss << ", \"TYPE\": \"storage_cube\"";
                else if(atx.dimensions == 3)
                  oss << ", \"TYPE\": \"storage_3d\"";
                else if(atx.is_array)
                  oss << ", \"TYPE\": \"storage_image_array\"";
                else
                  oss << ", \"TYPE\": \"storage_image\"";
              }
              else if(atx.is_cubemap)
                oss << ", \"TYPE\": \"cubemap\"";
              else
                oss << ", \"TYPE\": \"image\"";
              if(atx.is_array && !atx.is_storage)
                oss << ", \"IS_ARRAY\": true";
              if(atx.dimensions != 2 && !atx.is_storage)
                oss << ", \"DIMENSIONS\": " << atx.dimensions;
              if(atx.is_depth)
                oss << ", \"IS_DEPTH\": true";
              if(atx.is_storage)
              {
                if(!atx.format.empty() && atx.format != "rgba8")
                  oss << ", \"FORMAT\": \"" << escape_json(atx.format) << "\"";
                if(!atx.access.empty() && atx.access != "read_write")
                  oss << ", \"ACCESS\": \"" << escape_json(atx.access) << "\"";
              }
              emit_sampler_config(oss, atx.sampler);
              oss << "}";
              if(i < nt - 1)
                oss << ",";
              oss << "\n";
            }
            oss << "      ]";
          }
          oss << "\n";
        }
      };

      ossia::visit(input_serializer{oss, compute}, input.data);

      oss << "    }";
      if(i < m_desc.inputs.size() - 1)
        oss << ",";
      oss << "\n";
    }

    oss << "  ]";

    // Add comma if there are passes
    if(!m_desc.passes.empty())
    {
      oss << ",";
    }
    oss << "\n";
  }

  // Add passes if present
  if(!m_desc.passes.empty())
  {
    oss << "  \"PASSES\": [\n";

    for(size_t i = 0; i < m_desc.passes.size(); ++i)
    {
      const auto& pass = m_desc.passes[i];
      oss << "    {\n";

      if(!pass.target.empty())
      {
        oss << "      \"TARGET\": \"" << escape_json(pass.target) << "\",\n";
      }

      if(pass.persistent)
      {
        oss << "      \"PERSISTENT\": true,\n";
      }

      if(pass.float_storage)
      {
        oss << "      \"FLOAT\": true,\n";
      }

      if(pass.nearest_filter)
      {
        oss << "      \"FILTER\": \"NEAREST\",\n";
      }

      if(!pass.width_expression.empty())
      {
        // Check if it's a numeric value or expression
        try
        {
          std::stod(pass.width_expression);
          oss << "      \"WIDTH\": " << pass.width_expression << ",\n";
        }
        catch(...)
        {
          oss << "      \"WIDTH\": \"" << escape_json(pass.width_expression) << "\",\n";
        }
      }

      if(!pass.height_expression.empty())
      {
        // Check if it's a numeric value or expression
        try
        {
          std::stod(pass.height_expression);
          oss << "      \"HEIGHT\": " << pass.height_expression << ",\n";
        }
        catch(...)
        {
          oss << "      \"HEIGHT\": \"" << escape_json(pass.height_expression) << "\",\n";
        }
      }

      if(!pass.z_expression.empty())
      {
        try
        {
          std::stod(pass.z_expression);
          oss << "      \"Z\": " << pass.z_expression << ",\n";
        }
        catch(...)
        {
          oss << "      \"Z\": \"" << escape_json(pass.z_expression) << "\",\n";
        }
      }

      if(!pass.format.empty())
      {
        oss << "      \"FORMAT\": \"" << escape_json(pass.format) << "\",\n";
      }

      // Remove trailing comma if last property
      auto str = oss.str();
      if(str.size() > 2 && str[str.size() - 2] == ',')
      {
        oss.str(str.substr(0, str.size() - 2) + "\n");
        // str() resets the put position to the beginning of the new buffer;
        // move it back to the end so subsequent writes append instead of
        // overwriting the start of the document.
        oss.seekp(0, std::ios_base::end);
      }

      oss << "    }";
      if(i < m_desc.passes.size() - 1)
        oss << ",";
      oss << "\n";
    }

    oss << "  ]\n";
  }

  oss << "}\n*/\n\n";

  // Add the fragment shader code
  if(!m_fragment.empty())
  {
    oss << m_fragment;
  }

  return oss.str();
}

// A VSA shader is WebGL GLSL: it reads its image inputs with raw texture(),
// textureLod() and texelFetch(), not IMG_NORM_PIXEL. A cabled image is in the
// published row order of score (score-plugin-gfx Gfx/Graph/RowOrder.hpp):
// bottom row first in memory on OpenGL, Metal and Direct3D, top row first on
// Vulkan, so the same raw read gave the bottom of the image on the first three
// and the top on Vulkan. Route the coordinate of those calls on 2D image inputs
// through isf_vsa_uv / isf_vsa_texel, which flip it on SPIR-V: v = 0 is then
// the bottom of the image on every backend, as with IMG_NORM_PIXEL and as in
// OpenGL. isf_vsa_uv also settles a v on the edge between two rows the same
// way everywhere (see its definition in parse_vsa).
//
//   texture(img, uv[, bias])     -> texture(img, isf_vsa_uv(uv, textureSize(img, 0).y)[, bias])
//   textureLod(img, uv, lod)     -> textureLod(img, isf_vsa_uv(uv, textureSize(img, 0).y), lod)
//   texelFetch(img, p, lod)      -> texelFetch(img, isf_vsa_texel(p, textureSize(img, lod).y), lod)
//
// Other sampling functions (textureGrad, textureOffset, textureProj,
// textureGather, ...) are left as written.
static void isf_vsa_orient_image_reads(std::string& src, const descriptor& d)
{
  std::vector<std::string> names;
  for(const auto& in : d.inputs)
    if(auto* img = ossia::get_if<image_input>(&in.data))
      if(img->dimensions == 2 && !img->is_array)
        names.push_back(in.name);
  if(names.empty())
    return;

  static constexpr std::string_view funcs[] = {"texture", "textureLod", "texelFetch"};
  const auto skip_ws = [&](std::size_t i) {
    while(i < src.size() && std::isspace((unsigned char)src[i]))
      i++;
    return i;
  };
  // End of the argument starting at i: the next ',' or ')' at depth 0.
  const auto arg_end = [&](std::size_t i) -> std::size_t {
    int depth = 0;
    for(; i < src.size(); i++)
    {
      const char c = src[i];
      if(c == '(' || c == '[')
        depth++;
      else if(c == ')' || c == ']')
      {
        if(depth == 0)
          return i;
        depth--;
      }
      else if(c == ',' && depth == 0)
        return i;
    }
    return std::string::npos;
  };

  for(std::size_t p = 0; p < src.size();)
  {
    if(!isf_is_ident_char(src[p]) || (p > 0 && isf_is_ident_char(src[p - 1])))
    {
      p++;
      continue;
    }
    std::size_t e = p;
    while(e < src.size() && isf_is_ident_char(src[e]))
      e++;
    const std::string_view word(src.data() + p, e - p);
    const auto* f = std::find(std::begin(funcs), std::end(funcs), word);
    if(f == std::end(funcs))
    {
      p = e;
      continue;
    }
    std::size_t a = skip_ws(e);
    if(a >= src.size() || src[a] != '(')
    {
      p = e;
      continue;
    }
    a = skip_ws(a + 1);
    std::size_t b = a;
    while(b < src.size() && isf_is_ident_char(src[b]))
      b++;
    const std::string name = src.substr(a, b - a);
    std::size_t comma = skip_ws(b);
    if(std::find(names.begin(), names.end(), name) == names.end()
       || comma >= src.size() || src[comma] != ',')
    {
      p = e;
      continue;
    }
    const std::size_t c0 = comma + 1;
    const std::size_t c1 = arg_end(c0);
    if(c1 == std::string::npos)
      break;
    const std::string coord = src.substr(c0, c1 - c0);
    std::string repl;
    if(*f == "texelFetch")
    {
      // The level is the third argument.
      std::string lod = "0";
      if(src[c1] == ',')
      {
        const std::size_t l1 = arg_end(c1 + 1);
        if(l1 != std::string::npos)
          lod = src.substr(c1 + 1, l1 - c1 - 1);
      }
      repl = "isf_vsa_texel(" + coord + ", textureSize(" + name + ", " + lod + ").y)";
    }
    else
    {
      repl = "isf_vsa_uv(" + coord + ", textureSize(" + name + ", 0).y)";
    }
    src.replace(c0, c1 - c0, repl);
    // Resume inside the replacement: a read nested in the coordinate is
    // rewritten too.
    p = c0 + std::string_view{repl}.find('(') + 1;
  }
}

void parser::parse_vsa()
{
  // VSA shaders are vertex shaders, so we process the vertex source

  auto [end, desc] = parse_header(m_sourceVertex, header_mode::other);
  default_image_visibility(desc, "fragment");
  m_desc = std::move(desc);

  // VSA has a material UBO and sampled images / audio, nothing else: storage
  // buffers, uniform blocks, geometry and storage images have no runtime path,
  // and declaring them would emit `layout(binding = N) buffer name;`, which
  // does not compile. Drop them, so that no port is created either.
  std::erase_if(m_desc.inputs, [](const isf::input& in) {
    const bool unsupported = ossia::get_if<storage_input>(&in.data)
                             || ossia::get_if<uniform_input>(&in.data)
                             || ossia::get_if<geometry_input>(&in.data)
                             || ossia::get_if<csf_image_input>(&in.data);
    if(unsupported)
      fmt::print(
          stderr,
          "[isf] VERTEX_SHADER_ART: input \"{}\" is a storage, uniform, "
          "geometry or image resource, which VSA does not support; ignored.\n",
          in.name);
    return unsupported;
  });

  // Remove the ISF json
  m_sourceVertex.erase(0, end + 2);

  // Replace main() so that we can override gl_Position.y in vulkan
  static constexpr auto main_rexp_str
      = ctll::fixed_string{R"_(main\s*\(\s*(void)?\s*\))_"};
  static constexpr auto main_rex = ctre::search<main_rexp_str>;

  if(auto match = main_rex(m_sourceVertex))
  {
    auto idx = match.begin();
    auto e = match.end();
    m_sourceVertex.replace(
        idx - m_sourceVertex.begin(), int(e - idx), "main__vsa_ossia()");
  }
  else
  {
    return;
  }

  // There is always one pass at least
  if(m_desc.passes.empty())
  {
    m_desc.passes.push_back(isf::pass{});
  }

  std::string vsaSource = m_sourceVertex;

  // Set up descriptor for VSA
  m_desc.mode = isf::descriptor::VSA;
  if(m_desc.description.empty())
    m_desc.description = "Vertex Shader Art";
  if(std::find(m_desc.categories.begin(), m_desc.categories.end(), "VSA")
     == m_desc.categories.end())
    m_desc.categories.push_back("VSA");
  m_desc.default_vertex_shader = false;

  // Add standard VSA inputs to descriptor, at the end so that we can easily replace audioreactive ones
  // Vertex count control
  {
    input vertexCount;
    vertexCount.name = "vertexCount";
    vertexCount.label = "Vertex Count";
    float_input vc;
    vc.min = 3.0;
    vc.max = 100000.0;
    // Without POINT_COUNT: one triangle.
    vc.def = 3.0;
    if(m_desc.point_count > 0)
      vc.def = m_desc.point_count;
    vertexCount.data = vc;
    m_desc.inputs.push_back(vertexCount);
  }

  // Primitive type
  {
    input primitiveType;
    primitiveType.name = "primitiveType";
    primitiveType.label = "Primitive Type";
    long_input vc;
    vc.values.push_back("POINTS");
    vc.values.push_back("LINE_STRIP");
    vc.values.push_back("LINE_LOOP");
    vc.values.push_back("LINES");
    vc.values.push_back("TRI_STRIP");
    vc.values.push_back("TRI_FAN");
    vc.values.push_back("TRIANGLES");
    vc.def = 6;
    if(!m_desc.primitive_mode.empty())
    {
      bool known = false;
      for(int i = 0; i < 7; i++)
        if(boost::algorithm::iequals(
               m_desc.primitive_mode, ossia::get<std::string>(vc.values[i])))
        {
          vc.def = i;
          known = true;
          break;
        }
      if(!known)
        fmt::print(
            stderr,
            "[isf] VERTEX_SHADER_ART: unknown PRIMITIVE_MODE \"{}\" (POINTS, "
            "LINE_STRIP, LINE_LOOP, LINES, TRI_STRIP, TRI_FAN, TRIANGLES); "
            "drawing TRIANGLES.\n",
            m_desc.primitive_mode);
    }
    primitiveType.data = vc;
    m_desc.inputs.push_back(primitiveType);
  }
  check_input_names(m_desc);

  // Generate GLSL 4.5 vertex shader
  m_vertex = GLSL45.versionPrelude;

  // Add uniforms
  m_vertex += GLSL45.defaultUniforms;
  m_vertex += GLSL45.defaultFunctions;

  {
    int sampler_binding = 3;
    auto& d = m_desc;
    std::string material_ubos;
    std::string samplers;
    std::string globalvars;
    material_ubos += "layout(std140, binding = 2) uniform material_t {\n";
    for(const isf::input& val : d.inputs)
    {
      auto [type, isSampler] = ossia::visit(create_val_visitor_450{}, val.data);

      if(isSampler)
      {
        samplers += "layout(binding = ";
        samplers += std::to_string(sampler_binding);
        samplers += ") ";
        samplers += type;
        samplers += ' ';
        samplers += val.name;
        samplers += ";\n";

        sampler_binding++;

        if(auto* img = ossia::get_if<isf::image_input>(&val.data))
        {
          if(img->depth)
          {
            samplers += "layout(binding = ";
            samplers += std::to_string(sampler_binding);
            samplers += ") uniform sampler2D ";
            samplers += val.name;
            samplers += "_depth;\n";
            sampler_binding++;
          }
        }
        else if(auto* cube = ossia::get_if<isf::cubemap_input>(&val.data))
        {
          if(cube->depth)
          {
            samplers += "layout(binding = ";
            samplers += std::to_string(sampler_binding);
            samplers += ") uniform samplerCube ";
            samplers += val.name;
            samplers += "_depth;\n";
            sampler_binding++;
          }
        }
      }
      else
      {
        material_ubos += type;
        material_ubos += ' ';
        material_ubos += val.name;
        material_ubos += ";\n";

        // See comment above regarding little dance to make spirv-cross happy
        globalvars += type;
        globalvars += ' ';
        globalvars += val.name;
        globalvars += " = isf_material_uniforms.";
        globalvars += val.name;
        globalvars += ";\n";
      }
    }

    material_ubos += "} isf_material_uniforms;\n";
    material_ubos += "\n";
    material_ubos += globalvars;
    material_ubos += "\n";

    material_ubos += samplers;
    m_vertex += material_ubos;
  }

  // Add material uniforms for VSA
  m_vertex += R"_(
// Compatibility defines for VSA
float time = TIME;
vec2 resolution = RENDERSIZE;

// Raw reads of the image inputs, v = 0 at the bottom on every backend
// (isf_vsa_orient_image_reads).
// A v on the edge between two rows, n / h, reads the row above the edge,
// floor(v * h), as the nearest-filtering formula says. Texture units round
// coordinates to a few sub-texel bits and land on either side; mirrored on
// SPIR-V they land on the other one, and VSA art indexes rows as n / 240 all
// the time. Within 1/512 of a texel of an edge, move 1/128 of a texel up.
vec2 isf_vsa_uv(vec2 uv, int h)
{
  float H = float(h);
  float y = uv.y * H;
  float r = round(y);
  if(abs(y - r) < 1.0 / 512.0)
    y = r + 1.0 / 128.0;
#if defined(QSHADER_SPIRV)
  y = H - y;
#endif
  return vec2(uv.x, y / H);
}
#if defined(QSHADER_SPIRV)
ivec2 isf_vsa_texel(ivec2 p, int h) { return ivec2(p.x, h - 1 - p.y); }
#else
ivec2 isf_vsa_texel(ivec2 p, int h) { return p; }
#endif
)_";

  // Add vertex input - using gl_VertexIndex for simplicity
  m_vertex += R"_(
// VSA Vertex Shader inputs
float vertexId = float(gl_VertexIndex);

layout(location = 0) out vec4 v_color;
)_";
  // Add the processed VSA code
  isf_vsa_orient_image_reads(vsaSource, m_desc);
  isf_rewrite_straight_sampling(vsaSource, m_desc);
  m_vertex += vsaSource;

  m_vertex += R"_(

void main() {
#if !defined(QSHADER_HLSL)
  gl_PointSize = 1.0;
#endif
  // A shader that never writes it draws in this colour, as in WebGL, which
  // clears what is not initialised, and not in whatever the register held.
  v_color = vec4(0.0);
  main__vsa_ossia();
#if defined(QSHADER_MSL)
  // Vulkan and GL clamp a point to at least 1 pixel; Metal draws nothing below
  // that. vertexshaderart sizes points with fading factors, so match the others.
  gl_PointSize = max(gl_PointSize, 1.0);
#endif
#if defined(QSHADER_SPIRV) || defined(QSHADER_HLSL) || defined(QSHADER_MSL)
  gl_Position.y = - gl_Position.y;
  gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;
#endif
}
)_";

  m_fragment = GLSL45.versionPrelude;
  m_fragment += R"_(
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 isf_FragColor;

void main() {
  isf_FragColor = v_color;
)_";
  if(premultiplied_by_engine(resolve_alpha(m_desc), resolve_composite(m_desc)))
    m_fragment += "  isf_FragColor.rgb *= isf_FragColor.a;\n";
  m_fragment += "}\n";
}

// <geo>_isf_colmeta(k): column k's uvec4 (byte offset of row 0, byte stride,
// format, 1 when both are word multiples), from the table the engine fills,
// or the constants of `table`. A switch, not an array: with a constant k it
// folds to the literal.
static std::string isf_column_meta_function(
    const std::string& geo, std::size_t count, const std::vector<uint32_t>& table)
{
  const std::string last = std::to_string(count == 0 ? 0 : count - 1) + "u";
  std::string s = "uvec4 " + geo + "_isf_colmeta(uint k) { ";
  if(table.size() != 4 * count || count == 0)
  {
    s += "return " + geo + "_isf_columns_meta.entries[min(k, " + last + ")];";
  }
  else
  {
    s += "switch(k) { ";
    for(std::size_t k = 0; k < count; k++)
    {
      s += "case " + std::to_string(k) + "u: return uvec4(";
      for(int c = 0; c < 4; c++)
        s += (c == 0 ? "" : ", ") + std::to_string(table[4 * k + c]) + "u";
      s += "); ";
    }
    s += "default: return uvec4(0u); }";
  }
  s += " }";
  return s;
}

// The vector a row of `row_words` words is read in: the widest that divides it.
static uint32_t isf_column_row_vector(uint32_t row_words) noexcept
{
  return row_words % 4 == 0 ? 4 : row_words % 2 == 0 ? 2 : 1;
}

// RUNTIME accessors of geometry input `geo`, bound at `binding` (its header,
// presence flags and draw records) and `binding + 1` (the upstream's index
// buffer). The header words, filled by RenderedCSFNode, are:
//   0 stored vertex count       1 topology (ossia::geometry order)
//   2 index width in bytes, 0 when not indexed
//   3 byte offset of the indices in the index buffer
//   4 draw records held         5 live draw count, min-ed with word 4
//   6 declared attribute count  7 unused
// then one presence word per declared attribute, then the draw records, five
// words each: { count, instances, first, baseVertex or firstInstance,
// firstInstance or unused }, the indexed or the non-indexed layout of an
// indirect draw.
//
// Every index or count is what the draws reach, in draw order, so several
// draws reaching one vertex or instance enumerate it once per draw. A vertex
// enumeration of an indexed geometry is its stored vertices instead. An index
// past what a draw or the index buffer holds reads 0xffffffff, never another
// element; strips and fans touching a primitive-restart index have no
// triangles there.
static std::string runtime_accessors(
    const std::string& geo, const geometry_input& g, int binding)
{
  std::string s = R"_GLSL_(
// RUNTIME geometry "@G@": how its upstream is drawn.
layout(binding = @B0@, std430) readonly buffer @G@_isf_rt_buf { uint @G@_isf_rt[]; };
layout(binding = @B1@, std430) readonly buffer @G@_isf_rt_index_buf { uint @G@_isf_rt_index[]; };
#ifndef ISF_VERTEX_COUNT
#define ISF_VERTEX_COUNT(g) g ## _isf_rt_vertex_count()
#define ISF_VERTEX_INDEX(g, i) g ## _isf_rt_vertex_index(uint(i))
#define ISF_ELEMENT_COUNT(g) g ## _isf_rt_element_count()
#define ISF_INDEX(g, e) g ## _isf_rt_index_of(uint(e))
#define ISF_INSTANCE_COUNT(g) g ## _isf_rt_instance_count()
#define ISF_INSTANCE_INDEX(g, i) g ## _isf_rt_instance_index(uint(i))
#define ISF_TRIANGLE_COUNT(g) g ## _isf_rt_triangle_count()
#define ISF_TRIANGLE_INDEX(g, t, c) g ## _isf_rt_triangle_index(uint(t), uint(c))
#define ISF_HAS_ATTRIBUTE(g, a) g ## _isf_rt_has_ ## a()
#endif
uint @G@_isf_rt_word(uint i) { return i < uint(@G@_isf_rt.length()) ? @G@_isf_rt[i] : 0u; }
uint @G@_isf_rt_draws() { return min(@G@_isf_rt_word(4u), @G@_isf_rt_word(5u)); }
uint @G@_isf_rt_cmd(uint d, uint k) { return @G@_isf_rt_word(8u + @G@_isf_rt_word(6u) + d * 5u + k); }
bool @G@_isf_rt_indexed() { return @G@_isf_rt_word(2u) != 0u; }
uint @G@_isf_rt_stored_index(uint d, uint k)
{
  uint width = @G@_isf_rt_word(2u);
  uint byte_index = @G@_isf_rt_word(3u) + (@G@_isf_rt_cmd(d, 2u) + k) * width;
  uint word = byte_index >> 2u;
  if(word >= uint(@G@_isf_rt_index.length()))
    return 0xffffffffu;
  uint v = @G@_isf_rt_index[word];
  return width == 2u ? (v >> ((byte_index & 2u) * 8u)) & 0xffffu : v;
}
uint @G@_isf_rt_element(uint d, uint k)
{
  if(k >= @G@_isf_rt_cmd(d, 0u))
    return 0xffffffffu;
  if(!@G@_isf_rt_indexed())
    return @G@_isf_rt_cmd(d, 2u) + k;
  uint v = @G@_isf_rt_stored_index(d, k);
  if(v == 0xffffffffu)
    return v;
  int vertex = int(v) + int(@G@_isf_rt_cmd(d, 3u));
  return vertex < 0 ? 0xffffffffu : uint(vertex);
}
uint @G@_isf_rt_element_count()
{
  uint n = 0u;
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
    n += @G@_isf_rt_cmd(d, 0u);
  return n;
}
uint @G@_isf_rt_index_of(uint e)
{
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
  {
    uint n = @G@_isf_rt_cmd(d, 0u);
    if(e < n)
      return @G@_isf_rt_element(d, e);
    e -= n;
  }
  return 0xffffffffu;
}
uint @G@_isf_rt_vertex_count()
{
  return @G@_isf_rt_indexed() ? @G@_isf_rt_word(0u) : @G@_isf_rt_element_count();
}
uint @G@_isf_rt_vertex_index(uint i)
{
  if(@G@_isf_rt_indexed())
    return i < @G@_isf_rt_word(0u) ? i : 0xffffffffu;
  return @G@_isf_rt_index_of(i);
}
uint @G@_isf_rt_instance_count()
{
  uint n = 0u;
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
    n += @G@_isf_rt_cmd(d, 1u);
  return n;
}
uint @G@_isf_rt_instance_index(uint i)
{
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
  {
    uint n = @G@_isf_rt_cmd(d, 1u);
    if(i < n)
      return @G@_isf_rt_cmd(d, @G@_isf_rt_indexed() ? 4u : 3u) + i;
    i -= n;
  }
  return 0xffffffffu;
}
uint @G@_isf_rt_draw_triangles(uint d)
{
  uint n = @G@_isf_rt_cmd(d, 0u);
  uint topology = @G@_isf_rt_word(1u);
  if(topology == 0u)
    return n / 3u;
  return (topology == 1u || topology == 2u) && n >= 3u ? n - 2u : 0u;
}
uint @G@_isf_rt_triangle_count()
{
  uint n = 0u;
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
    n += @G@_isf_rt_draw_triangles(d);
  return n;
}
uint @G@_isf_rt_triangle_index(uint t, uint c)
{
  if(c >= 3u)
    return 0xffffffffu;
  uint topology = @G@_isf_rt_word(1u);
  for(uint d = 0u; d < @G@_isf_rt_draws(); ++d)
  {
    uint n = @G@_isf_rt_draw_triangles(d);
    if(t >= n)
    {
      t -= n;
      continue;
    }
    if(topology == 0u)
      return @G@_isf_rt_element(d, t * 3u + c);
    uint first = topology == 2u ? 0u : t;
    if(@G@_isf_rt_indexed())
    {
      uint restart = @G@_isf_rt_word(2u) == 2u ? 0xffffu : 0xffffffffu;
      if(@G@_isf_rt_stored_index(d, first) == restart
         || @G@_isf_rt_stored_index(d, t + 1u) == restart
         || @G@_isf_rt_stored_index(d, t + 2u) == restart)
        return 0xffffffffu;
    }
    // The rasterizer's winding: odd strip triangles swap their first two
    // corners, fan triangles all start at the fan's first element.
    if(topology == 2u)
      return @G@_isf_rt_element(d, c == 0u ? 0u : t + c);
    return @G@_isf_rt_element(d, t + ((t & 1u) != 0u && c < 2u ? 1u - c : c));
  }
  return 0xffffffffu;
}
)_GLSL_";
  for(std::size_t a = 0; a < g.attributes.size(); a++)
    s += "bool @G@_isf_rt_has_" + g.attributes[a].name + "() { return @G@_isf_rt_word("
         + std::to_string(8 + a) + "u) != 0u; }\n";
  boost::algorithm::replace_all(s, "@B0@", std::to_string(binding));
  boost::algorithm::replace_all(s, "@B1@", std::to_string(binding + 1));
  boost::algorithm::replace_all(s, "@G@", geo);
  return s;
}

std::string column_data_block(std::string_view geo, uint32_t row_words)
{
  std::string s = std::string{geo} + "_isf_columns_data_buf {\n    ";
  if(row_words == 0)
    return s + "uint words[];\n";
  const uint32_t v = isf_column_row_vector(row_words);
  s += v == 4 ? "uvec4" : v == 2 ? "uvec2" : "uint";
  return s + " words[][" + std::to_string(row_words / v) + "];\n";
}

// Accessors of a geometry input's COLUMNS. Each declared column k has a
// uvec4: x = byte offset of row 0, y = byte stride, z = format (0 when the
// upstream lacks the column), w = 1 when x and y are multiples of 4.
// <geo>_isf_colmeta(k) reads it from the table the engine fills
// (<geo>_isf_columns_meta). <geo>_isf_columns_data.words is the upstream
// buffer, bound as is, read one 32-bit word at a time.
//
// Once the upstream layout is known, the engine recompiles the shader with
// these accessors generated from that layout: the table becomes constants,
// and ISF_HAS_COLUMN a literal. When the word-aligned 32-bit columns share
// one stride of `row_words` words, the data block is declared as rows of
// that many words (in uvec4 or uvec2 when they divide it), and such a column
// reads words[i][c]: one row address per splat and a constant offset per
// column, as the members of a struct are read. A flat words[i * S + c] costs
// an address per column: the driver cannot fold c into the address of a
// 32-bit index that may wrap. Other columns fold to the table-driven decode
// with constants.
std::string column_accessors(
    std::string_view geo_v, const std::vector<geometry_input::column_request>& columns,
    const std::vector<uint32_t>& table, uint32_t row_words)
{
  const std::string geo{geo_v};
  const bool fixed = !columns.empty() && table.size() == 4 * columns.size();
  if(!fixed)
    row_words = 0;
  const std::string words = geo + "_isf_columns_data.words";
  const std::string S = std::to_string(row_words) + "u";
  const uint32_t V = isf_column_row_vector(row_words);
  std::string s;
  s += "// COLUMNS of geometry \"" + geo + "\", read in place.\n";
  s += "#ifndef ISF_COLUMN\n";
  s += "#define ISF_COLUMN(geo, col, idx) geo ## _col_ ## col(idx)\n";
  s += "#define ISF_HAS_COLUMN(geo, col) geo ## _has_ ## col()\n";
  s += "#define ISF_COLUMN_AT(geo, k, idx) geo ## _column(k, idx)\n";
  s += "#define ISF_COLUMN_INDEX(geo, col) geo ## _COLUMN_ ## col\n";
  s += "float isf_f64_to_f32(uint lo, uint hi)\n"
       "{\n"
       "  uint sgn = hi & 0x80000000u;\n"
       "  int e = int((hi >> 20u) & 0x7FFu);\n"
       "  uint mh = hi & 0xFFFFFu;\n"
       "  if(e == 0x7FF)\n"
       "    return uintBitsToFloat(sgn | 0x7F800000u | ((mh | lo) != 0u ? 0x400000u : 0u));\n"
       "  int fe = e - 896;\n"
       "  if(fe >= 255) return uintBitsToFloat(sgn | 0x7F800000u);\n"
       "  if(fe <= 0) return uintBitsToFloat(sgn);\n"
       "  uint m = (mh << 3u) | (lo >> 29u);\n"
       "  uint rest = lo & 0x1FFFFFFFu;\n"
       "  uint bits = sgn | (uint(fe) << 23u) | m;\n"
       "  if(rest > 0x10000000u || (rest == 0x10000000u && (m & 1u) != 0u)) bits += 1u;\n"
       "  return uintBitsToFloat(bits);\n"
       "}\n";
  s += "#endif\n";

  // 32-bit word w of the rows.
  if(row_words == 0)
    s += "uint " + geo + "_isf_word(uint w) { return " + words + "[w]; }\n";
  else
  {
    const std::string vs = std::to_string(V) + "u";
    s += "uint " + geo + "_isf_word(uint w) { uint c = w % " + S + "; return " + words
         + "[w / " + S + "]" + (V == 1 ? std::string{"[c]"} : "[c / " + vs + "][c % " + vs + "]")
         + "; }\n";
  }
  // n bytes from byte address b, any alignment; reads the next word only
  // when the value straddles it. Rows of whole words make a buffer of whole
  // words. A flat buffer may end inside a word, which words[] does not cover:
  // the next word is not read past the end of words[] (a producer pads its
  // buffer to whole words so that no value is cut).
  s += "uint " + geo + "_isf_col_bits(uint b, uint n)\n"
       "{\n"
       "  uint w = b >> 2u;\n"
       "  uint sh = (b & 3u) * 8u;\n"
       "  uint lo = " + geo + "_isf_word(w) >> sh;\n"
       "  if(sh + n * 8u <= 32u) return lo;\n";
  if(row_words == 0)
    s += "  if(w + 1u >= uint(" + words + ".length())) return lo;\n";
  s += "  return lo | (" + geo + "_isf_word(w + 1u) << (32u - sh));\n"
       "}\n";
  // Format codes: 1 f32, 2 f64, 3 f16, 4 i8, 5 u8, 6 i16, 7 u16, 8 i32,
  // 9 u32, 10 unorm8 (RenderedCSFNode columnFormatCode).
  s += "float " + geo + "_isf_col_decode(uvec4 m, uint i)\n"
       "{\n"
       "  if(m.z == 1u && m.w == 1u)\n"
       "    return uintBitsToFloat(" + geo + "_isf_word((m.x >> 2u) + i * (m.y >> 2u)));\n"
       "  uint b = m.x + i * m.y;\n"
       "  switch(m.z)\n"
       "  {\n"
       "    case 1u: return uintBitsToFloat(" + geo + "_isf_col_bits(b, 4u));\n"
       "    case 2u: return isf_f64_to_f32(" + geo + "_isf_col_bits(b, 4u), " + geo + "_isf_col_bits(b + 4u, 4u));\n"
       "    case 3u: return unpackHalf2x16(" + geo + "_isf_col_bits(b, 2u)).x;\n"
       "    case 4u: return float(int(" + geo + "_isf_col_bits(b, 1u) << 24u) >> 24);\n"
       "    case 5u: return float(" + geo + "_isf_col_bits(b, 1u) & 0xFFu);\n"
       "    case 6u: return float(int(" + geo + "_isf_col_bits(b, 2u) << 16u) >> 16);\n"
       "    case 7u: return float(" + geo + "_isf_col_bits(b, 2u) & 0xFFFFu);\n"
       "    case 8u: return float(int(" + geo + "_isf_col_bits(b, 4u)));\n"
       "    case 9u: return float(" + geo + "_isf_col_bits(b, 4u));\n"
       "    case 10u: return float(" + geo + "_isf_col_bits(b, 1u) & 0xFFu) / 255.0;\n"
       "    default: return 0.0;\n"
       "  }\n"
       "}\n";
  s += "int " + geo + "_isf_col_decode_int(uvec4 m, uint i)\n"
       "{\n"
       "  uint b = m.x + i * m.y;\n"
       "  switch(m.z)\n"
       "  {\n"
       "    case 4u: return int(" + geo + "_isf_col_bits(b, 1u) << 24u) >> 24;\n"
       "    case 5u: return int(" + geo + "_isf_col_bits(b, 1u) & 0xFFu);\n"
       "    case 6u: return int(" + geo + "_isf_col_bits(b, 2u) << 16u) >> 16;\n"
       "    case 7u: return int(" + geo + "_isf_col_bits(b, 2u) & 0xFFFFu);\n"
       "    case 8u: case 9u: return int(" + geo + "_isf_col_bits(b, 4u));\n"
       "    default: return int(" + geo + "_isf_col_decode(m, i));\n"
       "  }\n"
       "}\n";
  s += "uint " + geo + "_isf_col_decode_uint(uvec4 m, uint i)\n"
       "{\n"
       "  if(m.z == 9u) return " + geo + "_isf_col_bits(m.x + i * m.y, 4u);\n"
       "  if(m.z >= 4u && m.z <= 8u) return uint(" + geo + "_isf_col_decode_int(m, i));\n"
       "  return uint(" + geo + "_isf_col_decode(m, i));\n"
       "}\n";
  s += isf_column_meta_function(geo, columns.size(), fixed ? table : std::vector<uint32_t>{})
       + "\n";

  // Column k read as `type` (float, int or uint) at row i, with the same
  // conversions as the table-driven decode.
  const auto read = [&](std::size_t k, const std::string& type) -> std::string {
    const std::string fn = type == "int"    ? "_isf_col_decode_int"
                           : type == "uint" ? "_isf_col_decode_uint"
                                            : "_isf_col_decode";
    if(!fixed)
      return geo + fn + "(" + geo + "_isf_colmeta(" + std::to_string(k) + "u), i)";
    const uint32_t x = table[4 * k], y = table[4 * k + 1], z = table[4 * k + 2],
                   a = table[4 * k + 3];
    if(z == 0)
      return type == "float" ? "0.0" : type == "int" ? "0" : "0u";
    if(a == 1 && (z == 1 || z == 8 || z == 9) && row_words > 0 && y == 4 * row_words)
    {
      const uint32_t w = x / 4;
      const uint32_t q = w / row_words;
      const std::string row = q == 0 ? std::string{"i"} : "i + " + std::to_string(q) + "u";
      std::string bits
          = words + "[" + row + "][" + std::to_string((w % row_words) / V) + "]";
      if(V > 1)
        bits += std::string{'.', "xyzw"[(w % row_words) % V]};
      if(z == 1)
        return type == "float" ? "uintBitsToFloat(" + bits + ")"
                               : type + "(uintBitsToFloat(" + bits + "))";
      if(type == "float")
        return z == 8 ? "float(int(" + bits + "))" : "float(" + bits + ")";
      return type == "int" ? "int(" + bits + ")" : bits;
    }
    return geo + fn + "(uvec4(" + std::to_string(x) + "u, " + std::to_string(y) + "u, "
           + std::to_string(z) + "u, " + std::to_string(a) + "u), i)";
  };
  const auto by_index = [&](const std::string& type, const char* zero) {
    std::string f = type + " " + geo + (type == "float" ? "_column" : "_column_" + type)
                    + "(uint k, uint i) { ";
    if(!fixed)
    {
      const std::string fn = type == "int"    ? "_isf_col_decode_int"
                             : type == "uint" ? "_isf_col_decode_uint"
                                              : "_isf_col_decode";
      return f + "return " + geo + fn + "(" + geo + "_isf_colmeta(k), i); }\n";
    }
    f += "switch(k) { ";
    for(std::size_t k = 0; k < columns.size(); k++)
      f += "case " + std::to_string(k) + "u: return " + read(k, type) + "; ";
    return f + "default: return " + zero + "; } }\n";
  };
  s += by_index("float", "0.0");
  s += by_index("int", "0");
  s += by_index("uint", "0u");
  for(std::size_t k = 0; k < columns.size(); k++)
  {
    const auto& c = columns[k];
    const std::string ks = std::to_string(k) + "u";
    s += "const uint " + geo + "_COLUMN_" + c.name + " = " + ks + ";\n";
    s += c.type + " " + geo + "_col_" + c.name + "(uint i) { return " + read(k, c.type)
         + "; }\n";
    // Specialized, ISF_HAS_COLUMN is a literal: what the shader derives from it
    // (an SH degree, a layout) is a constant even across calls the driver
    // does not inline.
    if(fixed)
      s += "#define " + geo + "_has_" + c.name + "() "
           + (table[4 * k + 2] != 0 ? "true" : "false") + "\n";
    else
      s += "bool " + geo + "_has_" + c.name + "() { return " + geo + "_isf_colmeta(" + ks
           + ").z != 0u; }\n";
  }
  s += "\n";
  return s;
}

void parser::parse_csf()
{
  using namespace std::literals;

  auto [end, desc] = parse_header(m_sourceFragment, header_mode::compute);
  // RESOURCES is the list of a compute shader's controls and resources
  // (shader board C07); INPUTS, its older spelling, is still read.
  default_image_visibility(desc, "compute");
  m_desc = std::move(desc);
  check_input_names(m_desc);

  // An acceleration structure is declared by its name, as an input is: not a
  // name GLSL or the generated code keep, nor the one of another resource.
  for(const auto& as : m_desc.raytrace.acceleration_structures)
  {
    const std::string who = "AUXILIARY \"" + as.name + "\"";
    if(const char* why = reserved_name_reason(as.name))
      throw invalid_file{who + ": the name is " + why + "; rename it."};
    const auto has = [&](const auto& list) {
      return std::any_of(list.begin(), list.end(), [&](const auto& e) {
        return e.name == as.name;
      });
    };
    std::string other;
    if(has(m_desc.inputs))
      other = "input \"" + as.name + "\"";
    else if(has(m_desc.types))
      other = "TYPES \"" + as.name + "\"";
    else if(has(m_desc.auxiliary) || has(m_desc.auxiliary_textures))
      other = "another AUXILIARY entry";
    if(!other.empty())
      throw invalid_file{
          who + " and " + other + " are both declared as \"" + as.name
          + "\"; rename one of them."};
  }
  m_desc.mode = descriptor::CSF;

  // Every pass of a compute shader is a compute pass, LOCAL_SIZE or not
  // (shader board C30): one without it was read as a raster pass, dropped
  // from the dispatch list, and the passes after it renumbered.
  if(!m_desc.csf_pass_candidates.empty())
  {
    m_desc.csf_passes = std::move(m_desc.csf_pass_candidates);
    m_desc.passes.clear();
    m_desc.pass_targets.clear();
  }
  m_desc.csf_pass_candidates.clear();
  for(std::size_t i = 0; i < m_desc.csf_passes.size(); i++)
    for(int axis = 0; axis < 3; axis++)
      if(m_desc.csf_passes[i].local_size[axis] < 1)
        throw invalid_file{
            "CSF PASSES[" + std::to_string(i) + "]: LOCAL_SIZE must be three integers of at least 1, got "
            + std::to_string(m_desc.csf_passes[i].local_size[axis]) + "."};

  for(auto& inp : m_desc.inputs)
  {
    if(auto* img = ossia::get_if<image_input>(&inp.data))
    {
      // An INPUTS image without ACCESS / FORMAT, the ISF meaning still read
      // in a compute shader: a sampled texture.
      if(img->depth)
        throw invalid_file{
            "CSF input \"" + inp.name
            + "\": TYPE image without ACCESS/FORMAT is a sampled texture; "
              "IS_DEPTH is not supported on it in a compute shader."};
      texture_input tex;
      tex.dimensions = img->dimensions;
      tex.is_array = img->is_array;
      tex.is_static = img->is_static;
      tex.sampler = img->sampler;
      inp.data = std::move(tex);
    }
    else if(auto* cube = ossia::get_if<cubemap_input>(&inp.data))
    {
      if(cube->depth)
        throw invalid_file{
            "CSF input \"" + inp.name
            + "\": TYPE cubemap with IS_DEPTH is not supported in a compute shader."};
      texture_input tex;
      tex.cube = true;
      tex.sampler = cube->sampler;
      inp.data = std::move(tex);
    }
    else if(auto* st = ossia::get_if<storage_input>(&inp.data); st && st->layout.empty())
    {
      // A compute shader declares every storage buffer, BUFFER_USAGE ones
      // included: an empty LAYOUT is `buffer { };` (invalid GLSL) and a
      // zero-byte allocation.
      throw invalid_file{
          "CSF storage \"" + inp.name
          + "\" declares no LAYOUT. A compute shader reads and writes it, so it "
            "needs its members, e.g. \"LAYOUT\": [ { \"NAME\": \"xyz\", "
            "\"TYPE\": \"uint[3]\" } ] for dispatch_args."};
    }
  }

  // COLUMNS read the upstream rows through two storage blocks of the
  // geometry input: the row words, bound to the upstream buffer itself, and
  // one uvec4 per column (byte offset, byte stride, format, flags) filled by
  // the engine. They travel as auxiliaries, last, so that they are declared
  // and bound like any other. (A uniform block would not do: the OpenGL
  // backend sets uniform blocks member by member and drops uvec4 arrays.)
  for(auto& inp : m_desc.inputs)
  {
    auto* geo = ossia::get_if<geometry_input>(&inp.data);
    if(!geo || geo->columns.empty())
      continue;
    for(const auto& aux : geo->auxiliary)
      if(aux.name.rfind("isf_columns_", 0) == 0)
        throw invalid_file{
            "geometry \"" + inp.name + "\": the AUXILIARY name \"" + aux.name
            + "\" is reserved for COLUMNS."};
    geometry_input::auxiliary_request data;
    data.name = "isf_columns_data";
    data.access = "read_only";
    data.layout.push_back({.name = "words", .type = "uint[]"});
    data.size = "1";
    data.column_block = 1;
    geo->auxiliary.push_back(std::move(data));

    geometry_input::auxiliary_request meta;
    meta.name = "isf_columns_meta";
    meta.access = "read_only";
    meta.layout.push_back({.name = "entries", .type = "uvec4[]"});
    meta.size = std::to_string(geo->columns.size());
    meta.column_block = 2;
    geo->auxiliary.push_back(std::move(meta));
  }

  std::string& compWithoutCSF = m_sourceFragment;
  compWithoutCSF.erase(0, end + 2);
  for(std::string_view tok : {"gl_NumWorkGroups"sv, "isf_NumWorkGroups"sv})
  {
    for(auto p = compWithoutCSF.find(tok); p != std::string::npos;
        p = compWithoutCSF.find(tok, p + 1))
    {
      const auto e = p + tok.size();
      if((p == 0 || !isf_is_ident_char(compWithoutCSF[p - 1]))
         && (e == compWithoutCSF.size() || !isf_is_ident_char(compWithoutCSF[e])))
      {
        m_desc.csf_reads_num_workgroups = true;
        break;
      }
    }
  }

  const std::string scene_helpers = isf_compute_scene_helpers(m_desc);

  // Generate compute shader
  m_fragment.clear();

  // Add version
  m_fragment += GLSL45.versionPrelude;
  m_fragment += "\n";
  // A shader that declares an acceleration structure reads it with ray
  // queries (rayQueryEXT).
  if(!m_desc.raytrace.acceleration_structures.empty())
    m_fragment += "#extension GL_EXT_ray_query : require\n";
  if(!scene_helpers.empty())
    m_fragment += "#extension GL_EXT_ray_tracing_position_fetch : require\n";

  // User-declared GLSL EXTENSIONS must come right after #version.
  m_fragment += isf_emit_user_extensions(m_desc.extensions, m_fragment);

  // Add standard ProcessUBO uniforms (same as ISF/VSA)
  m_fragment += GLSL45.defaultUniforms;
  // Compute passes have no views: the view index slot holds the iteration of
  // the innermost REPEAT group a pass belongs to.
  m_fragment += "#define ITERATIONINDEX isf_process_uniforms.VIEWINDEX_\n";
  m_fragment += "\n";

  // Storage-image and sampling macros. A CSF that uses them is orientation-
  // portable; one that calls imageStore()/texture() directly still gets the
  // raw texel index and is upside down on OpenGL.
  m_fragment += GLSL45.computeImageMacros;
  m_fragment += "\n";

  // Add local_size placeholder — substituted per-pass at pipeline creation time
  // to support different local_size per pass.
  m_fragment += "layout(local_size_x = ISF_LOCAL_SIZE_X"
                ", local_size_y = ISF_LOCAL_SIZE_Y"
                ", local_size_z = ISF_LOCAL_SIZE_Z) in;\n\n";

  // Generate struct definitions from TYPES section.
  //
  // No auto-padding: GLSL+std430 handles alignment based on actual member
  // types (vec4 16B-aligned, float/uint 4B-aligned, struct rounds to its
  // largest member). The previous "(4 - field_count % 4) % 4 trailing
  // floats" heuristic was based on the field count modulo 4, completely
  // unrelated to real alignment, and silently grew the struct stride
  // when field_count wasn't a multiple of 4. RawLight (7 fields) became
  // 68B → 80B std430-stride here while every rasterizer (graphics-path
  // TYPES emitter has no such heuristic) and ScenePreprocessor's
  // RawLight arena both use 64B stride — pack_lights_from_points writes
  // landed at 80B intervals while the consumer rasterizer read at 64B
  // intervals, garbling every slot past index 0 (the user's symptom:
  // procedural light positions acting like colours, all lights piled up
  // at the constant light_color value). Mirror the graphics-path
  // emitter (isf_emit_types_struct) verbatim instead.
  if(!m_desc.types.empty())
  {
    m_fragment += "// Struct definitions from TYPES section\n";
    for(const auto& type_def : m_desc.types)
    {
      m_fragment += "struct " + type_def.name + " {\n";
      for(const auto& field : type_def.layout)
      {
        auto bracket = field.type.find('[');
        if(bracket != std::string::npos)
          m_fragment += "    " + field.type.substr(0, bracket) + " " + field.name
                        + field.type.substr(bracket) + ";\n";
        else
          m_fragment += "    " + field.type + " " + field.name + ";\n";
      }
      m_fragment += "};\n\n";
    }
  }

  // Generate uniform buffer for ISF-style inputs
  bool has_uniforms = false;

  // Count ISF-style inputs (non-resource types)
  for(const auto& inp : m_desc.inputs)
  {
    auto storage = ossia::get_if<storage_input>(&inp.data);
    if(storage && storage->access.contains("write"))
    {
      has_uniforms = true;
      break;
    }
    auto image = ossia::get_if<csf_image_input>(&inp.data);
    if(image && image->access.contains("write"))
    {
      has_uniforms = true;
      break;
    }

    // Geometry inputs with $USER specs contribute int uniforms to the material UBO
    auto geo = ossia::get_if<geometry_input>(&inp.data);
    if(geo)
    {
      if(geo->vertex_count.find("$USER") != std::string::npos
         || geo->instance_count.find("$USER") != std::string::npos)
      {
        has_uniforms = true;
        break;
      }
      for(const auto& aux : geo->auxiliary)
      {
        if(aux.size.find("$USER") != std::string::npos)
        {
          has_uniforms = true;
          break;
        }
      }
      if(has_uniforms)
        break;
      continue;
    }

    if(!storage && !image && !ossia::get_if<texture_input>(&inp.data)
       && !geo)
    {
      has_uniforms = true;
      break;
    }
  }

  int binding = 2; // Start at 2 since ProcessUBO takes slots 0 and 1

  if(has_uniforms)
  {
    std::string material_block;
    material_block += "// Automatically generated uniform block from INPUTS\n";
    material_block += "layout(std140, binding = 2) uniform Params {\n";

    int k = 0;
    for(const auto& inp : m_desc.inputs)
    {
      // Generate uniform declarations for ISF-style inputs
      if(ossia::get_if<float_input>(&inp.data))
      {
        k++;
        material_block += "    float " + inp.name + ";\n";
      }
      else if(ossia::get_if<long_input>(&inp.data))
      {
        k++;
        material_block += "    int " + inp.name + ";\n";
      }
      else if(ossia::get_if<bool_input>(&inp.data))
      {
        k++;
        material_block += "    bool " + inp.name + ";\n";
      }
      else if(ossia::get_if<point2d_input>(&inp.data))
      {
        k++;
        material_block += "    vec2 " + inp.name + ";\n";
      }
      else if(ossia::get_if<point3d_input>(&inp.data))
      {
        k++;
        material_block += "    vec3 " + inp.name + ";\n";
      }
      else if(ossia::get_if<point4d_input>(&inp.data))
      {
        k++;
        material_block += "    vec4 " + inp.name + ";\n";
      }
      else if(ossia::get_if<color_input>(&inp.data))
      {
        k++;
        material_block += "    vec4 " + inp.name + ";\n";
      }
      else if(ossia::get_if<event_input>(&inp.data))
      {
        k++;
        material_block += "    bool " + inp.name + ";\n";
      }
      else if(auto* geo = ossia::get_if<geometry_input>(&inp.data))
      {
        // $USER vertex_count/instance_count/aux sizes are int uniforms
        if(geo->vertex_count.find("$USER") != std::string::npos)
        {
          k++;
          material_block += "    int " + inp.name + "_vertex_count;\n";
        }
        if(geo->instance_count.find("$USER") != std::string::npos)
        {
          k++;
          material_block += "    int " + inp.name + "_instance_count;\n";
        }
        for(const auto& aux : geo->auxiliary)
        {
          if(aux.size.find("$USER") != std::string::npos)
          {
            k++;
            material_block += "    int " + inp.name + "_" + aux.name + "_size;\n";
          }
        }
      }
      else if(auto* storage = ossia::get_if<storage_input>(&inp.data))
      {
        // A writable storage buffer whose LAYOUT ends in a flexible-array
        // member gets a synthesized host-side size int (see ISFVisitors /
        // RenderedCSFNode). Declare it here so this std140 block matches the
        // packed material blob; otherwise every uniform after it reads shifted.
        if(storage->access.find("write") != std::string::npos
           && !storage->layout.empty()
           && storage->layout.back().type.find("[]") != std::string::npos)
        {
          k++;
          material_block += "    int " + inp.name + "_size;\n";
        }
      }
    }

    material_block += "};\n\n";

    // Only advance `binding` when the Params UBO is actually emitted. k==0
    // means has_uniforms was set by a write storage/image (or similar) but no
    // scalar / $USER / flex-array-size member was declared, so the block is
    // dropped. The runtime SRB (RenderedCSFNode) gates the binding-2 material
    // UBO on m_materialSize>0, which is also 0 in that case — so it binds the
    // first real resource at slot 2. Advancing `binding` unconditionally here
    // made the shader declare that resource at slot 3 -> pipeline-layout
    // mismatch / create failure for no-parameter write generators.
    if(k > 0)
    {
      m_fragment += material_block;
      binding++;
    }
  }

  // Helper: derive GLSL image/sampler prefix from format string.
  // Unsigned integer formats (R32UI, RGBA16UI, ...) → "u"
  // Signed integer formats (R32I, RGBA16I, ...) → "i"
  // Float formats (R32F, RGBA8, ...) → ""
  auto glsl_type_prefix = [](const std::string& format) -> std::string {
    if(format.empty())
      return "";
    // Uppercase copy for matching
    std::string fmt = format;
    for(auto& c : fmt) c = toupper((unsigned char)c);
    // Check for unsigned int formats (end with UI or contain UI before digits)
    if(fmt.find("UI") != std::string::npos)
      return "u";
    // Check for signed int: ends with I (but not UI, F, or SNORM/UNORM)
    // Integer formats: R8I, R16I, R32I, RG8I, RG16I, RG32I, RGBA8I, RGBA16I, RGBA32I
    if(fmt.size() >= 2 && fmt.back() == 'I' && fmt[fmt.size()-2] != 'U')
      return "i";
    return "";
  };

  // Detect aux name collisions across multiple geometry_inputs.
  // When the same aux name appears in more than one geometry input, the GLSL
  // interface block instance names would collide, so we prefix them with the
  // geometry input name. Single-geometry shaders keep the legacy unprefixed
  // instance name for backwards compatibility.
  std::set<std::string> colliding_aux_names;
  {
    std::map<std::string, int> aux_name_counts;
    for(const auto& inp : m_desc.inputs)
    {
      if(auto* g = ossia::get_if<geometry_input>(&inp.data))
      {
        for(const auto& aux : g->auxiliary)
        {
          if(aux.forward)
            continue;
          aux_name_counts[aux.name]++;
        }
      }
    }
    for(const auto& [name, count] : aux_name_counts)
    {
      if(count > 1)
        colliding_aux_names.insert(name);
    }
  }

  int image_binding = binding;
  for(const auto& inp : m_desc.inputs)
  {
    if(auto* img = ossia::get_if<csf_image_input>(&inp.data))
      binding += img->persistent ? 2 : 1;
    else if(auto* geo = ossia::get_if<geometry_input>(&inp.data))
      for(const auto& atx : geo->auxiliary_textures)
        if(atx.is_storage)
          binding++;
  }

  // Generate resource bindings
  m_fragment += "// From RESOURCES - bindings assigned automatically\n";
  bool emitted_indirect_struct = false;
  bool emitted_indexed_indirect_struct = false;
  for(const auto& inp : m_desc.inputs)
  {
    if(auto* storage_ptr = ossia::get_if<storage_input>(&inp.data))
    {
      const auto& storage = *storage_ptr;

      m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";

      if(storage.access == "read_only")
        m_fragment += "readonly ";
      else if(storage.access == "write_only")
        m_fragment += "writeonly ";
      else
        m_fragment += "restrict ";

      auto emit_fields = [&] {
        for(const auto& field : storage.layout)
        {
          auto bracket = field.type.find('[');
          if(bracket != std::string::npos)
            m_fragment += "    " + field.type.substr(0, bracket) + " " + field.name
                          + field.type.substr(bracket) + ";\n";
          else
            m_fragment += "    " + field.type + " " + field.name + ";\n";
        }
      };

      m_fragment += "buffer " + inp.name + "_buf {\n";
      emit_fields();
      m_fragment += "} " + inp.name + ";\n\n";

      binding++;

      // PERSISTENT: a readonly `<name>_prev` at the following slot holds what
      // the buffer contained when the previous frame's passes finished.
      if(storage.persistent)
      {
        m_fragment += "layout(binding = " + std::to_string(binding)
                      + ", std430) readonly buffer " + inp.name + "_prev_buf {\n";
        emit_fields();
        m_fragment += "} " + inp.name + "_prev;\n\n";
        binding++;
      }
    }
    else if(auto* img_ptr = ossia::get_if<csf_image_input>(&inp.data))
    {
      const auto& img = *img_ptr;

      // Emit the primary image binding, then — if persistent — emit a
      // readonly `<name>_prev` alias at the following slot. The runtime
      // ping-pongs between two textures and swaps pointers each frame so
      // the shader sees current-frame writes on `<name>` and the previous
      // frame's state on `<name>_prev`.
      auto emit_image = [&](int b, const std::string& decl_name, bool alias_prev) {
        // Built into a local first, not straight into m_fragment: a cube is
        // emitted as a preprocessor-gated PAIR of declarations, so everything
        // ahead of the shape token has to be repeated inside each branch.
        std::string head = "layout(binding = " + std::to_string(b);

        if(!img.format.empty())
        {
          std::string format = img.format;
          boost::algorithm::to_lower(format);
          head += ", " + format;
        }
        else
        {
          head += ", rgba8"; // Default format
        }

        head += ") ";

        if(alias_prev || img.access == "read_only")
          head += "readonly ";
        else if(img.access == "write_only")
          head += "writeonly ";
        else
          head += "restrict ";

        auto prefix = glsl_type_prefix(img.format);
        head += "uniform " + prefix;

        // Cubes take the HLSL 2D-array-view lowering: Direct3D has no writable
        // cube texture type, so `imageCube` cannot be translated at all
        // (isf_emit_cube_image_decl). Everything the author writes is
        // unchanged — the coordinate for imageStore/imageLoad is ivec3 on both.
        if(img.isCube())
        {
          m_fragment += isf_emit_cube_image_decl(head, decl_name);
          return;
        }
        const char* shape = "image2D";
        if(img.is3D())        shape = "image3D";
        else if(img.is_array) shape = "image2DArray";
        m_fragment += head + shape + " ";
        m_fragment += decl_name + ";\n";
      };

      emit_image(image_binding, inp.name, /*alias_prev=*/false);
      image_binding++;
      if(img.persistent)
      {
        emit_image(image_binding, inp.name + "_prev", /*alias_prev=*/true);
        image_binding++;
      }
    }
    else if(auto* tex_ptr = ossia::get_if<texture_input>(&inp.data))
    {
      m_fragment += "layout(binding = " + std::to_string(binding) + ") ";
      m_fragment += tex_ptr->dimensions == 3 ? "uniform sampler3D "
                    : tex_ptr->cube            ? "uniform samplerCube "
                    : tex_ptr->is_array        ? "uniform sampler2DArray "
                                               : "uniform sampler2D ";
      m_fragment += inp.name + ";\n";
      binding++;
    }
    else if(ossia::get_if<audio_input>(&inp.data)
            || ossia::get_if<audioFFT_input>(&inp.data)
            || ossia::get_if<audioHist_input>(&inp.data))
    {
      m_fragment += "layout(binding = " + std::to_string(binding) + ") ";
      m_fragment += "uniform sampler2D " + inp.name + ";\n";
      binding++;
    }
    else if(auto* uni_ptr = ossia::get_if<uniform_input>(&inp.data))
    {
      m_fragment += isf_emit_ubo_decl(binding, inp.name, *uni_ptr);
      binding++;
    }
    else if(auto* geo_ptr = ossia::get_if<geometry_input>(&inp.data))
    {
      const auto& geo = *geo_ptr;

      m_fragment += "// Geometry input \"" + inp.name + "\" — SoA: one SSBO per attribute\n";
      m_fragment += "#define ISF_READ(geo, attr) geo ## _ ## attr ## _in\n";
      m_fragment += "#define ISF_WRITE(geo, attr) geo ## _ ## attr ## _out\n";
      // Nested-aux structured-SSBO/UBO instance access. Resolves to the
      // instance name emitted by the SSBO/UBO block below — bare aux name
      // when there's no cross-geometry collision, prefixed otherwise.
      // Use this instead of writing `scene_cluster_aabbs.data[...]` by
      // hand: the macro keeps shaders working if the same aux name later
      // appears in another geometry input and forces a name collision
      // (the SSBO emitter switches to the prefixed instance name then).
      m_fragment += "#define ISF_AUX(geo, name) geo ## _ ## name\n";
      // Nested-aux image access (storage images: read_only / write_only /
      // read_write). For images there's no _in / _out distinction at the
      // GLSL level — the same identifier carries the full access mode
      // determined by the layout qualifier. Same one-name-per-image
      // contract applies via the alias #define emitted in the texture
      // block below.
      m_fragment += "#define ISF_IMG(geo, name) geo ## _ ## name\n";
      // Nested-aux sampler access (read-only sampled textures with
      // texture()/textureLod()/etc.). Symmetric to ISF_IMG — separate
      // macro because the GLSL type differs (samplerXY vs imageXY).
      m_fragment += "#define ISF_TEX(geo, name) geo ## _ ## name\n";

      // Bound before the attributes: RenderedCSFNode::buildComputeSrbBindings.
      if(geo.runtime)
      {
        m_fragment += runtime_accessors(inp.name, geo, binding);
        binding += 2;
      }

      for(const auto& attr : geo.attributes)
      {
        // "none" access: forwarded via COPY_FROM, no SSBO needed
        if(attr.access == "none")
          continue;

        const std::string prefix = inp.name + "_" + attr.name;

        if(attr.access == "read_only")
        {
          // Single readonly SSBO, 1 binding
          m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";
          m_fragment += "readonly buffer " + prefix + "_in_buf { ";
          m_fragment += attr.type + " " + prefix + "_in[]; };\n";
          binding++;
        }
        else if(attr.access == "write_only")
        {
          // Single writeonly SSBO, 1 binding
          m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";
          m_fragment += "writeonly buffer " + prefix + "_out_buf { ";
          m_fragment += attr.type + " " + prefix + "_out[]; };\n";
          binding++;
        }
        else
        {
          // _in and _out always exist for read_write and gather; whether they
          // resolve to the same buffer is a graph question the engine answers.
          m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";
          m_fragment += "readonly buffer " + prefix + "_in_buf { ";
          m_fragment += attr.type + " " + prefix + "_in[]; };\n";
          binding++;

          m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";
          m_fragment += "restrict buffer " + prefix + "_out_buf { ";
          m_fragment += attr.type + " " + prefix + "_out[]; };\n";
          binding++;
        }
        // No shorthand alias — users must use ISF_READ(geo, attr) / ISF_WRITE(geo, attr)
      }

      // Auxiliary structured SSBOs (travel with the geometry)
      for(const auto& aux : geo.auxiliary)
      {
        // COPY_FROM auxiliaries are forwarded in pushOutputGeometry, no SSBO needed
        if(aux.forward)
          continue;

        const std::string aux_prefix = inp.name + "_" + aux.name;

        // Use a prefixed instance name when the same aux name appears in
        // multiple geometry inputs (otherwise GLSL would reject the duplicate
        // interface block instance name). Single-geometry shaders keep the
        // legacy unprefixed instance name for backwards compatibility.
        const bool collides = colliding_aux_names.count(aux.name) > 0;
        const std::string instance_name = collides ? aux_prefix : aux.name;

        if(aux.is_uniform)
        {
          // std140 UBO: no access qualifier, `uniform` not `buffer`.
          m_fragment += "layout(std140, binding = " + std::to_string(binding) + ") uniform ";
        }
        else
        {
          m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) ";
          if(aux.access == "read_only")
            m_fragment += "readonly ";
          else if(aux.access == "write_only")
            m_fragment += "writeonly ";
          else
            m_fragment += "restrict ";
          m_fragment += "buffer ";
        }

        m_fragment += aux_prefix + "_buf {\n";
        for(const auto& field : aux.layout)
        {
          // Handle array types: "vec4[512]" → "vec4 entries[512];"
          auto bracket = field.type.find('[');
          if(bracket != std::string::npos)
          {
            m_fragment += "    " + field.type.substr(0, bracket) + " " + field.name
                          + field.type.substr(bracket) + ";\n";
          }
          else
          {
            m_fragment += "    " + field.type + " " + field.name + ";\n";
          }
        }
        m_fragment += "} " + instance_name + ";\n";

        // Generate ISF_READ/ISF_WRITE-compatible aliases. UBOs are always
        // read-only from GLSL's perspective (the `access` field is ignored
        // for UBO kind), so only the `_in` / unqualified aliases exist.
        const std::string eff_access = aux.is_uniform ? "read_only" : aux.access;
        if(eff_access == "read_only")
        {
          m_fragment += "#define " + aux_prefix + "_in " + instance_name + "\n";
          if(!collides)
            m_fragment += "#define " + aux_prefix + " " + instance_name + "\n";
        }
        else if(eff_access == "write_only")
        {
          m_fragment += "#define " + aux_prefix + "_out " + instance_name + "\n";
          if(!collides)
            m_fragment += "#define " + aux_prefix + " " + instance_name + "\n";
        }
        else // read_write
        {
          m_fragment += "#define " + aux_prefix + "_in " + instance_name + "\n";
          m_fragment += "#define " + aux_prefix + "_out " + instance_name + "\n";
          if(!collides)
            m_fragment += "#define " + aux_prefix + " " + instance_name + "\n";
        }
        m_fragment += "\n";

        binding++;
      }

      if(!geo.columns.empty())
        m_fragment += column_accessors(inp.name, geo.columns);

      // Auxiliary textures (travel with the geometry; resolved by the
      // renderer from ossia::geometry::auxiliary_textures by name).
      // RenderedCSFNode binds them right after aux SSBOs in the compute
      // SRB build loop — order here must match that order.
      //
      // Each texture is emitted under its bare aux name (e.g.
      // `voxel_grid`) — same convention as the structured-SSBO/UBO block
      // above when there's no name collision. A `#define
      // <geo>_<aux> <aux>` alias is also emitted so author shaders can
      // use either the prefixed form directly OR the ISF_IMG /
      // ISF_TEX macros (which expand to `geo ## _ ## aux`). Keeps
      // image-aux access symmetric with SSBO/UBO-aux access.
      for(const auto& atx : geo.auxiliary_textures)
      {
        const std::string aux_prefix = inp.name + "_" + atx.name;
        const bool aliased = (aux_prefix != atx.name);

        if(atx.is_storage)
        {
          // Cube-arrays are parser-rejected so no imageCubeArray branch.
          const char* image_type = "image2D";
          if(atx.is_cubemap)                 image_type = "imageCube";
          else if(atx.dimensions == 3)       image_type = "image3D";
          else if(atx.is_array)              image_type = "image2DArray";

          const char* access_q =
              (atx.access == "read_only") ? "readonly " :
              (atx.access == "write_only") ? "writeonly " : "";

          // Integer formats (r32ui, r32i, …) require uimage*/iimage*.
          std::string scalar_prefix = isf_glsl_type_prefix(atx.format);

          const std::string aux_head = "layout(binding = "
                                       + std::to_string(image_binding) + ", "
                                       + atx.format + ") uniform " + access_q
                                       + scalar_prefix;
          // Cube storage images become a 2D-array view on HLSL: Direct3D has
          // no writable cube type at all (isf_emit_cube_image_decl).
          if(atx.is_cubemap)
            m_fragment += isf_emit_cube_image_decl(aux_head, atx.name);
          else
            m_fragment += aux_head + image_type + " " + atx.name + ";\n";
          if(aliased)
            m_fragment += "#define " + aux_prefix + " " + atx.name + "\n";
          image_binding++;
        }
        else
        {
          const bool cmp = isf_is_comparison_sampler(atx.sampler);
          const char* sampler_type = "sampler2D";
          // Cube-arrays (samplerCubeArray) are parser-rejected — no QRhi
          // backend plumbs CubeMap|TextureArray views correctly.
          if(atx.is_cubemap)
            sampler_type = cmp ? "samplerCubeShadow" : "samplerCube";
          else if(atx.dimensions == 3)
            sampler_type = "sampler3D";
          else if(atx.is_array)
            sampler_type = cmp ? "sampler2DArrayShadow" : "sampler2DArray";
          else
            sampler_type = cmp ? "sampler2DShadow" : "sampler2D";

          // One binding, DEPTH:true included: RenderedCSFNode binds one
          // texture per auxiliary, there is no <name>_depth companion.
          m_fragment += "layout(binding = " + std::to_string(binding)
                        + ") uniform " + sampler_type + " " + atx.name + ";\n";
          if(aliased)
            m_fragment += "#define " + aux_prefix + " " + atx.name + "\n";
          binding++;
        }
      }

      // Indirect draw command buffer (user-writable SSBO)
      //
      // Two record shapes, both 5 words / 20-byte stride, selected by
      // INDIRECT: { "INDEXED": ... }. The word order is the GPU ABI, not a
      // convention we are free to pick: the driver reads the command straight
      // out of this buffer.
      //
      //   non-indexed (default) -- words 0..3 are a native
      //     QRhiDrawIndirectCommand { vertexCount, instanceCount, firstVertex,
      //     firstInstance }; word 4 is `baseVertex`, meaningless for a
      //     non-indexed draw and ignored by the GPU, kept only so the stride
      //     and the member names match the indexed shape.
      //
      //   indexed -- the 5 words are a native QRhiDrawIndexedIndirectCommand
      //     { indexCount, instanceCount, firstIndex, baseVertex,
      //       firstInstance }, under those names.
      //
      // Emitting the indexed order for a non-indexed draw is what made
      // drawIndirect() read firstInstance out of word 3 (baseVertex) while
      // the CPU readback rung read word 4, so the two rungs of the ladder
      // silently disagreed.
      if(geo.indirect)
      {
        const bool indexed_layout = geo.indirect->indexed;
        const char* cmd_type
            = indexed_layout ? "DrawIndexedIndirectCommand" : "DrawIndirectCommand";
        if(indexed_layout && !emitted_indexed_indirect_struct)
        {
          m_fragment += "struct DrawIndexedIndirectCommand {\n"
                        "    uint indexCount;\n"
                        "    uint instanceCount;\n"
                        "    uint firstIndex;\n"
                        "    int  baseVertex;\n"
                        "    uint firstInstance;\n"
                        "};\n\n";
          emitted_indexed_indirect_struct = true;
        }
        else if(!indexed_layout && !emitted_indirect_struct)
        {
          m_fragment += "struct DrawIndirectCommand {\n"
                        "    uint vertexCount;\n"
                        "    uint instanceCount;\n"
                        "    uint firstVertex;\n"
                        "    uint firstInstance;\n"
                        "    int  baseVertex;\n"
                        "};\n\n";
          emitted_indirect_struct = true;
        }
        const std::string buf_name = inp.name + "_indirect";
        m_fragment += "layout(binding = " + std::to_string(binding) + ", std430) "
                      "restrict buffer " + buf_name + "_buf {\n"
                      "    " + cmd_type + " " + buf_name + "[];\n"
                      "};\n";
        // One definition for every geometry: a per-geometry
        // `#define ISF_INDIRECT(<name>) <name>_indirect` is redefined by the
        // second INDIRECT geometry and the shader does not compile.
        m_fragment += "#ifndef ISF_INDIRECT\n#define ISF_INDIRECT(geo) geo##_indirect\n#endif\n\n";
        binding++;

        // GPU-written draw count (INDIRECT: { DRAW_COUNT: true }): a single
        // u32 the shader sets to the number of live commands. Binding order
        // is load-bearing: RenderedCSFNode appends the count buffer to the
        // compute SRB immediately after the command buffer — keep the two
        // emissions adjacent.
        if(geo.indirect->draw_count)
        {
          const std::string cnt_name = inp.name + "_indirect_count";
          m_fragment += "layout(binding = " + std::to_string(binding)
                        + ", std430) restrict buffer " + cnt_name + "_buf {\n"
                        "    uint " + cnt_name + ";\n"
                        "};\n";
          m_fragment += "#ifndef ISF_INDIRECT_COUNT\n"
                         "#define ISF_INDIRECT_COUNT(geo) geo##_indirect_count\n"
                         "#endif\n\n";
          binding++;
        }
      }

      // Element count uniform (packed into the material UBO or standalone)
      m_fragment += "// Element count for geometry input \"" + inp.name + "\"\n";
      m_fragment += "// (set by the renderer from ossia::geometry::vertices)\n";
      m_fragment += "// Access via the ProcessUBO or a dedicated uniform.\n";

      // #define guards for attribute presence
      for(const auto& attr : geo.attributes)
      {
        std::string upper_name = attr.name;
        for(auto& c : upper_name)
          c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        m_fragment += "#define HAS_" + upper_name + " 1\n";
      }
      m_fragment += "\n";
    }
  }

  // Acceleration structures (top-level AUXILIARY entries of TYPE
  // acceleration_structure), after every other resource: the renderer binds
  // them natively, next to the resources it binds through QRhi.
  for(auto& as : m_desc.raytrace.acceleration_structures)
  {
    as.binding = binding++;
    m_fragment += fmt::format(
        "layout(binding = {}) uniform accelerationStructureEXT {};\n", as.binding,
        as.name);
  }

  m_fragment += "\n";
  m_fragment += scene_helpers;

  // Add the user's compute shader code (without the JSON header)
  boost::algorithm::trim(compWithoutCSF);
  isf_rewrite_straight_sampling(compWithoutCSF, m_desc);
  m_fragment += compWithoutCSF;

  // Sanity-check: every ATTRIBUTES.TYPE references a real GLSL built-in
  // or a TYPES entry. Throws invalid_file with the offending name on
  // miss — surfaces typos at parse time.
  validate_attribute_types(m_desc);
}

descriptor::Mode parser::mode() const
{
  return m_desc.mode;
}

std::string parser::compute_shader() const
{
  return m_fragment;
}

}
