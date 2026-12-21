#pragma once
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <QByteArray>
#include <QString>

#include <Dataset/Playback.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

/**
 * The columns of a table as GPU data: outputs that are buffers or geometries,
 * each made of fields whose components are columns, in the order and the
 * type chosen.
 *
 * The bytes are packed on a worker from the immutable table and published as
 * an immutable payload; the render thread uploads a payload once and, for an
 * extent that follows the playhead, only moves what it draws.
 */
namespace Dataset
{
struct Stream;

//! A buffer (for a Buffer view, a compute shader), or vertices.
enum class GpuOutputKind : int8_t
{
  Buffer,
  Geometry
};

//! The type of a field's components.
enum class GpuScalar : int8_t
{
  F32,
  F16,
  //! 0..255 over the column's min..max
  UNorm8,
  //! Rounded to the nearest, saturated; a missing cell is 0
  U32,
  I32
};

/**
 * @brief How the fields of a binding are laid out in an element.
 *
 * Std430 and Std140 are what a GLSL struct of these fields reads in a storage
 * or uniform block. Halves and bytes are then packed in 32-bit words, read
 * with unpackHalf2x16 / unpackUnorm4x8. Tight: each field after the other,
 * aligned to 4 bytes, halves and bytes as they are: what vertex attributes
 * read. Custom: Tight, with an element stride of one's own.
 */
enum class GpuPacking : int8_t
{
  Std430,
  Std140,
  Tight,
  Custom
};

//! The rows drawn or held: all of them, those up to the row playing (a trail
//! that grows), a window of rows centred on it, or the rows from the one
//! playing on. Saved as its number: new ones go at the end.
enum class GpuExtent : int8_t
{
  All,
  Trail,
  Window,
  //! Element 0 is the row playing. A buffer keeps its count of elements:
  //! past the last row of the table, they are missing (NaN as a float or
  //! half, 0 otherwise).
  From
};

enum class GpuPrimitive : int8_t
{
  Points,
  Lines,
  LineStrip,
  Triangles
};

enum class GpuSemantic : int8_t
{
  Position,
  Color,
  Normal,
  UV,
  Size,
  Custom
};

//! One component of a field: a column (a float of it when it holds several),
//! the time of the row in seconds from the first row, its index, or a
//! constant.
struct GpuSource
{
  enum Kind : int8_t
  {
    Column,
    Time,
    Index,
    Constant
  } kind{Column};
  //! Column: found as the column selection finds a ColumnRef: by name, the
  //! index choosing among columns of the same name; by index only when the
  //! name is empty. When none is found, the field is left out.
  std::string column;
  int32_t index{-1};
  //! Column: the float of the cell
  int32_t component{};
  //! Constant
  float constant{};

  bool operator==(const GpuSource&) const noexcept = default;
};

//! A field of a buffer, or an attribute of a geometry.
struct GpuField
{
  //! Buffer: the field's name in the GLSL struct. Geometry: the name of a
  //! Custom attribute.
  std::string name;
  //! Geometry
  GpuSemantic semantic{GpuSemantic::Custom};
  //! In order: (a, c, f) is a vec3 of a, c and f. Buffer: any number, more
  //! than 4 is an array; geometry: 1 to 4.
  std::vector<GpuSource> sources;
  GpuScalar type{GpuScalar::F32};
  //! Fields of one binding are interleaved in it; each binding is a plane of
  //! its own (a vertex buffer binding for a geometry).
  int32_t binding{};

  bool operator==(const GpuField&) const noexcept = default;
};

struct GpuOutput
{
  //! Unique in the process, kept for its life: the outlet's id is
  //! ProcessModel::gpuOutletId(key).
  int32_t key{};
  GpuOutputKind kind{};
  //! The outlet's name
  std::string name;
  std::vector<GpuField> fields;
  GpuPacking packing{GpuPacking::Std430};
  //! Custom: bytes per element of each binding, at least what it packs
  int32_t stride{};
  //! Geometry
  GpuPrimitive primitive{GpuPrimitive::Points};
  //! Buffer: All, Window or From
  GpuExtent extent{GpuExtent::All};
  int32_t windowRows{1024};

