#include <Gfx/Graph/RawPipelineCameraInlet.hpp>

#include <Gfx/Graph/CameraMath.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <QDebug>

#include <algorithm>
#include <span>
#include <vector>

namespace score::gfx
{
void RawPipelineCameraInlet::pack(
    RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize,
    int64_t declaredSize, const char* bufferName, const Scenes& scenes)
{
  const ossia::scene_spec scene
      = scenes.size() == 1 ? scenes.front()
                           : ossia::merge_scenes(std::span<const ossia::scene_spec>{
                                 scenes.data(), scenes.size()});
  FlatScene fs;
  flattenScene(
      scene, fs,
      renderSize.height() > 0 ? float(renderSize.width()) / renderSize.height() : 1.f);
  const std::size_t count = fs.cameras.size();
  if(count > 0 && !buffer)
  {
    const int64_t size = std::max<int64_t>(
        (declaredSize + 15) & ~int64_t(15), 16 * (int64_t)sizeof(CameraUBOData));
    buffer = renderer.state.rhi->newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, (quint32)size);
    buffer->setName(bufferName);
    uploaded = false;
    if(!buffer->create())
    {
      qWarning() << "RawRaster: could not create the camera buffer for the Camera input";
      delete buffer;
      buffer = nullptr;
    }
  }
  if(count > 0 && buffer)
  {
    const std::size_t fit
        = std::min<std::size_t>(count, buffer->size() / sizeof(CameraUBOData));
    // The whole buffer: a shader may read more cameras than the scene has, and
    // finds zeros there.
    std::vector<CameraUBOData> packed(
        (buffer->size() + sizeof(CameraUBOData) - 1) / sizeof(CameraUBOData));
    for(std::size_t k = 0; k < fit; ++k)
    {
      const auto& e = fs.cameras[cameraPackIndex(k, count, fs.activeCameraIndex)];
      packCameraUBO(packed[k], *e.component, e.worldTransform, renderSize, 0.f);
    }
    uint64_t h = 0xcbf29ce484222325ull ^ fit;
    {
      const auto* p = reinterpret_cast<const unsigned char*>(packed.data());
      for(std::size_t i = 0, n = fit * sizeof(CameraUBOData); i < n; i++)
        h = (h ^ p[i]) * 0x100000001b3ull;
    }
    // The same cameras as the buffer holds are not uploaded again.
    if(!uploaded || h != contentHash)
    {
      res.updateDynamicBuffer(buffer, 0, buffer->size(), packed.data());
      uploaded = true;
    }
    contentHash = h;
    active = true;
  }
}

void RawPipelineCameraInlet::dropGeometryOfPort(NodeRenderer& r, int port)
{
  if(port < 0)
    return;
  bool clobbered = false;
  for(auto it = r.m_portGeometries.begin(); it != r.m_portGeometries.end();)
  {
    if(it->first.first == port)
    {
      clobbered |= it->second == r.geometry;
      it = r.m_portGeometries.erase(it);
    }
    else
    {
      ++it;
    }
  }
  if(!clobbered)
    return;
  ossia::geometry_spec own;
  if(!r.m_portGeometries.empty())
    own = r.m_portGeometries.begin()->second;
  if(r.geometry != own)
  {
    r.geometry = std::move(own);
    r.geometryChanged = true;
  }
}

void RawPipelineCameraInlet::release()
{
  if(buffer)
  {
    buffer->deleteLater();
    buffer = nullptr;
  }
  frame = -1;
  active = false;
  uploaded = false;
  packedState.reset();
}
}
