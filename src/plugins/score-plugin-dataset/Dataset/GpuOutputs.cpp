#include "GpuOutputs.hpp"

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/math/safe_math.hpp>

#include <QObject>

#include <Dataset/Reader.hpp>
#include <Dataset/Readers/Columnar.hpp>

#include <algorithm>
#include <bit>
#include <stdexcept>
#include <cctype>
#include <cmath>
#include <cstring>

namespace Dataset
{
uint16_t floatToHalf(float f) noexcept
{
  const uint32_t x = std::bit_cast<uint32_t>(f);
  const uint32_t sign = (x >> 16) & 0x8000u;
  const uint32_t a = x & 0x7fffffffu;
  if(a > 0x7f800000u)
    return 0x7e00u;
  // 65520 and above round to infinity
  if(a >= 0x477ff000u)
    return uint16_t(sign | 0x7c00u);
  if(a < 0x38800000u)
  {
    // Below 2^-25 (and 2^-25 itself, a tie to the even 0): zero
    if(a <= 0x33000000u)
      return uint16_t(sign);
    // A subnormal half: the mantissa with its implicit bit, in units of 2^-24
    const uint32_t e = a >> 23;
    const uint32_t m = (a & 0x7fffffu) | 0x800000u;
    const uint32_t shift = 126u - e;
    uint32_t h = m >> shift;
    const uint32_t rem = m & ((1u << shift) - 1u);
    const uint32_t half = 1u << (shift - 1u);
    if(rem > half || (rem == half && (h & 1u)))
      h++;
    return uint16_t(sign | h);
  }
  uint32_t h = (a >> 13) - (112u << 10);
  const uint32_t rem = a & 0x1fffu;
  if(rem > 0x1000u || (rem == 0x1000u && (h & 1u)))
    h++;
  return uint16_t(sign | h);
}

uint8_t unorm8(float v, float min, float max) noexcept
{
  if(ossia::safe_isnan(v) || !(max > min))
    return 0;
  const double t = std::clamp((double(v) - min) / (double(max) - min), 0., 1.);
  // An infinite range
  if(ossia::safe_isnan(t))
    return 0;
  return uint8_t(std::lround(t * 255.));
}

uint32_t toU32(float v) noexcept
{
  if(ossia::safe_isnan(v))
    return 0;
  if(ossia::safe_isinf(v))
    return v > 0.f ? UINT32_MAX : 0;
  const double r = std::clamp(std::nearbyint(double(v)), 0., double(UINT32_MAX));
  return uint32_t(r);
}

int32_t toI32(float v) noexcept
{
  if(ossia::safe_isnan(v))
    return 0;
  if(ossia::safe_isinf(v))
    return v > 0.f ? INT32_MAX : INT32_MIN;
  const double r
      = std::clamp(std::nearbyint(double(v)), double(INT32_MIN), double(INT32_MAX));
  return int32_t(r);
}

QString scalarName(GpuScalar t)
{
  switch(t)
  {
    case GpuScalar::F32:
      return QObject::tr("f32");
    case GpuScalar::F16:
      return QObject::tr("f16");
    case GpuScalar::UNorm8:
      return QObject::tr("unorm8");
    case GpuScalar::U32:
      return QObject::tr("u32");
    case GpuScalar::I32:
      return QObject::tr("i32");
  }
  return {};
}

namespace
{
std::string defaultName(GpuOutputKind k)
{
  return k == GpuOutputKind::Buffer ? "Buffer" : "Geometry";
}

template <typename E>
E bounded(E v, E last, E fallback) noexcept
{
  return int(v) >= 0 && int(v) <= int(last) ? v : fallback;
}
}

GpuOutput newGpuOutput(GpuOutputKind kind, const GpuOutputs& existing)
{
  GpuOutput o;
  o.kind = kind;
  // The smallest key free: ids stay those of the outputs there
  for(int k = 0; k < maxGpuOutputs; k++)
    if(std::ranges::none_of(existing, [k](const GpuOutput& e) { return e.key == k; }))
    {
      o.key = k;
      break;
    }
  o.name = defaultName(kind);
  for(int n = 2; std::ranges::any_of(
          existing, [&](const GpuOutput& e) { return e.name == o.name; });
      n++)
    o.name = defaultName(kind) + "_" + std::to_string(n);
  GpuField f;
  if(kind == GpuOutputKind::Buffer)
  {
    o.packing = GpuPacking::Std430;
    f.name = "field0";
  }
  else
  {
    o.packing = GpuPacking::Tight;
    f.name = "position";
    f.semantic = GpuSemantic::Position;
  }
  o.fields.push_back(std::move(f));
  return o;
}

bool normalizeGpuOutputs(GpuOutputs& outs)
{
  const auto before = outs;
  if(std::ssize(outs) > maxGpuOutputs)
    outs.resize(maxGpuOutputs);
  std::vector<bool> used(maxGpuOutputs);
  ossia::hash_set<std::string> names;
  names.reserve(outs.size());
  // Keys taken first by those that have a valid one, in order
  std::vector<bool> keep(outs.size());
  for(std::size_t i = 0; i < outs.size(); i++)
  {
    const int k = outs[i].key;
    if(k >= 0 && k < maxGpuOutputs && !used[k])
    {
      used[k] = true;
      keep[i] = true;
    }
  }
  for(std::size_t i = 0; i < outs.size(); i++)
  {
    auto& o = outs[i];
    if(!keep[i])
    {
      for(int k = 0; k < maxGpuOutputs; k++)
        if(!used[k])
        {
          used[k] = true;
          o.key = k;
          break;
        }
    }
    o.kind = bounded(o.kind, GpuOutputKind::Geometry, GpuOutputKind::Buffer);
    o.packing = bounded(o.packing, GpuPacking::Custom, GpuPacking::Std430);
    o.primitive = bounded(o.primitive, GpuPrimitive::Triangles, GpuPrimitive::Points);
    o.extent = bounded(o.extent, GpuExtent::From, GpuExtent::All);
    o.windowRows = std::clamp<int32_t>(o.windowRows, 0, 1 << 30);
    o.stride = std::clamp<int32_t>(o.stride, 0, 1 << 16);
    std::string name
        = o.name.empty() ? defaultName(o.kind) : sanitizeColumnName(o.name, i);
    if(names.contains(name))
    {
      for(int n = 2;; n++)
      {
        auto other = name + "_" + std::to_string(n);
        if(!names.contains(other))
        {
          name = std::move(other);
          break;
        }
      }
    }
    names.insert(name);
    o.name = std::move(name);
    if(std::ssize(o.fields) > maxGpuFields)
      o.fields.resize(maxGpuFields);
    for(auto& f : o.fields)
    {
      f.binding = std::clamp<int32_t>(f.binding, 0, maxGpuBindings - 1);
      f.type = bounded(f.type, GpuScalar::I32, GpuScalar::F32);
      f.semantic = bounded(f.semantic, GpuSemantic::Custom, GpuSemantic::Custom);
      if(std::ssize(f.sources) > maxFieldSources)
        f.sources.resize(maxFieldSources);
      for(auto& s : f.sources)
      {
        s.kind = bounded(s.kind, GpuSource::Constant, GpuSource::Constant);
        s.index = std::max(-1, s.index);
        s.component = std::max(0, s.component);
      }
    }
  }
  return outs != before;
}

namespace
{
int findColumn(const GpuSource& s, std::span<const ColumnInfo> cols) noexcept
{
  const int n = std::ssize(cols);
  if(s.column.empty())
    return s.index >= 0 && s.index < n ? s.index : -1;
  if(s.index >= 0 && s.index < n && cols[s.index].name == s.column)
    return s.index;
  for(int c = 0; c < n; c++)
    if(cols[c].name == s.column)
      return c;
  return -1;
}

double lastSeconds(const PackRows& t) noexcept
{
  return t.totalRows > 0 ? t.seconds(t.totalRows - 1) : 0.;
}

constexpr int64_t alignUp(int64_t v, int64_t a) noexcept
{
  return (v + a - 1) / a * a;
}

//! Components of @p t in a 32-bit word
constexpr int perWord(GpuScalar t) noexcept
{
  return 4 / scalarBytes(t);
}

const char* glslScalar(GpuScalar t) noexcept
{
  switch(t)
  {
    case GpuScalar::F32:
      return "float";
    case GpuScalar::I32:
      return "int";
    default:
      return "uint";
  }
}
const char* glslVector(GpuScalar t) noexcept
{
  switch(t)
  {
    case GpuScalar::F32:
      return "vec";
    case GpuScalar::I32:
      return "ivec";
    default:
      return "uvec";
  }
}

//! The ossia::geometry::attribute format of n components of t; a byte
//! triple is held in four bytes.
int attributeFormat(GpuScalar t, int n) noexcept
{
  using A = ossia::geometry::attribute;
  switch(t)
  {
    case GpuScalar::F32:
      return n == 4 ? A::float4 : n == 3 ? A::float3 : n == 2 ? A::float2 : A::float1;
    case GpuScalar::F16:
      return n == 4 ? A::half4 : n == 3 ? A::half3 : n == 2 ? A::half2 : A::half1;
    case GpuScalar::UNorm8:
      return n >= 3 ? A::unormbyte4 : n == 2 ? A::unormbyte2 : A::unormbyte1;
    case GpuScalar::U32:
      return n == 4 ? A::uint4 : n == 3 ? A::uint3 : n == 2 ? A::uint2 : A::uint1;
    case GpuScalar::I32:
      return n == 4 ? A::sint4 : n == 3 ? A::sint3 : n == 2 ? A::sint2 : A::sint1;
  }
  return A::float4;
}

//! Places @p f in the element whose bytes so far are @p cursor; returns the
//! alignment it needs.
uint32_t place(ResolvedField& f, GpuPacking packing, GpuOutputKind kind, uint32_t& cursor)
{
  const int n = int(f.components.size());
  const int sb = scalarBytes(f.type);
  if(packing == GpuPacking::Std430 || packing == GpuPacking::Std140)
  {
    // In 32-bit words: halves two by two, bytes four by four
    const int words = (n + perWord(f.type) - 1) / perWord(f.type);
    uint32_t align{}, size{};
    if(words <= 4)
    {
      align = words == 1 ? 4 : words == 2 ? 8 : 16;
      size = uint32_t(words) * 4;
      f.wordStride = 4;
      f.glsl = words == 1 ? glslScalar(f.type)
                          : glslVector(f.type) + std::to_string(words);
    }
    else
    {
      // An array of scalars: 16 bytes per element in std140
      const uint32_t es = packing == GpuPacking::Std140 ? 16 : 4;
      align = packing == GpuPacking::Std140 ? 16 : 4;
      size = uint32_t(words) * es;
      f.wordStride = es;
      f.glsl = std::string{glslScalar(f.type)} + "[" + std::to_string(words) + "]";
    }
    f.offset = uint32_t(alignUp(cursor, align));
    f.size = size;
    cursor = f.offset + size;
    if(kind == GpuOutputKind::Geometry)
      f.format = attributeFormat(f.type, n);
    return align;
  }
  // Tight, Custom: as they are, each field aligned to 4 bytes
  int stored = n;
  if(kind == GpuOutputKind::Geometry)
  {
    f.format = attributeFormat(f.type, n);
    if(f.type == GpuScalar::UNorm8 && n == 3)
      stored = 4;
  }
  f.wordStride = 4;
  f.offset = uint32_t(alignUp(cursor, 4));
  f.size = uint32_t(stored * sb);
  cursor = f.offset + f.size;
  if(sb == 4)
    f.glsl = n == 1   ? std::string{glslScalar(f.type)}
             : n <= 4 ? glslVector(f.type) + std::to_string(n)
                      : std::string{glslScalar(f.type)} + "[" + std::to_string(n) + "]";
  else
  {
    // Halves and bytes, as the 32-bit words they fill
    const int words = (int(f.size) + 3) / 4;
    f.glsl = words == 1   ? std::string{"uint"}
             : words <= 4 ? "uvec" + std::to_string(words)
                          : "uint[" + std::to_string(words) + "]";
  }
  return 4;
}
}

ResolvedOutput resolveOutput(const GpuOutput& o, const PackRows& table)
{
  ResolvedOutput r;
  r.key = o.key;
  r.kind = o.kind;
  r.name = o.name;
  r.packing = o.packing;
  r.primitive = o.primitive;
  r.extent = o.kind == GpuOutputKind::Buffer && o.extent == GpuExtent::Trail
                 ? GpuExtent::Window
                 : o.extent;
  r.windowRows = o.kind == GpuOutputKind::Buffer ? std::max<int64_t>(1, o.windowRows)
                                                 : std::max<int64_t>(0, o.windowRows);
  const std::span<const ColumnInfo> cols
      = table.columns ? std::span<const ColumnInfo>{*table.columns}
                      : std::span<const ColumnInfo>{};

  r.fields.reserve(o.fields.size());
  for(int i = 0; i < std::ssize(o.fields); i++)
  {
    const auto& f = o.fields[i];
    if(f.sources.empty())
    {
      r.dropped.push_back({i, QObject::tr("No column chosen")});
      continue;
    }
    if(o.kind == GpuOutputKind::Geometry && std::ssize(f.sources) > maxAttributeComponents)
    {
      r.dropped.push_back(
          {i, QObject::tr("A vertex attribute has 1 to 4 components, not %1")
                  .arg(f.sources.size())});
      continue;
    }
    ResolvedField rf;
    rf.field = i;
    rf.name = f.name;
    rf.semantic = f.semantic;
    rf.type = f.type;
    rf.binding = std::clamp(f.binding, 0, maxGpuBindings - 1);
    rf.components.reserve(f.sources.size());
    QString missing;
    for(const auto& s : f.sources)
    {
      GpuComponent c;
      c.kind = s.kind;
      switch(s.kind)
      {
        case GpuSource::Column: {
          const int col = findColumn(s, cols);
          if(col < 0)
            missing = QObject::tr("The column %1 is not in the table")
                          .arg(QString::fromStdString(
                              s.column.empty() ? std::to_string(s.index + 1) : s.column));
          else if(cols[col].storage != Storage::Numeric)
            missing = QObject::tr("The column %1 does not hold numbers")
                          .arg(QString::fromStdString(cols[col].name));
          else if(s.component < 0 || s.component >= int(cols[col].width))
            missing = QObject::tr("The column %1 has %2 values, not %3")
                          .arg(QString::fromStdString(cols[col].name))
                          .arg(cols[col].width)
                          .arg(s.component + 1);
          else
          {
            c.column = col;
            c.component = s.component;
            c.min = cols[col].min;
            c.max = cols[col].max;
          }
          break;
        }
        case GpuSource::Time:
          c.min = 0.f;
          c.max = float(lastSeconds(table));
          break;
        case GpuSource::Index:
          c.min = 0.f;
          c.max = float(std::max<int64_t>(0, table.totalRows - 1));
          break;
        case GpuSource::Constant:
          c.constant = s.constant;
          c.min = 0.f;
          c.max = 1.f;
          break;
      }
      if(!missing.isEmpty())
        break;
      rf.components.push_back(c);
    }
    if(!missing.isEmpty())
    {
      r.dropped.push_back({i, missing});
      continue;
    }
    r.fields.push_back(std::move(rf));
  }

  // The bindings used, in increasing order, then each one's layout
  for(const auto& f : r.fields)
    if(std::ranges::find(r.bindingNumbers, f.binding) == r.bindingNumbers.end())
      r.bindingNumbers.push_back(f.binding);
  std::ranges::sort(r.bindingNumbers);
  for(int b = 0; b < std::ssize(r.bindingNumbers); b++)
  {
    uint32_t cursor = 0;
    uint32_t align = o.packing == GpuPacking::Std140 ? 16 : 4;
    for(auto& f : r.fields)
    {
      if(f.binding != r.bindingNumbers[b])
        continue;
      align = std::max(align, place(f, o.packing, o.kind, cursor));
    }
    uint32_t stride = uint32_t(alignUp(cursor, align));
    if(o.packing == GpuPacking::Custom && o.stride > 0)
    {
      const auto custom = uint32_t(alignUp(o.stride, 4));
      if(custom < stride)
        r.strideRaised = true;
      stride = std::max(stride, custom);
    }
    r.strides.push_back(stride);
  }
  for(auto& f : r.fields)
    f.binding = int32_t(std::ranges::find(r.bindingNumbers, f.binding) - r.bindingNumbers.begin());
  return r;
}

namespace
{
std::string identifier(std::string_view name, int index)
{
  std::string out;
  for(char c : name)
  {
    const auto u = static_cast<unsigned char>(c);
    out.push_back(std::isalnum(u) || c == '_' ? c : '_');
  }
  if(out.empty())
    out = "field" + std::to_string(index);
  else if(std::isdigit(static_cast<unsigned char>(out.front())))
    out.insert(out.begin(), 'f');
  return out;
}
}

QString semanticName(GpuSemantic s)
{
  switch(s)
  {
    case GpuSemantic::Position:
      return QObject::tr("position");
    case GpuSemantic::Color:
      return QObject::tr("color");
    case GpuSemantic::Normal:
      return QObject::tr("normal");
    case GpuSemantic::UV:
      return QObject::tr("uv");
    case GpuSemantic::Size:
      return QObject::tr("size");
    case GpuSemantic::Custom:
      break;
  }
  return {};
}

std::string glslStruct(const ResolvedOutput& o, int b)
{
  if(b < 0 || b >= std::ssize(o.strides))
    return {};
  std::string s = "struct "
                  + identifier(o.name, 0)
                  + (o.strides.size() > 1 ? "_" + std::to_string(o.bindingNumbers[b]) : "")
                  + " {";
  uint32_t cursor = 0;
  int pad = 0;
  for(const auto& f : o.fields)
  {
    if(f.binding != b)
      continue;
    // Tight and Custom place what std430 would not: the struct says it
    while(cursor < f.offset)
    {
      s += " uint pad" + std::to_string(pad++) + ";";
      cursor += 4;
    }
    const auto bracket = f.glsl.find('[');
    if(bracket == std::string::npos)
      s += " " + f.glsl + " " + identifier(f.name, f.field) + ";";
    else
      s += " " + f.glsl.substr(0, bracket) + " " + identifier(f.name, f.field)
           + f.glsl.substr(bracket) + ";";
    cursor = f.offset + f.size;
  }
  s += " };  // " + std::to_string(o.strides[b]) + " bytes";
  return s;
}

QString layoutText(const ResolvedOutput& o)
{
  // Field lines indented by a tab: the editor shows them one level in
  QStringList lines;
  for(int b = 0; b < std::ssize(o.strides); b++)
  {
    QString head = QObject::tr("Binding %1: %2 bytes per element")
                       .arg(o.bindingNumbers[b])
                       .arg(o.strides[b]);
    if(b > 0)
      head += QObject::tr(", aligned to %1 bytes").arg(gpuPlaneAlignment);
    lines.push_back(head);
    for(const auto& f : o.fields)
    {
      if(f.binding != b)
        continue;
      QString name = QString::fromStdString(f.name);
      if(o.kind == GpuOutputKind::Geometry && f.semantic != GpuSemantic::Custom)
        name = semanticName(f.semantic);
      QString type = QString::fromStdString(f.glsl);
      if(f.type == GpuScalar::F16 || f.type == GpuScalar::UNorm8)
        type += QStringLiteral(" (%1 x %2)").arg(f.components.size()).arg(scalarName(f.type));
      lines.push_back(QObject::tr("\t%1: %2, offset %3, %4 bytes")
                          .arg(name, type)
                          .arg(f.offset)
                          .arg(f.size));
    }
    // Tight and Custom do not follow the alignment of a GLSL block: a
    // shader reads them by index
    if(o.kind == GpuOutputKind::Buffer
       && (o.packing == GpuPacking::Std430 || o.packing == GpuPacking::Std140))
      lines.push_back(QStringLiteral("\t") + QString::fromStdString(glslStruct(o, b)));
  }
  if(o.strideRaised)
    lines.push_back(QObject::tr("Stride raised to fit the fields"));
  if(lines.isEmpty())
    lines.push_back(QObject::tr("No field has columns"));
  return lines.join('\n');
}

int64_t planeOffsets(
    std::span<const uint32_t> strides, int64_t elements, std::span<int64_t> offsets) noexcept
{
  int64_t end = 0;
  for(std::size_t b = 0; b < strides.size(); b++)
  {
    int64_t at = 0, size = 0;
    if(b > 0 && detail::add_overflow(end, gpuPlaneAlignment - 1, &at))
      return -1;
    at = b == 0 ? 0 : at / gpuPlaneAlignment * gpuPlaneAlignment;
    if(elements < 0 || detail::mul_overflow(elements, int64_t(strides[b]), &size)
       || detail::add_overflow(at, size, &end))
      return -1;
    if(b < offsets.size())
      offsets[b] = at;
  }
  return end;
}

namespace
{
//! Reads a component of each row: chosen once, not per value
struct ComponentReader
{
  GpuSource::Kind kind{};
  const float* base{};
  //! A column of exact integers (Table::exactBlocks): read by integer fields
  const int64_t* exact{};
  int64_t width{};
  float constant{};