  bool operator==(const GpuOutput&) const noexcept = default;
};
using GpuOutputs = std::vector<GpuOutput>;

//! At most this many outputs: their outlets have ids of their own.
inline constexpr int maxGpuOutputs = 64;
//! A field's binding, up to this
inline constexpr int maxGpuBindings = 16;
//! Geometry attributes have 1 to 4 components
inline constexpr int maxAttributeComponents = 4;
//! Bounds of what a document can ask for
inline constexpr int maxGpuFields = 256;
inline constexpr int maxFieldSources = 1024;
//! Each plane of an output starts at a multiple of this: the largest
//! minStorageBufferOffsetAlignment in common use, so that a plane can be
//! bound by offset.
inline constexpr int64_t gpuPlaneAlignment = 256;

//! A new output of @p kind: the smallest key free in @p existing, a name of
//! its kind, the packing of its kind (std430 for a buffer, Tight for a
//! geometry), one field without columns.
SCORE_PLUGIN_DATASET_EXPORT
GpuOutput newGpuOutput(GpuOutputKind kind, const GpuOutputs& existing);

//! What a document can hold: at most maxGpuOutputs, keys unique and in
//! range, names short and unique among the outputs, bindings and counts
//! bounded. True when @p o was changed.
SCORE_PLUGIN_DATASET_EXPORT
bool normalizeGpuOutputs(GpuOutputs& o);

//! Bytes of a component of @p t, as it is stored outside std430/std140.
constexpr int scalarBytes(GpuScalar t) noexcept
{
  return t == GpuScalar::F16 ? 2 : t == GpuScalar::UNorm8 ? 1 : 4;
}

SCORE_PLUGIN_DATASET_EXPORT
QString scalarName(GpuScalar t);
//! The name of a geometry attribute's semantic; empty for Custom.
SCORE_PLUGIN_DATASET_EXPORT
QString semanticName(GpuSemantic s);

//! IEEE 754 half, rounded to nearest even. NaN: 0x7e00; out of range: ±inf.
//! On the bits: correct with -ffast-math.
SCORE_PLUGIN_DATASET_EXPORT
uint16_t floatToHalf(float f) noexcept;

//! 0..255 over [min, max], rounded; NaN, or min == max: 0.
SCORE_PLUGIN_DATASET_EXPORT
uint8_t unorm8(float v, float min, float max) noexcept;

//! Rounded to the nearest and saturated; NaN: 0.
SCORE_PLUGIN_DATASET_EXPORT
uint32_t toU32(float v) noexcept;
SCORE_PLUGIN_DATASET_EXPORT
int32_t toI32(float v) noexcept;

/// Resolved against a table ///

//! A component as the packers read it.
struct GpuComponent
{
  GpuSource::Kind kind{GpuSource::Column};
  int32_t column{-1};
  int32_t component{};
  float constant{};
  //! UNorm8: the range mapped to 0..255
  float min{}, max{1.f};
  bool operator==(const GpuComponent&) const noexcept = default;
};

//! A field whose components were all found, placed in its binding.
struct ResolvedField
{
  //! Its index in GpuOutput::fields
  int32_t field{};
  std::string name;
  GpuSemantic semantic{};
  GpuScalar type{};
  std::vector<GpuComponent> components;
  //! Index in ResolvedOutput::strides (bindings in increasing order)
  int32_t binding{};
  uint32_t offset{};
  //! Bytes it takes in its element, padding excluded
  uint32_t size{};
  //! From a component to the 32-bit word of the next ones: 16 for an array
  //! in std140, else 4. Components are scalarBytes() apart in a word.
  uint32_t wordStride{4};
  //! Geometry: its ossia::geometry::attribute format
  int format{};
  //! GLSL: "vec3", "uint", "float[6]"…
  std::string glsl;
  bool operator==(const ResolvedField&) const noexcept = default;
};

//! A field left out, and why.
struct DroppedField
{
  int32_t field{};
  QString reason;
  bool operator==(const DroppedField&) const noexcept = default;
};

struct ResolvedOutput
{
  int32_t key{};
  GpuOutputKind kind{};
  std::string name;
  GpuPacking packing{};
  std::vector<ResolvedField> fields;
  //! Element stride of each binding, in increasing order of binding
  ossia::small_vector<uint32_t, 2> strides;
  //! The bindings of the output, as numbered by its fields
  ossia::small_vector<int32_t, 2> bindingNumbers;
  //! The Custom stride asked for was smaller than what a binding packs
  bool strideRaised{};
  GpuPrimitive primitive{};
  GpuExtent extent{};
  int64_t windowRows{};
  std::vector<DroppedField> dropped;

