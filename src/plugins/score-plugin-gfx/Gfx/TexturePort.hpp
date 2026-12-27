#pragma once
#include <Process/Dataflow/Port.hpp>

#include <Dataflow/PortItem.hpp>
#include <Gfx/CommandFactory.hpp>
#include <Gfx/ShaderSamplerSource.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/PropertyCommand.hpp>

#include <ossia/dataflow/texture_port.hpp>
#include <ossia/gfx/port_index.hpp>

#include <score_plugin_gfx_export.h>

namespace Gfx
{
class TextureInlet;
class TextureOutlet;
}
UUID_METADATA(, Process::Port, Gfx::TextureInlet, "5ac86198-2d03-4830-9e41-a6d529922d29")
UUID_METADATA(
    , Process::Port, Gfx::TextureOutlet, "f1c71046-b754-49a5-8e66-d01374773dfc")
namespace Gfx
{
SCORE_PLUGIN_GFX_EXPORT void registerTexturePortConverters();

class SCORE_PLUGIN_GFX_EXPORT TextureInlet : public Process::Inlet
{
  W_OBJECT(TextureInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(TextureInlet)
  TextureInlet() = delete;
  ~TextureInlet() override;
  TextureInlet(const TextureInlet&) = delete;
  TextureInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  TextureInlet(DataStream::Deserializer& vis, QObject* parent);
  TextureInlet(JSONObject::Deserializer& vis, QObject* parent);
  TextureInlet(DataStream::Deserializer&& vis, QObject* parent);
  TextureInlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR Process::PortType type() const noexcept override
  {
    return Process::PortType::Texture;
  }

  std::optional<QSize> renderSize() const noexcept;
  void renderSizeChanged(std::optional<QSize> sz) W_SIGNAL(renderSizeChanged, sz);
  void setRenderSize(std::optional<QSize> sz);
  void unsetRenderSize();

  PROPERTY(
      std::optional<QSize>,
      renderSize W_READ renderSize W_WRITE setRenderSize W_NOTIFY renderSizeChanged)

  INLINE_PROPERTY_VALUE(
      std::optional<ossia::texture_format>, textureFormat, = std::nullopt,
      textureFormat, setTextureFormat, textureFormatChanged)
  // The sampler fields the user set on this inlet. One left unset is the
  // shader's when its JSON declares a sampler (WRAP, FILTER, MIPMAP_MODE),
  // otherwise linear, clamped to the edge, without mipmaps (shader board
  // U34).
  INLINE_PROPERTY_VALUE(
      std::optional<ossia::texture_filter>, textureFilter, = std::nullopt,
      textureFilter, setTextureFilter, textureFilterChanged)
  INLINE_PROPERTY_VALUE(
      std::optional<ossia::texture_address_mode>, textureAddressMode, = std::nullopt,
      textureAddressMode, setTextureAddressMode, textureAddressModeChanged)
  INLINE_PROPERTY_VALUE(
      std::optional<ossia::texture_filter>, textureMipmapMode, = std::nullopt,
      textureMipmapMode, setTextureMipmapMode, textureMipmapModeChanged)

  //! The sampler the shader's JSON declares for this input, read from the
  //! process that owns the inlet (ShaderSamplerSource); null when it
  //! declares none, or the process has no shader.
  const isf::sampler_config* shaderSampler() const noexcept;

  void setupExecution(ossia::inlet&, QObject* exec_context) const noexcept override;

private:
  std::optional<QSize> m_renderSize;
};


class SCORE_PLUGIN_GFX_EXPORT TextureOutlet : public Process::Outlet
{
  W_OBJECT(TextureOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(TextureOutlet)
  TextureOutlet() = delete;
  ~TextureOutlet() override;
  TextureOutlet(const TextureOutlet&) = delete;
  TextureOutlet(const QString& name, Id<Process::Port> c, QObject* parent);

  TextureOutlet(DataStream::Deserializer& vis, QObject* parent);
  TextureOutlet(JSONObject::Deserializer& vis, QObject* parent);
  TextureOutlet(DataStream::Deserializer&& vis, QObject* parent);
  TextureOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR Process::PortType type() const noexcept override
  {
    return Process::PortType::Texture;
  }

  int nodeId{-1};
  //! Its place in the node, when it is not the one it has in the process.
  int nodePort{-1};
  // Model outlet order includes value ports; unregistered outlets return {-1, -1}.
  // An outlet that forwards has no node: it is the one of what it forwards, the
  // topmost if several play.
  ossia::gfx::port_index graphicsPort() const;
};

struct SCORE_PLUGIN_GFX_TEST_EXPORT TextureInletFactory final
    : public Dataflow::AutomatablePortFactory
{
  using Model_T = TextureInlet;
  Process::Port* makePort(
      bool input, Process::PortType type, const QString& name, Id<Process::Port> id,
      QObject* parent) override
  {
    if(input != true || type != Process::PortType::Texture)
      return nullptr;
    return new Model_T{name, id, parent};
  }
  UuidKey<Process::Port> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  Model_T* load(const VisitorVariant& vis, QObject* parent) override
  {
    return score::deserialize_dyn(vis, [&](auto&& deserializer) {
      return new Model_T{deserializer, parent};
    });
  }

  void setupInletInspector(
      const Process::Inlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context) override;
};

struct TextureOutletFactory final : public Dataflow::AutomatablePortFactory
{
  using Model_T = TextureOutlet;
  Process::Port* makePort(
      bool input, Process::PortType type, const QString& name, Id<Process::Port> id,
      QObject* parent) override
  {
    if(input != false || type != Process::PortType::Texture)
      return nullptr;
    return new Model_T{name, id, parent};
  }
  UuidKey<Process::Port> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  Model_T* load(const VisitorVariant& vis, QObject* parent) override
  {
    return score::deserialize_dyn(vis, [&](auto&& deserializer) {
      return new Model_T{deserializer, parent};
    });
  }

