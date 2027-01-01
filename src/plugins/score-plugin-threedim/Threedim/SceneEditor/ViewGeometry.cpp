#include "ViewGeometry.hpp"

#include <Threedim/GeometryViewer/CloudPoints.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>

#include <QMatrix4x4>
#include <QQuaternion>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace Gfx::SceneEditor
{
namespace
{
constexpr uint32_t noIndex = 0xffffffffu;

uint8_t toByte(float v)
{
  return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f));
}

float linearToDisplay(float v)
{
  v = std::clamp(v, 0.f, 1.f);
  return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
}

//! Reads one attribute of a primitive, whatever its format, as floats.
struct AttributeReader
{
  const unsigned char* bytes{};
  std::size_t size{}, offset{}, stride{};
  ossia::vertex_format format{};
  int components{};
  //! Stored as bytes: colours of this kind are what the screen shows.
  bool normalizedBytes{};

  explicit operator bool() const noexcept { return bytes != nullptr; }

  static AttributeReader
  make(const ossia::mesh_primitive& prim, ossia::attribute_semantic semantic)
  {
    using F = ossia::vertex_format;
    for(const auto& a : prim.attributes)
    {
      if(a.semantic != semantic || a.buffer_index >= prim.vertex_buffers.size())
        continue;
      AttributeReader r;
      std::size_t elem = 0;
      switch(a.format)
      {
        case F::float1: r.components = 1; elem = 4; break;
        case F::float2: r.components = 2; elem = 8; break;
        case F::float3: r.components = 3; elem = 12; break;
        case F::float4: r.components = 4; elem = 16; break;
        case F::unorm8x4: r.components = 4; elem = 4; r.normalizedBytes = true; break;
        case F::uint8x4: r.components = 4; elem = 4; r.normalizedBytes = true; break;
        default: continue;
      }
      const auto& vb = prim.vertex_buffers[a.buffer_index];
      const auto* data = vb ? ossia::get_if<ossia::buffer_data>(&vb->resource) : nullptr;
      if(!data || !data->data || data->byte_size <= 0)
        continue;
      r.bytes = static_cast<const unsigned char*>(data->data.get());
      r.size = std::size_t(data->byte_size);
      r.offset = a.byte_offset;
      r.stride = a.byte_stride ? a.byte_stride : elem;
      r.format = a.format;
      return r;
    }
    return {};
  }

  bool read(std::size_t i, float out[4]) const
  {
    const std::size_t at = offset + i * stride;
    if(normalizedBytes)
    {
      if(at + 4 > size)
        return false;
      for(int c = 0; c < 4; c++)
        out[c] = bytes[at + c] / 255.f;
      return true;
    }
    if(at + std::size_t(components) * 4 > size)
      return false;
    std::memcpy(out, bytes + at, std::size_t(components) * 4);
    return true;
  }
};

struct Extractor
{
  ViewGeometry& out;
  const std::size_t maxTriangles;
  //! Bounds of the triangles, and of the points.
  QVector3D lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  bool anyTriangle{false};
  QVector3D plo{1e30f, 1e30f, 1e30f}, phi{-1e30f, -1e30f, -1e30f};
  bool anyPoint{false};
  //! Points still to be read in the scene: what the thinning goes by.
  uint64_t totalPoints{};

  void extend(QVector3D p)
  {
    lo = {std::min(lo.x(), p.x()), std::min(lo.y(), p.y()), std::min(lo.z(), p.z())};
    hi = {std::max(hi.x(), p.x()), std::max(hi.y(), p.y()), std::max(hi.z(), p.z())};
    anyTriangle = true;
  }

  void extendPoints(QVector3D p)
  {
    plo = {std::min(plo.x(), p.x()), std::min(plo.y(), p.y()), std::min(plo.z(), p.z())};
    phi = {std::max(phi.x(), p.x()), std::max(phi.y(), p.y()), std::max(phi.z(), p.z())};
    anyPoint = true;
  }

  std::size_t pointStep() const
  {
    return std::max<std::size_t>(1, (totalPoints + maxViewPoints - 1) / maxViewPoints);
  }

