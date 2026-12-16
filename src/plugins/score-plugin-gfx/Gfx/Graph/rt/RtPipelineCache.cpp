#include <Gfx/Graph/rt/RtPipelineCache.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <cstring>
#include <vector>

namespace score::gfx
{
bool rtPipelineCacheDataMatches(const RtDevice& d, const char* data, std::size_t size) noexcept
{
  // uint32 headerSize, headerVersion, vendorID, deviceID; uint8 pipelineCacheUUID[16].
  constexpr std::size_t headerSize = 16 + VK_UUID_SIZE;
  if(!data || size < headerSize)
    return false;
  uint32_t fields[4];
  std::memcpy(fields, data, sizeof(fields));
  return fields[0] == headerSize && fields[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE
         && fields[2] == d.vendorId && fields[3] == d.deviceId
         && std::memcmp(data + 16, d.pipelineCacheUuid, VK_UUID_SIZE) == 0;
}

QString RtPipelineCache::defaultPath()
{
  QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if(root.isEmpty())
    root = QDir::tempPath();
  return root + QStringLiteral("/ossia-score/pipeline-cache/vk-rt.bin");
}

RtPipelineCache RtPipelineCache::create(const RtDevice& d, QString path)
{
  RtPipelineCache c;
  if(!d || !d.vk.CreatePipelineCache || qEnvironmentVariableIsSet("SCORE_RT_NO_PIPELINE_CACHE"))
    return c;
  c.path = path.isEmpty() ? defaultPath() : path;

  QByteArray data;
  if(QFile f{c.path}; f.open(QIODevice::ReadOnly))
    data = f.readAll();
  // Only data this device and driver wrote: the header says who did
  // (VkPipelineCacheHeaderVersionOne). Anything else is not handed over.
  if(!rtPipelineCacheDataMatches(d, data.constData(), std::size_t(data.size())))
    data.clear();

  VkPipelineCacheCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  info.initialDataSize = std::size_t(data.size());
  info.pInitialData = data.isEmpty() ? nullptr : data.constData();
  if(d.vk.CreatePipelineCache(d.dev, &info, nullptr, &c.cache) != VK_SUCCESS)
  {
    // Data the driver does not take: an empty cache.
    info.initialDataSize = 0;
    info.pInitialData = nullptr;
    data.clear();
    if(d.vk.CreatePipelineCache(d.dev, &info, nullptr, &c.cache) != VK_SUCCESS)
    {
      c.cache = VK_NULL_HANDLE;
      return c;
    }
  }
  // What the cache holds now: a driver that refused the data without an
  // error has only its header.
  std::size_t size = 0;
  if(d.vk.GetPipelineCacheData(d.dev, c.cache, &size, nullptr) == VK_SUCCESS)
    c.storedSize = size;
  c.loadedSize = data.isEmpty() ? 0 : c.storedSize;
  return c;
}

bool RtPipelineCache::store(const RtDevice& d)
{
  if(cache == VK_NULL_HANDLE || !d || path.isEmpty())
    return false;
  std::size_t size = 0;
  if(d.vk.GetPipelineCacheData(d.dev, cache, &size, nullptr) != VK_SUCCESS || size == 0
     || size == storedSize)
    return false;
  std::vector<char> data(size);
  if(d.vk.GetPipelineCacheData(d.dev, cache, &size, data.data()) != VK_SUCCESS)
    return false;
  QDir{}.mkpath(QFileInfo{path}.absolutePath());
  // Whole or not at all: another instance may be reading it.
  QSaveFile f{path};
  if(!f.open(QIODevice::WriteOnly) || f.write(data.data(), qint64(size)) != qint64(size)
     || !f.commit())
    return false;
  storedSize = size;
  return true;
}

bool RtPipelineCache::destroy(const RtDevice& d)
{
  if(cache != VK_NULL_HANDLE && d.dev != VK_NULL_HANDLE && d.vk.DestroyPipelineCache)
    d.vk.DestroyPipelineCache(d.dev, cache, nullptr);
  cache = VK_NULL_HANDLE;
  return true;
}
}

#endif
