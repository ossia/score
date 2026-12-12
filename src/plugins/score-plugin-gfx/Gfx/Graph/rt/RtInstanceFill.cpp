#include <Gfx/Graph/rt/RtInstanceFill.hpp>

#include <Gfx/Graph/Utils.hpp>

#include <algorithm>
#include <cstring>

namespace score::gfx
{

static_assert(sizeof(RtInstanceFill::Group) == 96);

static const QString instanceFillShaderSource = QStringLiteral(R"_(
#version 450

layout(local_size_x = 64) in;

struct Group {
    mat4 model;
    uint first;
    uint count;
    uint slot_base;
    uint flags;
    uint custom_mask;
    uint sbt_flags;
    uint blas_lo;
    uint blas_hi;
};

layout(std430, binding = 0) readonly buffer Attribs { float attribs[]; };
layout(std430, binding = 1) readonly buffer Groups { Group groups[]; };
layout(std430, binding = 2) writeonly buffer Records { uint records[]; };
layout(std140, binding = 3) uniform FillParams {
    uint total;            // records of one variant
    uint group_count;      // groups of one variant
    uint variant_count;
    uint slot_words;
    uint matrix_word;
    uint translation_word;
    // Workgroups along X, for a dispatch spread across Y past the backend's
    // per-dimension limit.
    uint num_workgroups_x;
    uint pad;
};

void main()
{
    uint i = gl_GlobalInvocationID.y * num_workgroups_x * gl_WorkGroupSize.x
             + gl_GlobalInvocationID.x;
    if(i >= total * variant_count)
        return;
    uint v = i / total;
    uint k = i - v * total;

    // The last group of the variant that starts at or before k.
    uint base = v * group_count;
    uint lo = 0u;
    uint hi = group_count;
    while(hi - lo > 1u)
    {
        uint mid = (lo + hi) >> 1u;
        if(groups[base + mid].first <= k)
            lo = mid;
        else
            hi = mid;
    }
    uint g = base + lo;

    uint s = (groups[g].slot_base + (k - groups[g].first)) * slot_words;
    uint tw = s + translation_word;
    vec3 t = vec3(attribs[tw], attribs[tw + 1u], attribs[tw + 2u]);
    mat3 l = mat3(1.0);
    if((groups[g].flags & 1u) != 0u)
    {
        uint mw = s + matrix_word;
        l = mat3(
            attribs[mw], attribs[mw + 1u], attribs[mw + 2u],
            attribs[mw + 4u], attribs[mw + 5u], attribs[mw + 6u],
            attribs[mw + 8u], attribs[mw + 9u], attribs[mw + 10u]);
    }
    // model * (l * p + t): what the rasterizer draws the instance with.
    mat4 m = groups[g].model * mat4(vec4(l[0], 0.0), vec4(l[1], 0.0), vec4(l[2], 0.0), vec4(t, 1.0));

    // VkAccelerationStructureInstanceKHR: three rows of the transform, then
    // custom index and mask, table offset and flags, the bottom level.
    uint o = i * 16u;
    for(int r = 0; r < 3; r++)
        for(int c = 0; c < 4; c++)
            records[o + uint(r * 4 + c)] = floatBitsToUint(m[c][r]);
    records[o + 12u] = groups[g].custom_mask;
    records[o + 13u] = groups[g].sbt_flags;
    records[o + 14u] = groups[g].blas_lo;
    records[o + 15u] = groups[g].blas_hi;
}
)_");

RtInstanceFill::Group RtInstanceFill::group(
    const float model[16], uint32_t first, uint32_t count, uint32_t slotBase,
    bool hasMatrix, uint32_t customIndex, uint8_t mask, uint32_t sbtOffset,
    uint32_t instanceFlags, uint64_t blas) noexcept
{
  Group g;
  std::memcpy(g.model, model, sizeof(g.model));
  g.first = first;
  g.count = count;
  g.slot_base = slotBase;
  g.flags = hasMatrix ? HasMatrix : 0u;
  g.custom_mask = (customIndex & 0x00FFFFFFu) | (uint32_t(mask) << 24);
  g.sbt_flags = (sbtOffset & 0x00FFFFFFu) | ((instanceFlags & 0xFFu) << 24);
  g.blas_lo = uint32_t(blas & 0xFFFFFFFFull);
  g.blas_hi = uint32_t(blas >> 32);
  return g;
}

std::array<uint32_t, 16> RtInstanceFill::record(
    const Group& g, const float* slot, const SlotLayout& layout) noexcept
{
  const float* t = slot + layout.translation / 4u;
  // Columns of the instance's own transform.
  float inst[4][4]{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {t[0], t[1], t[2], 1}};
  if(g.flags & HasMatrix)
  {
    const float* m = slot + layout.matrix / 4u;
    for(int c = 0; c < 3; c++)
      for(int r = 0; r < 3; r++)
        inst[c][r] = m[c * 4 + r];
  }
  std::array<uint32_t, 16> out{};
  for(int r = 0; r < 3; r++)
    for(int c = 0; c < 4; c++)
    {
      float v = 0.f;
      for(int k = 0; k < 4; k++)
        v += g.model[k * 4 + r] * inst[c][k];
      std::memcpy(&out[r * 4 + c], &v, 4);
    }
  out[12] = g.custom_mask;
  out[13] = g.sbt_flags;
  out[14] = g.blas_lo;
  out[15] = g.blas_hi;
  return out;
}

bool RtInstanceFill::init(RenderState& state)
{
  QRhi& rhi = *state.rhi;
  if(!rhi.isFeatureSupported(QRhi::Compute))
    return false;
  if(const int maxDim = rhi.resourceLimit(QRhi::MaxThreadGroupsPerDimension); maxDim > 0)
    m_maxWorkgroupsPerDim = maxDim;
  try
  {
    m_shader = makeCompute(state, instanceFillShaderSource);
  }
  catch(const std::exception& e)
  {
    qWarning() << "RtInstanceFill: failed to compile shader:" << e.what();
    return false;
  }
  m_params = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32);
  m_params->setName("RtInstanceFill::params");
  if(!m_params->create())
  {
    release();
    return false;
  }
  m_pipeline = rhi.newComputePipeline();
  m_pipeline->setName("RtInstanceFill");
  m_pipeline->setShaderStage(QRhiShaderStage(QRhiShaderStage::Compute, m_shader));
  return true;
}