  void primitive(const ossia::mesh_primitive& prim, const QMatrix4x4& m)
  {
    using T = ossia::primitive_topology;
    using S = ossia::attribute_semantic;
    const AttributeReader pos = AttributeReader::make(prim, S::position);
    if(!pos || pos.components < 3 || pos.normalizedBytes)
      return;
    const AttributeReader nor = AttributeReader::make(prim, S::normal);
    const AttributeReader tex = AttributeReader::make(prim, S::texcoord0);
    const AttributeReader col = AttributeReader::make(prim, S::color0);

    // The indices, when there are any.
    const unsigned char* ibytes{};
    std::size_t isize = 0, ibytesSize = 0;
    if(prim.index_type == ossia::index_format::uint32)
      isize = 4;
    else if(prim.index_type == ossia::index_format::uint16)
      isize = 2;
    if(isize && prim.index_buffer && prim.index_count > 0)
    {
      const auto* data = ossia::get_if<ossia::buffer_data>(&prim.index_buffer->resource);
      if(!data || !data->data)
        return;
      ibytes = static_cast<const unsigned char*>(data->data.get());
      ibytesSize = std::size_t(data->byte_size);
    }
    const std::size_t count = ibytes ? prim.index_count : prim.vertex_count;
    // Which vertex of the buffers the k-th element is.
    auto source = [&](std::size_t k, std::size_t& i) {
      if(!ibytes)
      {
        i = k + prim.first_vertex;
        return true;
      }
      const std::size_t at = (k + prim.first_index) * isize;
      if(at + isize > ibytesSize)
        return false;
      int64_t v;
      if(isize == 4)
      {
        uint32_t u;
        std::memcpy(&u, ibytes + at, 4);
        v = u;
      }
      else
      {
        uint16_t u;
        std::memcpy(&u, ibytes + at, 2);
        v = u;
      }
      v += prim.vertex_offset;
      if(v < 0)
        return false;
      i = std::size_t(v) + prim.first_vertex;
      return true;
    };

    // The material: its base colour, and the texture of it.
    float base[4] = {0.8f, 0.8f, 0.8f, 1.f};
    const int32_t texIndex = -1;
    float cutoff = 0.f;
    if(prim.material)
    {
      for(int c = 0; c < 3; c++)
        base[c] = linearToDisplay(prim.material->base_color_factor[c]);
      base[3] = prim.material->base_color_factor[3];
      if(prim.material->alpha == ossia::alpha_mode::mask)
        cutoff = prim.material->alpha_cutoff;
      else if(prim.material->alpha == ossia::alpha_mode::blend)
        cutoff = 0.1f;
    }
    auto colour = [&](std::size_t i, uint8_t rgba[4]) {
      float c[4] = {1.f, 1.f, 1.f, 1.f};
      if(col && col.read(i, c))
      {
        if(col.components < 4)
          c[3] = 1.f;
        if(!col.normalizedBytes)
          for(int k = 0; k < 3; k++)
            c[k] = linearToDisplay(c[k]);
      }
      for(int k = 0; k < 4; k++)
        rgba[k] = toByte(c[k] * base[k]);
    };

    if(prim.topology == T::points)
    {
      const std::size_t step = pointStep();
      for(std::size_t k = 0; k < count; k += step)
      {
        std::size_t i;
        float p[4];
        if(!source(k, i) || !pos.read(i, p))
          continue;
        const QVector3D w = m.map(QVector3D{p[0], p[1], p[2]});
        ViewPoint pt;
        pt.position[0] = w.x();
        pt.position[1] = w.y();
        pt.position[2] = w.z();
        colour(i, pt.rgba);
        pt.radius = 0.f;
        out.points.push_back(pt);
        extendPoints(w);
      }
      out.sourcePoints += count;
      return;
    }
    if(prim.topology != T::triangles && prim.topology != T::triangle_strip)
      return;

    const QMatrix3x3 nm = m.normalMatrix();
    auto mapNormal = [&](const float n[3]) {
      return QVector3D{
          nm(0, 0) * n[0] + nm(0, 1) * n[1] + nm(0, 2) * n[2],
          nm(1, 0) * n[0] + nm(1, 1) * n[1] + nm(1, 2) * n[2],
          nm(2, 0) * n[0] + nm(2, 1) * n[1] + nm(2, 2) * n[2]};
    };

    // Only the vertices the primitive uses, numbered anew: several
    // primitives often share one large buffer.
    std::vector<uint32_t> remap;
    const std::size_t firstVertex = out.vertices.size();
    const std::size_t firstIndex = out.indices.size();
    auto vertex = [&](std::size_t i, uint32_t& index) {
      if(i < remap.size() && remap[i] != noIndex)
      {
        index = remap[i];
        return true;
      }
      float p[4];
      if(!pos.read(i, p))
        return false;
      ViewVertex v{};
      const QVector3D w = m.map(QVector3D{p[0], p[1], p[2]});
      v.position[0] = w.x();
      v.position[1] = w.y();
      v.position[2] = w.z();
      extend(w);
      float n[4];
      if(nor && nor.components >= 3 && nor.read(i, n))
      {
        const QVector3D wn = mapNormal(n).normalized();
        v.normal[0] = wn.x();
        v.normal[1] = wn.y();
        v.normal[2] = wn.z();
      }
      float t[4];
      if(tex && tex.components >= 2 && tex.read(i, t))
      {
        v.uv[0] = t[0];
        v.uv[1] = t[1];
      }
      colour(i, v.rgba);
      if(i >= remap.size())
        remap.resize(i + 1, noIndex);
      index = uint32_t(out.vertices.size());
      remap[i] = index;
      out.vertices.push_back(v);
      return true;
    };
    auto triangle = [&](std::size_t a, std::size_t b, std::size_t c) {
      std::size_t i[3];
      uint32_t v[3];
      if(!source(a, i[0]) || !source(b, i[1]) || !source(c, i[2]))
        return;
      if(out.indices.size() / 3 >= maxTriangles)
      {
        float p[4];
        for(const std::size_t k : i)
          if(pos.read(k, p))
            extend(m.map(QVector3D{p[0], p[1], p[2]}));
        return;
      }
      if(vertex(i[0], v[0]) && vertex(i[1], v[1]) && vertex(i[2], v[2]))
        out.indices.insert(out.indices.end(), {v[0], v[1], v[2]});
    };
    if(prim.topology == T::triangles)
      for(std::size_t k = 0; k + 2 < count; k += 3)
        triangle(k, k + 1, k + 2);
    else
      for(std::size_t k = 0; k + 2 < count; k++)
        (k & 1) ? triangle(k + 1, k, k + 2) : triangle(k, k + 1, k + 2);

    if(out.indices.size() == firstIndex)
      return;

    if(!nor || nor.components < 3)
    {
      // No normals in the file: those of the faces, averaged at each vertex.
      std::vector<QVector3D> sum(out.vertices.size() - firstVertex);
      for(std::size_t k = firstIndex; k + 2 < out.indices.size(); k += 3)
      {
        const auto& a = out.vertices[out.indices[k]];
        const auto& b = out.vertices[out.indices[k + 1]];
        const auto& c = out.vertices[out.indices[k + 2]];
        const QVector3D pa{a.position[0], a.position[1], a.position[2]};
        const QVector3D pb{b.position[0], b.position[1], b.position[2]};
        const QVector3D pc{c.position[0], c.position[1], c.position[2]};
        const QVector3D fn = QVector3D::crossProduct(pb - pa, pc - pa);
        for(int j = 0; j < 3; j++)
          sum[out.indices[k + j] - firstVertex] += fn;
      }
      for(std::size_t k = 0; k < sum.size(); k++)
      {
        const QVector3D n = sum[k].normalized();
        auto& v = out.vertices[firstVertex + k];
        v.normal[0] = n.x();
        v.normal[1] = n.y();
        v.normal[2] = n.z();
      }
    }

    // Joined to the previous run when it draws the same way.
    if(!out.parts.empty() && out.parts.back().texture == texIndex
       && out.parts.back().alphaCutoff == cutoff
       && out.parts.back().firstIndex + out.parts.back().indexCount == firstIndex)
      out.parts.back().indexCount += uint32_t(out.indices.size() - firstIndex);
    else
      out.parts.push_back(
          {uint32_t(firstIndex), uint32_t(out.indices.size() - firstIndex), texIndex, cutoff});
  }