  float operator()(const PackRows& t, int64_t row) const noexcept
  {
    switch(kind)
    {
      case GpuSource::Column:
        return base[(row - t.cellsFirst) * width];
      case GpuSource::Time:
        return float(t.seconds(row));
      case GpuSource::Index:
        return float(row);
      case GpuSource::Constant:
        return constant;
    }
    return 0.f;
  }
};

ComponentReader readerOf(const PackRows& t, const GpuComponent& c) noexcept
{
  ComponentReader r{c.kind, nullptr, nullptr, 0, c.constant};
  if(c.kind == GpuSource::Column)
  {
    const auto& col = (*t.columns)[c.column];
    r.base = t.cells->numericBlocks[col.offset].data() + c.component;
    r.width = col.width;
    if(col.exact >= 0 && std::size_t(col.exact) < t.cells->exactBlocks.size())
      r.exact = t.cells->exactBlocks[col.exact].data();
  }
  return r;
}

//! Where component k of a field is in its element
uint32_t componentOffset(const ResolvedField& f, int k) noexcept
{
  const int pw = perWord(f.type);
  return f.offset + uint32_t(k / pw) * f.wordStride + uint32_t(k % pw) * scalarBytes(f.type);
}

void writeScalar(char* dst, float v, GpuScalar t, float min, float max) noexcept
{
  switch(t)
  {
    case GpuScalar::F32:
      std::memcpy(dst, &v, 4);
      break;
    case GpuScalar::F16: {
      const uint16_t h = floatToHalf(v);
      std::memcpy(dst, &h, 2);
      break;
    }
    case GpuScalar::UNorm8:
      *reinterpret_cast<uint8_t*>(dst) = unorm8(v, min, max);
      break;
    case GpuScalar::U32: {
      const uint32_t u = toU32(v);
      std::memcpy(dst, &u, 4);
      break;
    }
    case GpuScalar::I32: {
      const int32_t i = toI32(v);
      std::memcpy(dst, &i, 4);
      break;
    }
  }
}

//! An exact integer as an I32 or U32 field holds it: saturated
void writeInteger(char* dst, int64_t v, GpuScalar t) noexcept
{
  if(t == GpuScalar::U32)
  {
    const auto u = uint32_t(std::clamp<int64_t>(v, 0, std::numeric_limits<uint32_t>::max()));
    std::memcpy(dst, &u, 4);
  }
  else
  {
    const auto i = int32_t(std::clamp<int64_t>(
        v, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
    std::memcpy(dst, &i, 4);
  }
}

//! The value a shader reads of what writeScalar() wrote
float decoded(const char* src, GpuScalar t) noexcept
{
  switch(t)
  {
    case GpuScalar::F32: {
      float v;
      std::memcpy(&v, src, 4);
      return v;
    }
    case GpuScalar::F16: {
      uint16_t h;
      std::memcpy(&h, src, 2);
      return detail::halfToFloat(h);
    }
    case GpuScalar::UNorm8:
      return float(*reinterpret_cast<const uint8_t*>(src)) / 255.f;
    case GpuScalar::U32: {
      uint32_t u;
      std::memcpy(&u, src, 4);
      return float(u);
    }
    case GpuScalar::I32: {
      int32_t i;
      std::memcpy(&i, src, 4);
      return float(i);
    }
  }
  return 0.f;
}

//! A field and how its components are read, prepared once per pack
struct FieldPlan
{
  const ResolvedField* field{};
  ossia::small_vector<ComponentReader, 4> readers;
  ossia::small_vector<uint32_t, 4> offsets;
  //! F32 components 0..n-1 of one column, contiguous in the element: one
  //! memcpy per row
  bool copy{};
};

std::vector<FieldPlan> planOf(const PackRows& t, const ResolvedOutput& o)
{
  std::vector<FieldPlan> plans;
  plans.reserve(o.fields.size());
  for(const auto& f : o.fields)
  {
    FieldPlan p;
    p.field = &f;
    const int n = int(f.components.size());
    p.readers.reserve(n);
    p.offsets.reserve(n);
    bool copy = f.type == GpuScalar::F32 && f.wordStride == 4;
    for(int k = 0; k < n; k++)
    {
      const auto& c = f.components[k];
      p.readers.push_back(readerOf(t, c));
      p.offsets.push_back(componentOffset(f, k));
      copy = copy && c.kind == GpuSource::Column && c.column == f.components[0].column
             && c.component == f.components[0].component + k;
    }
    p.copy = copy && n > 0;
    plans.push_back(std::move(p));
  }
  return plans;
}

//! Writes row @p row of field @p p in the element at @p elt
void writeField(const PackRows& t, const FieldPlan& p, int64_t row, char* elt) noexcept
{
  const auto& f = *p.field;
  if(p.copy)
  {
    const float* src = &p.readers[0].base[(row - t.cellsFirst) * p.readers[0].width];
    std::memcpy(elt + f.offset, src, p.readers.size() * 4);
    return;
  }
  const bool integer = f.type == GpuScalar::I32 || f.type == GpuScalar::U32;
  for(std::size_t k = 0; k < p.readers.size(); k++)
  {
    const auto& c = f.components[k];
    const auto& r = p.readers[k];
    // Integers float32 does not hold: their exact value, not its float
    if(integer && r.exact)
      if(const int64_t e = r.exact[row - t.cellsFirst]; e != missingInteger)
      {
        writeInteger(elt + p.offsets[k], e, f.type);
        continue;
      }
    if(integer && r.kind == GpuSource::Index)
    {
      writeInteger(elt + p.offsets[k], row, f.type);
      continue;
    }
    writeScalar(elt + p.offsets[k], r(t, row), f.type, c.min, c.max);
  }
}

//! A field of no row: NaN as a float or half, 0 otherwise (the element is
//! zeroed already). Written as bits, so that -ffast-math cannot fold it.
void writeMissing(const FieldPlan& p, char* elt) noexcept
{
  const auto t = p.field->type;
  if(t != GpuScalar::F32 && t != GpuScalar::F16)
    return;
  for(uint32_t at : p.offsets)
  {
    if(t == GpuScalar::F32)
    {
      const uint32_t nan = 0x7fc00000u;
      std::memcpy(elt + at, &nan, 4);
    }
    else
    {
      const uint16_t nan = 0x7e00u;
      std::memcpy(elt + at, &nan, 2);
    }
  }
}

//! Throws when @p elements of @p o take more than maxGpuPackBytes: nothing
//! is allocated, the feeder reports the message.
int64_t checkedBytes(const ResolvedOutput& o, int64_t elements, std::span<int64_t> offsets)
{
  const int64_t bytes = planeOffsets(o.strides, elements, offsets);
  if(bytes < 0 || bytes > maxGpuPackBytes)
    throw std::length_error(
        QObject::tr("%1 rows of %2 take more than the %3 bytes a GPU buffer holds")
            .arg(elements)
            .arg(QString::fromStdString(o.name))
            .arg(maxGpuPackBytes)
            .toStdString());
  return bytes;
}

void allocate(PackedOutput& out, const ResolvedOutput& o, int64_t elements)
{
  out.elements = elements;
  out.planes.resize(o.strides.size());
  int64_t offsets[maxGpuBindings]{};
  const int64_t bytes = checkedBytes(o, elements, {offsets, o.strides.size()});
  for(std::size_t b = 0; b < o.strides.size(); b++)
    out.planes[b] = {o.strides[b], offsets[b]};
  // Zeroed: padding and the bytes no field writes are 0
  if(bytes > 0)
    out.bytes = QByteArray(qsizetype(bytes), '\0');
}
}

PackedOutput
packOutput(const PackRows& t, int64_t first, int64_t count, const ResolvedOutput& o)
{
  PackedOutput out;
  out.kind = o.kind;
  out.extent = o.extent;
  out.windowRows = o.windowRows;
  out.primitive = o.primitive;
  if(o.empty() || !t.cells)
    return out;
  const auto plans = planOf(t, o);

  if(o.kind == GpuOutputKind::Buffer)
  {
    first = std::clamp<int64_t>(first, 0, t.totalRows);
    count = std::clamp<int64_t>(count, 0, t.totalRows - first);
    out.firstRow = first;
    out.rows = count;
    // From the row playing to past the last one: a window of missing rows
    // after it, uploaded as the rows are
    const int64_t past = o.extent == GpuExtent::From && first + count == t.totalRows
                             ? std::min(o.windowRows, count)
                             : 0;
    allocate(out, o, count + past);
    if(out.bytes.isEmpty())
      return out;
    char* data = out.bytes.data();
    for(const auto& p : plans)
    {
      const auto& plane = out.planes[p.field->binding];
      char* base = data + plane.offset;
      for(int64_t r = 0; r < count; r++)
        writeField(t, p, first + r, base + r * plane.stride);
      for(int64_t r = count; r < count + past; r++)
        writeMissing(p, base + r * plane.stride);
    }
    return out;
  }

  // Geometry
  const int k = primitiveRows(o.primitive);
  const int64_t end = std::clamp<int64_t>(first + count, 0, t.totalRows);
  first = std::clamp<int64_t>(first, 0, end);
  first -= first % k;
  out.firstRow = first;
  out.rows = end - first;
  for(const auto& f : o.fields)
    out.attributes.push_back(
        {f.semantic, f.name, f.format, f.offset, f.binding, int(f.components.size())});

  // At most a vertex per row
  const int64_t rows = out.rows;
  checkedBytes(o, rows, {});
  // The rows that have a value in every column of a field
  std::vector<uint8_t> valid(std::size_t(rows), 1);
  for(const auto& p : plans)
    for(std::size_t c = 0; c < p.readers.size(); c++)
    {
      if(p.readers[c].kind != GpuSource::Column)
        continue;
      for(int64_t r = 0; r < rows; r++)
        if(valid[r] && ossia::safe_isnan(p.readers[c](t, first + r)))
          valid[r] = 0;
    }

  // The rows that make a vertex: valid ones, in a whole primitive of valid
  // rows for lines and triangles
  std::vector<uint8_t> emit(std::size_t(rows), 0);
  out.rowVertex.resize(std::size_t(rows) + 1);
  out.rowVertex[0] = 0;
  for(int64_t r = 0; r < rows; r++)
  {
    uint32_t add = 0;
    if(k == 1)
    {
      add = valid[r];
      emit[r] = valid[r];
    }
    else if((r + 1) % k == 0)
    {
      bool all = true;
      for(int j = 0; j < k; j++)
        all = all && valid[r - j];
      if(all)
      {
        add = k;
        for(int j = 0; j < k; j++)
          emit[r - j] = 1;
      }
    }
    out.rowVertex[r + 1] = out.rowVertex[r] + add;
  }

  const int64_t vertices = out.vertexCount();
  if(o.primitive == GpuPrimitive::LineStrip)
  {
    for(int64_t r = 0; r < rows;)
    {
      if(!valid[r])
      {
        r++;
        continue;
      }
      const uint32_t v0 = out.rowVertex[r];
      while(r < rows && valid[r])
        r++;
      out.runs.push_back({v0, out.rowVertex[r]});
    }
  }

  allocate(out, o, vertices);
  if(vertices <= 0 || out.bytes.isEmpty())
    return out;
  char* data = out.bytes.data();
  // Of the finite positions only, as the shader reads them
  bool bounded[3]{};
  int64_t v = 0;
  for(int64_t r = 0; r < rows; r++)
  {
    if(!emit[r])
      continue;
    for(const auto& p : plans)
    {
      const auto& f = *p.field;
      const auto& plane = out.planes[f.binding];
      char* elt = data + plane.offset + v * plane.stride;
      writeField(t, p, first + r, elt);
      // The fourth byte of a byte triple: opaque for a colour
      if(f.type == GpuScalar::UNorm8 && f.components.size() == 3
         && f.semantic == GpuSemantic::Color)
        *reinterpret_cast<uint8_t*>(elt + p.offsets[2] + 1) = 255;
      if(f.semantic == GpuSemantic::Position)
      {
        for(std::size_t c = 0; c < std::min<std::size_t>(3, p.offsets.size()); c++)
        {
          const float value = decoded(elt + p.offsets[c], f.type);
          if(!ossia::safe_isfinite(value))
            continue;
          out.boundsMin[c] = bounded[c] ? std::min(out.boundsMin[c], value) : value;
          out.boundsMax[c] = bounded[c] ? std::max(out.boundsMax[c], value) : value;
          bounded[c] = true;
        }
      }
    }
    v++;
  }
  return out;
}

RowSpan
extentRows(GpuExtent e, int64_t playhead, int64_t windowRows, int64_t totalRows) noexcept
{
  totalRows = std::max<int64_t>(0, totalRows);
  switch(e)
  {
    case GpuExtent::All:
      return {0, totalRows};
    case GpuExtent::Trail: {
      if(playhead < 0)
        return {0, 0};
      const int64_t end = std::min(playhead + 1, totalRows);
      const int64_t first = windowRows > 0 ? std::max<int64_t>(0, end - windowRows) : 0;
      return {first, end};
    }
    case GpuExtent::Window: {
      if(windowRows <= 0 || windowRows >= totalRows)
        return {0, totalRows};
      const int64_t centre = std::max<int64_t>(0, playhead);
      const int64_t first
          = std::clamp<int64_t>(centre - windowRows / 2, 0, totalRows - windowRows);
      return {first, first + windowRows};
    }
    case GpuExtent::From: {
      const int64_t first = std::clamp<int64_t>(playhead, 0, totalRows);
      const int64_t left = totalRows - first;
      return {first, first + (windowRows > 0 ? std::min(windowRows, left) : left)};
    }
  }
  return {0, totalRows};
}

void drawRange(const PackedOutput& g, RowSpan rows, DrawRange& d) noexcept
{
  d.first = 0;
  d.count = 0;
  d.runs.clear();
  if(g.rowVertex.empty())
    return;
  const int k = primitiveRows(g.primitive);
  int64_t first = std::clamp(rows.first, g.firstRow, g.firstRow + g.rows);
  int64_t end = std::clamp(rows.end, first, g.firstRow + g.rows);
  // Whole primitives only, aligned on the table's rows
  first = (first + k - 1) / k * k;
  end -= end % k;
  if(end <= first)
    return;
  const uint32_t v0 = g.rowVertex[std::size_t(first - g.firstRow)];
  const uint32_t v1 = g.rowVertex[std::size_t(end - g.firstRow)];
  if(g.primitive != GpuPrimitive::LineStrip)
  {
    d.first = v0;
    d.count = v1 - v0;
    return;
  }
  // The runs are in order: from the first that ends after v0
  auto it = std::ranges::partition_point(
      g.runs, [v0](const auto& run) { return run.second <= v0; });
  for(; it != g.runs.end() && it->first < v1; ++it)
  {
    const uint32_t s = std::max(it->first, v0);
    const uint32_t e = std::min(it->second, v1);
    if(e > s)
      d.runs.push_back({s, e - s});
  }
  if(d.runs.size() == 1)
  {
    d.first = d.runs.front().first;
    d.count = d.runs.front().second;
    d.runs.clear();
  }
  else if(!d.runs.empty())
  {
    d.first = d.runs.front().first;
    d.count = d.runs.back().first + d.runs.back().second - d.first;
  }
}

DrawRange drawRange(const PackedOutput& g, RowSpan rows) noexcept
{
  DrawRange d;
  drawRange(g, rows, d);
  return d;
}

RowSpan streamCoverage(
    GpuExtent e, int64_t playhead, int64_t windowRows, int64_t totalRows) noexcept
{
  windowRows = std::clamp<int64_t>(windowRows, 1, maxStreamWindowRows);
  const auto needed
      = extentRows(e == GpuExtent::All ? GpuExtent::Window : e, playhead, windowRows, totalRows);
  int64_t first = std::max<int64_t>(0, needed.first - windowRows);
  int64_t end = std::min(totalRows, std::max(needed.end, needed.first + 1) + windowRows);
  first -= first % 6;
  end = std::min(totalRows, (end + 5) / 6 * 6);
  return {first, std::max(first, end)};
}

GpuPayload
packPayload(const PackRows& rows, RowSpan cells, std::span<const ResolvedOutput> outputs)
{
  GpuPayload p;
  p.tableRows = rows.totalRows;
  p.outputs.resize(outputs.size());
  const int64_t count = cells.end - cells.first;
  for(std::size_t i = 0; i < outputs.size(); i++)
    if(!outputs[i].empty())
      p.outputs[i]
          = std::make_shared<PackedOutput>(packOutput(rows, cells.first, count, outputs[i]));
  return p;
}

QString streamedExtentText()
{
  return QObject::tr(
      "Streamed: only the rows up to, around or from the current one, not all of them");
}
}
