#include "GeometryToBuffer.hpp"

#include <QDebug>

#include <Threedim/Debug.hpp>
#include <halp/geometry.hpp>

namespace Threedim
{

ExtractBuffer::ExtractBuffer() { }

halp::attribute_semantic ExtractBuffer::toAttributeLocation(Attribute attr) noexcept
{
  using namespace halp;
  switch(attr)
  {
    case Position:
      return attribute_semantic::position;
    case TexCoord:
      return attribute_semantic::texcoord0;
    case Color:
      return attribute_semantic::color0;
    case Normal:
      return attribute_semantic::normal;
    case Tangent:
      return attribute_semantic::tangent;
  }
  return attribute_semantic::position;
}

void ExtractBuffer::init(
    score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  const auto& mesh = inputs.geometry.mesh;

  if(mesh.vertices == 0)
  {
    qDebug() << this << "GeometryToBuffer::init - Empty mesh";
    updateOutput();
    return;
  }

  QRhi& rhi = *renderer.state.rhi;

  m_currentAttribute = inputs.attribute.value;
  m_currentPadToVec4 = inputs.pad_to_vec4.value;

  if(inputs.attribute.value < Attribute::Index)
  {
    // Normal attribute-semantic based strategy
    const auto location = toAttributeLocation(inputs.attribute.value);
    const auto lookup
        = inputs.attribute.value < Attribute::Attribute_0
              ? findAttribute(mesh, location)
              : findAttribute(mesh, inputs.attribute.value - Attribute::Attribute_0);

    if(!lookup)
    {
      qDebug() << this << "GeometryToBuffer::init - Attribute not found:"
               << magic_enum::enum_name(location);
      updateOutput();
      return;
    }

    if(!lookup->buffer || !lookup->buffer->handle)
    {
      updateOutput();
      return;
    }

    const bool hasIndexBuffer = mesh.index.buffer >= 0;
    const bool canDirectRef = lookup->canDirectReference() && !hasIndexBuffer;

    bool success = false;

    if(hasIndexBuffer)
    {
      auto& strategy = m_strategy.emplace<IndexedExtractionStrategy>();
      success = strategy.init(renderer.state, rhi, mesh, *lookup, m_currentPadToVec4);
      if(!success)
      {
        qDebug() << this << "GeometryToBuffer::init - IndexedExtractionStrategy failed";
        m_strategy = std::monostate{};
      }
    }
    else if(canDirectRef)
    {
      auto& strategy = m_strategy.emplace<DirectReferenceStrategy>();
      success = strategy.init(renderer.state, rhi, mesh, *lookup, m_currentPadToVec4);
      if(!success)
      {
        qDebug() << this << "GeometryToBuffer::init - DirectReferenceStrategy failed";
        m_strategy = std::monostate{};
      }
    }
    else
    {
      auto& strategy = m_strategy.emplace<ComputeExtractionStrategy>();
      success = strategy.init(renderer.state, rhi, mesh, *lookup, m_currentPadToVec4);
      if(!success)
      {
        qDebug() << this << "GeometryToBuffer::init - ComputeExtractionStrategy failed";
        m_strategy = std::monostate{};
      }
    }
  }
  else if(inputs.attribute.value == Attribute::Index)
  {
    // Extract the input buffer if any
    if(mesh.index.buffer >= 0 && mesh.index.buffer < mesh.buffers.size())
    {
      auto& strategy = m_strategy.emplace<DirectBufferReferenceStrategy>();
      int64_t index_byte_size = 0;
      switch(mesh.index.format)
      {
        case halp::index_format::uint16:
          index_byte_size = mesh.vertices * 2;
          break;
        case halp::index_format::uint32:
          index_byte_size = mesh.vertices * 4;
          break;
      }

      const bool success = strategy.init(
          renderer.state, rhi, mesh, mesh.index.buffer, mesh.index.byte_offset,
          index_byte_size);
      if(!success)
      {
        qDebug() << this
                 << "GeometryToBuffer::init - DirectBufferReferenceStrategy failed";
        m_strategy = std::monostate{};
      }
    }
  }
  else if(inputs.attribute.value <= Attribute::Buffer_8)
  {
    int buffer_index = inputs.attribute.value - std::to_underlying(Attribute::Buffer_0);
    if(buffer_index >= 0 && buffer_index < mesh.buffers.size())
    {
      // Extract a whole buffer by index
      auto& strategy = m_strategy.emplace<DirectBufferReferenceStrategy>();
      const bool success = strategy.init(
          renderer.state, rhi, mesh, buffer_index, 0,
          mesh.buffers[buffer_index].byte_size);
      if(!success)
      {
        qDebug() << this
                 << "GeometryToBuffer::init - DirectBufferReferenceStrategy failed";
        m_strategy = std::monostate{};
      }
    }
  }
  else
  {
    m_strategy = std::monostate{};
  }

  updateOutput();
}

void ExtractBuffer::update(
    score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res, score::gfx::Edge* e)
{
  const auto& mesh = inputs.geometry.mesh;

  // A strategy holds pointers to the producer's buffers, which the producer
  // frees once it stops publishing them (cable removed, geometry emptied):
  // when the source cannot be resolved anymore, nothing that refers to it may
  // stay published on the outlet or bound in a compute pass.
  const auto drop = [&] {
    releaseStrategy();
    updateOutput();
  };

  if(mesh.vertices == 0)
  {
    drop();
    return;
  }

  // Check if attribute or pad setting changed - requires full reinit
  const bool attributeChanged = (inputs.attribute.value != m_currentAttribute);
  const bool padChanged = (inputs.pad_to_vec4.value != m_currentPadToVec4);

  if(attributeChanged || padChanged)
  {
    releaseStrategy();
    init(renderer, res);
    return;
  }

  if(std::holds_alternative<std::monostate>(m_strategy))
  {
    init(renderer, res);
    return;
  }

  // FIXME:
  if(!inputs.geometry.dirty_mesh)
  {
    bool any_dirty = false;
    for(auto& buf : inputs.geometry.mesh.buffers)
    {
      any_dirty |= buf.dirty;
      buf.dirty = false;
    }
    if(!any_dirty)
      return;
  }
  inputs.geometry.dirty_mesh = false;

  QRhi& rhi = *renderer.state.rhi;

  if(inputs.attribute.value < Attribute::Index)
  {
    const auto location = toAttributeLocation(inputs.attribute.value);
    const auto lookup
        = inputs.attribute.value < Attribute::Attribute_0
              ? findAttribute(mesh, location)
              : findAttribute(mesh, inputs.attribute.value - Attribute::Attribute_0);

    if(!lookup || !lookup->buffer->handle)
    {
      drop();
      return;
    }

    // Check if strategy type needs to change
    const bool hasIndexBuffer = mesh.index.buffer >= 0;
    const bool canDirectRef = lookup->canDirectReference() && !hasIndexBuffer;

    const bool needsIndexed = hasIndexBuffer;
    const bool needsDirect = canDirectRef && !hasIndexBuffer;
    const bool needsCompute = !canDirectRef && !hasIndexBuffer;

    const bool isIndexed = std::holds_alternative<IndexedExtractionStrategy>(m_strategy);
    const bool isDirect = std::holds_alternative<DirectReferenceStrategy>(m_strategy);
    const bool isCompute = std::holds_alternative<ComputeExtractionStrategy>(m_strategy);

    // Strategy type changed - reinitialize
    if((needsIndexed && !isIndexed) || (needsDirect && !isDirect)
       || (needsCompute && !isCompute))
    {
      releaseStrategy();
      init(renderer, res);
      return;
    }

    // Update existing strategy
    std::visit([&](auto& strategy) {
      using T = std::decay_t<decltype(strategy)>;
      if constexpr(!std::is_same_v<T, std::monostate>)
      {
        strategy.update(rhi, mesh, *lookup, m_currentPadToVec4);
      }
    }, m_strategy);
  }
  else if(inputs.attribute.value == Attribute::Index)
  {
    auto* strategy = std::get_if<DirectBufferReferenceStrategy>(&m_strategy);
    if(!strategy)
    {
      releaseStrategy();
      init(renderer, res);
      return;
    }

    // Re-fetch the source buffer pointer in case the upstream rebuilt
    // its index buffer (resize / new allocation). DirectBufferReference-
    // Strategy only stores raw pointers + size, so re-init is just a
    // pointer assignment -- safe to do every frame and necessary to
    // avoid holding a stale handle when the upstream replaces it.
    if(mesh.index.buffer >= 0 && mesh.index.buffer < (int)mesh.buffers.size())
    {
      int64_t index_byte_size = 0;
      switch(mesh.index.format)
      {
        case halp::index_format::uint16:
          index_byte_size = mesh.vertices * 2;
          break;
        case halp::index_format::uint32:
          index_byte_size = mesh.vertices * 4;
          break;
      }
      strategy->init(
          renderer.state, rhi, mesh, mesh.index.buffer, mesh.index.byte_offset,
          index_byte_size);
    }
    else
    {
      drop();
      return;
    }
  }
  else if(inputs.attribute.value <= Attribute::Buffer_8)
  {
    auto* strategy = std::get_if<DirectBufferReferenceStrategy>(&m_strategy);
    if(!strategy)
    {
      releaseStrategy();
      init(renderer, res);
      return;
    }

    // Same re-fetch story as the Index branch above. The original code
    // was the source of the "buffer_0 doesn't work" bug: when the
    // upstream rebuilt its QRhiBuffer, the strategy kept its old
    // pointer and downstream consumers got a stale (or freed) handle.
    const int buffer_index
        = inputs.attribute.value - std::to_underlying(Attribute::Buffer_0);
    if(buffer_index >= 0 && buffer_index < (int)mesh.buffers.size())
    {
      strategy->init(
          renderer.state, rhi, mesh, buffer_index, 0,
          mesh.buffers[buffer_index].byte_size);
    }
    else
    {
      drop();
      return;
    }
  }
  else
  {
    drop();
    return;
  }

  updateOutput();
}

void ExtractBuffer::releaseStrategy()
{
  std::visit([](auto& strategy) {
    using T = std::decay_t<decltype(strategy)>;
    if constexpr(!std::is_same_v<T, std::monostate>)
    {
      strategy.release();
    }
  }, m_strategy);

  m_strategy = std::monostate{};
}

void ExtractBuffer::release(score::gfx::RenderList& renderer)
{
  releaseStrategy();

  // Every buffer behind these handles belongs to the render list being
  // released. The input handles come back once the next list has uploaded its
  // own buffers, and init() runs before that: left in place, it would build on
  // freed buffers and publish one of them, which downstream nodes keep as long
  // as the handle looks unchanged.
  for(auto& buf : inputs.geometry.mesh.buffers)
    buf.handle = nullptr;
  outputs.buffer.buffer = {};
}

void ExtractBuffer::runInitialPasses(
    score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
    QRhiResourceUpdateBatch*& res, score::gfx::Edge& edge)
{
  QRhi& rhi = *renderer.state.rhi;

  std::visit([&](auto& strategy) {
    using T = std::decay_t<decltype(strategy)>;
    if constexpr(!std::is_same_v<T, std::monostate>)
    {
      if constexpr(T::needsCompute())
      {
        strategy.runCompute(rhi, commands, res);
      }
    }
  }, m_strategy);
}

void ExtractBuffer::updateOutput()
{
  std::visit([this](const auto& strategy) {
    using T = std::decay_t<decltype(strategy)>;
    if constexpr(!std::is_same_v<T, std::monostate>)
    {
      gpu_buffer_view out = strategy.output();
      outputs.buffer.buffer.handle = out.buffer;
      outputs.buffer.buffer.byte_size = out.size;
      outputs.buffer.buffer.byte_offset = out.offset;
    }
    else
    {
      outputs.buffer.buffer = {};
    }
  }, m_strategy);
}

void ExtractBuffer::operator()()
{
  // qDebug() << inputs.geometry.mesh;
  return;
  /*
  outputs.buffer.buffer.byte_size = 0;
  if(inputs.geometry.mesh.buffers.size() > 0)
  {
    outputs.buffer.buffer.handle = inputs.geometry.mesh.buffers[0].handle;
    outputs.buffer.buffer.byte_size = inputs.geometry.mesh.buffers[0].byte_size;
  }*/
}
}
