#pragma once
// OpenVDB files made by hand, for the tests that need grids no fixture has:
// any number of grids, each with its name, its kind of values, its class and
// its transform. The format is the one tests/threedim/VdbReader.cpp writes
// byte by byte (224, grid offsets, active-mask compression, no zip); every
// grid is one leaf of 8^3 active voxels at the origin of its index space.
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace vdb_hand_made
{
struct Grid
{
  std::string name;
  // 1: a float per voxel; 3: three.
  int components{1};
  // "fog volume", "level set", "staggered", or empty for none.
  std::string cls{"fog volume"};
  // World = scale * index + translate.
  double scale{1.0};
  double translate[3]{};
  // A scalar voxel holds `value`; a vector one (value, 2 value, 3 value).
  float value{1.f};
};

struct Bytes
{
  std::string b;
  template <typename T>
  void put(T v)
  {
    b.append(reinterpret_cast<const char*>(&v), sizeof(T));
  }
  void str(std::string_view s)
  {
    put<uint32_t>(uint32_t(s.size()));
    b.append(s);
  }
  void zeros(std::size_t n) { b.append(n, '\0'); }
  void ones(std::size_t n) { b.append(n, '\xff'); }
};

inline std::string file(const std::vector<Grid>& grids)
{
  Bytes f;
  f.put<int64_t>(0x56444220);
  f.put<uint32_t>(224);
  f.zeros(8);         // library version
  f.put<uint8_t>(1);  // grid offsets
  f.zeros(36);        // UUID
  f.put<uint32_t>(0); // file metadata
  f.put<int32_t>(int32_t(grids.size()));

  for(const Grid& g : grids)
  {
    f.str(g.name);
    f.str(g.components == 3 ? "Tree_vec3s_5_4_3" : "Tree_float_5_4_3");
    f.str(""); // instance parent
    const std::size_t offsets = f.b.size();
    f.zeros(24);
    const int64_t pos = int64_t(f.b.size());

    f.put<uint32_t>(0x2); // active-mask compression only
    if(g.cls.empty())
    {
      f.put<uint32_t>(0);
    }
    else
    {
      f.put<uint32_t>(1);
      f.str("class");
      f.str("string");
      f.str(g.cls);
    }
    f.str("ScaleTranslateMap");
    for(double t : g.translate)
      f.put<double>(t);
    for(int i = 0; i < 3; i++)
      f.put<double>(g.scale);
    f.zeros(4 * 24);

    f.put<int32_t>(1); // buffers per leaf
    for(int c = 0; c < g.components; c++)
      f.put<float>(0.f); // background
    f.put<uint32_t>(0);  // tiles of the root
    f.put<uint32_t>(1);  // children of the root

    // The root's child at the origin: a 32^3 node whose first slot is a 16^3
    // node, whose first slot is the leaf.
    f.put<int32_t>(0);
    f.put<int32_t>(0);
    f.put<int32_t>(0);
    f.put<uint64_t>(1);
    f.zeros(4096 - 8);
    f.zeros(4096);
    f.put<int8_t>(0);
    f.put<uint64_t>(1);
    f.zeros(512 - 8);
    f.zeros(512);
    f.put<int8_t>(0);
    f.ones(64);

    // The buffer of the leaf: its mask again, then its 512 values.
    f.ones(64);
    f.put<int8_t>(0);
    for(int i = 0; i < 512; i++)
      for(int c = 0; c < g.components; c++)
        f.put<float>(g.value * float(c + 1));

    const int64_t end = int64_t(f.b.size());
    std::memcpy(f.b.data() + offsets, &pos, 8);
    std::memcpy(f.b.data() + offsets + 16, &end, 8);
  }
  return f.b;
}
}