  void cloud(const ossia::primitive_cloud_component& c, const QMatrix4x4& m)
  {
    // The same points the shaded view draws; here a thinning of them is
    // enough, to find what a click is on.
    const auto cloud = GeometryViewer::cloudPoints(c);
    if(!cloud || !cloud->points)
      return;
    out.keep.push_back(cloud);
    out.splats = out.splats || cloud->splats;
    out.sourcePoints += cloud->source_count;
    const float enlarge = std::cbrt(std::max(1e-20f, float(std::abs(m.determinant()))));
    const auto& pts = *cloud->points;
    const std::size_t count = std::min(pts.size(), maxViewPoints);
    out.points.reserve(out.points.size() + count);
    for(std::size_t i = 0; i < count; i++)
    {
      const auto& src = pts[i];
      const QVector3D w = m.map(QVector3D{src.position[0], src.position[1], src.position[2]});
      ViewPoint pt;
      pt.position[0] = w.x();
      pt.position[1] = w.y();
      pt.position[2] = w.z();
      std::memcpy(pt.rgba, src.rgba, 4);
      pt.radius = 0.5f * src.width * enlarge;
      out.points.push_back(pt);
    }
    // Where the bulk of the cloud is, not its strays.
    const auto& b = cloud->bounds;
    for(int i = 0; i < 8; i++)
      extendPoints(m.map(QVector3D{
          (i & 1) ? b.max[0] : b.min[0], (i & 2) ? b.max[1] : b.min[1],
          (i & 4) ? b.max[2] : b.min[2]}));
  }