  bool empty() const noexcept { return fields.empty(); }
  bool operator==(const ResolvedOutput&) const noexcept = default;
};

/// Packing ///

//! Rows of a table to pack: those of a table in memory, or the cells of a
//! chunk of a streamed one.
struct PackRows
{
  const std::vector<ColumnInfo>* columns{};
  //! Its row 0 is row `cellsFirst` of the whole table
  const Table* cells{};
  int64_t cellsFirst{};
  //! Of the whole table; empty: rows spaced by 1 / rate
  std::span<const int64_t> time;
  double rate{1.};
  int64_t totalRows{};

  static PackRows of(const Table& t) noexcept
  {
    return {&t.columns, &t, 0, t.time.get(), t.rate, t.rows};
  }
  //! Seconds from the first row
  double seconds(int64_t row) const noexcept
  {
    if(time.empty())
      return rate > 0. ? double(row) / rate : 0.;
    // Dates far apart: their distance may not be an int64
    int64_t d{};
    if(Playback::subOverflows(time[row], time[0], d))
      return (double(time[row]) - double(time[0])) * 1e-9;
    return double(d) * 1e-9;
  }
};

/**
 * @brief @p o against the columns of @p table, laid out.
 *
 * Each field's sources are found, else the field is left out (DroppedField),
 * and the others are placed: per binding, offsets and stride as the packing
 * says. A geometry field of more than 4 components is left out. No row is
 * read.
 */
SCORE_PLUGIN_DATASET_EXPORT
ResolvedOutput resolveOutput(const GpuOutput& o, const PackRows& table);

//! The layout in words: per binding its stride, each field's offset, size
//! and type; for a buffer the GLSL struct of each binding.
SCORE_PLUGIN_DATASET_EXPORT
QString layoutText(const ResolvedOutput& o);
//! The GLSL struct of binding @p b of a buffer
SCORE_PLUGIN_DATASET_EXPORT
std::string glslStruct(const ResolvedOutput& o, int b);

//! The most bytes an output packs: what a GPU binds of a storage buffer
//! (Vulkan's maxStorageBufferRange is 32-bit).
inline constexpr int64_t maxGpuPackBytes = int64_t(1) << 32;

//! The offset of each plane in a buffer of @p elements per binding: each
//! after the one before, at a multiple of gpuPlaneAlignment. Returns the
//! bytes of the whole buffer; -1 when they do not fit an int64.
SCORE_PLUGIN_DATASET_EXPORT
int64_t planeOffsets(
    std::span<const uint32_t> strides, int64_t elements, std::span<int64_t> offsets) noexcept;

//! What the render thread uploads of an output. Immutable once published.
struct PackedOutput
{
  GpuOutputKind kind{};
  //! Given by the feeder: two packs of an output never have the same
  uint64_t serial{};
  //! Each binding's plane at planes[b].offset
  QByteArray bytes;
  struct Plane
  {
    uint32_t stride{};
    int64_t offset{};
  };
  ossia::small_vector<Plane, 2> planes;
  //! The rows held: [firstRow, firstRow + rows)
  int64_t firstRow{};
  int64_t rows{};
  //! Elements of each plane: the rows of a buffer, the vertices of a geometry.
  //! A From buffer that holds the last row of the table has min(windowRows,
  //! rows) missing elements after its rows: what it holds past the end.
  int64_t elements{};
  GpuExtent extent{};
  int64_t windowRows{};

  /// Geometry ///
  struct Attribute
  {
    GpuSemantic semantic{};
    std::string name;
    //! ossia::geometry::attribute format
    int format{};
    uint32_t offset{};
    int binding{};
    int components{};
  };
  std::vector<Attribute> attributes;
  GpuPrimitive primitive{};
  //! rows + 1: the vertices of the primitives that end before row
  //! firstRow + r. A row missing a value has no vertex.
  std::vector<uint32_t> rowVertex;
  //! LineStrip: [first vertex, end) of each run of rows without a missing
  //! one, where the strip is broken.
  std::vector<std::pair<uint32_t, uint32_t>> runs;
  //! Of the position as a shader reads it (0..1 for bytes), over its finite
  //! values; 0 on an axis without any
  float boundsMin[3]{};
  float boundsMax[3]{};

