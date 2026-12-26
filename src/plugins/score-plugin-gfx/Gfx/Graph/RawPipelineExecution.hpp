#pragma once
// EXECUTION_MODEL of the raw pipeline formats: how many times a frame the
// shader runs, and what it is told about each run.
//
//   Single        once.
//   PerMip        once per mip level of the target output (times the views of a
//                 lowered multiview shader); PASSINDEX is the mip level.
//   PerCubeFace   once per cube face.
//   PerLayer      once per array layer.
//   Manual        COUNT times, an expression evaluated every frame; the shader
//                 branches on PASSINDEX.
//
// Each invocation after the first needs a process UBO of its own: a QRhi
// Dynamic buffer has one slot per frame in flight, so several uploads to one
// buffer within a frame leave every draw reading the last value.

#include <Gfx/Graph/CommonUBOs.hpp>
#include <isf.hpp>

#include <QtGui/private/qrhi_p.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace score::gfx
{
enum class RawPipelineExecutionMode : std::uint8_t
{
  Single,
  PerMip,
  PerCubeFace, // Iterate 6 cube faces; target = CubeMap + setLayer(i)
  PerLayer,    // Iterate N array layers; target = TextureArray + setLayer(i)
  Manual
};

//! EXECUTION_MODEL TYPE, case-insensitive; anything else is Single.
inline RawPipelineExecutionMode
parseRawPipelineExecutionMode(const isf::descriptor& desc)
{
  std::string et = desc.execution_model.type;
  for(auto& c : et)
    c = (char)std::toupper((unsigned char)c);
  if(et == "PER_MIP")
    return RawPipelineExecutionMode::PerMip;
  if(et == "PER_CUBE_FACE")
    return RawPipelineExecutionMode::PerCubeFace;
  if(et == "PER_LAYER")
    return RawPipelineExecutionMode::PerLayer;
  if(et == "MANUAL")
    return RawPipelineExecutionMode::Manual;
  return RawPipelineExecutionMode::Single;
}

//! What invocation `i` reads in the process UBO. PASSINDEX is the mip level
//! for PerMip (whatever view it renders) and the invocation index otherwise.
//! The view index a lowered multiview shader reads is the view within the mip
//! for PerMip (`views` per mip), and the face / layer for the per-face and
//! per-layer loops.
inline void stampRawPipelineInvocation(
    ProcessUBO& ubo, RawPipelineExecutionMode mode, int i, int views) noexcept
{
  if(mode == RawPipelineExecutionMode::PerMip)
  {
    ubo.passIndex = i / views;
    ubo.viewIndex = i % views;
  }
  else
  {
    ubo.passIndex = i;
    ubo.viewIndex = (mode == RawPipelineExecutionMode::PerCubeFace
                     || mode == RawPipelineExecutionMode::PerLayer)
                        ? i
                        : 0;
  }
}

//! The most invocations a frame runs: each one after the first has a uniform
//! buffer and a set of bindings of its own. A MANUAL COUNT past this is an
//! expression gone wrong ($WIDTH * $HEIGHT): the frame is not drawn.
inline constexpr int kRawPipelineMaxInvocations = 4096;

//! The process UBO and the bindings of invocations 1..N-1. Invocation 0 uses
//! the pass's own. Grows on demand, which Manual needs since its count is
//! decided per frame.
struct RawPipelineInvocationPool
{
  std::vector<QRhiBuffer*> ubos;
  std::vector<QRhiShaderResourceBindings*> srbs;

  //! Makes room for `invocationCount` invocations. Each new set of bindings
  //! is a clone of `mainSrb` with the process UBO, the uniform buffer at
  //! binding 1, swapped for the invocation's own: structurally identical, so
  //! compatible with the same pipeline. With a null `mainSrb` only the
  //! buffers are made and `srbs` holds nulls. False when the device refuses
  //! one of them: the pool then holds less than was asked for, and the
  //! invocations must not run.
  [[nodiscard]] bool grow(
      QRhi& rhi, int invocationCount, QRhiShaderResourceBindings* mainSrb,
      const char* uboName, const char* srbName)
  {
    const int needed_extra = std::max(0, invocationCount - 1);
    while((int)ubos.size() < needed_extra)
    {
      const int k = (int)ubos.size() + 1;

      auto* ubo = rhi.newBuffer(
          QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
      ubo->setName((uboName + std::to_string(k)).c_str());
      if(!ubo->create())
      {
        delete ubo;
        return false;
      }

      // Without bindings to clone (a renderer that writes its own descriptor
      // sets): only the buffer.
      if(!mainSrb)
      {
        ubos.push_back(ubo);
        srbs.push_back(nullptr);
        continue;
      }

      std::vector<QRhiShaderResourceBinding> tmp;
      tmp.assign(mainSrb->cbeginBindings(), mainSrb->cendBindings());
      for(auto& b : tmp)
      {
        auto* d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
        if(d->type == QRhiShaderResourceBinding::Type::UniformBuffer && d->binding == 1)
        {
          d->u.ubuf.buf = ubo;
        }
      }
      auto* srb = rhi.newShaderResourceBindings();
      srb->setName((srbName + std::to_string(k)).c_str());
      srb->setBindings(tmp.begin(), tmp.end());
      if(!srb->create())
      {
        delete srb;
        delete ubo;
        return false;
      }
      ubos.push_back(ubo);
      srbs.push_back(srb);
    }
    return true;
  }

  QRhiBuffer* ubo(int i, QRhiBuffer* main) const noexcept
  {
    return i == 0 ? main : ubos[i - 1];
  }
  QRhiShaderResourceBindings* srb(int i, QRhiShaderResourceBindings* main) const noexcept
  {
    return i == 0 ? main : srbs[i - 1];
  }

  void release()
  {
    for(auto* ubo : ubos)
      if(ubo)
        ubo->deleteLater();
    ubos.clear();
    for(auto* srb : srbs)
      if(srb)
        srb->deleteLater();
    srbs.clear();
  }
};
}