  void node(const ossia::scene_node& n, QMatrix4x4 m, int depth)
  {
    if(!n.children || depth > 256)
      return;
    for(const auto& payload : *n.children)
    {
      if(auto* t = ossia::get_if<ossia::scene_transform>(&payload))
      {
        // A transform applies to what follows it in its node.
        m.translate(t->translation[0], t->translation[1], t->translation[2]);
        m.rotate(QQuaternion{t->rotation[3], t->rotation[0], t->rotation[1], t->rotation[2]});
        m.scale(t->scale[0], t->scale[1], t->scale[2]);
      }
      else if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
      {
        if(*mesh)
          for(const auto& prim : (*mesh)->primitives)
            primitive(prim, m);
      }
      else if(auto* pc = ossia::get_if<ossia::primitive_cloud_component_ptr>(&payload))
      {
        if(*pc)
          cloud(**pc, m);
      }
      else if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
      {
        if(*child)
          node(**child, m, depth + 1);
      }
    }
  }

  static uint64_t countPoints(const ossia::scene_node& n, int depth)
  {
    uint64_t res = 0;
    if(!n.children || depth > 256)
      return res;
    for(const auto& payload : *n.children)
    {
      if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
      {
        if(*mesh)
          for(const auto& prim : (*mesh)->primitives)
            if(prim.topology == ossia::primitive_topology::points)
              res += prim.index_count ? prim.index_count : prim.vertex_count;
      }
      else if(auto* pc = ossia::get_if<ossia::primitive_cloud_component_ptr>(&payload))
      {
        if(*pc)
          res += (*pc)->primitive_count;
      }
      else if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
      {
        if(*child)
          res += countPoints(**child, depth + 1);
      }
    }
    return res;
  }

  void finish()
  {
    if(anyTriangle && anyPoint)
    {
      out.boundsMin = {std::min(lo.x(), plo.x()), std::min(lo.y(), plo.y()),
                       std::min(lo.z(), plo.z())};
      out.boundsMax = {std::max(hi.x(), phi.x()), std::max(hi.y(), phi.y()),
                       std::max(hi.z(), phi.z())};
    }
    else if(anyTriangle)
    {
      out.boundsMin = lo;
      out.boundsMax = hi;
    }
    else if(anyPoint)
    {
      out.boundsMin = plo;
      out.boundsMax = phi;
    }
  }
};
}

namespace
{
//! Fewer triangles than this are all looked at.
constexpr std::size_t maxLeafTriangles = 16;

struct Centre
{
  float at[3];
  uint32_t triangle;
};

struct BoxBuilder
{
  ViewGeometry& g;
  std::vector<Centre>& centres;