  int64_t vertexCount() const noexcept { return rowVertex.empty() ? 0 : rowVertex.back(); }
};
using PackedOutputPtr = std::shared_ptr<const PackedOutput>;

//! Rows a primitive takes: 2 for lines, 3 for triangles, else 1.
constexpr int primitiveRows(GpuPrimitive p) noexcept
{
  return p == GpuPrimitive::Lines ? 2 : p == GpuPrimitive::Triangles ? 3 : 1;
}

/**
 * @brief Rows [first, first + count) of @p rows packed as @p o says.
 *
 * A buffer holds every row; a missing cell is NaN as a float or half, 0
 * otherwise. A geometry has no vertex for a row with a missing value in a
 * column of a field: points skip it, a line strip breaks there, lines and
 * triangles drop the primitive it is in. Primitives are rows (2k, 2k+1) and
 * (3k, 3k+1, 3k+2) of the whole table: @p first is rounded down to a
 * primitive's first row.
 */
SCORE_PLUGIN_DATASET_EXPORT
PackedOutput
packOutput(const PackRows& rows, int64_t first, int64_t count, const ResolvedOutput& o);

//! The rows of the table an extent holds at @p playhead: [first, end).
//! Before any row has played (-1): All, the window at the start, no trail,
//! From the first row. From: windowRows rows from the playhead, fewer at the
//! end of the table; 0 rows: up to the end.
struct RowSpan
{
  int64_t first{};
  int64_t end{};
  bool operator==(const RowSpan&) const noexcept = default;
};
SCORE_PLUGIN_DATASET_EXPORT
RowSpan extentRows(GpuExtent e, int64_t playhead, int64_t windowRows, int64_t totalRows) noexcept;

//! What a geometry draws: vertices [first, first + count), or, for a line
//! strip broken in the span, one draw per run.
struct DrawRange
{
  uint32_t first{};
  uint32_t count{};
  ossia::small_vector<std::pair<uint32_t, uint32_t>, 4> runs;
  bool operator==(const DrawRange&) const noexcept = default;
};
SCORE_PLUGIN_DATASET_EXPORT
DrawRange drawRange(const PackedOutput& g, RowSpan rows) noexcept;
//! Into @p out, whose storage is reused: what the render thread calls each
//! frame. Finds the runs of a strip by binary search.
SCORE_PLUGIN_DATASET_EXPORT
void drawRange(const PackedOutput& g, RowSpan rows, DrawRange& out) noexcept;

/// From the GUI to the render thread ///

//! What the render thread uploads. Immutable once published.
struct GpuPayload
{
  uint64_t version{};
  int64_t tableRows{};
  //! One per GPU outlet, in their order; null: nothing to pack
  std::vector<PackedOutputPtr> outputs;
};
using GpuPayloadPtr = std::shared_ptr<const GpuPayload>;

/**
 * @brief Shared by the GUI, the audio thread and the render thread.
 *
 * - payload: produced by the GUI thread when a worker has packed it,
 *   consumed by the gfx thread once per graph update. The previous payload
 *   goes back into the buffer and is freed by the next produce, on the GUI
 *   thread.
 * - playhead: the row playing, written by the audio thread each tick; the
 *   newest wins.
 * - the counters, for the tests: uploads done by the render thread.
 */
struct SCORE_PLUGIN_DATASET_EXPORT GpuFeed
{
  ossia::triple_buffer<GpuPayloadPtr> payload;
  std::atomic<int64_t> playhead{-1};

  std::atomic<int64_t> bufferUploads{};
  std::atomic<int64_t> bufferWindowUploads{};
  std::atomic<int64_t> geometryUploads{};
  std::atomic<int64_t> geometryRanges{};

  //! GUI thread
  void publish(GpuPayloadPtr p) noexcept { payload.produce(std::move(p)); }
};

/**
 * @brief The rows that a payload of a streamed table holds for an extent at
 * the playhead: the window or trail with as many rows again on each side, so
 * that a payload lasts while the playhead moves. Aligned to 6 rows (a
 * primitive of lines or triangles).
 */
SCORE_PLUGIN_DATASET_EXPORT
RowSpan streamCoverage(GpuExtent e, int64_t playhead, int64_t windowRows, int64_t totalRows) noexcept;

//! Packs a payload of @p rows: the cells of rows [first, end) of the table,
//! for each output of @p outputs (null for an empty one).
SCORE_PLUGIN_DATASET_EXPORT
GpuPayload
packPayload(const PackRows& rows, RowSpan cells, std::span<const ResolvedOutput> outputs);

//! The largest window of a streamed table, in rows.
inline constexpr int64_t maxStreamWindowRows = 1 << 20;

//! Why "All" cannot be chosen for a streamed table.
SCORE_PLUGIN_DATASET_EXPORT
QString streamedExtentText();
}
