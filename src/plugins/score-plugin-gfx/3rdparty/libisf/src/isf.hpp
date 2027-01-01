#pragma once
#include <ossia/detail/variant.hpp>

#include <score_plugin_gfx_export.h>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace isf
{
// Exported: thrown from the plug-in, caught by type outside it (tests, editors).
class SCORE_PLUGIN_GFX_TEST_EXPORT invalid_file : public std::runtime_error
{
public:
  using std::runtime_error::runtime_error;
};

struct event_input
{
};

struct bool_input
{
  using value_type = bool;
  using has_default = std::true_type;
  bool def{};
};

struct long_input
{
  using value_type = int64_t;
  using has_minmax = std::true_type;
  std::vector<ossia::variant<int64_t, double, std::string>> values;
  std::vector<std::string> labels;

  // Enum mode (values/labels non-empty): `def` is the INDEX into `values`.
  // Numeric mode (values empty, min/max set): `def` is the default VALUE.
  //
  // The shader always receives the selected numeric VALUE from `values[i]`
  // (for int/double entries) or the INDEX (for string-only VALUES, since
  // GLSL can't consume strings). The renderer's UBO-init path resolves this
  // index→value step so the initial shader state matches what arrives after
  // any user interaction — see ISFNode.cpp / GeometryFilterNode.cpp long_input
  // port visitors.
  std::size_t def{};

  // Numeric mode: when values/labels are empty and min/max are set,
  // create an IntSpinBox instead of a ComboBox. In that mode `def` is the
  // default value directly (not an index).
  std::optional<int64_t> min;
  std::optional<int64_t> max;
};

struct float_input
{
  using value_type = double;
  using has_minmax = std::true_type;
  double min{0.};
  double max{0.};
  double def{0.};
};

struct point2d_input
{
  using value_type = std::array<double, 2>;
  using has_minmax = std::true_type;
  std::optional<value_type> def{};
  std::optional<value_type> min{};
  std::optional<value_type> max{};
};

struct point3d_input
{
  using value_type = std::array<double, 3>;
  using has_minmax = std::true_type;
  std::optional<value_type> def{};
  std::optional<value_type> min{};
  std::optional<value_type> max{};

  // AS_COLOR: hint to the UI that this vec3 should be shown as a color
  // swatch (RGB picker) rather than three spin boxes. Useful for e.g.
  // direction-as-RGB visualisations where editing components individually
  // is awkward. Does not affect the GLSL type (still vec3).
  bool as_color{false};
};

// A four-component vector (vec4) that is not a colour: a matrix column, a
// plane equation, a quaternion. DEFAULT / MIN / MAX are four-element arrays.
struct point4d_input
{
  using value_type = std::array<double, 4>;
  using has_minmax = std::true_type;
  std::optional<value_type> def{};
  std::optional<value_type> min{};
  std::optional<value_type> max{};
};

struct color_input
{
  using value_type = std::array<double, 4>;
  using has_minmax = std::true_type;
  std::optional<value_type> def{};
  std::optional<value_type> min{};
  std::optional<value_type> max{};
};

// Sampler configuration fields shared by image/texture/cubemap inputs.
// All fields are optional: empty/unset string keeps the current default.
// Address modes accept: "repeat", "clamp_to_edge"/"clamp", "mirror"/"mirrored_repeat",
//                       "mirror_once"/"mirror_clamp_to_edge".
// Filter modes accept:  "nearest", "linear" (and "none" for mipmap_mode).
// Border color accepts: "transparent_black"/"transparent", "opaque_black", "opaque_white".
// Compare op accepts:   "never", "less", "less_equal"/"lequal", "equal",
//                       "greater", "greater_equal"/"gequal", "not_equal"/"neq", "always".
//                       When set (and not "never") a comparison sampler is created and
//                       the GLSL type becomes sampler*Shadow. Supported on 2D,
//                       2D-array, cubemap (image/texture/cubemap inputs) and
//                       cubemap-array (AUXILIARY only). Silently dropped with a
//                       stderr warning on 3D inputs (sampler3DShadow is not a core
//                       GLSL type) — use a 2D / 2D-array / cube shadow instead.
//                       With the engine's reverse-Z convention, the typical
//                       compare op for a standard "shadowed if closer" test is
//                       "greater_equal" (not "less_equal").
struct sampler_config
{
  std::string wrap;       // Applied to all 3 axes if individual WRAP_S/T/R unset
  std::string wrap_s;
  std::string wrap_t;
  std::string wrap_r;
  std::string filter;     // Applied to both min and mag if individual MIN/MAG_FILTER unset
  std::string min_filter;
  std::string mag_filter;
  std::string mipmap_mode;
  std::optional<float> anisotropy;
  std::string border_color;
  std::optional<float> lod_bias;
  std::optional<float> min_lod;
  std::optional<float> max_lod;
  std::string compare; // empty / "never" = no comparison sampler

  friend bool operator==(const sampler_config&, const sampler_config&) = default;
};

// COMPOSITE header key: how a colour output is composited onto what its
// target already holds. `unspecified` resolves to `over`.
enum class composite_mode : uint8_t
{
  unspecified,
  over,
  add,
  multiply,
  screen,
  replace
};

struct image_input
{
  int dimensions{2};    // 2 or 3
  bool depth{false};    // true = shader wants sampleable depth on this input
  bool is_array{false}; // true = sampler2DArray rather than sampler2D
  // STATIC: producer publishes a long-lived QRhiTexture that downstream binds
  // directly; engine skips the consumer-side render-target allocation. Use for
  // precomputed LUTs, IBL bakes, asset caches — anything where the upstream
  // is a CPU producer (avnd gpu_texture_output, etc.) rather than an ISF /
  // raster pass that draws into the consumer's RT each frame. Orthogonal to
  // dimensions / is_array (cube + 3D + array inputs already grab from source
  // implicitly because they can't be 2D color attachments anyway).
  bool is_static{false};
  sampler_config sampler;
};

struct cubemap_input
{
  // DEPTH: true = request a sampleable depth cube alongside the color cube.
  // Mirrors image_input::depth: pairs the main `samplerCube` (or
  // `samplerCubeShadow` under COMPARE) with a `samplerCube <name>_depth`
  // companion for raw depth reads. Useful for omni-directional scene probes
  // where the upstream provides both a colour cube and its depth cube.
  // For plain shadow-cube sampling (HW PCF only) set COMPARE instead and
  // leave DEPTH false — the texture already has to be depth-format for the
  // compare sampler to return meaningful values.
  //
  // Note: cube-arrays (samplerCubeArray) are intentionally NOT exposed. No
  // QRhi backend (Vulkan/D3D12/Metal/GL) constructs a cube-array view
  // correctly from the CubeMap | TextureArray flag combination, so the
  // shader-side type would always disagree with the bound resource. Bind N
  // individual cubemap inputs instead, or decompose to a sampler2DArray
  // with face math in the shader.
  bool depth{false};
  sampler_config sampler;
};

// Sampler state accepted by all audio input flavours. Reuses the same
// string vocabulary as sampler_config (see above) — any unrecognised or
// empty string keeps the built-in default (linear / clamp_to_edge). Full
// sampler_config is overkill here: audio textures are 1-mip 2D samplers
// with no COMPARE / BORDER_COLOR / LOD semantics, so only FILTER and WRAP
// are honoured. Nearest filtering is the common ask for band-exact FFT
// reads where linear interpolation would smear adjacent bins.
struct audio_sampler_config
{
  std::string filter; // "nearest" or "linear" (default)
  std::string wrap;   // "repeat", "clamp_to_edge"/"clamp", "mirror"/"mirrored_repeat"
};

struct audio_input
{
  int max{};
  audio_sampler_config sampler;
};

struct audioFFT_input
{
  int max{};
  audio_sampler_config sampler;
};

struct audioHist_input
{
  int max{};
  audio_sampler_config sampler;
};

// UBO-style input declared in INPUTS as `"TYPE": "uniform"`.
//
// Emitted as `layout(std140, binding=N) uniform <name>_t { ... } <name>;`
// and bound via QRhiShaderResourceBinding::uniformBuffer (not bufferLoad).
//
// Use for small (≤ MaxUniformBufferRange, typically 16KB), read-only data
// like cameras, light/material counts, indexing constants. For larger or
// writable data, use `storage_input` (SSBO) instead.
struct uniform_input
{
  // Reuse storage_input's layout_field shape via full struct definition here
  // to keep the type self-contained.
  struct layout_field
  {
    std::string name;
    std::string type;
  };

  std::vector<layout_field> layout;

  // VISIBILITY: which shader stage(s) see this binding in a graphics pipeline.
  // Accepted values: "vertex+fragment"/"both" (default), "fragment", "vertex",
  // "compute" (implicit for CSF). Only the stages it names declare the block.
  std::string visibility{"vertex+fragment"};
};

// CSF-specific input types
struct storage_input
{
  std::string access; // "read_only", "write_only", "read_write"

  struct layout_field
  {
    std::string name;
    std::string type;
  };

  std::vector<layout_field> layout;

  std::string buffer_usage; // "", "indirect_draw", "indirect_draw_indexed", "dispatch_args"

  // DEFAULT: for a written buffer whose layout ends in a flexible array, the
  // element count its "<name> size" control starts at.
  int default_count{1024};

  // PERSISTENT: creates a ping-pong pair of SSBOs swapped each frame.
  // In GLSL, `name` is the current (read-write) buffer, `name_prev` is the
  // previous frame's read-only buffer.
  bool persistent{false};

  // VISIBILITY: which shader stage(s) see this binding in a graphics pipeline.
  // Accepted values: "fragment" (default), "vertex", "vertex+fragment"/"both",
  // "compute" (implicit for CSF), "none" (no shader binding).
  std::string visibility{"fragment"};

  // The header has a VISIBILITY: only the stages it names declare the buffer.
  // Without one, both the vertex and the fragment stage do.
  bool visibility_declared{false};
};

struct texture_input
{
  int dimensions{2}; // 2 or 3
  // IS_ARRAY: sampler2DArray; STATIC: bound straight from the producer's
  // texture. Same meaning as on image_input. CUBE: samplerCube, as a
  // cubemap_input (shader board C07).
  bool is_array{false};
  bool is_static{false};
  bool cube{false};
  sampler_config sampler;
};

struct csf_image_input
{
  std::string access; // "read_only", "write_only", "read_write"
  std::string format; // "RGBA8", "R32F", etc.

  std::string width_expression;
  std::string height_expression;
  std::string depth_expression; // non-empty means 3D texture

  int dimensions{2}; // 2 or 3 (alternative to depth_expression for declaring 3D)

  // Set internally when the RESOURCES entry uses TYPE: "image_cube".
  // Writable cubemap (imageCube in GLSL, QRhiTexture::CubeMap |
  // UsedWithLoadStore). Width must equal height (face edge length). Use for
  // in-compute reflection-probe baking, environment IBL, etc. Read-only
  // sampling of the same data is done via TYPE: "cubemap".
  bool cubemap{false};

  // IS_ARRAY: writable 2D texture array (image2DArray in GLSL, allocated
  // via QRhi::newTextureArray + UsedWithLoadStore). Layer count comes from
  // layers_expression (LAYERS: "$USER" / literal). Useful for shadow
  // cascades, layered G-buffers, compute-written texture atlases.
  //
  // Cube-arrays (imageCubeArray) are intentionally NOT supported: no QRhi
  // backend plumbs CubeMap | TextureArray views correctly, and the shader-
  // side type would disagree with the bound resource. The parser rejects
  // is_array + cubemap combinations with a stderr warning.
  bool is_array{false};
  std::string layers_expression; // LAYERS: expression for arraySize, may contain $USER

  // VISIBILITY: which shader stage(s) see this binding: "fragment", "vertex",
  // "vertex+fragment" (also "both", "graphics", "all"), "compute", "none".
  // Without it, the parser sets "compute" in a compute shader and "fragment"
  // in a graphics one.
  std::string visibility;

  // PERSISTENT: creates a ping-pong pair of images swapped each frame.
  // In GLSL, `<name>` is the current (write or read_write) image and
  // `<name>_prev` is the previous frame's read-only image — mirrors the
  // storage_input convention. Works for both 2D and 3D images.
  bool persistent{false};

  // GENERATE_MIPS: when true, the runtime runs QRhi's generateMips() on
  // this image after every frame's compute dispatches complete, so
  // downstream samplers with MIPMAP_MODE: linear / nearest see a valid
  // mip chain instead of zero-filled upper levels. Ignored for 3D images,
  // cubemaps, and 2D arrays where generateMips semantics differ across
  // QRhi backends (per-face / per-layer / per-slice).
  bool generate_mips{false};

  // COMPOSITE: how the copy of this image into a consumer is composited.
  composite_mode composite{composite_mode::unspecified};

  bool is3D() const noexcept { return dimensions == 3 || !depth_expression.empty(); }
  bool isCube() const noexcept { return cubemap; }
};

// CSF geometry port input: SoA layout, one SSBO per attribute.
// Declares which geometry attributes the compute shader wants to access.
struct geometry_input
{
  // Explicit cross-geometry forwarding directive.
  // Used when an output geometry needs data from a different input geometry.
  struct copy_from
  {
    std::string geometry;   // Source geometry resource name (e.g. "geoIn")
    std::string attribute;  // Source attribute name (for attribute forwarding)
    std::string auxiliary;  // Source auxiliary name (for auxiliary forwarding; defaults to this name)
  };

  struct attribute_request
  {
    std::string name;     // Attribute name used in GLSL (e.g. "position", "velocity")
    std::string semantic; // Maps to ossia::attribute_semantic name (e.g. "position", "custom")
    std::string type;     // GLSL type (e.g. "vec3", "vec4", "float")
    // "read_only", "write_only", "read_write". The buffer of a write_only one
    // is the shader's own: the elements it does not write are undefined, not
    // those of the upstream geometry, whose buffer it does not write into. A
    // geometry that is PERSISTENT or closes a loop is worked on in place.
    std::string access;
    std::string rate;     // "vertex" (default) or "instance"
    bool required{true};  // false = optional, zero fallback if missing

    // DEFAULT: what an optional attribute the shader reads holds where the
    // upstream lacks it, one 32-bit word per component of the declared type,
    // in that type's own representation (float, int or uint bits). Empty:
    // zeros. A read_write one starts from it and keeps what the shader writes.
    std::vector<uint32_t> default_value;

    // ACCESS "gather": read_write, and the shader reads indices other than its
    // own invocation's. Those reads must not observe this dispatch's writes, so
    // _in and _out become two buffers and the engine keeps them apart -- a
    // ping-pong swap for a feedback receiver, a per-frame snapshot otherwise.
    // Plain read_write reads only its own index, where aliasing _in onto _out
    // is well defined and costs nothing.
    bool gathers{false};

    // If set, this attribute is forwarded from another geometry's buffer
    // rather than being allocated/computed by this shader.
    std::optional<copy_from> forward;
  };

  // Structured buffers that travel with the geometry (matched by name
  // against ossia::geometry::auxiliary_buffer entries). Default kind is
  // SSBO (`layout(std430) buffer`); set `is_uniform = true` to declare a
  // std140 UBO instead (`layout(std140) uniform`).
  struct auxiliary_request
  {
    std::string name;
    std::string access; // "read_only", "write_only", "read_write"
                        //  (meaningful for SSBO kind only; UBO is always read-only from GLSL)
    std::vector<storage_input::layout_field> layout;
    std::string size; // expression for flexible array count, may contain $USER
                      //  (SSBO only; UBOs require fixed-size layouts per std140)

    // If set, this auxiliary is forwarded from another geometry's upstream.
    std::optional<copy_from> forward;

    // Set on the two blocks the parser adds for COLUMNS (see
    // geometry_input::columns): 1 = the row words, bound to the upstream
    // buffer the columns live in; 2 = the per-column table. They are not
    // matched by name against the upstream auxiliaries.
    int column_block{0};

    // Added by the parser for SCENE_GEOMETRY, not written in the header.
    bool generated{false};

    // Raw-raster only: when true the node owns a ping-pong pair of buffers
    // (allocated from the LAYOUT + SIZE) that are swapped each frame, and
    // the auxiliary is NOT resolved from upstream geometry. In GLSL,
    // `<name>` is the current (writable) buffer, `<name>_prev` is the
    // previous frame's read-only buffer. Useful for temporal accumulation
    // / history buffers that live only in the rendering node.
    // (SSBO only; persistent ping-pong makes no sense for read-only UBOs.)
    bool persistent{false};

    // When true, declare/bind this auxiliary as a std140 uniform block
    // (`layout(std140, binding=N) uniform name_t { … } name;`) and bind
    // with QRhiShaderResourceBinding::uniformBuffer. When false (default),
    // it's an std430 SSBO. The upstream geometry's
    // ossia::geometry::auxiliary_buffer is kind-agnostic — the shader's
    // declaration alone determines how the buffer is bound.
    bool is_uniform{false};

    // VISIBILITY, raw raster only: the stages that declare the buffer and that
    // it is bound to; "none" and "compute" leave it without a binding. Empty
    // when the header has none: vertex and fragment. A ray tracing pipeline
    // declares it in every stage.
    std::string visibility;
  };

  // Texture variant of auxiliary: resolved from ossia::geometry::auxiliary_textures
  // by name, no score input port. Declared in the top-level AUXILIARY array
  // with TYPE: "image" / "texture" / "cubemap". Unlike regular INPUTS
  // textures, does not create an input port — the texture handle travels
  // bundled with the geometry (e.g. ScenePreprocessor ships `base_color_array`
  // / `skybox` / `shadow_atlas`).
  struct auxiliary_texture_request
  {
    std::string name;
    int dimensions{2};     // 2 or 3
    bool is_array{false};  // sampler2DArray when true
    bool is_cubemap{false};// samplerCube when true
    bool is_depth{false};  // sampleable depth (promotes comparison when cfg set)
    // Storage-image kind: emit `image2D/3D/Cube/Array` with imageLoad/
    // imageStore semantics instead of `sampler2D/…` with texture(). Set
    // by TYPE: "storage_image" in the AUXILIARY JSON. Paired with:
    //   - `format`: GLSL layout qualifier (e.g. "rgba8", "r32f", "rgba16f").
    //   - `access`: "read_only" / "write_only" / "read_write", controlling
    //     imageLoad / imageStore / imageLoadStore binding type + the
    //     GLSL `readonly`/`writeonly` decoration.
    bool is_storage{false};
    std::string format{"rgba8"}; // only meaningful when is_storage
    std::string access{"read_write"}; // only meaningful when is_storage

    // Sizing expressions for write_only / read_write storage images. Same
    // convention as csf_image_input (top-level INPUTS images): an integer
    // literal or a `$variable` reference resolved against the shader's
    // long/float input ports + the standard $WIDTH/$HEIGHT/$DEPTH/$LAYERS
    // family. Empty → engine falls back to renderer state (renderSize for
    // 2D, voxel-resolution heuristics for 3D). When the engine
    // auto-allocates a writable nested-aux storage image, these strings
    // drive its dimensions; for sampled (read-only) entries they're
    // ignored — the texture comes from the upstream producer at whatever
    // size that producer baked.
    std::string width_expression;
    std::string height_expression;
    std::string depth_expression;   // 3rd dimension for 3D textures
    std::string layers_expression;  // array slice count for 2D arrays

    sampler_config sampler;

    //! Ladder grouping. A run of entries whose names differ only by a
    //! trailing index -- baseColorArray0..15, the shape ScenePreprocessor
    //! emits one bucket per -- collapses into a single
    //! `texture<shape> <base>_tex[N]` binding plus one shared `sampler
    //! <base>_smp`. N separate combined bindings would cost N SRB slots and
    //! N of Metal's 16 sampler slots.
    //!
    //! ladder_base is empty when the entry is not part of a ladder. Only
    //! the rung with ladder_index == 0 owns SRB slots; the others are
    //! elements of its array and carry binding == -1.
    std::string ladder_base;
    int ladder_index{-1};
    int ladder_size{0};

    bool in_ladder() const noexcept { return !ladder_base.empty(); }
    bool owns_ladder() const noexcept { return ladder_index == 0 && in_ladder(); }
  };

  // SCENE_GEOMETRY, SCENE_EMITTERS (compute shaders): this input is the scene
  // the shader traces (ray queries into `scene_tlas`). Its vertices, per-draw
  // table and emitters are declared among `auxiliary`, with the isf_scene_*()
  // and isf_rq_*() helpers a ray tracing pipeline gets from the root keys of
  // the same names (descriptor::scene_geometry).
  bool scene_geometry{false};
  bool scene_emitters{false};

  // COLUMNS (compute shaders): scalar attributes read in place, wherever
  // and however the upstream stores them. Each column is resolved by name
  // against the upstream geometry's attributes like an ATTRIBUTES entry, but
  // nothing is copied: the buffer holding the columns is bound as is, and a
  // small table gives each column's byte offset, byte stride and scalar
  // format. Reads go through generated accessors:
  //   ISF_COLUMN(geo, name, idx)     the value of row idx, as TYPE
  //   ISF_HAS_COLUMN(geo, name)      whether the upstream has the column
  //   ISF_COLUMN_AT(geo, k, idx)     the k-th declared column, k computed
  //   ISF_COLUMN_INDEX(geo, name)    k of a declared column
  // A column the upstream lacks reads as 0. Columns must share one upstream
  // buffer (those in another read as absent). Interleaved rows, mixed
  // scalar types and unaligned columns are all read where they are.
  struct column_request
  {
    std::string name; // GLSL identifier and upstream attribute name
    std::string type; // "float" (default), "int" or "uint"
  };
  std::vector<column_request> columns;

  std::vector<attribute_request> attributes;
  std::vector<auxiliary_request> auxiliary;
  std::vector<auxiliary_texture_request> auxiliary_textures;

  // Nothing declared: the geometry is forwarded as is (an input and an
  // output port).
  bool passes_through() const noexcept
  {
    return attributes.empty() && columns.empty();
  }

  // Whether this geometry reads an upstream geometry, and so has an input
  // port: a read_only or read_write attribute, or a column.
  bool reads_upstream() const noexcept
  {
    if(!columns.empty())
      return true;
    for(const auto& a : attributes)
      if(a.access == "read_only" || a.access == "read_write")
        return true;
    return false;
  }

  std::string vertex_count;   // expression string, may contain $USER
  // Expression string, may contain $USER. It counts for the first mesh of the
  // input: the others go on as they came.
  std::string instance_count;

  // PERSISTENT: read_write attributes and auxiliaries work in place on the
  // upstream's buffers, so their changes accumulate frame to frame and every
  // other consumer of the upstream sees them. Without it they work on a copy
  // of the upstream data refreshed every frame.
  bool persistent{false};

  // RUNTIME (compute shaders): the shader also reads how the upstream is
  // drawn -- its draw commands, live draw count, index buffer and topology --
  // and which declared attributes it provides, through the ISF_*_COUNT,
  // ISF_*_INDEX and ISF_HAS_ATTRIBUTE accessors parse_csf generates. Only on a
  // geometry that reads an upstream.
  bool runtime{false};

  // Optional format identity stamped onto the consumer geometry's
  // filter_tag (rapidhash truncated to 32 bits). Only meaningful on
  // RESOURCES of TYPE: geometry used as outputs (geoOut). Empty leaves
  // filter_tag at 0 (the "untagged" sentinel) — no routing change for
  // CSFs that don't author an output format.
  std::string format_id;

  // Primitive topology of an output geometry: triangles, triangle_strip,
  // triangle_fan, lines, line_strip or points. Empty inherits the upstream
  // geometry's topology, or points without one. Declared, or with INDIRECT
  // commands of the shader's own, it holds for every command: the topologies
  // of the draws of a scene (`draw_topologies`) are not passed on.
  std::string topology;

  struct indirect_request
  {
    std::string count; // expression string (same resolver as vertex_count)
    // "DRAW_COUNT": true — additionally allocate a GPU-writable u32 draw
    // count exposed to the compute pass as <name>_indirect_count and
    // published downstream through the "_indirect_draw_count" auxiliary, for
    // consumption by drawIndexedIndirectCount (Qt 6.13-era). The command
    // slots beyond the written count must stay zeroed by the shader so the
    // capacity-draw fallback rungs paint the same picture.
    bool draw_count{false};

    // "INDEXED": true — the commands in this buffer drive an INDEXED draw
    // (the geometry carries an index buffer, e.g. forwarded from upstream),
    // so the record must be laid out as QRhiDrawIndexedIndirectCommand:
    //   { indexCount, instanceCount, firstIndex, baseVertex, firstInstance }.
    //
    // Default (false) is the NON-INDEXED layout, whose first four words are
    // a native QRhiDrawIndirectCommand:
    //   { vertexCount, instanceCount, firstVertex, firstInstance }
    // followed by an unused fifth word so that both shapes keep the same
    // 20-byte stride. Getting this wrong shifts firstInstance by one word
    // between the GPU indirect rung and the CPU readback rung.
    bool indexed{false};
  };
  std::optional<indirect_request> indirect;
};

struct input
{
  using input_impl = ossia::variant<
      float_input, long_input, event_input, bool_input, color_input, point2d_input,
      point3d_input, image_input, cubemap_input, audio_input, audioFFT_input,
      audioHist_input, storage_input, texture_input, csf_image_input,
      geometry_input, uniform_input, point4d_input>;

  std::string name;
  std::string label;

  input_impl data;
};

// Matches QShaderDescription::VariableType
enum class attribute_type
{
  Unknown = 0,

  Float,
  Vec2,
  Vec3,
  Vec4,
  Mat2,
  Mat2x3,
  Mat2x4,
  Mat3,
  Mat3x2,
  Mat3x4,
  Mat4,
  Mat4x2,
  Mat4x3,

  Int,
  Int2,
  Int3,
  Int4,

  Uint,
  Uint2,
  Uint3,
  Uint4,

  Bool,
  Bool2,
  Bool3,
  Bool4,

  Double,
  Double2,
  Double3,
  Double4,
  DMat2,
  DMat2x3,
  DMat2x4,
  DMat3,
  DMat3x2,
  DMat3x4,
  DMat4,
  DMat4x2,
  DMat4x3,

  Sampler1D,
  Sampler2D,
  Sampler2DMS,
  Sampler3D,
  SamplerCube,
  Sampler1DArray,
  Sampler2DArray,
  Sampler2DMSArray,
  Sampler3DArray,
  SamplerCubeArray,
  SamplerRect,
  SamplerBuffer,
  SamplerExternalOES,
  Sampler,

  Image1D,
  Image2D,
  Image2DMS,
  Image3D,
  ImageCube,
  Image1DArray,
  Image2DArray,
  Image2DMSArray,
  Image3DArray,
  ImageCubeArray,
  ImageRect,
  ImageBuffer,

  Struct,

  Half,
  Half2,
  Half3,
  Half4
};

struct vertex_attribute
{
  int location{};
  attribute_type type{};
  std::string name;

  // Optional explicit ossia attribute_semantic name ("position", "velocity",
  // "texcoord0", ..., "custom"). Only meaningful on `vertex_input` (raw
  // raster), where it controls how the runtime matches the declared input
  // to an upstream geometry attribute — same lookup algorithm as CSF
  // attribute_request. When empty, the parser implicitly uses `name` as the
  // semantic key. Set to "custom" to force exact-name matching against
  // custom attributes.
  std::string semantic;

  // Interpolation qualifier (only applicable to vertex_output / fragment_input).
  // Allowed: "smooth" (default), "flat", "noperspective", "centroid", "sample".
  // "sample" forces per-sample fragment shading on this varying — the fragment
  // shader runs once per MSAA sample for that coverage. Required when MSAA
  // outputs need per-sample correct interpolation (specular highlights,
  // normal-mapped surfaces). Empty string = default smooth.
  std::string interpolation;
};

struct vertex_input : vertex_attribute
{
  // When false, the raw-raster renderer tolerates an upstream geometry that
  // does not carry a matching attribute: instead of failing the pipeline
  // build, it synthesises a tiny PerInstance step_rate=1 buffer filled with
  // a neutral "identity" value (zero for translation, white for color, 1
  // for roughness, etc.) and binds that in place of the missing upstream
  // attribute. Lets a single shader cover both instanced and non-instanced
  // upstreams without per-shape variants.
  //
  // When false AND `default_val` is set, those explicit numbers are used
  // verbatim (after component-truncation / zero-padding against the
  // declared TYPE). When false AND `default_val` is empty, the runtime
  // looks the semantic up in a built-in whitelist (see
  // score::gfx::vertexFallbackDefault) — non-whitelisted semantics without
  // an explicit DEFAULT are rejected at pipeline-build time with a clear
  // error to avoid silently-wrong rendering.
  //
  // When true (default), the upstream geometry MUST provide the attribute
  // or the pipeline build fails — existing strict behaviour.
  bool required{true};

  // Explicit DEFAULT numbers from the JSON header. Stored as doubles for
  // JSON fidelity; converted to the runtime format (float / int) at
  // buffer-build time. Empty = use the whitelist neutral (see `required`).
  // Length is not pre-validated against TYPE here — the runtime truncates
  // or zero-pads to match the declared GLSL type width.
  std::vector<double> default_val;
};
struct vertex_output : vertex_attribute
{
};
struct fragment_input : vertex_attribute
{
};
struct fragment_output : vertex_attribute
{
};

// --- Pipeline state control (PIPELINE_STATE descriptor key) ---------------
//
// All fields are optional (std::optional): missing = keep current/legacy
// default. Two instances live in `descriptor`: a global `default_state`
// (from PIPELINE_STATE), and a per-pass `override_state` that merges on top.

// ALPHA header key: how a shader output's colour relates to its alpha.
// `unspecified` resolves per mode through resolve_alpha().
enum class alpha_mode : uint8_t
{
  unspecified,
  straight,
  premultiplied
};

struct blend_attachment
{
  bool enable{false};
  std::string src_color{"src_alpha"};
  std::string dst_color{"one_minus_src_alpha"};
  std::string op_color{"add"};
  std::string src_alpha{"one"};
  std::string dst_alpha{"one_minus_src_alpha"};
  std::string op_alpha{"add"};
  std::string color_write{"rgba"}; // "rgba", "rgb", "r", ...
};

struct stencil_op_state
{
  std::string fail_op{"keep"};
  std::string depth_fail_op{"keep"};
  std::string pass_op{"keep"};
  std::string compare_op{"always"};
};

struct pipeline_state
{
  std::optional<bool> depth_test;
  std::optional<bool> depth_write;
  std::optional<std::string> depth_compare; // "less", "less_equal", "greater", ...
  std::optional<float> depth_bias;
  std::optional<float> slope_scaled_depth_bias;

  std::optional<std::string> cull_mode;   // "none", "front", "back"
  std::optional<std::string> front_face;  // "ccw", "cw"
  std::optional<std::string> polygon_mode;// "fill", "line"
  std::optional<float> line_width;

  // Procedural-draw override (Vertex Shader Art style). When
  // `vertex_count` is set, the renderer issues a single
  // cb.draw(vertex_count, instance_count, 0, 0) and ignores the
  // incoming geometry's index / indirect buffers entirely. The vertex
  // shader drives positions purely from gl_VertexIndex +
  // gl_InstanceIndex. Use cases:
  //   - Fullscreen passes: VERTEX_COUNT=3, TOPOLOGY=triangles (skybox).
  //   - VSA-style plasma / curves: VERTEX_COUNT=10000,
  //     TOPOLOGY=line_strip.
  //   - Procedural particle grids: VERTEX_COUNT=65536, TOPOLOGY=points.
  //
  // Safety: if VERTEX_INPUTS is non-empty (the shader declares vertex
  // attribute reads), the renderer clamps vertex_count to the incoming
  // geometry's vertex_count to avoid reading past buffer ends. Shaders
  // that rely purely on gl_VertexIndex should declare an empty
  // `VERTEX_INPUTS: []` so the pipeline is built with no vertex
  // bindings and the draw count is used verbatim.
  //
  // Either count may instead be a string expression ("$count * 3",
  // "$COUNT_particles"), evaluated every frame against the raw raster's
  // expression surface; the literal field stays unset then.
  std::optional<uint32_t> vertex_count;
  std::optional<uint32_t> instance_count;
  std::string vertex_count_expression;
  std::string instance_count_expression;
  // Topology override. When unset, the incoming geometry's topology is
  // used. Values: "triangles", "triangle_strip", "triangle_fan",
  // "lines", "line_strip", "points".
  std::optional<std::string> topology;

  // Colour write mask of every attachment ("rgba", "rgb", "r", "none", ...),
  // whatever blend applies. BLEND / BLEND_PER_ATTACHMENT entries can also carry
  // their own COLOR_WRITE; this one wins over them.
  std::optional<std::string> color_write;

  // Blending: either a single state applied to all color attachments, or a
  // per-attachment vector. If both are present the per-attachment wins.
  std::optional<blend_attachment> blend_all;
  std::vector<blend_attachment> blend_per_attachment;

  // Stencil (optional)
  std::optional<bool> stencil_test;
  std::optional<uint32_t> stencil_read_mask;
  std::optional<uint32_t> stencil_write_mask;
  std::optional<stencil_op_state> stencil_front;
  std::optional<stencil_op_state> stencil_back;

  // Variable-rate shading (VRS).
  //   "SHADING_RATE": [w, h]   — per-draw shading rate where w,h ∈ {1, 2, 4}.
  //                              [1,1] = 1×1 (full rate, default).
  //                              [2,2] = 1 invocation per 2×2 pixel block.
  //                              [4,4] = 1 per 4×4 block.
  // Combined with a shading-rate map (set on the render target) the actual
  // rate is the per-draw rate combined with the per-tile rate via the chosen
  // combiner op. Requires QRhi::Feature::VariableRateShading (Vulkan, D3D12).
  std::optional<std::array<int, 2>> shading_rate;
};

struct pass
{
  std::string target;
  bool persistent{};
  bool float_storage{};
  bool nearest_filter{};
  std::string width_expression{};
  std::string height_expression{};

  // Render to a specific layer of a texture-array output (-1 = layer 0).
  int layer{-1};

  // Render to a specific Z-slice of a 3D output. Expression string so the
  // slice can be computed from inputs (e.g. "$USER_slice"). Empty = slice 0
  // when the target is 3D, or irrelevant when 2D.
  std::string z_expression{};

  // Optional format override for the intermediate render target of this
  // pass (e.g. "rgba16f" for precision-sensitive blur stages). Empty = use
  // FLOAT: true mapping (rgba32f / rgba8) as before.
  std::string format{};

  // Per-pass pipeline state overrides (merged with descriptor.default_state).
  pipeline_state override_state;
};

struct output_declaration
{
  std::string name;     // User-chosen name (e.g. "color", "sceneDepth")
  std::string type;     // "color" (default) or "depth"

  // LAYERS: >1 allocates a texture array with this many layers.
  int layers{1};

  // DEPTH: >1 allocates a 3D texture of this depth. Mutually exclusive with
  // LAYERS (a ThreeDimensional texture is not a TextureArray). A fragment
  // PASSES entry with Z renders into a single Z-slice via a color attachment
  // with setLayer(z).
  int depth{1};

  // FORMAT: optional explicit texture format ("rgba8", "rgba16f", "r32f", "d32f", ...).
  // Empty = use the default (RGBA8 for color, D32F for depth).
  std::string format;

  // SAMPLES: MSAA sample count (1, 2, 4, 8, 16, 32, 64). 1 = no MSAA.
  // 0 = not declared: the renderer's own sample count applies.
  // The renderer allocates an MSAA texture and inserts an automatic resolve
  // pass when downstream consumers expect a non-MSAA input. Each declared
  // OUTPUT can have its own sample count; the depth attachment for a colour
  // OUTPUT inherits the same sample count.
  int samples{0};

  // CUBEMAP: when true the output is allocated with the QRhi cubemap flag
  // so downstream consumers can bind it as a samplerCube. Implies
  // `layers == 6` on allocation even when the shader didn't set LAYERS
  // explicitly. Used by the IBL precompute path (irradiance_convolve,
  // prefilter_ggx) together with MULTIVIEW:6.
  bool is_cubemap{false};

  // GENERATE_MIPS: when true the runtime calls generateMips() on this
  // output's texture after the render pass completes, auto-averaging
  // the base level into a full mip chain. Implies the QRhi
  // `MipMapped` + `UsedWithGenerateMips` flags on allocation. Use this
  // for "source-data" targets whose base level is authored by the
  // fragment shader and whose sub-mips should be GPU-filtered (skybox
  // converter, base color textures, SSAO LUTs…). NOT for the
  // prefilter-style case where each mip has distinct shader-authored
  // content — use EXECUTION_MODEL: PER_MIP instead.
  bool generate_mips{false};

  // WIDTH / HEIGHT: explicit target size for offscreen outputs. Set
  // by the shader author when the intrinsic size of the algorithm
  // isn't tied to the window / swap-chain (IBL precompute, shadow
  // atlases, post-process LUTs, …). Zero → fall back to the
  // renderer's render-size (classic behaviour). Integer literal or
  // string expression; the expression is evaluated once at init
  // against the same variable surface as CSF dispatch expressions
  // ($WIDTH_<input> / $HEIGHT_<input> / scalar input values).
  //
  // All colour OUTPUTs of a single RAW_RASTER_PIPELINE shader share
  // a render pass and must therefore resolve to the same final size;
  // the runtime uses the first colour OUTPUT's resolved size as the
  // RT size and allocates every attachment at that size. Cubemaps
  // are additionally clamped to square via min(w, h) (QRhi contract).
  int width{0};
  int height{0};
  std::string width_expression;
  std::string height_expression;

  // ALPHA: overrides the descriptor-level ALPHA for this output.
  alpha_mode alpha{alpha_mode::unspecified};

  // COMPOSITE: overrides the descriptor-level COMPOSITE for this output.
  composite_mode composite{composite_mode::unspecified};
};

// QUEUE header key: the order of the cables sharing a consumer input.
// `unspecified` resolves to transparent for a LAYER shader, else opaque.
enum class render_queue : uint8_t
{
  unspecified,
  opaque,
  transparent
};

// One LAYER.TARGETS entry: a private colour target the draw writes as the
// fragment output of the same NAME.
struct layer_target
{
  std::string name;
  std::string format{"rgba16f"};
  std::array<float, 4> clear{0.f, 0.f, 0.f, 0.f};
  std::optional<blend_attachment> blend;
  composite_mode composite{composite_mode::unspecified};
};

// LAYER.RESOLVE: the shader's own full-screen pass into the consumer, compiled
// from the fragment source with ISF_RESOLVE_PASS defined.
struct layer_resolve
{
  bool declared{false};
  std::string output{"isf_FragColor"};
  std::optional<blend_attachment> blend;
  composite_mode composite{composite_mode::unspecified};
  bool depth_write{false};
  std::string depth_input;
  std::string fragment;
};

struct layer_state
{
  bool declared{false};
  std::vector<layer_target> targets;
  bool depth_test{true};
  layer_resolve resolve;

  bool enabled() const noexcept { return declared; }
};

// --- RAW_RAYTRACE_PIPELINE ------------------------------------------------
//
// One file: the JSON header, then code common to every stage, then one
// section per shader stage, each opened by a line
//
//   #pragma stage raygen
//   #pragma stage miss <name>
//   #pragma stage closest_hit <name>
//   #pragma stage any_hit <name>
//   #pragma stage intersection <name>
//   #pragma stage callable <name>
//
// and holding that stage's `void main()`. Such a line inside a comment opens
// nothing; one inside an `#if 0` region does (conditional compilation is not
// evaluated). A shader that calls traceRayEXT needs at least one MISS entry.
// The header names which stage goes where:
//
//   "MODE": "RAW_RAYTRACE_PIPELINE",
//   "INPUTS", "AUXILIARY", "OUTPUTS", "TYPES", "EXECUTION_MODEL", "EXTENSIONS":
//       as in RAW_RASTER_PIPELINE, bound in the same order. Each OUTPUTS entry
//       is a storage image of its NAME that the stages imageStore() into. An
//       AUXILIARY entry of TYPE "acceleration_structure" is a top-level
//       acceleration structure; without one, `scene_tlas` is declared. With
//       "CONTENT": "boxes" it holds only the boxes of the hit groups' BOXES.
//   "MAX_RECURSION_DEPTH": 1,
//   "PAYLOADS":       [ { "NAME": "prd", "TYPE": "Payload" }, ... ],
//   "HIT_ATTRIBUTES": [ { "NAME": "sphere_hit", "TYPE": "vec3" }, ... ],
//   "CALLABLE_DATA":  [ { "NAME": "bsdf", "TYPE": "BsdfIO" }, ... ],
//   "RAY_TYPES":      [ { "NAME": "radiance", "PAYLOAD": "prd" }, ... ],
//   "MISS":           [ { "NAME": "sky", "PAYLOAD": "prd" }, ... ],
//   "HIT_GROUPS":     [ { "NAME": "opaque", "CLOSEST_HIT": "shade",
//                         "ANY_HIT": "cutout", "INTERSECTION": "sphere",
//                         "HIT_ATTRIBUTE": "sphere_hit", "BOXES": "sphere_boxes",
//                         "RAYS": { "shadow": { "ANY_HIT": "cutout" } } }, ... ],
//   "CALLABLES":      [ { "NAME": "lambert", "DATA": "bsdf" }, ... ]
//
// RAY_TYPES, MISS and CALLABLES entries may be plain names when there is a
// single payload (or callable data) to give them. Without RAY_TYPES there is
// one ray type, "primary".
//
// Nothing is imposed on what the stages compute. The generated code declares
// the resources and index constants (RAY_TYPE_<NAME>, RAY_TYPE_COUNT,
// MISS_<NAME>, HIT_GROUP_<NAME>, CALLABLE_<NAME>, PAYLOAD_<NAME>,
// CALLABLE_DATA_<NAME>, MAX_RECURSION_DEPTH), then comes the common code, then
// the variables of the stage: the payloads at their locations (rayPayloadInEXT
// for the payload a stage receives, rayPayloadEXT for the others in the stages
// that can trace), the hit attribute, the callable data; then the stage.
//
// ACCUMULATION_INDEX (an int, declared for a shader that names it) is the
// number of frames the node traced since something the picture depends on
// last changed: 0 in the frame of the change, which is when a progressive
// renderer discards what it accumulated in its persistent INPUTS.
//
// So the TYPE of a payload, hit attribute or callable data may be a struct
// that the common code declares, and a function of the common code that works
// on one takes it as a parameter: the variable is not declared yet there.

enum class raytrace_stage_kind : uint8_t
{
  raygen,
  miss,
  closest_hit,
  any_hit,
  intersection,
  callable
};

// A PAYLOADS, HIT_ATTRIBUTES or CALLABLE_DATA entry. Its location is its index
// in its list. `size` is the byte size of TYPE counted as 4 bytes per float /
// int / uint / bool component and 8 per double, through arrays and TYPES
// structs, or the entry's "SIZE"; 0 when TYPE is a struct the header does not
// declare, or one it cannot size (2^30 bytes or more, a struct that contains
// itself, structs nested more than 64 deep). TYPE is the name of a type,
// optionally followed by array sizes: anything else is rejected.
struct raytrace_variable
{
  std::string name;
  std::string type;
  int size{0};
};

struct raytrace_ray_type
{
  std::string name;
  // Index in payloads of what its hit stages receive; -1 when there is no
  // payload, or several and the ray type (which then has no hit stage) names
  // none.
  int payload{-1};
  std::string payload_name; // PAYLOAD as written
};

// A MISS or CALLABLES entry: `variable` is the PAYLOAD (miss) or DATA
// (callable) name, resolved into the stage.
struct raytrace_named_stage
{
  std::string name;
  std::string variable;
};

// A HIT_GROUPS entry. Its index is what MaterialGPU::hit_group_id holds.
struct raytrace_hit_group
{
  std::string name;
  std::string closest_hit;
  std::string any_hit;
  std::string intersection;  // non-empty: procedural (AABB) geometry
  std::string hit_attribute; // HIT_ATTRIBUTES name, procedural groups only
  // BOXES: the name of the auxiliary buffer of a geometry that holds this
  // group's boxes, six floats each (minimum x, y, z, then maximum). A mesh
  // that carries a buffer of that name is boxes of this group for the host,
  // whoever filled it. Procedural groups only.
  std::string boxes;

  // RAYS: the closest-hit / any-hit stages of one ray type, instead of the
  // group's. An empty entry gives that ray type no hit stage.
  struct ray_override
  {
    std::string ray_type;
    std::string closest_hit;
    std::string any_hit;
  };
  std::vector<ray_override> rays;

  // MATERIAL: { "WITH": [...], "WITHOUT": [...] }: the group is the one of a
  // material that has every feature of the first list and none of the
  // second, for a host that chooses the group of a surface from its material
  // (the first group in declaration order whose rule holds). The names are
  // the host's; libisf only checks that they are identifiers.
  std::vector<std::string> material_with;
  std::vector<std::string> material_without;
  bool material_rule{false};

  bool procedural() const noexcept { return !intersection.empty(); }
};

// One shader stage of the pipeline; parser::raytrace_stages() has its GLSL at
// the same index.
struct raytrace_stage
{
  raytrace_stage_kind kind{};
  std::string name;

  int payload{-1};       // the payload it receives (miss, closest-hit, any-hit)
  int hit_attribute{-1}; // HIT_ATTRIBUTES index of a procedural hit stage
  int callable_data{-1}; // the callable data it receives (callable)
  // closest-hit / any-hit: whether it runs on procedural geometry (its hit
  // attribute is the intersection stage's) or on triangles (barycentrics).
  bool procedural{false};
  int line{0}; // of its #pragma stage line in the source given to the parser
};

// One shader group, a VkRayTracingShaderGroupCreateInfoKHR: stage indices, -1
// for VK_SHADER_UNUSED_KHR.
struct raytrace_shader_group
{
  enum Type : uint8_t
  {
    general,         // raygen, miss, callable
    triangles_hit,
    procedural_hit
  } type{general};
  int general_stage{-1};
  int closest_hit{-1};
  int any_hit{-1};
  int intersection{-1};
};

struct raytrace_acceleration_structure
{
  std::string name;
  int binding{-1};
  // CONTENT: "boxes": the structure holds the boxes the hit groups declare
  // (BOXES) and nothing else; the host builds it itself. Otherwise it holds
  // the geometry: the structure the geometry publishes under this name when
  // it does, else one of every mesh, boxes included.
  bool boxes_only{false};
};

struct raytrace_pipeline
{
  // --- As declared ---
  int max_recursion_depth{1};
  std::vector<raytrace_variable> payloads;
  std::vector<raytrace_variable> hit_attributes;
  std::vector<raytrace_variable> callable_data;
  std::vector<raytrace_ray_type> ray_types;
  std::vector<raytrace_named_stage> miss;
  std::vector<raytrace_hit_group> hit_groups;
  std::vector<raytrace_named_stage> callables;
  std::vector<raytrace_acceleration_structure> acceleration_structures;

  // --- Resolved by parse_raw_raytrace_pipeline ---

  // Stage 0 is the raygen, then the miss stages in MISS order, the hit stages
  // (closest-hit, any-hit, intersection) in order of first use by HIT_GROUPS,
  // and the callables in CALLABLES order.
  std::vector<raytrace_stage> stages;

  // Shader groups, which is also the order of the shader binding table:
  //   [0]                                    raygen
  //   [miss_group_offset + m]                MISS[m]
  //   [hit_group_offset + h * R + r]         HIT_GROUPS[h] for ray type r
  //   [callable_group_offset + c]            CALLABLES[c]
  // with R = ray_types.size(), the sbtRecordStride to trace with; an
  // instance's SBT offset is its hit group index times R.
  std::vector<raytrace_shader_group> groups;
  int miss_group_offset{0};
  int hit_group_offset{0};
  int callable_group_offset{0};

  // Bindings after those of the resources shared with raw raster: the
  // acceleration structures (in acceleration_structures), then one storage
  // image per OUTPUTS entry.
  int first_binding{0};
  std::vector<int> output_bindings;

  // Largest `size` among payloads / hit attributes (those known), in bytes.
  int max_payload_size{0};
  int max_hit_attribute_size{0};

  int hit_record_stride() const noexcept { return (int)ray_types.size(); }
  int hit_group_index(std::string_view name) const noexcept
  {
    for(std::size_t i = 0; i < hit_groups.size(); i++)
      if(hit_groups[i].name == name)
        return (int)i;
    return -1;
  }
};

// How many ray types, stages, hit groups and variables a pipeline can have.
//
// The ray types are bounded by the shader binding table indexing, whatever
// the device: traceRayEXT uses "only the 4 least-significant bits" of
// sbtRecordOffset and of sbtRecordStride (GLSL_EXT_ray_tracing; same sentence
// for SBT Offset and SBT Stride of OpTraceRayKHR in SPV_KHR_ray_tracing). The
// stride to trace with is the number of ray types and the offset is the ray
// type, so there are at most 15 ray types: with 16 the stride reads as 0 and
// every ray type runs the hit stages of the first.
//
// The other counts are bounded by the generated code: every stage repeats one
// index macro per MISS, HIT_GROUPS, CALLABLES, PAYLOADS and CALLABLE_DATA
// entry and one declaration per payload and callable data, so the text
// generated for a file grows with the number of stages times the number of
// entries. The limits are far above what a shader declares, and keep that
// product small. They are within what the shader binding table can index:
// "only the 16 least-significant bits" of missIndex are used, and an
// instance's offset, its hit group index times the number of ray types, is
// VkAccelerationStructureInstanceKHR's 24-bit
// instanceShaderBindingTableRecordOffset.
struct raytrace_limits
{
  static constexpr std::size_t max_ray_types = 15;
  // "#pragma stage" sections in a file.
  static constexpr std::size_t max_stages = 512;
  static constexpr std::size_t max_miss = 256;
  static constexpr std::size_t max_hit_groups = 1024;
  static constexpr std::size_t max_callables = 256;
  static constexpr std::size_t max_payloads = 256;
  static constexpr std::size_t max_hit_attributes = 256;
  static constexpr std::size_t max_callable_data = 256;

  static constexpr std::size_t max_miss_index = (std::size_t(1) << 16) - 1;
  static constexpr std::size_t max_instance_sbt_offset = (std::size_t(1) << 24) - 1;
};
static_assert(raytrace_limits::max_miss - 1 <= raytrace_limits::max_miss_index);
static_assert(
    (raytrace_limits::max_hit_groups - 1) * raytrace_limits::max_ray_types
    <= raytrace_limits::max_instance_sbt_offset);

// Empty when the counts fit raytrace_limits, otherwise what to change.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string
raytrace_count_error(std::size_t ray_types, std::size_t miss, std::size_t hit_groups);

// What the device offers, as the #define lines to hand to the GLSL compiler
// as its preamble (they must follow #version, so they are not part of the
// generated stages). The stages require the matching GLSL extensions on them:
//   ISF_RT_INVOCATION_REORDER   GL_EXT_shader_invocation_reorder (hit objects)
//   ISF_RT_OPACITY_MICROMAP     GL_EXT_opacity_micromap
//   ISF_RT_MAX_RECURSION_DEPTH  the device's maxRayRecursionDepth
struct raytrace_capabilities
{
  bool invocation_reorder{false};
  bool opacity_micromap{false};
  int max_recursion_depth{1};
};
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string raytrace_capability_defines(const raytrace_capabilities& caps);

// Whether an INPUTS resource with this VISIBILITY is declared, with a binding,
// in the stages of a ray tracing pipeline: any value but "none". Whoever
// builds the descriptor set layout of such a pipeline uses this, not its own
// reading of the string: a resource counted on one side only shifts every
// binding after it.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool raytrace_visibility(std::string_view vis);

struct descriptor
{
  enum Mode
  {
    ISF,
    VSA,
    CSF,
    RawRaster,
    RawRaytrace
  } mode{ISF};
  std::string description;
  std::string credits;
  std::vector<std::string> categories;

  // ALPHA: what every colour output writes, unless an OUTPUTS entry says
  // otherwise. Unspecified: straight for ISF, premultiplied for CSF, raw
  // raster and VSA.
  alpha_mode alpha{alpha_mode::unspecified};

  // COMPOSITE: how every colour output is composited onto its target, unless
  // an OUTPUTS entry or a storage image says otherwise. Unspecified: over.
  composite_mode composite{composite_mode::unspecified};
  std::vector<input> inputs;
  std::vector<output_declaration> outputs; // Parsed from OUTPUTS array; empty = single color output
  std::vector<pass> passes;
  std::vector<std::string> pass_targets;
  bool default_vertex_shader{};

  // RUN_ONCE (compute shaders, raw raster pipelines drawing into their own
  // targets, and fragment shaders of one pass drawn into their destination):
  // what the passes write does not depend on the frame.
  // They run when the shader is set up and after one of its controls or what
  // it reads changes: an input image, a buffer or a geometry replaced or
  // written again, other samples in an audio input. They are skipped
  // otherwise. A buffer whose writes the renderer cannot tell counts as
  // written in every frame. The parser warns where the key is read and has no
  // effect.
  bool run_once{};

  // ENABLED_BY (compute shaders): the name of a long input. While it is 0, the
  // passes do not run and each geometry output is the geometry of its input, as
  // it came: nothing is copied or dispatched. So it is while the first mesh of
  // an input geometry lacks a read_only storage auxiliary the shader declares;
  // a further mesh that lacks one goes on as it came, next to the others.
  std::string enabled_by;

  // For VSA
  int point_count{};
  std::string primitive_mode;
  std::string line_size;
  std::array<double, 4> background_color{};

  // For CSF
  struct type_definition
  {
    std::string name;
    std::vector<storage_input::layout_field> layout;
  };
  std::vector<type_definition> types;

  struct dispatch_info
  {
    std::array<int, 3> local_size{16, 16, 1};
    std::string execution_type{"2D_IMAGE"}; // "2D_IMAGE", "1D_BUFFER", "PER_VERTEX", "PER_INSTANCE", "MANUAL", "USER", "INDIRECT"
    std::string target_resource;
    // MANUAL: the dispatch size. INDIRECT: the mandatory worst-case CEILING
    // used when the backend cannot dispatch indirectly (Qt < 6.13 or the
    // feature is absent/killed): the pass is dispatched at this size and the
    // shader must bound itself by reading its own arguments buffer.
    std::array<int, 3> workgroups{1, 1, 1};
    // INDIRECT only: byte offset of the {x,y,z} u32 triplet inside the
    // TARGET storage buffer ("OFFSET" key, 4-byte aligned).
    int indirect_byte_offset{0};
    std::array<std::string, 3> stride{"1", "1", "1"}; // Per-axis stride (supports formulas)
    std::array<int, 3> user_dispatch_ports{-1, -1, -1}; // Port indices for USER mode (X, Y, Z)
  };
  std::vector<dispatch_info> csf_passes;
  // Every PASSES entry read as a dispatch, in authored order; parse_csf
  // makes it csf_passes (a header key handler cannot know the MODE).
  std::vector<dispatch_info> csf_pass_candidates;
  // REPEAT groups of a compute shader's PASSES, parents before children:
  // the passes [first, end) run `count` times in a row inside the group
  // `parent` (-1: at the top level). `count` is a literal or an expression.
  // ITERATIONINDEX is the innermost group's iteration.
  struct pass_repeat
  {
    int parent{-1};
    std::size_t first{};
    std::size_t end{};
    std::string count;
  };
  std::vector<pass_repeat> csf_repeats;
  // The CSF's own code names gl_NumWorkGroups / isf_NumWorkGroups.
  bool csf_reads_num_workgroups{};

  // For raw shaders

  std::vector<vertex_input> vertex_inputs;
  std::vector<vertex_output> vertex_outputs;
  std::vector<fragment_input> fragment_inputs;
  std::vector<fragment_output> fragment_outputs;

  // Auxiliary SSBOs expected from upstream geometry (matched by name).
  // Populated from top-level AUXILIARY key in RAW_RASTER_PIPELINE mode.
  std::vector<geometry_input::auxiliary_request> auxiliary;

  // Auxiliary textures travelling with the geometry (matched by name
  // against ossia::geometry::auxiliary_textures). Populated from the same
  // top-level AUXILIARY array when entries have TYPE: "image" / "texture"
  // / "cubemap". Unlike INPUTS-declared textures they don't consume a
  // score input port — the renderer looks them up on the geometry every
  // frame.
  std::vector<geometry_input::auxiliary_texture_request> auxiliary_textures;

  // Header content that was accepted but has no effect in the engine, one
  // message each (e.g. a sampler key QRhi has no setting for, shader board
  // U36). Also printed to stderr when the header is parsed.
  std::vector<std::string> warnings;

  // PIPELINE_STATE: global pipeline state (depth, blend, cull, stencil, ...).
  // Applies to every output pass; may be overridden per-pass via pass::override_state.
  pipeline_state default_state;

  // MULTIVIEW: render to N layers of a texture array in a single draw.
  // 0 or 1 = disabled. N>=2 = enabled (requires QRhi::MultiView capability).
  int multiview_count{0};

  // SCENE_GEOMETRY (RAW_RAYTRACE_PIPELINE; in a compute shader, a key of the
  // geometry input that is the scene): the shader reads the vertices and
  // materials of the scene it traces. The parser declares the Scene
  // Preprocessor's vertex streams (scene_vtx_position, scene_vtx_normal,
  // scene_vtx_texcoord0, scene_vtx_tangent, scene_vtx_color0,
  // scene_vtx_texcoord1, scene_indices), its per-draw table (scene_rt_draws)
  // and, unless the shader declares it, per_draws, as AUXILIARY buffers, and
  // generates helpers over them: isf_scene_*() in every stage, isf_hit_*() in
  // the closest-hit and any-hit stages of triangle hit groups, isf_rq_*() for
  // ray queries, and the ISF_RT_MASK_* / ISF_RT_DRAW_* constants. See
  // isf_scene_geometry_helpers in isf.cpp for the list.
  bool scene_geometry{false};

  // SCENE_EMITTERS (with SCENE_GEOMETRY): the shader samples light from the
  // scene's emissive geometry. The parser declares the tables the Scene
  // Preprocessor publishes for it (scene_emitters, scene_emitter_alias,
  // scene_emitter_tri_cdf) and generates the helpers that pick a point of an
  // emitting triangle and give the density it was picked with; see
  // isf_scene_emitters_common in isf.cpp.
  bool scene_emitters{false};

  // EXECUTION_MODEL (RAW_RASTER_PIPELINE only — silently ignored in other
  // modes). Drives the invocation count of the single raster pass:
  //
  //   "SINGLE"        (default) — one invocation per frame, RT bound at
  //                   mip 0.
  //   "PER_MIP"       — N invocations, RT bound at mip `i` on iteration
  //                     `i`. N is derived from the `target` texture's
  //                     mip chain (floor(log2(min(w, h))) + 1).
  //                     ProcessUBO.passIndex carries the mip index.
  //   "PER_CUBE_FACE" — 6 invocations, RT bound at cube layer `i`
  //                     (face order +X, -X, +Y, -Y, +Z, -Z). Target
  //                     OUTPUT must be CUBEMAP: true. Mutually
  //                     exclusive with MULTIVIEW (which already
  //                     amplifies one draw to 6 faces).
  //   "PER_LAYER"     — N invocations, RT bound at array layer `i`. N
  //                     comes from the target OUTPUT's `layers`
  //                     declaration. Works on either colour TextureArray
  //                     targets (setLayer attachment) or depth
  //                     TextureArray targets (rendered to a scratch
  //                     and copied into the array layer post-pass —
  //                     QRhi 6.11 has no per-layer depth attachment
  //                     API). ProcessUBO.passIndex carries the layer
  //                     index. Drives shadow_cascades.frag. An optional
  //                     `count` expression draws only the first
  //                     min(count, N) layers, at least one (a count
  //                     below 1 draws the first), evaluated every frame
  //                     like MANUAL's (shadow_cascades.frag:
  //                     "$COUNT_shadow_cascade_matrices").
  //   "MANUAL"        — N invocations, same RT each time, where N is
  //                     evaluated from the `count` expression string
  //                     via the math_expression parser every frame
  //                     (same variable bindings as CSF's stride /
  //                     image-size expressions: $WIDTH, $HEIGHT,
  //                     $<inputName>, ...).
  struct raster_execution_model
  {
    std::string type;            // "SINGLE" / "PER_MIP" / "PER_CUBE_FACE" / "PER_LAYER" / "MANUAL"
    std::string target;          // PER_MIP / PER_CUBE_FACE / PER_LAYER: OUTPUT name to iterate
    std::string count_expression; // MANUAL: integer-valued expression
    // MANUAL, RAW_RAYTRACE_PIPELINE: {width, height} expressions of the
    // launch of invocation i ("LAUNCH_SIZES"). Invocations past the end, and
    // entries left empty, launch at the size of the outputs.
    std::vector<std::array<std::string, 2>> launch_sizes;
    bool launch_sizes_malformed{};
  };
  raster_execution_model execution_model;

  // For RAW_RAYTRACE_PIPELINE.
  raytrace_pipeline raytrace;

  // User-declared GLSL extension names, emitted as `#extension NAME : require`
  // immediately after `#version` in every generated stage. Examples:
  // "GL_KHR_shader_subgroup_arithmetic", "GL_EXT_shader_atomic_float".
  std::vector<std::string> extensions{
      "GL_GOOGLE_include_directive", "GL_GOOGLE_cpp_style_line_directive"};

  // CLIP_DISTANCES: number of gl_ClipDistance[N] outputs the vertex shader
  // writes (1..8 typical). When > 0 the parser injects
  // `out float gl_ClipDistance[N];` in the vertex stage so user code can
  // assign without writing the declaration. Each declared distance enables
  // one user-defined clipping plane: fragments where gl_ClipDistance[i] < 0
  // are discarded.
  int clip_distances{0};

  // PRIMITIVE_DATA (RAW_RASTER_PIPELINE): the fragment stage gets PRIMITIVE_ID,
  // the index of its primitive in the draw, and BARYCENTRIC, its position in
  // the primitive, both derived from gl_VertexIndex in the vertex stage. The
  // renderer expands indexed and strip meshes into lists so every primitive
  // has vertices of its own.
  bool primitive_data{false};

  // CULL_DISTANCES: like clip distances but per-primitive: a primitive whose
  // every vertex has all gl_CullDistance[i] < 0 is fully culled before
  // rasterisation. Useful for cheap frustum-/occlusion-style culling.
  int cull_distances{0};

  // LAYER (RAW_RASTER_PIPELINE): the draw renders into private targets of the
  // consumer's size instead of the consumer, then a resolve pass writes the
  // consumer.
  //   TARGETS     [{ NAME, FORMAT, CLEAR, BLEND | COMPOSITE }]: one per
  //               FRAGMENT_OUTPUTS entry, same names, same order (synthesised
  //               as vec4 outputs when FRAGMENT_OUTPUTS is absent). FORMAT
  //               rgba8 | rgba16f (default) | rgba32f | r8 | rg8 | r16 | rg16 |
  //               r16f | r32f; CLEAR a vec4, default transparent black; BLEND
  //               a PIPELINE_STATE.BLEND value, COMPOSITE a COMPOSITE mode,
  //               default the premultiplied over. Without TARGETS, one rgba16f
  //               target per FRAGMENT_OUTPUTS entry.
  //   DEPTH_TEST  test the draw against the consumer's depth, read-only
  //               (default true).
  //   RESOLVE     { OUTPUT, BLEND | COMPOSITE, DEPTH_WRITE, DEPTH_INPUT }: the
  //               shader's `#if defined(ISF_RESOLVE_PASS)` section runs as a
  //               full-screen pass into the consumer, each target a sampler2D
  //               of its NAME, DEPTH_INPUT (a name) the consumer's depth,
  //               writing OUTPUT (default isf_FragColor) and, with DEPTH_WRITE,
  //               gl_FragDepth through the consumer's depth test. Without
  //               RESOLVE the first target is composited with COMPOSITE.
  // Needs no OUTPUTS, SINGLE execution, no MULTIVIEW.
  layer_state layer;

  // QUEUE: "opaque" | "transparent". Transparent sources draw after the opaque
  // ones into an input they share.
  render_queue queue{render_queue::unspecified};

  // DEPTH_LAYOUT: conservative-depth qualifier on gl_FragDepth. Allowed:
  //   "any"        — driver default (no guarantee, disables early-Z when
  //                  gl_FragDepth is written).
  //   "greater"    — promise the value written is >= the value rasterisation
  //                  would have produced. Lets the HW keep early-Z reject
  //                  for fragments already deeper than the depth buffer.
  //   "less"       — symmetric promise in the other direction.
  //   "unchanged"  — promise the written value equals the rasterised value
  //                  (mostly for documentation; same fast path as "greater"
  //                   on hardware where reverse-Z applies).
  // Empty = no qualifier emitted.
  std::string depth_layout;
};

// A LAYOUT field TYPE split into its base type and its array extents, in
// declaration order: "vec4[2][3]" is {vec4, {2, 3}}, "float[4 * 8]" {float, {32}},
// "uint[]" {uint, {0}}. Each extent is an integer constant expression
// (+ - * / %, parentheses); 0 is a runtime-sized [], -1 one that is not a
// positive integer constant.
struct array_type
{
  std::string base;
  std::vector<int64_t> extents;
};
SCORE_PLUGIN_GFX_EXPORT
array_type parse_array_type(std::string_view type);

// The GLSL accessors of the COLUMNS of geometry `geo`. With an empty `table`
// they take each column's (byte offset, byte stride, format, aligned) from
// the table the engine fills; given those values, 4 per column, they read
// each column at constant offsets, and with `row_words` != 0 read the data
// block as rows of that many 32-bit words. The CSF source holds the first
// form; replacing it with the second, and column_data_block(geo, 0) with
// column_data_block(geo, row_words), specializes the shader to one upstream
// layout.
SCORE_PLUGIN_GFX_EXPORT
std::string column_accessors(
    std::string_view geo, const std::vector<geometry_input::column_request>& columns,
    const std::vector<uint32_t>& table = {}, uint32_t row_words = 0);

// The head of the COLUMNS data block of geometry `geo`: one array of words,
// or rows of `row_words` words.
SCORE_PLUGIN_GFX_EXPORT
std::string column_data_block(std::string_view geo, uint32_t row_words);

// The ALPHA convention of a colour output: the OUTPUTS entry's, else the
// descriptor's, else the mode's default.
SCORE_PLUGIN_GFX_EXPORT
alpha_mode resolve_alpha(
    const descriptor& d, const output_declaration* out = nullptr) noexcept;

// The COMPOSITE of a colour output: the OUTPUTS entry's (or the storage
// image's), else the descriptor's, else over.
SCORE_PLUGIN_GFX_EXPORT
composite_mode resolve_composite(
    const descriptor& d, const output_declaration* out = nullptr) noexcept;
SCORE_PLUGIN_GFX_EXPORT
composite_mode resolve_composite(const descriptor& d, const csf_image_input& img) noexcept;

// A straight output composited with multiply or screen has no exact blend
// factors: the generated code (or the engine's copy) premultiplies it, and it
// is blended as premultiplied.
SCORE_PLUGIN_GFX_EXPORT
bool premultiplied_by_engine(alpha_mode alpha, composite_mode composite) noexcept;

// Whether the shader's DEPTH_COMPARE keeps the greater depth (reverse-Z, the
// default) rather than the smaller one.
SCORE_PLUGIN_GFX_EXPORT
bool depth_nearer_is_greater(const descriptor& d) noexcept;

// Whether the shader draws in the transparent QUEUE.
SCORE_PLUGIN_GFX_EXPORT
bool draws_transparent(const descriptor& d) noexcept;

// Whether a raw raster renders into the faces of a cube OUTPUT. Its clip-space
// y is then negated on every backend whose clip space is not y-up, so that the
// faces land in the order of the GL cube-map face table.
SCORE_PLUGIN_GFX_EXPORT
bool renders_cube_faces(const descriptor& d) noexcept;

// Whether a raw raster draws points as screen-aligned quads on the HLSL
// target. Direct3D has no point size: a point is one pixel whatever the shader
// writes to gl_PointSize. For a declared PIPELINE_STATE TOPOLOGY "points" the
// generated HLSL vertex stage therefore expands each point into a quad of
// gl_PointSize pixels -- six vertices per instance, one instance per point --
// and hands gl_PointCoord to the fragment stage through a varying. The
// renderer must draw such a pipeline that way on D3D11 / D3D12.
SCORE_PLUGIN_GFX_EXPORT
bool raw_raster_point_quads(const descriptor& d) noexcept;

// Whether a pipeline state declares BLEND or BLEND_PER_ATTACHMENT.
SCORE_PLUGIN_GFX_EXPORT
bool declares_blend(const pipeline_state& s) noexcept;

//! Whether the passes of a fragment shader each draw one LAYER of its only
//! OUTPUT, a texture array.
bool passes_draw_layers(const descriptor& d) noexcept;

// Whether an input samples the engine's premultiplied render target (a 2D
// image or texture input fed by cables), rather than a producer's texture
// bound as is (3D, array, STATIC, cubemap, audio). IMG_PIXEL, IMG_NORM_PIXEL,
// IMG_THIS_PIXEL and IMG_THIS_NORM_PIXEL unpremultiply such inputs.
SCORE_PLUGIN_GFX_EXPORT
bool is_premultiplied_render_target(const input& in) noexcept;

class SCORE_PLUGIN_GFX_EXPORT parser
{
  std::string m_sourceVertex;
  std::string m_sourceFragment;
  std::string m_source_geometry_filter;
  int m_version{450};

  std::string m_vertex;
  std::string m_fragment;
  std::string m_geometry_filter;

  // True when parse_raw_raster_pipeline synthesised the `camera` auxiliary
  // rather than the shader declaring its own. Gates the typed accessors: a
  // hand-written camera block has its own layout and must not be shadowed.
  bool m_injected_camera_aux{false};

  // RAW_RAYTRACE_PIPELINE: the GLSL of m_desc.raytrace.stages, same indices.
  std::vector<std::string> m_raytrace_stages;

  descriptor m_desc;

public:
  enum class ShaderType
  {
    Autodetect,
    ISF,
    ShaderToy,
    GLSLSandBox,
    GeometryFilter,
    VertexShaderArt,
    CSF,
    RawRasterPipeline,
    RawRaytracePipeline,
    RawMeshPipeline
  };
  parser(std::string vert, std::string frag, int glslVersion, ShaderType);
  explicit parser(std::string isf_geom_filter, ShaderType t);

  descriptor data() const;
  descriptor::Mode mode() const;
  std::string vertex() const;
  std::string fragment() const;
  std::string geometry_filter() const;
  std::string compute_shader() const;
  // RAW_RAYTRACE_PIPELINE: one complete GLSL stage per data().raytrace.stages
  // entry, to compile for Vulkan 1.3+ / SPIR-V 1.6 (glslang; QShaderBaker has
  // no ray tracing stage) with raytrace_capability_defines() as preamble.
  const std::vector<std::string>& raytrace_stages() const;
  static std::pair<int, descriptor> parse_isf_header(std::string_view source);
  void parse_shadertoy_json(const std::string& json);

  std::string write_isf() const;

private:
  void parse_isf();
  void parse_raw_raster_pipeline();
  void parse_raw_raytrace_pipeline();
  void parse_shadertoy();
  void parse_glsl_sandbox();
  void parse_geometry_filter();
  void parse_vsa();
  void parse_csf();
};
}