  //! Returns the number of the box it made.
  uint32_t build(std::size_t first, std::size_t count)
  {
    const auto self = uint32_t(g.boxes.size());
    g.boxes.emplace_back();
    ViewGeometry::Box box{
        .lo = {1e30f, 1e30f, 1e30f}, .first = uint32_t(first), .hi = {-1e30f, -1e30f, -1e30f}, .count = 0};
    if(count <= maxLeafTriangles)
    {
      box.count = uint32_t(count);
      for(std::size_t i = first; i < first + count; i++)
        for(int k = 0; k < 3; k++)
        {
          const auto& p = g.vertices[g.indices[3 * std::size_t(centres[i].triangle) + k]].position;
          for(int c = 0; c < 3; c++)
          {
            box.lo[c] = std::min(box.lo[c], p[c]);
            box.hi[c] = std::max(box.hi[c], p[c]);
          }
        }
    }
    else
    {
      // In two halves, along the longest side.
      float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
      const auto begin = centres.begin() + std::ptrdiff_t(first);
      for(auto it = begin; it != begin + std::ptrdiff_t(count); ++it)
        for(int c = 0; c < 3; c++)
        {
          lo[c] = std::min(lo[c], it->at[c]);
          hi[c] = std::max(hi[c], it->at[c]);
        }
      int axis = 0;
      for(int c = 1; c < 3; c++)
        if(hi[c] - lo[c] > hi[axis] - lo[axis])
          axis = c;
      const std::size_t half = count / 2;
      std::nth_element(
          begin, begin + std::ptrdiff_t(half), begin + std::ptrdiff_t(count),
          [axis](const Centre& a, const Centre& b) { return a.at[axis] < b.at[axis]; });
      const uint32_t one = build(first, half);
      const uint32_t two = build(first + half, count - half);
      box.first = two;
      for(int c = 0; c < 3; c++)
      {
        box.lo[c] = std::min(g.boxes[one].lo[c], g.boxes[two].lo[c]);
        box.hi[c] = std::max(g.boxes[one].hi[c], g.boxes[two].hi[c]);
      }
    }
    g.boxes[self] = box;
    return self;
  }
};

//! Whether a ray enters a box before `best` (negative: anywhere ahead).
bool entersBox(
    const ViewGeometry::Box& box, const QVector3D& origin, const QVector3D& direction,
    float best)
{
  float from = 0.f, to = best < 0.f ? std::numeric_limits<float>::infinity() : best;
  for(int c = 0; c < 3; c++)
  {
    if(direction[c] == 0.f)
    {
      if(origin[c] < box.lo[c] || origin[c] > box.hi[c])
        return false;
      continue;
    }
    const float a = (box.lo[c] - origin[c]) / direction[c];
    const float b = (box.hi[c] - origin[c]) / direction[c];
    from = std::max(from, std::min(a, b));
    to = std::min(to, std::max(a, b));
  }
  // A flat box is entered where it is left, up to the rounding.
  return from <= to + 1e-5f * std::abs(to);
}
}

void ViewGeometry::buildBoxes()
{
  boxes.clear();
  order.clear();
  const std::size_t n = triangles();
  if(n <= maxLeafTriangles)
    return;
  std::vector<Centre> centres(n);
  for(std::size_t t = 0; t < n; t++)
  {
    const auto& a = vertices[indices[3 * t]].position;
    const auto& b = vertices[indices[3 * t + 1]].position;
    const auto& c = vertices[indices[3 * t + 2]].position;
    for(int k = 0; k < 3; k++)
    {
      // An order is needed: what is not a number has none.
      const float sum = a[k] + b[k] + c[k];
      centres[t].at[k] = std::isfinite(sum) ? sum : 0.f;
    }
    centres[t].triangle = uint32_t(t);
  }
  boxes.reserve(4 * n / maxLeafTriangles);
  BoxBuilder{*this, centres}.build(0, n);
  boxes.shrink_to_fit();
  order.reserve(n);
  for(const auto& c : centres)
    order.push_back(c.triangle);
}

