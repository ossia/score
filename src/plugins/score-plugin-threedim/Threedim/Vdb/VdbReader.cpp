#include "VdbReader.hpp"

#include "Blosc.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>

// The layout read here is the one OpenVDB writes in io/Archive.cc,
// io/GridDescriptor.cc, io/Compression.h, Grid.cc, math/Maps.h and the
// readTopology / readBuffers of tree/RootNode.h, InternalNode.h and LeafNode.h.

namespace Threedim::vdb
{
namespace
{
struct error : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

struct cursor
{
  const uint8_t* begin{};
  const uint8_t* p{};
  const uint8_t* end{};

  const uint8_t* take(std::size_t n)
  {
    if(n > std::size_t(end - p))
      throw error("unexpected end of file");
    const uint8_t* r = p;
    p += n;
    return r;
  }

  template <typename T>
  T get()
  {
    T v;
    std::memcpy(&v, take(sizeof(T)), sizeof(T));
    return v;
  }

  std::string string()
  {
    const uint32_t n = get<uint32_t>();
    const uint8_t* s = take(n);
    return std::string(reinterpret_cast<const char*>(s), n);
  }

  void seek(int64_t pos)
  {
    if(pos < 0 || pos > end - begin)
      throw error("grid offset outside of the file");
    p = begin + pos;
  }
};

enum file_version : uint32_t
{
  version_selective_compression = 220,
  version_node_mask_compression = 222,
  version_blosc_compression = 223,
  // The newest layout this reader knows.
  version_newest = 224
};

enum compression : uint32_t
{
  compress_zip = 0x1,
  compress_active_mask = 0x2,
  compress_blosc = 0x4
};

// How one value is stored.
enum class scalar : uint8_t
{
  f32,
  f64,
  i32,
  i64
};

struct value_type
{
  scalar kind{scalar::f32};
  int components{1};

  bool real() const noexcept { return kind == scalar::f32 || kind == scalar::f64; }
  std::size_t scalar_size() const noexcept
  {
    return (kind == scalar::f32 || kind == scalar::i32) ? 4 : 8;
  }
  std::size_t size() const noexcept { return scalar_size() * components; }
};

float half_to_float(uint16_t h) noexcept
{
  const uint32_t sign = uint32_t(h & 0x8000u) << 16;
  uint32_t exponent = (h >> 10) & 0x1fu;
  uint32_t mantissa = h & 0x3ffu;
  uint32_t bits;
  if(exponent == 0)
  {
    if(mantissa == 0)
    {
      bits = sign;
    }
    else
    {
      // Subnormal: shift the mantissa up to its leading one.
      int shift = 0;
      while(!(mantissa & 0x400u))
      {
        mantissa <<= 1;
        shift++;
      }
      mantissa &= 0x3ffu;
      bits = sign | (uint32_t(127 - 15 + 1 - shift) << 23) | (mantissa << 13);
    }
  }
  else if(exponent == 31)
  {
    bits = sign | 0x7f800000u | (mantissa << 13);
  }
  else
  {
    bits = sign | ((exponent + (127 - 15)) << 23) | (mantissa << 13);
  }
  return std::bit_cast<float>(bits);
}

struct reader
{
  cursor in;
  uint32_t version{};
  uint32_t compression{};

  value_type type;
  bool half{};
  float background[3]{};

  sink* to{};
  limits lim;
  // Bytes the grids read so far decode to.
  uint64_t spent{};

  std::vector<uint8_t> raw;
  std::vector<float> scratch;

  // The masks and values of the node being read at each of the two levels of
  // internal nodes: kept from one node to the next.
  struct node_buffers
  {
    std::vector<uint64_t> child_mask, value_mask;
    std::vector<float> vals, packed;
  } nodes[2];

  void charge(uint64_t bytes)
  {
    check_wanted();
    if(bytes > lim.file_bytes || spent > lim.file_bytes - bytes)
      throw error(
          "the grids of the file decode to more than "
          + std::to_string(lim.file_bytes >> 20) + " MiB");
    if(lim.memory)
      lim.memory->take(bytes);
    spent += bytes;
  }

  void refund(uint64_t bytes) noexcept
  {
    if(lim.memory)
      lim.memory->give(bytes);
    spent -= bytes;
  }

  void check_wanted() const
  {
    if(lim.stopped())
      throw error("not wanted any more");
  }

