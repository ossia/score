#pragma once
#include <Gfx/Graph/rt/RtGpuProfile.hpp>
#include <Gfx/Graph/rt/RtPipelineCache.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

namespace score::gfx
{
/**
 * @brief What the nodes of one RenderList share for native ray tracing: the
 * device behind the list's QRhi and the retire queue of that QRhi.
 *
 * Frame slots are per QRhi, so there is one queue per RenderList, and every
 * node that owns native objects (acceleration structures, pipelines,
 * descriptor pools, device-address buffers) retires them here instead of
 * destroying them. RenderList::renderImpl begins the queue's frame with
 * RenderList::frame, which changes on every render; RenderList::release
 * drains it after QRhi::finish().
 *
 * Obtained from RenderList::rayTracing(), which is null when the device was
 * not created with the ray tracing extensions.
 */
struct RenderListRayTracing
{
  RtDevice dev;
  RtRetireQueue retire;
  // What the ray tracing pipelines are created with; on disk between runs.
  RtPipelineCache pipelineCache;
  // SCORE_GFX_GPU_PROFILE: where the GPU time of the list's frames goes.
  // Here, with the device and for as long as the list has one, and not in a
  // table beside the render lists: a list has its own, reached without a
  // lookup, and it is destroyed with the device that made its query pool.
  // Not created (no query pool, no cost) unless the variable is set.
  RtGpuProfile gpuProfile;

  RenderListRayTracing(QRhi& rhi, const RayTracingCaps& caps)
      : dev{RtDevice::fromRhi(rhi, caps)}
      , retire{rhi.resourceLimit(QRhi::FramesInFlight)}
      , pipelineCache{RtPipelineCache::create(dev)}
  {
  }
  RenderListRayTracing(const RenderListRayTracing&) = delete;
  RenderListRayTracing& operator=(const RenderListRayTracing&) = delete;
  ~RenderListRayTracing()
  {
    gpuProfile.destroy(dev);
    pipelineCache.store(dev);
    pipelineCache.destroy(dev);
  }
};
}

#endif
