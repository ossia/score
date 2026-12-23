#include <Gfx/Graph/rt/RtSkinDeform.hpp>

#include <Gfx/Graph/Utils.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace score::gfx
{

static_assert(sizeof(RtSkinDeform::Job) == 16);

static const QString skinDeformShaderSource = QStringLiteral(R"_(
#version 450

layout(local_size_x = 64) in;

struct Job {
    uint first;
    uint count;
    uint source;
    uint skeleton;
};

layout(std430, binding = 0) readonly buffer Positions { vec4 positions[]; };
layout(std430, binding = 1) readonly buffer Normals { vec4 normals[]; };
layout(std430, binding = 2) readonly buffer Tangents { vec4 tangents[]; };
layout(std430, binding = 3) readonly buffer Skin { uint skin[]; };
layout(std430, binding = 4) readonly buffer Joints { mat4 joints[]; };
layout(std430, binding = 5) readonly buffer Jobs { Job jobs[]; };
layout(std430, binding = 6) buffer OutPositions { vec4 out_positions[]; };
layout(std430, binding = 7) writeonly buffer OutNormals { vec4 out_normals[]; };
layout(std430, binding = 8) writeonly buffer OutTangents { vec4 out_tangents[]; };
layout(std430, binding = 9) writeonly buffer OutPrevious { vec4 out_previous[]; };
layout(std140, binding = 10) uniform DeformParams {
    uint total;
    uint job_count;
    // The position buffer does not hold the last pose of these vertices.
    uint fresh;
    // Workgroups along X, for a dispatch spread across Y past the backend's
    // per-dimension limit.
    uint num_workgroups_x;
};

// A joint index past the matrices there are contributes nothing, as in
// RtSkinDeform::pose: reading past the buffer is undefined, and what comes
// back would go into the positions a bottom level is built from.
mat4 jointMatrix(uint j)
{
    return j < uint(joints.length()) ? joints[j] : mat4(0.0);
}

void main()
{
    uint i = gl_GlobalInvocationID.y * num_workgroups_x * gl_WorkGroupSize.x
             + gl_GlobalInvocationID.x;
    if(i >= total)
        return;

    // The last job that starts at or before i.
    uint lo = 0u;
    uint hi = job_count;
    while(hi - lo > 1u)
    {
        uint mid = (lo + hi) >> 1u;
        if(jobs[mid].first <= i)
            lo = mid;
        else
            hi = mid;
    }
    Job job = jobs[lo];
    uint v = job.source + (i - job.first);

    uint s = v * 6u;
    vec4 w = vec4(unpackHalf2x16(skin[s + 4u]), unpackHalf2x16(skin[s + 5u]));
    float wsum = w.x + w.y + w.z + w.w;
    mat4 m = mat4(1.0);
    if(wsum >= 1e-5)
    {
        w /= wsum;
        m = w.x * jointMatrix(job.skeleton + skin[s])
          + w.y * jointMatrix(job.skeleton + skin[s + 1u])
          + w.z * jointMatrix(job.skeleton + skin[s + 2u])
          + w.w * jointMatrix(job.skeleton + skin[s + 3u]);
    }

    vec3 p = (m * vec4(positions[v].xyz, 1.0)).xyz;

    // The cofactors of the linear part: its inverse transpose times its
    // determinant, which also exists when it flattens the mesh.
    mat3 l = mat3(m);
    mat3 c = mat3(cross(l[1], l[2]), cross(l[2], l[0]), cross(l[0], l[1]));
    vec3 n = (dot(l[0], c[0]) < 0.0 ? -1.0 : 1.0) * (c * normals[v].xyz);
    float nn = dot(n, n);
    n = nn > 1e-24 ? n * inversesqrt(nn) : vec3(0.0);

    vec4 tangent = tangents[v];
    vec3 t = l * tangent.xyz;
    float tt = dot(t, t);
    t = tt > 1e-24 ? t * inversesqrt(tt) : vec3(0.0);

    out_previous[i] = fresh != 0u ? vec4(p, 1.0) : out_positions[i];
    out_positions[i] = vec4(p, 1.0);
    out_normals[i] = vec4(n, 0.0);
    out_tangents[i] = vec4(t, tangent.w);
}
)_");

RtSkinDeform::Vertex RtSkinDeform::pose(
    const Vertex& bind, const uint32_t joint[4], const float weight[4],
    std::span<const float> joints, uint32_t skeleton) noexcept
{
  // Column-major, as the shader's.
  float m[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  const float wsum = weight[0] + weight[1] + weight[2] + weight[3];
  if(wsum >= 1e-5f)
  {
    std::fill(std::begin(m), std::end(m), 0.f);
    for(int k = 0; k < 4; k++)
    {
      const std::size_t at = (std::size_t(skeleton) + joint[k]) * 16;
      if(at + 16 > joints.size())
        continue;
      for(int e = 0; e < 16; e++)
        m[e] += weight[k] / wsum * joints[at + e];
    }
  }
  const auto col = [&](int c, int r) { return m[c * 4 + r]; };
  const auto cross = [](const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
  };
  const auto normalize = [](float v[3]) {
    const float d = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    const float s = d > 1e-24f ? 1.f / std::sqrt(d) : 0.f;
    for(int k = 0; k < 3; k++)
      v[k] *= s;
  };

  Vertex out;
  for(int r = 0; r < 3; r++)
  {
    out.position[r] = col(0, r) * bind.position[0] + col(1, r) * bind.position[1]
                      + col(2, r) * bind.position[2] + col(3, r);
    out.tangent[r] = col(0, r) * bind.tangent[0] + col(1, r) * bind.tangent[1]
                     + col(2, r) * bind.tangent[2];
  }
  const float l0[3]{m[0], m[1], m[2]}, l1[3]{m[4], m[5], m[6]}, l2[3]{m[8], m[9], m[10]};
  float c0[3], c1[3], c2[3];
  cross(l1, l2, c0);
  cross(l2, l0, c1);
  cross(l0, l1, c2);
  const float det = l0[0] * c0[0] + l0[1] * c0[1] + l0[2] * c0[2];
  const float sign = det < 0.f ? -1.f : 1.f;
  for(int r = 0; r < 3; r++)
    out.normal[r] = sign
                    * (c0[r] * bind.normal[0] + c1[r] * bind.normal[1]
                       + c2[r] * bind.normal[2]);
  normalize(out.normal);
  normalize(out.tangent);
  return out;
}

bool RtSkinDeform::init(RenderState& state)
{
  QRhi& rhi = *state.rhi;
  if(!rhi.isFeatureSupported(QRhi::Compute))
    return false;
  if(const int maxDim = rhi.resourceLimit(QRhi::MaxThreadGroupsPerDimension); maxDim > 0)
    m_maxWorkgroupsPerDim = maxDim;
  try
  {
    m_shader = makeCompute(state, skinDeformShaderSource);
  }
  catch(const std::exception& e)
  {
    qWarning() << "RtSkinDeform: failed to compile shader:" << e.what();
    return false;
  }
  m_params = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16);
  m_params->setName("RtSkinDeform::params");
  if(!m_params->create())
  {
    release();
    return false;
  }
  m_pipeline = rhi.newComputePipeline();
  m_pipeline->setName("RtSkinDeform");
  m_pipeline->setShaderStage(QRhiShaderStage(QRhiShaderStage::Compute, m_shader));
  return true;
}

void RtSkinDeform::release()
{
  delete m_pipeline;
  m_pipeline = nullptr;
  delete m_srb;
  m_srb = nullptr;
  for(QRhiBuffer** b : {&m_params, &m_jobs})
  {
    delete *b;
    *b = nullptr;
  }
  m_uploaded.clear();
  m_bound = {};
  m_srbDirty = true;
  m_dispatchX = m_dispatchY = 0;
}

bool RtSkinDeform::prepare(
    QRhi& rhi, QRhiResourceUpdateBatch& res, const Buffers& b, std::span<const Job> jobs,
    uint32_t total, bool fresh)
{
  m_dispatchX = m_dispatchY = 0;
  QRhiBuffer* const external[9]{b.positions,    b.normals,    b.tangents,
                                b.skin,         b.joints,     b.outPositions,
                                b.outNormals,   b.outTangents, b.outPrevious};
  if(!m_pipeline || !m_params || jobs.empty() || total == 0)
    return false;
  for(QRhiBuffer* buf : external)
    if(!buf)
      return false;

  const quint64 jobBytes = jobs.size() * sizeof(Job);
  if(!m_jobs || quint64(m_jobs->size()) < jobBytes)
  {
    delete m_jobs;
    m_jobs = rhi.newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(jobBytes + jobBytes / 2));
    m_jobs->setName("RtSkinDeform::jobs");
    if(!m_jobs->create())
    {
      delete m_jobs;
      m_jobs = nullptr;
      return false;
    }
    m_uploaded.clear();
    m_srbDirty = true;
  }
  if(m_uploaded.size() != jobs.size()
     || !std::equal(jobs.begin(), jobs.end(), m_uploaded.begin()))
  {
    res.uploadStaticBuffer(m_jobs, 0, quint32(jobBytes), jobs.data());
    m_uploaded.assign(jobs.begin(), jobs.end());
  }

  const int64_t maxGroups = std::max(1, m_maxWorkgroupsPerDim);
  const int64_t workgroups = (int64_t(total) + LocalSize - 1) / LocalSize;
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

  const uint32_t data[4]{total, uint32_t(jobs.size()), fresh ? 1u : 0u, uint32_t(m_dispatchX)};
  res.updateDynamicBuffer(m_params, 0, sizeof(data), data);

  // The buffers may have been reallocated since the bindings were made: a
  // buffer freed and reallocated can come back at the same address.
  for(int k = 0; k < 9; k++)
    if(const quint64 id = external[k]->globalResourceId(); id != m_bound[k])
    {
      m_bound[k] = id;
      m_srbDirty = true;
    }
  if(m_srbDirty)
  {
    if(!m_srb)
    {
      m_srb = rhi.newShaderResourceBindings();
      m_srb->setName("RtSkinDeform::srb");
    }
    using B = QRhiShaderResourceBinding;
    const auto load = [](int binding, QRhiBuffer* buffer, uint32_t bytes) {
      return bytes > 0 && bytes < buffer->size()
                 ? B::bufferLoad(binding, B::ComputeStage, buffer, 0, bytes)
                 : B::bufferLoad(binding, B::ComputeStage, buffer);
    };
    m_srb->setBindings({
        load(0, b.positions, b.arenaBytes),
        load(1, b.normals, b.arenaBytes),
        load(2, b.tangents, b.arenaBytes),
        load(3, b.skin, b.skinBytes),
        B::bufferLoad(4, B::ComputeStage, b.joints),
        B::bufferLoad(5, B::ComputeStage, m_jobs),
        B::bufferLoadStore(6, B::ComputeStage, b.outPositions),
        B::bufferStore(7, B::ComputeStage, b.outNormals),
        B::bufferStore(8, B::ComputeStage, b.outTangents),
        B::bufferStore(9, B::ComputeStage, b.outPrevious),
        B::uniformBuffer(10, B::ComputeStage, m_params),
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

void RtSkinDeform::dispatch(QRhiCommandBuffer& cb)
{
  if(!m_pipeline || !m_srb || m_dispatchX <= 0)
    return;
  cb.setComputePipeline(m_pipeline);
  cb.setShaderResources(m_srb);
  cb.dispatch(m_dispatchX, m_dispatchY, 1);
}

}