  // `count` scalars, as floats.
  void convert(const uint8_t* src, std::size_t count, bool from_half, float* dst) const
  {
    if(count == 0)
      return;
    if(from_half)
    {
      for(std::size_t i = 0; i < count; i++)
      {
        uint16_t h;
        std::memcpy(&h, src + i * 2, 2);
        dst[i] = half_to_float(h);
      }
      return;
    }
    switch(type.kind)
    {
      case scalar::f32:
        std::memcpy(dst, src, count * 4);
        break;
      case scalar::f64:
        for(std::size_t i = 0; i < count; i++)
        {
          double v;
          std::memcpy(&v, src + i * 8, 8);
          dst[i] = float(v);
        }
        break;
      case scalar::i32:
        for(std::size_t i = 0; i < count; i++)
        {
          int32_t v;
          std::memcpy(&v, src + i * 4, 4);
          dst[i] = float(v);
        }
        break;
      case scalar::i64:
        for(std::size_t i = 0; i < count; i++)
        {
          int64_t v;
          std::memcpy(&v, src + i * 8, 8);
          dst[i] = float(v);
        }
        break;
    }
  }

  // One value stored in full, outside of the compressed arrays.
  void value(float* dst)
  {
    convert(in.take(type.size()), type.components, false, dst);
  }

  // An array of `count` values: readData and HalfReader of io/Compression.h.
  void data(std::size_t count, float* dst)
  {
    const bool from_half = half && type.real();
    const std::size_t bytes = count * type.components * (from_half ? 2 : type.scalar_size());
    const uint8_t* src = nullptr;

    // Nothing at all is stored for an empty array of half floats.
    if(from_half && count == 0)
      return;

    if(compression & (compress_blosc | compress_zip))
    {
      // The compressed size, or minus the size when stored as is.
      const int64_t n = in.get<int64_t>();
      if(n <= 0)
      {
        // `bytes` is small (a node at most); n is any number of the file,
        // and is not negated.
        if(n != -int64_t(bytes))
          throw error("unexpected size of an uncompressed block");
        src = in.take(bytes);
      }
      else
      {
        if(!has_zlib && !(compression & compress_blosc))
          throw error(
              "the file is compressed with zlib, which this build of score does not have");
        if(uint64_t(n) > uint64_t(in.end - in.p))
          throw error("unexpected end of file");
        const uint8_t* comp = in.take(std::size_t(n));
        raw.resize(bytes);
        const std::ptrdiff_t got
            = (compression & compress_blosc)
                  ? blosc_decompress(comp, std::size_t(n), raw.data(), bytes)
                  : zlib_decompress(comp, std::size_t(n), raw.data(), bytes);
        if(got != std::ptrdiff_t(bytes))
          throw error(
              !(compression & compress_blosc)
                  ? "cannot decompress a zlib block"
                  : has_zlib
                        ? "cannot decompress a Blosc block (only the LZ4 and zlib "
                          "compressors are supported)"
                        : "cannot decompress a Blosc block (only the LZ4 compressor is "
                          "supported: this build of score does not have zlib)");
        src = raw.data();
      }
    }
    else
    {
      src = in.take(bytes);
    }
    convert(src, count * type.components, from_half, dst);
  }

  // The values of a node: readCompressedValues of io/Compression.h.
  // `mask` has `count` bits, set where the value is active.
  void values(std::size_t count, const uint64_t* mask, float* dst)
  {
    enum : int8_t
    {
      no_mask_or_inactive_vals,
      no_mask_and_minus_bg,
      no_mask_and_one_inactive_val,
      mask_and_no_inactive_vals,
      mask_and_one_inactive_val,
      mask_and_two_inactive_vals,
      no_mask_and_all_vals
    };
    const int C = type.components;
    const bool mask_compressed = compression & compress_active_mask;

    int8_t meta = no_mask_and_all_vals;
    if(version >= version_node_mask_compression)
      meta = in.get<int8_t>();

    float inactive0[3], inactive1[3];
    for(int c = 0; c < 3; c++)
    {
      inactive1[c] = background[c];
      inactive0[c] = meta == no_mask_or_inactive_vals ? background[c] : -background[c];
    }
    if(meta == no_mask_and_one_inactive_val || meta == mask_and_one_inactive_val
       || meta == mask_and_two_inactive_vals)
    {
      value(inactive0);
      if(meta == mask_and_two_inactive_vals)
        value(inactive1);
    }

    const uint8_t* selection = nullptr;
    if(meta == mask_and_no_inactive_vals || meta == mask_and_one_inactive_val
       || meta == mask_and_two_inactive_vals)
      selection = in.take(count / 8);

    std::size_t stored = count;
    if(mask_compressed && meta != no_mask_and_all_vals)
    {
      stored = 0;
      for(std::size_t w = 0; w < count / 64; w++)
        stored += std::popcount(mask[w]);
    }

    if(stored == count)
    {
      data(count, dst);
      return;
    }

    scratch.resize(stored * C);
    data(stored, scratch.data());
    const float* src = scratch.data();
    for(std::size_t i = 0; i < count; i++)
    {
      if(mask[i >> 6] & (uint64_t(1) << (i & 63)))
      {
        for(int c = 0; c < C; c++)
          dst[i * C + c] = *src++;
      }
      else
      {
        const bool sel = selection && (selection[i >> 3] & (1u << (i & 7)));
        const float* v = sel ? inactive1 : inactive0;
        for(int c = 0; c < C; c++)
          dst[i * C + c] = v[c];
      }
    }
  }

