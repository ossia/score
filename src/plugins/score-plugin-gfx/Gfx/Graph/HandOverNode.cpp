#include <Gfx/Graph/HandOverNode.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SimpleRenderedISFNode.hpp>
#include <Gfx/Graph/TextureKind.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/detail/algorithms.hpp>

#include <ranges>
#include <utility>

namespace score::gfx
{
namespace
{
struct RenderedHandOverNode final : SimpleRenderedISFNode
{
  const HandOverNode& m_node;
  const RenderList* m_list{};
  // A delayed cable can lead from an output back to an input.
  bool m_searching{};

  explicit RenderedHandOverNode(const HandOverNode& n) noexcept
      : SimpleRenderedISFNode{n}
      , m_node{n}
  {
  }

  void initState(RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    m_list = &r;
    SimpleRenderedISFNode::initState(r, res);
  }

  //! What f(edge) finds first, from the edge above the others.
  template <typename F>
  auto search(F&& f) -> decltype(f(std::declval<const Edge&>()))
  {
    if(!m_list || std::exchange(m_searching, true))
      return {};
    decltype(f(std::declval<const Edge&>())) res{};
    for(const int input : m_node.seenInputs())
    {
      if(input < 0 || res)
        break;
      for(const Edge* e : m_node.input[input]->edges | std::views::reverse)
        if((res = f(*e)))
          break;
    }
    m_searching = false;
    return res;
  }

  QRhiTexture* grabbedTexture(const Port&, TextureKind kind) override
  {
    return search([&](const Edge& e) {
      const auto tex = m_list->grabbedTexture(e, kind);
      return tex && TextureShape::of(*tex).kind == kind ? tex : nullptr;
    });
  }

  BufferView bufferForOutput(const Port&) override
  {
    return search([&](const Edge& e) { return m_list->bufferForInput(e); });
  }

  //! For those that show any kind of texture: images are drawn.
  QRhiTexture* textureForOutput(const Port&) override
  {
    const auto above = search([](const Edge& e) { return &e; });
    if(!above || std::exchange(m_searching, true))
      return nullptr;
    const auto tex = m_list->textureForInput(*above);
    m_searching = false;
    return tex && TextureShape::of(*tex).kind != TextureKind::Texture2D ? tex : nullptr;
  }
};

//! Of the bits of a channel, in a format that has them all.
int channelBits(QRhiTexture::Format f) noexcept
{
  switch(f)
  {
    case QRhiTexture::RGBA8:
    case QRhiTexture::BGRA8:
    case QRhiTexture::R8:
    case QRhiTexture::RED_OR_ALPHA8:
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
    case QRhiTexture::RG8:
#endif
      return 8;
    case QRhiTexture::RGBA16F:
    case QRhiTexture::R16F:
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
    case QRhiTexture::RGB10A2:
#endif
      return 16;
    default:
      return 32;
  }
}
}

void HandOverNode::adjustRenderTargetSpecs(
    int32_t port, RenderTargetSpecs& spec) const noexcept
{
  ISFNode::adjustRenderTargetSpecs(port, spec);
  if(std::exchange(m_adjusting, true))
    return;
  int bits = channelBits(spec.format);
  for(const Edge* e : output[0]->edges)
  {
    const Port& sink = *e->sink;
    if(sink.type != Types::Image
       || (sink.flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
      continue;
    const auto& inputs = sink.node->input;
    const auto index = int32_t(ossia::find(inputs, &sink) - inputs.begin());
    RenderTargetSpecs read;
    if(const auto it = sink.node->renderTargetSpecs.find(index);
       it != sink.node->renderTargetSpecs.end())
      read = toRenderTargetSpecs(it->second);
    sink.node->adjustRenderTargetSpecs(index, read);
    bits = std::max(bits, channelBits(read.format));
  }
  if(bits > channelBits(spec.format))
    spec.format = bits > 16 ? QRhiTexture::RGBA32F : QRhiTexture::RGBA16F;
  m_adjusting = false;
}

bool HandOverNode::outputsGrabbed() const noexcept
{
  if(std::exchange(m_adjusting, true))
    return false;
  const bool res = outputGrabbedBySink(*output[0]);
  m_adjusting = false;
  return res;
}

NodeRenderer* HandOverNode::createRenderer(RenderList&) const noexcept
{
  return new RenderedHandOverNode{*this};
}
}