  void setupOutletInspector(
      const Process::Outlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context) override;
};
}

namespace Gfx
{
class GeometryInlet;
class GeometryOutlet;
}
UUID_METADATA(
    , Process::Port, Gfx::GeometryInlet, "f2ab26ea-415d-45a2-bfbc-2968c7c92a33")
UUID_METADATA(
    , Process::Port, Gfx::GeometryOutlet, "848061c5-e8a0-4a13-9985-e8df30ce6d4f")
namespace Gfx
{

class SCORE_PLUGIN_GFX_EXPORT GeometryInlet : public Process::Inlet
{
  W_OBJECT(GeometryInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(GeometryInlet)
  GeometryInlet() = delete;
  ~GeometryInlet() override;
  GeometryInlet(const GeometryInlet&) = delete;
  GeometryInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  GeometryInlet(DataStream::Deserializer& vis, QObject* parent);
  GeometryInlet(JSONObject::Deserializer& vis, QObject* parent);
  GeometryInlet(DataStream::Deserializer&& vis, QObject* parent);
  GeometryInlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR Process::PortType type() const noexcept override
  {
    return Process::PortType::Geometry;
  }
};

class SCORE_PLUGIN_GFX_EXPORT GeometryOutlet : public Process::Outlet
{
  W_OBJECT(GeometryOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(GeometryOutlet)
  GeometryOutlet() = delete;
  ~GeometryOutlet() override;
  GeometryOutlet(const GeometryOutlet&) = delete;
  GeometryOutlet(const QString& name, Id<Process::Port> c, QObject* parent);

  GeometryOutlet(DataStream::Deserializer& vis, QObject* parent);
  GeometryOutlet(JSONObject::Deserializer& vis, QObject* parent);
  GeometryOutlet(DataStream::Deserializer&& vis, QObject* parent);
  GeometryOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR Process::PortType type() const noexcept override
  {
    return Process::PortType::Geometry;
  }
};

struct GeometryInletFactory final : public Dataflow::AutomatablePortFactory
{
  using Model_T = GeometryInlet;
  Process::Port* makePort(
      bool input, Process::PortType type, const QString& name, Id<Process::Port> id,
      QObject* parent) override
  {
    if(input != true || type != Process::PortType::Geometry)
      return nullptr;
    return new Model_T{name, id, parent};
  }
  UuidKey<Process::Port> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  void setupInletInspector(
      const Process::Inlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context) override;

  Model_T* load(const VisitorVariant& vis, QObject* parent) override
  {
    return score::deserialize_dyn(vis, [&](auto&& deserializer) {
      return new Model_T{deserializer, parent};
    });
  }
};

struct GeometryOutletFactory final : public Dataflow::AutomatablePortFactory
{
  using Model_T = GeometryOutlet;
  Process::Port* makePort(
      bool input, Process::PortType type, const QString& name, Id<Process::Port> id,
      QObject* parent) override
  {
    if(input != false || type != Process::PortType::Geometry)
      return nullptr;
    return new Model_T{name, id, parent};
  }
  UuidKey<Process::Port> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  void setupOutletInspector(
      const Process::Outlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context) override;

  Model_T* load(const VisitorVariant& vis, QObject* parent) override
  {
    return score::deserialize_dyn(vis, [&](auto&& deserializer) {
      return new Model_T{deserializer, parent};
    });
  }
};
}

W_REGISTER_ARGTYPE(std::optional<QSize>);
W_REGISTER_ARGTYPE(ossia::texture_format);
W_REGISTER_ARGTYPE(std::optional<ossia::texture_format>);
W_REGISTER_ARGTYPE(ossia::texture_filter);
W_REGISTER_ARGTYPE(ossia::texture_address_mode);
W_REGISTER_ARGTYPE(std::optional<ossia::texture_filter>);
W_REGISTER_ARGTYPE(std::optional<ossia::texture_address_mode>);

PROPERTY_COMMAND_T(
    Gfx, ChangeTextureInletRenderSize, TextureInlet::p_renderSize,
    "Change render target size")
SCORE_COMMAND_DECL_T(Gfx::ChangeTextureInletRenderSize)

PROPERTY_COMMAND_T(
    Gfx, ChangeTextureInletFormat, TextureInlet::p_textureFormat,
    "Change render target format")
SCORE_COMMAND_DECL_T(Gfx::ChangeTextureInletFormat)

PROPERTY_COMMAND_T(
    Gfx, ChangeTextureInletFilter, TextureInlet::p_textureFilter,
    "Change render target filter")
SCORE_COMMAND_DECL_T(Gfx::ChangeTextureInletFilter)

PROPERTY_COMMAND_T(
    Gfx, ChangeTextureInletAddressMode, TextureInlet::p_textureAddressMode,
    "Change render target address mode")
SCORE_COMMAND_DECL_T(Gfx::ChangeTextureInletAddressMode)

PROPERTY_COMMAND_T(
    Gfx, ChangeTextureInletMipmapMode, TextureInlet::p_textureMipmapMode,
    "Change render target mipmap mode")
SCORE_COMMAND_DECL_T(Gfx::ChangeTextureInletMipmapMode)

namespace Gfx
{
class AddOutputWindow final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddOutputWindow, "Add a window")
};
}