  void mask(uint64_t* dst, std::size_t words)
  {
    std::memcpy(dst, in.take(words * 8), words * 8);
  }

  // A slot of a node that holds one value for a whole region: a tile when it
  // is active, or when it says something else than the background.
  void add_tile(grid& g, const int32_t* origin, int32_t dim, const float* v, bool active)
  {
    if(!active && std::memcmp(v, background, type.components * sizeof(float)) == 0)
      return;
    charge(sizeof(tile));
    tile t;
    for(int c = 0; c < 3; c++)
    {
      t.origin[c] = origin[c];
      t.value[c] = c < type.components ? v[c] : 0.f;
    }
    t.dim = dim;
    t.active = active;
    g.tiles.push_back(t);
  }

  // A 32^3 (log2 = 5) or 16^3 (log2 = 4) node whose children are `child_dim`
  // voxels wide.
  void internal(grid& g, const int32_t* origin, int log2, int32_t child_dim)
  {
    const std::size_t count = std::size_t(1) << (3 * log2);
    const std::size_t words = count / 64;
    const int C = type.components;

    // A slot per child or tile is the least the node weighs once built.
    charge(count * sizeof(uint64_t));
    node_buffers& node = nodes[log2 - 4];
    std::vector<uint64_t>& child_mask = node.child_mask;
    std::vector<uint64_t>& value_mask = node.value_mask;
    std::vector<float>& vals = node.vals;
    child_mask.resize(words);
    value_mask.resize(words);
    mask(child_mask.data(), words);
    mask(value_mask.data(), words);

    vals.assign(count * C, 0.f);
    if(version >= version_node_mask_compression)
    {
      values(count, value_mask.data(), vals.data());
    }
    else
    {
      // Older files only store the values of the slots that have no child.
      std::size_t stored = count;
      for(std::size_t w = 0; w < words; w++)
        stored -= std::popcount(child_mask[w]);
      std::vector<float>& packed = node.packed;
      packed.resize(stored * C);
      values(stored, value_mask.data(), packed.data());
      const float* src = packed.data();
      for(std::size_t i = 0; i < count; i++)
      {
        if(child_mask[i >> 6] & (uint64_t(1) << (i & 63)))
          continue;
        for(int c = 0; c < C; c++)
          vals[i * C + c] = *src++;
      }
    }

    const int32_t m = (1 << log2) - 1;
    auto child_origin = [&](std::size_t i, int32_t* o) {
      o[0] = origin[0] + int32_t((i >> (2 * log2)) & m) * child_dim;
      o[1] = origin[1] + int32_t((i >> log2) & m) * child_dim;
      o[2] = origin[2] + int32_t(i & m) * child_dim;
    };

    for(std::size_t i = 0; i < count; i++)
    {
      const uint64_t bit = uint64_t(1) << (i & 63);
      if(!(child_mask[i >> 6] & bit))
      {
        int32_t o[3];
        child_origin(i, o);
        add_tile(g, o, child_dim, vals.data() + i * C, value_mask[i >> 6] & bit);
      }
    }

    for(std::size_t i = 0; i < count; i++)
    {
      if(!(child_mask[i >> 6] & (uint64_t(1) << (i & 63))))
        continue;
      int32_t o[3];
      child_origin(i, o);
      if(log2 == 5)
      {
        internal(g, o, 4, 8);
      }
      else
      {
        charge(sizeof(leaf));
        leaf l;
        std::copy_n(o, 3, l.origin);
        mask(l.mask, 8);
        g.leaves.push_back(l);
      }
    }
  }