float ViewGeometry::intersect(
    QVector3D origin, QVector3D direction, std::size_t* tested) const
{
  float best = -1.f;
  const auto test = [&](std::size_t triangle) {
    if(tested)
      ++*tested;
    const auto& a = vertices[indices[3 * triangle]].position;
    const auto& b = vertices[indices[3 * triangle + 1]].position;
    const auto& c = vertices[indices[3 * triangle + 2]].position;
    const QVector3D pa{a[0], a[1], a[2]};
    const QVector3D e1 = QVector3D{b[0], b[1], b[2]} - pa, e2 = QVector3D{c[0], c[1], c[2]} - pa;
    const QVector3D h = QVector3D::crossProduct(direction, e2);
    const float det = QVector3D::dotProduct(e1, h);
    if(std::abs(det) < 1e-12f)
      return;
    const float inv = 1.f / det;
    const QVector3D s = origin - pa;
    const float u = inv * QVector3D::dotProduct(s, h);
    if(u < 0.f || u > 1.f)
      return;
    const QVector3D q = QVector3D::crossProduct(s, e1);
    const float v = inv * QVector3D::dotProduct(direction, q);
    if(v < 0.f || u + v > 1.f)
      return;
    const float t = inv * QVector3D::dotProduct(e2, q);
    if(t > 1e-6f && (best < 0.f || t < best))
      best = t;
  };

  if(boxes.empty())
  {
    for(std::size_t t = 0, n = triangles(); t < n; t++)
      test(t);
    return best;
  }

  // Each level halves the triangles: never deeper than their number has bits.
  std::array<uint32_t, 64> waiting;
  std::size_t count = 0;
  waiting[count++] = 0;
  while(count > 0)
  {
    const uint32_t i = waiting[--count];
    const Box& box = boxes[i];
    if(!entersBox(box, origin, direction, best))
      continue;
    if(box.count > 0)
    {
      for(uint32_t k = box.first; k < box.first + box.count; k++)
        test(order[k]);
      continue;
    }
    waiting[count++] = box.first;
    waiting[count++] = i + 1;
  }
  return best;
}

float ViewGeometry::nearestPoint(
    QVector3D origin, QVector3D direction, float tangent, float slack, float& along) const
{
  float best = -1.f;
  for(const auto& p : points)
  {
    const QVector3D d = QVector3D{p.position[0], p.position[1], p.position[2]} - origin;
    const float t = QVector3D::dotProduct(d, direction);
    if(t <= 0.f)
      continue;
    const float off = (d - t * direction).length();
    // Within the cone of the click, or inside the point's own disc.
    if(off > std::max({tangent * t, p.radius, slack}))
      continue;
    if(best < 0.f || t < along)
    {
      best = off;
      along = t;
    }
  }
  return best;
}

std::shared_ptr<const ViewGeometry>
extractViewGeometry(const ossia::scene_state& scene, std::size_t maxTriangles)
{
  auto res = std::make_shared<ViewGeometry>();
  if(!scene.roots)
    return res;
  Extractor e{.out = *res, .maxTriangles = maxTriangles};
  for(const auto& r : *scene.roots)
    if(r)
      e.totalPoints += Extractor::countPoints(*r, 0);
  for(const auto& r : *scene.roots)
    if(r)
      e.node(*r, {}, 0);
  e.finish();
  res->buildBoxes();
  return res;
}

std::shared_ptr<const ViewGeometry> shapeViewGeometry(NodeKind kind)
{
  static std::array<std::shared_ptr<const ViewGeometry>, nodeKindCount> shapes;
  if(kind < NodeKind::Cube || kind > NodeKind::Torus)
    return {};
  auto& slot = shapes[std::size_t(kind)];
  if(slot)
    return slot;
  const auto shape = SceneBuilder::makeShape(kind);
  auto g = std::make_shared<ViewGeometry>();
  const std::size_t count = shape.positions ? shape.positions->size() / 3 : 0;
  g->vertices.resize(count);
  QVector3D lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  for(std::size_t i = 0; i < count; i++)
  {
    auto& v = g->vertices[i];
    for(int c = 0; c < 3; c++)
    {
      v.position[c] = (*shape.positions)[3 * i + c];
      v.normal[c] = shape.normals && shape.normals->size() > 3 * i + c
                        ? (*shape.normals)[3 * i + c]
                        : 0.f;
      lo[c] = std::min(lo[c], v.position[c]);
      hi[c] = std::max(hi[c], v.position[c]);
    }
    if(shape.texcoords && shape.texcoords->size() > 2 * i + 1)
    {
      v.uv[0] = (*shape.texcoords)[2 * i];
      v.uv[1] = (*shape.texcoords)[2 * i + 1];
    }
    v.rgba[0] = v.rgba[1] = v.rgba[2] = v.rgba[3] = 255;
  }
  if(shape.indices)
    g->indices = *shape.indices;
  g->parts.push_back({0, uint32_t(g->indices.size()), -1, 0.f});
  if(count > 0)
  {
    g->boundsMin = lo;
    g->boundsMax = hi;
  }
  slot = g;
  return slot;
}
}
