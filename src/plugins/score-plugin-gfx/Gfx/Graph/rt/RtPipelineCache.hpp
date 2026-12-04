#pragma once
#include <Gfx/Graph/rt/RtBuffer.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score_plugin_gfx_export.h>

#include <QString>

namespace score::gfx
{
/// Whether @p data starts with the header of a pipeline cache written by
/// the device and driver of @p d (VkPipelineCacheHeaderVersionOne).
SCORE_PLUGIN_GFX_EXPORT
bool rtPipelineCacheDataMatches(const RtDevice& d, const char* data, std::size_t size) noexcept;

/**
 * @brief The VkPipelineCache the ray tracing pipelines of a device are
 * created with, kept on disk between runs.
 *
 * QRhi's own pipeline cache (ScreenNode.cpp) holds the pipelines QRhi
 * creates; a ray tracing pipeline is created natively and is not one of
 * them. Without a cache the driver compiles every stage of a shader again
 * at each launch, which for a path tracer is seconds.
 *
 * The file is `<cache directory>/ossia-score/pipeline-cache/vk-rt.bin`. The
 * header of its data names the device and the driver that wrote it: a file
 * of another one, or one that is not a pipeline cache, is not given to
 * Vulkan, and the cache then starts empty.
 * `SCORE_RT_NO_PIPELINE_CACHE` disables it.
 */
struct SCORE_PLUGIN_GFX_EXPORT RtPipelineCache
{
  VkPipelineCache cache{VK_NULL_HANDLE};
  //! Size of the data when it was last read from or written to the file.
  std::size_t storedSize{0};
  //! Bytes the file gave the cache when it was created (0: none, or refused).
  std::size_t loadedSize{0};

  explicit operator bool() const noexcept { return cache != VK_NULL_HANDLE; }

  static QString defaultPath();

  /// @param path empty: defaultPath().
  static RtPipelineCache create(const RtDevice& d, QString path = {});
  /// Writes the cache's data when it grew since the last time.
  /// @return true when the file was written.
  bool store(const RtDevice& d);
  bool destroy(const RtDevice& d);

  QString path;
};
}

#endif
