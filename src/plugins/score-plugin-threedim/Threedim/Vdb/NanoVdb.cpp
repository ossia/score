#include "NanoVdb.hpp"

#include "Blosc.hpp"

#include <nanovdb/NanoVDB.h>

#include <nanovdb/util/Range.h>

// A conversion runs on the thread that asks for it, and on that one only.
// Without TBB, NanoVDB's own loops start half as many threads as the machine
// has cores for each pass over the nodes, a dozen passes per grid: the frames
// of a sequence, converted several at once on the worker pool, would start
// hundreds of threads per frame, and a thread that cannot be started ends the
// program. What follows stands for nanovdb/util/ForEach.h, Invoke.h and
// Reduce.h, which the tools included below ask for.
#define NANOVDB_UTIL_FOREACH_H_HAS_BEEN_INCLUDED
#define NANOVDB_UTIL_INVOKE_H_HAS_BEEN_INCLUDED
#define NANOVDB_UTIL_REDUCE_H_HAS_BEEN_INCLUDED
namespace nanovdb::util
{
template <typename RangeT, typename FuncT>
inline void forEach(RangeT range, const FuncT& func)
{
  if(!range.empty())
    func(range);
}
template <typename FuncT>
inline void forEach(size_t begin, size_t end, size_t grainSize, const FuncT& func)
{
  forEach(Range1D(begin, end, grainSize), func);
}
template <template <typename...> class ContainerT, typename... T, typename FuncT>
inline void forEach(const ContainerT<T...>& c, const FuncT& func)
{
  forEach(Range1D(0, c.size(), 1), func);
}
template <template <typename...> class ContainerT, typename... T, typename FuncT>
inline void forEach(const ContainerT<T...>& c, size_t grainSize, const FuncT& func)
{
  forEach(Range1D(0, c.size(), grainSize), func);
}

template <typename Func, typename... Rest>
inline int invoke(const Func& task, Rest... rest)
{
  task();
  (rest(), ...);
  return 1;
}

template <typename RangeT, typename T, typename FuncT, typename JoinT>
inline T reduce(RangeT range, const T& identity, const FuncT& func, const JoinT&)
{
  if(range.empty())
    return identity;
  return static_cast<T>(func(range, identity));
}
template <typename T, typename FuncT, typename JoinT>
inline T reduce(
    size_t begin, size_t end, size_t grainSize, const T& identity, const FuncT& func,
    const JoinT& join)
{
  return reduce(Range1D(begin, end, grainSize), identity, func, join);
}
template <
    template <typename...> class ContainerT, typename... ArgT, typename T, typename FuncT,
    typename JoinT>
inline T reduce(
    const ContainerT<ArgT...>& c, const T& identity, const FuncT& func, const JoinT& join)
{
  return reduce(Range1D(0, c.size(), 1), identity, func, join);
}
template <
    template <typename...> class ContainerT, typename... ArgT, typename T, typename FuncT,
    typename JoinT>
inline T reduce(
    const ContainerT<ArgT...>& c, size_t grainSize, const T& identity, const FuncT& func,
    const JoinT& join)
{
  return reduce(Range1D(0, c.size(), grainSize), identity, func, join);
}
}

#include <nanovdb/GridHandle.h>
#include <nanovdb/tools/CreateNanoGrid.h>
#include <nanovdb/tools/GridBuilder.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>