  void topology(grid& g)
  {
    in.get<int32_t>(); // Number of buffers per leaf, always 1.

    value(background);
    std::copy_n(background, 3, g.background);

    const uint32_t tiles = in.get<uint32_t>();
    const uint32_t children = in.get<uint32_t>();

    // The entries of the root are 4096^3 regions on a grid of that step, each
    // listed once: what is built from them, and the arithmetic on their
    // origins, relies on regions that do not overlap.
    const auto root_key = [](const int32_t* origin) {
      uint64_t key = 0;
      for(int c = 0; c < 3; c++)
      {
        if((origin[c] & 4095) != 0
           || origin[c] > std::numeric_limits<int32_t>::max() - 4096)
          throw error("root entry outside of the grid of the tree");
        key = (key << 20) | (uint64_t(uint32_t(origin[c])) >> 12);
      }
      return key;
    };
    std::vector<uint64_t> seen;

    for(uint32_t i = 0; i < tiles; i++)
    {
      int32_t origin[3];
      std::memcpy(origin, in.take(12), 12);
      seen.push_back(root_key(origin));
      float v[3]{};
      value(v);
      add_tile(g, origin, 4096, v, in.get<uint8_t>() != 0);
    }
    std::sort(seen.begin(), seen.end());
    if(std::adjacent_find(seen.begin(), seen.end()) != seen.end())
      throw error("root entry listed twice");

    for(uint32_t i = 0; i < children; i++)
    {
      int32_t origin[3];
      std::memcpy(origin, in.take(12), 12);
      const uint64_t key = root_key(origin);
      const auto at = std::lower_bound(seen.begin(), seen.end(), key);
      if(at != seen.end() && *at == key)
        throw error("root entry listed twice");
      seen.insert(at, key);
      internal(g, origin, 5, 128);
    }
  }

  // `begun` is set once the sink was told of the grid; `nodes` is what the
  // tree was charged. Returns what is to be refunded once the grid is made.
  uint64_t buffers(grid& g, uint64_t nodes, bool& begun)
  {
    const int C = type.components;
    // What the values weigh is known before any of them is decoded.
    const uint64_t bytes = uint64_t(g.leaves.size()) * 512 * C * sizeof(float);
    if(bytes > lim.grid_bytes)
      throw error("grid too large");
    charge(bytes);
    const uint64_t copy = to->twice() ? nodes + bytes : 0;
    charge(copy);

    begun = true;
    to->begin(g);
    for(std::size_t i = 0; i < g.leaves.size(); i++)
    {
      check_wanted();
      leaf& l = g.leaves[i];
      mask(l.mask, 8);
      int8_t count = 1;
      if(version < version_node_mask_compression)
      {
        in.take(12); // Origin
        count = in.get<int8_t>();
      }
      values(512, l.mask, to->leaf(g, i));
      if(count > 1)
        throw error("leaves with several buffers are not supported");
    }
    return copy;
  }

  // The transform, as an index to world matrix: math/Maps.h.
  void transform(grid& g)
  {
    const std::string kind = in.string();
    auto vec3 = [&](double* v) { std::memcpy(v, in.take(24), 24); };
    double* M = g.index_to_world;

    if(kind == "UniformScaleMap" || kind == "ScaleMap")
    {
      double s[3];
      vec3(s);
      in.take(4 * 24);
      M[0] = s[0], M[5] = s[1], M[10] = s[2];
    }
    else if(kind == "UniformScaleTranslateMap" || kind == "ScaleTranslateMap")
    {
      double t[3], s[3];
      vec3(t);
      vec3(s);
      in.take(4 * 24);
      M[0] = s[0], M[5] = s[1], M[10] = s[2];
      M[12] = t[0], M[13] = t[1], M[14] = t[2];
    }
    else if(kind == "TranslationMap")
    {
      double t[3];
      vec3(t);
      M[12] = t[0], M[13] = t[1], M[14] = t[2];
    }
    else if(kind == "AffineMap" || kind == "UnitaryMap")
    {
      // Stored by rows, for row vectors: the same sixteen numbers as the
      // column-major matrix for column vectors.
      std::memcpy(M, in.take(128), 128);
    }
    else
    {
      // A frustum (a grid in the view of a camera): not read.
      throw error("unsupported transform " + kind);
    }
  }