void RtInstanceFill::release()
{
  delete m_pipeline;
  m_pipeline = nullptr;
  delete m_srb;
  m_srb = nullptr;
  for(QRhiBuffer** b : {&m_params, &m_groups, &m_records})
  {
    delete *b;
    *b = nullptr;
  }
  m_uploaded.clear();
  m_attribsId = 0;
  m_srbDirty = true;
  m_dispatchX = m_dispatchY = 0;
}

// A static storage buffer of at least `bytes`, grown by half over what is
// asked for. True when it was (re)made.
static bool growStorage(QRhi& rhi, QRhiBuffer*& buf, quint64 bytes, const char* name)
{
  if(buf && quint64(buf->size()) >= bytes)
    return false;
  delete buf;
  buf = rhi.newBuffer(
      QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(bytes + bytes / 2));
  buf->setName(name);
  if(!buf->create())
  {
    delete buf;
    buf = nullptr;
  }
  return true;
}

bool RtInstanceFill::prepare(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QRhiBuffer* attribs, const SlotLayout& layout,
    std::span<const Group> groups, uint32_t variants, uint32_t total)
{
  m_dispatchX = m_dispatchY = 0;
  if(!m_pipeline || !m_params || !attribs || groups.empty() || variants == 0 || total == 0
     || groups.size() % variants != 0)
    return false;
  if((layout.stride | layout.matrix | layout.translation) % 4u)
    return false;
  const uint64_t records = uint64_t(variants) * total;
  // A QRhi buffer's size is 32 bits.
  if(records * RecordBytes + records * RecordBytes / 2 > 0xFFFFFFFFull)
    return false;

  if(growStorage(rhi, m_groups, groups.size() * sizeof(Group), "RtInstanceFill::groups"))
  {
    m_uploaded.clear();
    m_srbDirty = true;
  }
  if(growStorage(rhi, m_records, records * RecordBytes, "RtInstanceFill::records"))
    m_srbDirty = true;
  if(!m_groups || !m_records)
    return false;

  if(m_uploaded.size() != groups.size()
     || !std::equal(groups.begin(), groups.end(), m_uploaded.begin()))
  {
    res.uploadStaticBuffer(
        m_groups, 0, quint32(groups.size() * sizeof(Group)), groups.data());
    m_uploaded.assign(groups.begin(), groups.end());
  }

  const int64_t maxGroups = std::max(1, m_maxWorkgroupsPerDim);
  const int64_t workgroups = (int64_t(records) + LocalSize - 1) / LocalSize;
  if(workgroups <= maxGroups)
  {
    m_dispatchX = int(workgroups);
    m_dispatchY = 1;
  }
  else
  {
    m_dispatchX = int(maxGroups);
    m_dispatchY = int((workgroups + maxGroups - 1) / maxGroups);
  }

  const uint32_t data[8]{
      total,
      uint32_t(groups.size() / variants),
      variants,
      layout.stride / 4u,
      layout.matrix / 4u,
      layout.translation / 4u,
      uint32_t(m_dispatchX),
      0u};
  res.updateDynamicBuffer(m_params, 0, sizeof(data), data);

  // The buffers may have been reallocated since the bindings were made: a
  // buffer freed and reallocated can come back at the same address.
  if(const quint64 id = attribs->globalResourceId(); id != m_attribsId)
  {
    m_attribsId = id;
    m_srbDirty = true;
  }
  if(m_srbDirty)
  {
    if(!m_srb)
    {
      m_srb = rhi.newShaderResourceBindings();
      m_srb->setName("RtInstanceFill::srb");
    }
    m_srb->setBindings({
        QRhiShaderResourceBinding::bufferLoad(
            0, QRhiShaderResourceBinding::ComputeStage, attribs),
        QRhiShaderResourceBinding::bufferLoad(
            1, QRhiShaderResourceBinding::ComputeStage, m_groups),
        QRhiShaderResourceBinding::bufferStore(
            2, QRhiShaderResourceBinding::ComputeStage, m_records),
        QRhiShaderResourceBinding::uniformBuffer(
            3, QRhiShaderResourceBinding::ComputeStage, m_params),
    });
    if(!m_srb->create())
    {
      m_dispatchX = m_dispatchY = 0;
      return false;
    }
    m_srbDirty = false;
    if(!m_pipeline->shaderResourceBindings())
    {
      m_pipeline->setShaderResourceBindings(m_srb);
      if(!m_pipeline->create())
      {
        m_dispatchX = m_dispatchY = 0;
        return false;
      }
    }
  }
  return true;
}

void RtInstanceFill::dispatch(QRhiCommandBuffer& cb)
{
  if(!m_pipeline || !m_srb || m_dispatchX <= 0)
    return;
  cb.setComputePipeline(m_pipeline);
  cb.setShaderResources(m_srb);
  cb.dispatch(m_dispatchX, m_dispatchY, 1);
}

}