namespace Threedim::vdb
{
namespace
{
using handle_t = nanovdb::GridHandle<nanovdb::HostBuffer>;

grid_class to_class(nanovdb::GridClass c) noexcept
{
  switch(c)
  {
    case nanovdb::GridClass::LevelSet:
      return grid_class::level_set;
    case nanovdb::GridClass::FogVolume:
      return grid_class::fog_volume;
    case nanovdb::GridClass::Staggered:
      return grid_class::staggered;
    default:
      return grid_class::unknown;
  }
}

nanovdb::GridClass from_class(grid_class c) noexcept
{
  switch(c)
  {
    case grid_class::level_set:
      return nanovdb::GridClass::LevelSet;
    case grid_class::fog_volume:
      return nanovdb::GridClass::FogVolume;
    case grid_class::staggered:
      return nanovdb::GridClass::Staggered;
    default:
      return nanovdb::GridClass::Unknown;
  }
}

// Whether [offset, offset + count * each) lies in a region of `size` bytes.
bool fits(int64_t offset, uint64_t count, uint64_t each, uint64_t size) noexcept
{
  if(offset < 0 || uint64_t(offset) > size)
    return false;
  return count <= (size - uint64_t(offset)) / each;
}

// A NanoVDB grid is a memory image: the nodes point at each other with byte
// offsets, which a shader follows. This checks that every node the tree
// announces, and every child a node points at, lies inside the `size` bytes
// of the grid, so that a damaged file is refused instead of read out of
// bounds.
template <typename BuildT>
bool well_formed(const nanovdb::GridData* gd, uint64_t size) noexcept
{
  using Leaf = nanovdb::NanoLeaf<BuildT>;
  using Lower = nanovdb::NanoLower<BuildT>;
  using Upper = nanovdb::NanoUpper<BuildT>;
  using Root = nanovdb::NanoRoot<BuildT>;

  constexpr uint64_t head = sizeof(nanovdb::GridData);
  if(size < head + sizeof(nanovdb::TreeData) + sizeof(Root))
    return false;
  const auto* tree = reinterpret_cast<const nanovdb::TreeData*>(gd + 1);
  // Offsets from the tree, in the bytes that follow the grid header.
  const uint64_t room = size - head;
  const int64_t leaf0 = tree->mNodeOffset[0], lower0 = tree->mNodeOffset[1];
  const int64_t upper0 = tree->mNodeOffset[2], root0 = tree->mNodeOffset[3];
  const uint64_t leaves = tree->mNodeCount[0], lowers = tree->mNodeCount[1];
  const uint64_t uppers = tree->mNodeCount[2];
  if(!fits(leaf0, leaves, sizeof(Leaf), room) || !fits(lower0, lowers, sizeof(Lower), room)
     || !fits(upper0, uppers, sizeof(Upper), room) || !fits(root0, 1, sizeof(Root), room))
    return false;
  if((leaf0 | lower0 | upper0 | root0) & 31)
    return false;

  const auto* base = reinterpret_cast<const char*>(tree);
  const auto* root = reinterpret_cast<const Root*>(base + root0);
  const uint64_t tiles = root->data()->mTableSize;
  if(!fits(root0, 1, Root::memUsage(0), room)
     || tiles > (room - uint64_t(root0) - Root::memUsage(0)) / sizeof(typename Root::Tile))
    return false;

  // A child must be one of the nodes of the level below.
  auto child_ok = [&](const char* from, int64_t offset, int64_t first, uint64_t count,
                      uint64_t each) {
    // The offset is any number of the file: it is compared before it is used.
    if(offset < -int64_t(room) || offset > int64_t(room))
      return false;
    const int64_t at = (from - base) + offset - first;
    return at >= 0 && uint64_t(at) % each == 0 && uint64_t(at) / each < count;
  };

  for(uint64_t i = 0; i < tiles; i++)
  {
    const auto* tile = root->tile(uint32_t(i));
    if(tile->isChild()
       && !child_ok(reinterpret_cast<const char*>(root), tile->child, upper0, uppers, sizeof(Upper)))
      return false;
  }
  const auto* upper = reinterpret_cast<const Upper*>(base + upper0);
  for(uint64_t n = 0; n < uppers; n++)
  {
    const auto* data = upper[n].data();
    for(auto it = data->mChildMask.beginOn(); it; ++it)
      if(!child_ok(
             reinterpret_cast<const char*>(data), data->mTable[*it].child, lower0, lowers,
             sizeof(Lower)))
        return false;
  }
  const auto* lower = reinterpret_cast<const Lower*>(base + lower0);
  for(uint64_t n = 0; n < lowers; n++)
  {
    const auto* data = lower[n].data();
    for(auto it = data->mChildMask.beginOn(); it; ++it)
      if(!child_ok(
             reinterpret_cast<const char*>(data), data->mTable[*it].child, leaf0, leaves,
             sizeof(Leaf)))
        return false;
  }

  // Past its nodes a grid only has its blind data. Without any, a grid much
  // larger than its nodes is padding, which would be kept and uploaded.
  if(gd->mBlindMetadataCount == 0)
  {
    const uint64_t nodes = Root::memUsage(uint32_t(tiles)) + uppers * sizeof(Upper)
                           + lowers * sizeof(Lower) + leaves * sizeof(Leaf);
    if(room / 2 > nodes + 65536)
      return false;
  }
  return true;
}

// The box of the active voxels of a grid that does not say it (written
// without statistics), from the nodes: a leaf with an active voxel counts
// whole, which is at most seven voxels too many on a side.
template <typename BuildT>
void active_bounds(const nanovdb::GridData* gd, int32_t* lo, int32_t* hi) noexcept
{
  using Leaf = nanovdb::NanoLeaf<BuildT>;
  using Lower = nanovdb::NanoLower<BuildT>;
  using Upper = nanovdb::NanoUpper<BuildT>;
  using Root = nanovdb::NanoRoot<BuildT>;

  const auto* tree = reinterpret_cast<const nanovdb::TreeData*>(gd + 1);
  const auto* base = reinterpret_cast<const char*>(tree);
  int64_t l[3], h[3];
  std::fill_n(l, 3, std::numeric_limits<int64_t>::max());
  std::fill_n(h, 3, std::numeric_limits<int64_t>::min());
  auto extend = [&](const nanovdb::Coord& origin, int64_t dim) {
    for(int c = 0; c < 3; c++)
    {
      l[c] = std::min<int64_t>(l[c], origin[c]);
      h[c] = std::max<int64_t>(h[c], int64_t(origin[c]) + dim - 1);
    }
  };

  const auto* leaf = reinterpret_cast<const Leaf*>(base + tree->mNodeOffset[0]);
  for(uint64_t n = 0; n < tree->mNodeCount[0]; n++)
    if(!leaf[n].data()->mValueMask.isOff())
      extend(leaf[n].origin(), 8);
  const auto* lower = reinterpret_cast<const Lower*>(base + tree->mNodeOffset[1]);
  for(uint64_t n = 0; n < tree->mNodeCount[1]; n++)
  {
    const auto* data = lower[n].data();
    for(auto it = data->mValueMask.beginOn(); it; ++it)
      if(!data->mChildMask.isOn(*it))
        extend(lower[n].offsetToGlobalCoord(*it), 8);
  }
  const auto* upper = reinterpret_cast<const Upper*>(base + tree->mNodeOffset[2]);
  for(uint64_t n = 0; n < tree->mNodeCount[2]; n++)
  {
    const auto* data = upper[n].data();
    for(auto it = data->mValueMask.beginOn(); it; ++it)
      if(!data->mChildMask.isOn(*it))
        extend(upper[n].offsetToGlobalCoord(*it), 128);
  }
  const auto* root = reinterpret_cast<const Root*>(base + tree->mNodeOffset[3]);
  for(uint32_t i = 0; i < root->data()->mTableSize; i++)
  {
    const auto* tile = root->tile(i);
    if(!tile->isChild() && tile->state)
      extend(tile->origin(), 4096);
  }

  if(l[0] > h[0])
    return;
  for(int c = 0; c < 3; c++)
  {
    lo[c] = int32_t(std::max<int64_t>(l[c], std::numeric_limits<int32_t>::min()));
    hi[c] = int32_t(std::min<int64_t>(h[c], std::numeric_limits<int32_t>::max()));
  }
}

// Checks and describes the grid of `size` bytes at `gd`, which `owner` keeps
// alive.
bool describe(
    const std::shared_ptr<const void>& owner, const nanovdb::GridData* gd, uint64_t size,
    nano_file& out)
{
  if(!gd || size < sizeof(nanovdb::GridData))
    return false;

  nano_grid g;
  // The short name, which is inside the header whatever the file says.
  g.name.assign(gd->mGridName, strnlen(gd->mGridName, sizeof(gd->mGridName)));

  bool ok = gd->isValid() && gd->mGridSize == size;
  // isValid() takes a grid marked with the newer magic number whatever its
  // version, and the layout walked below is the one of this version.
  if(ok && !gd->mVersion.isCompatible())
  {
    out.skipped.push_back(
        g.name + " (NanoVDB format " + std::to_string(gd->mVersion.getMajor())
        + " is not supported)");
    return false;
  }
  if(ok && gd->mGridType == nanovdb::GridType::Float)
  {
    g.components = 1;
    ok = well_formed<float>(gd, size);
  }
  else if(ok && gd->mGridType == nanovdb::GridType::Vec3f)
  {
    g.components = 3;
    ok = well_formed<nanovdb::Vec3f>(gd, size);
  }
  else if(ok)
  {
    char type[64]{};
    nanovdb::toStr(type, gd->mGridType);
    out.skipped.push_back(g.name + " (" + type + ")");
    return false;
  }
  if(!ok)
  {
    out.skipped.push_back(g.name + " (damaged grid)");
    return false;
  }

  g.cls = to_class(gd->mGridClass);
  g.data = std::shared_ptr<const void>(owner, gd);
  g.byte_size = size;

  if(gd->mFlags.isMaskOn(nanovdb::GridFlags::HasBBox))
  {
    const nanovdb::CoordBBox& box = gd->indexBBox();
    for(int c = 0; c < 3; c++)
    {
      g.bbox_min[c] = box.min()[c];
      g.bbox_max[c] = box.max()[c];
    }
  }
  else if(g.components == 3)
  {
    active_bounds<nanovdb::Vec3f>(gd, g.bbox_min, g.bbox_max);
  }
  else
  {
    active_bounds<float>(gd, g.bbox_min, g.bbox_max);
  }
  g.active_voxels = reinterpret_cast<const nanovdb::TreeData*>(gd + 1)->mVoxelCount;

  // The map keeps its 3x3 part by rows, for column vectors.
  const nanovdb::Map& map = gd->mMap;
  for(int r = 0; r < 3; r++)
  {
    for(int c = 0; c < 3; c++)
      g.index_to_world[c * 4 + r] = map.mMatD[r * 3 + c];
    g.index_to_world[12 + r] = map.mVecD[r];
  }

  out.grids.push_back(std::move(g));
  return true;
}

bool invert3(const double m[3][3], double inv[3][3]) noexcept
{
  const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
                     - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                     + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  if(det == 0.0)
    return false;
  const double d = 1.0 / det;
  inv[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * d;
  inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * d;
  inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * d;
  inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * d;
  inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * d;
  inv[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * d;
  inv[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * d;
  inv[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * d;
  inv[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * d;
  return true;
}

template <typename BuildT>
BuildT make_value(const float* v) noexcept
{
  if constexpr(std::is_same_v<BuildT, float>)
    return v[0];
  else
    return BuildT(v[0], v[1], v[2]);
}

// The most a grid weighs: what a 32-bit offset of the shaders reaches.
constexpr uint64_t grid_max = uint64_t(1) << 32;

// Builds the tree of one grid, node by node, from what the reader hands out.
// Every slot is written once and where the tree says: a tile never replaces
// a node, a node never a node.
template <typename BuildT>
struct builder
{
  using Grid = nanovdb::tools::build::Grid<BuildT>;
  using Leaf = typename Grid::Node0;
  using Lower = typename Grid::Node1;
  using Upper = typename Grid::Node2;
  using Root = typename Grid::RootNodeType;
  static constexpr int components = std::is_same_v<BuildT, float> ? 1 : 3;
  static_assert(sizeof(BuildT) == sizeof(float) * components);
  // The reader charges the nodes to the memory of the decode.
  static constexpr uint64_t values = sizeof(float) * 512 * components;
  static_assert(sizeof(Upper) <= node_bytes(5, components));
  static_assert(sizeof(Lower) <= node_bytes(4, components));
  static_assert(sizeof(Leaf) <= leaf_node_bytes + values);
  static_assert(sizeof(nanovdb::NanoUpper<BuildT>) <= node_bytes(5, components));
  static_assert(sizeof(nanovdb::NanoLower<BuildT>) <= node_bytes(4, components));
  static_assert(sizeof(nanovdb::NanoLeaf<BuildT>) <= leaf_node_bytes + values);

  Grid dst;
  const BuildT background;
  // The leaves of a 128^3 node follow each other in the file.
  Lower* last{};
  nanovdb::Coord last_origin;

  explicit builder(const grid& src)
      : dst(make_value<BuildT>(src.background), src.name, from_class(src.cls))
      , background(make_value<BuildT>(src.background))
  {
    // The map takes the matrix for row vectors: the transpose of ours.
    const double* M = src.index_to_world;
    double mat[3][3], inv[3][3];
    for(int j = 0; j < 3; j++)
      for(int i = 0; i < 3; i++)
        mat[j][i] = M[j * 4 + i];
    if(!invert3(mat, inv))
    {
      for(int j = 0; j < 3; j++)
        for(int i = 0; i < 3; i++)
          mat[j][i] = inv[j][i] = (i == j) ? 1.0 : 0.0;
    }
    const nanovdb::Vec3d translation(M[12], M[13], M[14]);
    dst.mMap.set(mat, inv, translation, 1.0);

    // The values of the leaves are the bulk of the grid: more of them than a
    // grid holds is known before any node is made.
    if(uint64_t(src.leaves.size()) > grid_max / (sizeof(float) * 512 * src.components))
      throw std::runtime_error("grid too large");

    // The tiles stay tiles, whatever their size, active or not.
    for(const tile& t : src.tiles)
    {
      const nanovdb::Coord ijk(t.origin[0], t.origin[1], t.origin[2]);
      const BuildT v = make_value<BuildT>(t.value);
      if(t.dim == 4096)
      {
        const nanovdb::Coord key = Root::CoordToKey(ijk);
        if(dst.mRoot.mTable.find(key) != dst.mRoot.mTable.end())
          throw std::runtime_error("damaged tree");
        dst.mRoot.mTable.emplace(key, typename Root::Tile(v, t.active));
      }
      else if(t.dim == 128)
      {
        Upper& node = upper(ijk);
        const uint32_t n = Upper::CoordToOffset(ijk);
        if(node.mChildMask.isOn(n))
          throw std::runtime_error("damaged tree");
        node.mTable[n].value = v;
        node.mValueMask.set(n, t.active);
      }
      else if(t.dim == 8)
      {
        Lower& node = lower(ijk);
        const uint32_t n = Lower::CoordToOffset(ijk);
        if(node.mChildMask.isOn(n))
          throw std::runtime_error("damaged tree");
        node.mTable[n].value = v;
        node.mValueMask.set(n, t.active);
      }
    }
  }

  // The 4096^3 node around ijk, made of background when it is not there yet.
  Upper& upper(const nanovdb::Coord& ijk)
  {
    Root& root = dst.mRoot;
    const nanovdb::Coord key = Root::CoordToKey(ijk);
    auto it = root.mTable.find(key);
    if(it == root.mTable.end())
    {
      auto node = std::make_unique<Upper>(ijk, background, false);
      it = root.mTable.emplace(key, typename Root::Tile(node.get())).first;
      node.release();
    }
    else if(!it->second.child)
    {
      throw std::runtime_error("damaged tree");
    }
    return *it->second.child;
  }

  // The 128^3 node around ijk.
  Lower& lower(const nanovdb::Coord& ijk)
  {
    const nanovdb::Coord origin = ijk & ~Lower::MASK;
    if(last && origin == last_origin)
      return *last;
    Upper& node = upper(ijk);
    const uint32_t n = Upper::CoordToOffset(ijk);
    if(!node.mChildMask.isOn(n))
    {
      node.mTable[n].child = new Lower(ijk, background, false);
      node.mChildMask.setOn(n);
      node.mValueMask.set(n, false);
    }
    last = node.mTable[n].child;
    last_origin = origin;
    return *last;
  }

  // Makes the leaf, and returns where its 512 values go.
  float* leaf(const Threedim::vdb::leaf& l)
  {
    const nanovdb::Coord ijk(l.origin[0], l.origin[1], l.origin[2]);
    Lower& node = lower(ijk);
    const uint32_t n = Lower::CoordToOffset(ijk);
    if(node.mChildMask.isOn(n))
      throw std::runtime_error("damaged tree");
    Leaf* made = new Leaf(ijk, background, false);
    node.mTable[n].child = made;
    node.mChildMask.setOn(n);
    node.mValueMask.set(n, false);
    std::memcpy(const_cast<uint64_t*>(made->mValueMask.words()), l.mask, sizeof(l.mask));
    return reinterpret_cast<float*>(static_cast<void*>(made->mValues));
  }

  handle_t finish() { return nanovdb::tools::createNanoGrid(dst); }
};

// Converts the grids of a .vdb file as the reader decodes them: the values of
// a leaf are decoded into the leaf of the tree being built.
struct converter final : sink
{
  nano_file& out;
  std::optional<builder<float>> scalars;
  std::optional<builder<nanovdb::Vec3f>> vectors;

  explicit converter(nano_file& f)
      : out{f}
  {
  }

  void begin(grid& g) override
  {
    if(g.components == 3)
      vectors.emplace(g);
    else
      scalars.emplace(g);
  }

  float* leaf(grid& g, std::size_t index) override
  {
    return g.components == 3 ? vectors->leaf(g.leaves[index])
                             : scalars->leaf(g.leaves[index]);
  }

  void end(grid& g) override
  {
    // What the reader kept of the grid goes before the grid is made a second
    // time, in its final form.
    std::vector<Threedim::vdb::leaf>{}.swap(g.leaves);
    std::vector<tile>{}.swap(g.tiles);
    auto handle = std::make_shared<handle_t>(
        g.components == 3 ? vectors->finish() : scalars->finish());
    scalars.reset();
    vectors.reset();
    // More than the shaders address: nothing could draw it.
    if(handle->gridSize(0) > grid_max)
      throw std::runtime_error("grid too large");
    describe(handle, handle->gridData(0), handle->gridSize(0), out);
  }

  void fail(grid&) noexcept override
  {
    scalars.reset();
    vectors.reset();
  }

  // The tree being built, and the grid made of it.
  bool twice() const noexcept override { return true; }
};

// What a .nvdb file is made of (nanovdb/io/IO.h): segments, each a header,
// one record and name per grid, then the grids, whole or in compressed
// chunks.
struct span
{
  const uint8_t* p{};
  const uint8_t* end{};

  const uint8_t* take(uint64_t n)
  {
    if(n > uint64_t(end - p))
      throw std::runtime_error("unexpected end of file");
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
};

std::shared_ptr<void> aligned_bytes(uint64_t size)
{
  // A size the address space does not hold must not come out as a small one.
  if(size > std::numeric_limits<std::size_t>::max() - 31)
    throw std::runtime_error("invalid grid size");
  constexpr std::align_val_t alignment{32};
  void* p = ::operator new(
      std::size_t((size + 31) & ~uint64_t(31)), alignment, std::nothrow);
  if(!p)
    throw std::runtime_error("out of memory");
  return std::shared_ptr<void>(p, [](void* q) { ::operator delete(q, alignment); });
}

void read_nvdb(std::string_view bytes, nano_file& out, const limits& lim)
{
  enum : uint16_t { codec_none = 0, codec_zip = 1, codec_blosc = 2 };
  constexpr uint64_t meta_size = 176, chunk_max = uint64_t(1) << 30;

  span in{reinterpret_cast<const uint8_t*>(bytes.data()),
          reinterpret_cast<const uint8_t*>(bytes.data()) + bytes.size()};

  auto add = [&](std::shared_ptr<void> data, uint64_t size) {
    describe(data, static_cast<const nanovdb::GridData*>(data.get()), size, out);
  };

  // Called before a grid is allocated: what the grids of the file take, all
  // together, has a limit.
  uint64_t spent = 0;
  auto charge = [&](uint64_t size) {
    if(size > lim.file_bytes || spent > lim.file_bytes - size)
      throw std::runtime_error(
          "the grids of the file take more than " + std::to_string(lim.file_bytes >> 20)
          + " MiB");
    if(lim.memory)
      lim.memory->take(size);
    spent += size;
  };

  while(in.end - in.p >= 16)
  {
    const uint64_t magic = in.get<uint64_t>();
    if(magic != NANOVDB_MAGIC_NUMB && magic != NANOVDB_MAGIC_GRID && magic != NANOVDB_MAGIC_FILE)
      throw std::runtime_error("not a NanoVDB file");

    // A file segment has its version next; a bare grid has its checksum
    // there and the version after it.
    nanovdb::Version version;
    std::memcpy(static_cast<void*>(&version), in.p, sizeof(version));
    bool bare = magic == NANOVDB_MAGIC_GRID;
    if(magic == NANOVDB_MAGIC_NUMB && version.getMajor() != NANOVDB_MAJOR_VERSION_NUMBER
       && in.end - in.p >= 12)
    {
      // The magic number of before 32.6 is that of files and of bare grids
      // alike. As NanoVDB tells them apart: a bare grid when the version of
      // a grid is where a grid has it, a file of another format otherwise,
      // which is refused below as such.
      nanovdb::Version of_grid;
      std::memcpy(static_cast<void*>(&of_grid), in.p + 8, sizeof(of_grid));
      bare = of_grid.getMajor() == NANOVDB_MAJOR_VERSION_NUMBER;
    }
    if(bare)
    {
      in.p -= 8;
      if(uint64_t(in.end - in.p) < sizeof(nanovdb::GridData))
        throw std::runtime_error("unexpected end of file");
      nanovdb::GridData head;
      std::memcpy(static_cast<void*>(&head), in.p, sizeof(head));
      const uint64_t size = head.mGridSize;
      if(size < sizeof(nanovdb::GridData) || size > grid_max)
        throw std::runtime_error("invalid grid size");
      const uint8_t* src = in.take(size);
      charge(size);
      auto data = aligned_bytes(size);
      std::memcpy(data.get(), src, size);
      add(std::move(data), size);
      continue;
    }

    in.take(4);
    if(version.getMajor() != NANOVDB_MAJOR_VERSION_NUMBER)
      throw std::runtime_error(
          "NanoVDB file format " + std::to_string(version.getMajor()) + " is not supported ("
          + std::to_string(NANOVDB_MAJOR_VERSION_NUMBER) + " is)");
    const uint16_t count = in.get<uint16_t>();
    const uint16_t codec = in.get<uint16_t>();
    if(codec > codec_blosc)
      throw std::runtime_error("unknown compression");
    if(codec == codec_zip && !has_zlib)
      throw std::runtime_error(
          "the file is compressed with zlib, which this build of score does not have");

    std::vector<uint64_t> sizes(count);
    for(uint16_t i = 0; i < count; i++)
    {
      const uint8_t* meta = in.take(meta_size);
      std::memcpy(&sizes[i], meta, 8);
      uint32_t name_size;
      std::memcpy(&name_size, meta + 136, 4);
      in.take(name_size);
    }

    for(uint16_t i = 0; i < count; i++)
    {
      if(lim.stopped())
        throw std::runtime_error("not wanted any more");
      const uint64_t size = sizes[i];
      if(size < sizeof(nanovdb::GridData) || size > grid_max)
        throw std::runtime_error("invalid grid size");

      if(codec == codec_none)
      {
        const uint8_t* src = in.take(size);
        charge(size);
        auto data = aligned_bytes(size);
        std::memcpy(data.get(), src, size);
        add(std::move(data), size);
        continue;
      }

      // Compressed: a 64-bit size before each chunk. zlib has one chunk for
      // the grid, Blosc one per GiB. The first chunk is looked at before
      // anything is allocated for the grid.
      std::shared_ptr<void> data;
      uint64_t done = 0;
      while(done < size)
      {
        const uint64_t packed = in.get<uint64_t>();
        const uint8_t* src = in.take(packed);
        if(!data)
        {
          charge(size);
          data = aligned_bytes(size);
        }
        auto* dst = static_cast<uint8_t*>(data.get()) + done;
        const uint64_t chunk = codec == codec_zip ? size : std::min(size - done, chunk_max);
        const std::ptrdiff_t got = codec == codec_zip
                                       ? zlib_decompress(src, packed, dst, chunk)
                                       : blosc_decompress(src, packed, dst, chunk);
        if(got != std::ptrdiff_t(chunk))
          throw std::runtime_error("cannot decompress a grid");
        done += chunk;
      }
      add(std::move(data), size);
    }
  }
}
}

nano_file load_vdb(std::string_view bytes, const limits& lim)
{
  nano_file out;
  file report;
  converter to{out};
  read(bytes, to, report, lim);
  out.error = std::move(report.error);
  out.skipped.insert(
      out.skipped.end(), std::make_move_iterator(report.skipped.begin()),
      std::make_move_iterator(report.skipped.end()));
  if(out.grids.empty() && out.error.empty())
    out.error = "no float or vector grid in the file";
  return out;
}

nano_file load_nvdb(std::string_view bytes, const limits& lim)
{
  nano_file out;
  try
  {
    read_nvdb(bytes, out, lim);
  }
  catch(const std::exception& e)
  {
    out.error = e.what();
  }
  if(out.grids.empty() && out.error.empty())
    out.error = "no float or vector grid in the file";
  return out;
}
}
