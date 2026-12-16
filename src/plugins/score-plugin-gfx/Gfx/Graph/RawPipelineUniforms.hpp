#pragma once
// The uniform buffers every raw pipeline node feeds its shaders with, besides
// the per-pass process UBO: the material block (the INPUTS controls), the
// model matrix, and the frame counter that goes into the process UBO.

#include <Gfx/Graph/CommonUBOs.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <score/tools/Debug.hpp>

#include <QtGui/private/qrhi_p.h>

#include <algorithm>

namespace score::gfx
{
struct RawPipelineUniforms
{
  //! Binding 2. Null when the shader declares no control.
  QRhiBuffer* material{};
  int materialSize{};

  //! Last binding: one mat4, the transform the node received on its inlet.
  QRhiBuffer* model{};
  ossia::transform3d modelTransform;

  //! RenderList frame at which the frame index last advanced.
  int64_t frameIndexFrame{-1};

  //! Creates both buffers and uploads the material block when there is one.
  //! `materialName` / `modelName` are the debug names of the buffers; a null
  //! `modelName` leaves `model` null.
  //! False when the device refuses one of the buffers: none is kept then,
  //! and the node has nothing to bind its passes to.
  [[nodiscard]] bool init(
      QRhi& rhi, QRhiResourceUpdateBatch& res, int materialBytes,
      const char* materialData, const char* materialName, const char* modelName)
  {
    materialSize = materialBytes;
    if(materialSize > 0)
    {
      material
          = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, materialSize);
      material->setName(materialName);
      if(!material->create())
      {
        release();
        return false;
      }
      if(materialData)
        res.updateDynamicBuffer(material, 0, materialSize, materialData);
    }

    // No model block without a name for it: a ray tracing pipeline's
    // instances carry the transform.
    if(!modelName)
      return true;
    model = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(float[16]));
    model->setName(modelName);
    if(!model->create())
    {
      release();
      return false;
    }
    return true;
  }

  bool hasMaterial() const noexcept { return material && materialSize > 0; }

  // Nothing to upload into after an init() that failed.
  void uploadMaterial(QRhiResourceUpdateBatch& res, const char* data)
  {
    if(hasMaterial())
      res.updateDynamicBuffer(material, 0, materialSize, data);
  }

  void uploadModel(QRhiResourceUpdateBatch& res)
  {
    if(model)
      res.updateDynamicBuffer(model, 0, sizeof(float[16]), modelTransform.matrix);
  }

  //! Fills the per-frame fields of the process UBO for a draw into a target of
  //! `renderSize`. Returns true on the first call of a RenderList frame, the
  //! one that advanced the frame index.
  bool beginFrame(ProcessUBO& ubo, const RenderList& renderer, QSize renderSize) noexcept
  {
    ubo.passIndex = 0;
    ubo.viewIndex = 0;
    const bool firstUpdateOfFrame
        = advanceFrameIndex(ubo.frameIndex, frameIndexFrame, renderer.frame);
    std::copy_n(renderer.currentDate, 4, ubo.date);
    ubo.renderSize[0] = renderSize.width();
    ubo.renderSize[1] = renderSize.height();
    return firstUpdateOfFrame;
  }

  void release()
  {
    delete material;
    material = nullptr;

    delete model;
    model = nullptr;
  }
};
}