  void bounds(grid& g) const
  {
    int32_t lo[3]{INT32_MAX, INT32_MAX, INT32_MAX};
    int32_t hi[3]{INT32_MIN, INT32_MIN, INT32_MIN};
    uint64_t active = 0;
    auto extend = [&](const int32_t* a, const int32_t* b) {
      for(int c = 0; c < 3; c++)
      {
        lo[c] = std::min(lo[c], a[c]);
        hi[c] = std::max(hi[c], b[c]);
      }
    };
    for(const leaf& l : g.leaves)
    {
      for(int w = 0; w < 8; w++)
      {
        uint64_t bits = l.mask[w];
        active += std::popcount(bits);
        while(bits)
        {
          const int i = w * 64 + std::countr_zero(bits);
          bits &= bits - 1;
          const int32_t p[3]{
              l.origin[0] + (i >> 6), l.origin[1] + ((i >> 3) & 7), l.origin[2] + (i & 7)};
          extend(p, p);
        }
      }
    }
    for(const tile& t : g.tiles)
    {
      if(!t.active)
        continue;
      const int32_t q[3]{t.origin[0] + t.dim - 1, t.origin[1] + t.dim - 1, t.origin[2] + t.dim - 1};
      extend(t.origin, q);
      active += uint64_t(t.dim) * uint64_t(t.dim) * uint64_t(t.dim);
    }
    if(active > 0)
    {
      std::copy_n(lo, 3, g.bbox_min);
      std::copy_n(hi, 3, g.bbox_max);
    }
    g.active_voxels = active;
  }
};

bool parse_type(std::string_view name, value_type& t)
{
  // "Tree_<value>_5_4_3"
  static constexpr std::string_view prefix = "Tree_", suffix = "_5_4_3";
  if(!name.starts_with(prefix) || !name.ends_with(suffix))
    return false;
  name.remove_prefix(prefix.size());
  name.remove_suffix(suffix.size());
  if(name == "float")
    t = {scalar::f32, 1};
  else if(name == "double")
    t = {scalar::f64, 1};
  else if(name == "int32")
    t = {scalar::i32, 1};
  else if(name == "int64")
    t = {scalar::i64, 1};
  else if(name == "vec3s")
    t = {scalar::f32, 3};
  else if(name == "vec3d")
    t = {scalar::f64, 3};
  else if(name == "vec3i")
    t = {scalar::i32, 3};
  else
    return false;
  return true;
}

void skip_metadata(cursor& in, grid* g)
{
  const uint32_t count = in.get<uint32_t>();
  for(uint32_t i = 0; i < count; i++)
  {
    const std::string name = in.string();
    const std::string type = in.string();
    const uint32_t size = in.get<uint32_t>();
    const uint8_t* v = in.take(size);
    if(g && name == "class" && type == "string")
    {
      const std::string_view s(reinterpret_cast<const char*>(v), size);
      if(s == "level set")
        g->cls = grid_class::level_set;
      else if(s == "fog volume")
        g->cls = grid_class::fog_volume;
      else if(s == "staggered")
        g->cls = grid_class::staggered;
    }
  }
}

void read_file(std::string_view bytes, sink& to, file& out, const limits& lim)
{
  reader r;
  r.to = &to;
  r.lim = lim;
  cursor& in = r.in;
  in.begin = in.p = reinterpret_cast<const uint8_t*>(bytes.data());
  in.end = in.begin + bytes.size();

  if(in.get<int64_t>() != 0x56444220)
    throw error("not an OpenVDB file");
  r.version = in.get<uint32_t>();
  if(r.version < version_selective_compression)
    throw error("OpenVDB file format " + std::to_string(r.version) + " is too old (220 is the oldest supported)");
  // A later layout is not this one with more in it: read as this one, it
  // would be garbage, or worse, a grid.
  if(r.version > version_newest)
    throw error("OpenVDB file format " + std::to_string(r.version) + " is too new (224 is the newest supported)");
  in.take(8); // Library version
  const bool has_offsets = in.get<uint8_t>();

  // Files before 222 say once whether they are compressed; later ones say it
  // per grid.
  uint32_t file_compression = compress_zip | compress_active_mask;
  if(r.version < version_node_mask_compression)
    file_compression = in.get<uint8_t>() ? compress_zip : 0;

  in.take(36); // UUID
  skip_metadata(in, nullptr);

  // A grid is described by at least three strings and three offsets.
  const int32_t grid_count = in.get<int32_t>();
  if(grid_count < 0 || uint64_t(grid_count) > uint64_t(in.end - in.p) / 36)
    throw error("invalid grid count");

  for(int32_t i = 0; i < grid_count; i++)
  {
    grid g;
    g.name = in.string();
    // Grids of the same name are told apart by a suffix after this separator.
    if(auto sep = g.name.find('\x1e'); sep != std::string::npos)
      g.name.resize(sep);
    g.type = in.string();
    const std::string instance_parent = in.string();
    const int64_t grid_pos = in.get<int64_t>();
    in.get<int64_t>(); // Start of the buffers
    const int64_t end_pos = in.get<int64_t>();
    // The grids follow each other: an offset that points back would have the
    // same bytes read again, as many times as the file says it has grids.
    if(has_offsets && (grid_pos < in.p - in.begin || end_pos < grid_pos))
      throw error("grid offset outside of the file");

    std::string_view type_name = g.type;
    static constexpr std::string_view half_suffix = "_HalfFloat";
    r.half = type_name.ends_with(half_suffix);
    if(r.half)
      type_name.remove_suffix(half_suffix.size());

    const bool readable = parse_type(type_name, r.type) && instance_parent.empty();
    g.type.resize(type_name.size());
    if(!readable)
    {
      // An instance has a type that is read, and the tree of another grid.
      out.skipped.push_back(
          g.name + " ("
          + (instance_parent.empty() ? g.type : "instance of the grid " + instance_parent)
          + ")");
      if(!has_offsets)
        throw error("cannot skip grid " + g.name + " of type " + g.type);
      in.seek(end_pos);
      continue;
    }
    g.components = r.type.components;

    // A grid is read from its own bytes only: one that is cut short does not
    // go on into the next.
    const uint8_t* const file_end = in.end;
    if(has_offsets)
    {
      in.seek(grid_pos);
      if(end_pos > file_end - in.begin)
        throw error("grid offset outside of the file");
      in.end = in.begin + end_pos;
    }

    r.compression = file_compression;

    // What goes wrong in one grid leaves the others readable, when the file
    // says where they are.
    const uint64_t spent_before = r.spent;
    bool begun = false;
    try
    {
      if(r.version >= version_node_mask_compression)
        r.compression = in.get<uint32_t>();
      skip_metadata(in, &g);
      r.transform(g);
      r.topology(g);
      const uint64_t copy = r.buffers(g, r.spent - spent_before, begun);
      r.bounds(g);
      to.end(g);
      r.refund(copy);
    }
    catch(const std::exception& e)
    {
      in.end = file_end;
      if(begun)
        to.fail(g);
      // Nothing is kept of this grid.
      r.refund(r.spent - spent_before);
      if(!has_offsets || lim.stopped())
        throw;
      out.skipped.push_back(g.name + " (" + e.what() + ")");
      in.seek(end_pos);
      continue;
    }

    in.end = file_end;
    if(has_offsets)
      in.seek(end_pos);
  }
}

// Keeps the grids, values included.
struct store final : sink
{
  file& out;
  explicit store(file& f)
      : out{f}
  {
  }
  void begin(grid& g) override { g.values.resize(g.leaves.size() * 512 * g.components); }
  float* leaf(grid& g, std::size_t index) override
  {
    return g.values.data() + index * 512 * g.components;
  }
  void end(grid& g) override { out.grids.push_back(std::move(g)); }
  void fail(grid&) noexcept override { }
};
}

void read(std::string_view bytes, sink& to, file& report, const limits& lim)
{
  try
  {
    read_file(bytes, to, report, lim);
  }
  catch(const std::exception& e)
  {
    report.error = e.what();
  }
  catch(...)
  {
    report.error = "unknown error";
  }
}

memory_pool::memory_pool(uint64_t physical, int decodes) noexcept
{
  if(physical == 0)
    physical = uint64_t(16) << 30;
  const uint64_t all = physical / 4 * 3;
  rest = all / 2;
  share = rest / uint64_t(std::max(decodes, 1));
}

void memory_use::take(uint64_t bytes)
{
  if(bytes > m_pool.most() || m_taken > m_pool.most() - bytes)
    throw error(
        "reading the file takes more than the " + std::to_string(m_pool.most() >> 20)
        + " MiB there are for it on this machine");
  // The decode that has the rest waits for nothing else: it always ends.
  if(m_taken + bytes > m_pool.share && !m_rest.owns_lock())
    m_rest = std::unique_lock{m_pool.rest_taken};
  m_taken += bytes;
}

void memory_use::give(uint64_t bytes) noexcept
{
  m_taken -= std::min(bytes, m_taken);
}

file read(std::string_view bytes, const limits& lim)
{
  file out;
  store to{out};
  read(bytes, to, out, lim);
  return out;
}
}
