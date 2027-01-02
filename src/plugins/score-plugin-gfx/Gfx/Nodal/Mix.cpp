#include "Mix.hpp"

#include "Opacity.hpp"

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/EffectLaneNode.hpp>
#include <Gfx/Graph/HandOverNode.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_flat_map.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <chrono>

namespace Gfx::Nodal
{
namespace
{
// On colors premultiplied by their alpha, as they are in the textures.
constexpr auto opacity_shader = R"_(/*{
  "ISFVSN": "2",
  "ALPHA": "premultiplied",
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/
void main()
{
  gl_FragColor
      = amount > 0.0 ? IMG_THIS_NORM_PIXEL_PREMULTIPLIED(inputImage) * amount
                     : vec4(0.0);
}
)_";

// The one above, already faded, hides its alpha of this one: what is left of it is
// then what the amount says.
constexpr auto mixed_opacity_shader = R"_(/*{
  "ISFVSN": "2",
  "ALPHA": "premultiplied",
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "above", "TYPE": "image" }
  ]
}*/
void main()
{
  float left = 1.0 - IMG_THIS_NORM_PIXEL_PREMULTIPLIED(above).a;
  gl_FragColor = amount > 0.0 ? IMG_THIS_NORM_PIXEL_PREMULTIPLIED(inputImage)
                                    * (left > amount ? amount / left : 1.0)
                              : vec4(0.0);
}
)_";

// What is let through is left bit for bit as it was. `mode`: see LaneMode.
constexpr auto lane_shader = R"_(/*{
  "ISFVSN": "2",
  "ALPHA": "premultiplied",
  "INPUTS": [
    { "NAME": "base", "TYPE": "image" },
    { "NAME": "wet", "TYPE": "image" },
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "mode", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 2.0 },
    { "NAME": "under", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/
void main()
{
  vec4 b = IMG_THIS_NORM_PIXEL_PREMULTIPLIED(base) * under;
  vec4 w = IMG_THIS_NORM_PIXEL_PREMULTIPLIED(wet);
  if(mode > 1.5)
    gl_FragColor = w * amount;
  else if(amount <= 0.0)
    gl_FragColor = b;
  else if(mode > 0.5)
    gl_FragColor = w * amount + b * (1.0 - w.a * amount);
  else
    gl_FragColor = amount >= 1.0 ? w : mix(b, w, amount);
}
)_";

std::unique_ptr<score::gfx::Node> shaderNode(const char* fragment, auto make)
{
  const auto& [program, error] = ProgramCache::instance().get(
      programFromISFFragmentShaderPath({}, QByteArray{fragment}));
  if(program)
    return make(program->descriptor, program->vertex, program->fragment);
  qWarning() << "Mix:" << error;
  return {};
}

/**
 * What a pad is, seen from the renderer: open while the pad is, and at least
 * until each output that shows it drew a frame since it last opened.
 */
class FrameGate
{
public:
  //! The last bit: whether the pad is open. Above: how many times it did.
  static int state(uint32_t openings, bool on) noexcept
  {
    return int(((openings << 1) | uint32_t(on)) & 0x7FFFFFFF);
  }

  bool update(int state, const score::gfx::Node& node)
  {
    const auto now = std::chrono::steady_clock::now();
    if((state >> 1) != m_openings)
    {
      m_openings = state >> 1;
      m_frames.clear();
      for(const auto& [list, renderer] : node.renderedNodes)
        m_frames[list] = list->frame;
      // An output that draws no more must not keep it on the others.
      m_until = now + std::chrono::milliseconds(250);
    }
    if(state & 1)
      return true;
    if(now >= m_until)
      m_frames.clear();
    return ossia::any_of(node.renderedNodes, [&](const auto& r) {
      const auto it = m_frames.find(r.first);
      return it != m_frames.end() && it->second == r.first->frame;
    });
  }

private:
  int m_openings{};
  ossia::small_flat_map<const score::gfx::RenderList*, int64_t, 2> m_frames;
  std::chrono::steady_clock::time_point m_until{};
};

float amountOf(const score::gfx::Node& node, int port) noexcept
{
  return *static_cast<const float*>(node.input[port]->value);
}

class OpacityNode : public score::gfx::HandOverNode
{
public:
  using HandOverNode::HandOverNode;
  std::array<int, 2> seenInputs() const noexcept final
  {
    return {amountOf(*this, 1) > 0.f ? 0 : -1, -1};
  }
};

class ClipOpacityNode final : public OpacityNode
{
public:
  using OpacityNode::OpacityNode;
  std::optional<float> clipOpacity() const noexcept override
  {
    return amountOf(*this, 1);
  }
};

class PadTextureNode final : public OpacityNode
{
public:
  using OpacityNode::OpacityNode;
  using ISFNode::process;
  std::optional<float> clipOpacity() const noexcept override
  {
    return amountOf(*this, 1);
  }
  void process(int32_t port, const ossia::value& v) override
  {
    if(port != 1)
      return ISFNode::process(port, v);
    const bool on = m_gate.update(ossia::convert<int>(v), *this);
    if(on != m_on)
    {
      m_on = on;
      ISFNode::process(1, on ? 1.f : 0.f);
    }
  }

private:
  FrameGate m_gate;
  bool m_on{};
};

class PadGeometryNode final : public score::gfx::EffectLaneNode
{
public:
  using EffectLaneNode::process;
  void process(int32_t port, const ossia::value& v) override
  {
    if(port != 2)
      return EffectLaneNode::process(port, v);
    const bool on = m_gate.update(ossia::convert<int>(v), *this);
    EffectLaneNode::process(2, int(on ? Lane : Base));
  }

private:
  FrameGate m_gate;
};

class mix_node : public gfx_exec_node
{
public:
  mix_node(GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> n)
      : gfx_exec_node{ctx}
  {
    id = ctx.ui->register_node(std::move(n));
  }
  ~mix_node() { exec_context->ui->unregister_node(id); }

  std::string label() const noexcept override { return "rack_mix"; }
};

class pad_mix_node final : public mix_node
{
public:
  pad_mix_node(
      GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> n,
      std::shared_ptr<ossia::rack_pad> p)
      : mix_node{ctx, std::move(n)}
      , pad{std::move(p)}
  {
  }

  std::string label() const noexcept override { return "pad_mix"; }

  void run(const ossia::token_request& tk, ossia::exec_state_facade e) noexcept override
  {
    if(ossia::any_of(pad->shown.changes(), [](auto& c) { return c.on; }))
      openings++;
    (*state)->write_value(FrameGate::state(openings, pad->shown.on()), 0);
    gfx_exec_node::run(tk, e);
  }

  const std::shared_ptr<ossia::rack_pad> pad;
  ossia::value_inlet* state{};
  uint32_t openings{};
};

//! How a lane meets what is there, for lane_shader.
enum LaneMode
{
  //! As much of what is there is left as the Mix says.
  Effect,
  Over,
  Alone
};

class LaneTextureNode final : public score::gfx::HandOverNode
{
public:
  using HandOverNode::HandOverNode;
  std::array<int, 2> seenInputs() const noexcept override
  {
    const bool hidden = amountOf(*this, 3) > 1.5f || amountOf(*this, 4) <= 0.f;
    const int base = hidden ? -1 : 0;
    if(amountOf(*this, 2) > 0.f)
      return {1, base};
    return {base, -1};
  }
};

//! Two pictures or two geometries into one.
class layer_mix_node : public mix_node
{
public:
  using mix_node::mix_node;

  //! @p base: how much of what is there is seen.
  void set(
      score::gfx::EffectLaneNode::Selection geometries, LaneMode m, float level,
      float base = 1.f)
  {
    if(selection)
    {
      (*selection)->write_value(int(geometries), 0);
      return;
    }
    (*amount)->write_value(level, 0);
    (*mode)->write_value(float(m), 0);
    (*under)->write_value(base, 0);
  }

  // Of a geometry
  ossia::value_inlet* selection{};
  // Of a texture
  ossia::value_inlet* amount{};
  ossia::value_inlet* mode{};
  ossia::value_inlet* under{};
};

float inputLevel(const ossia::effect_routing& r) noexcept
{
  return r.passes_input() ? r.input_level : 0.f;
}

//! Tells its node what the lane is at the end of each tick.
class lane_mix_node final : public layer_mix_node
{
public:
  lane_mix_node(
      GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> n, int kind,
      std::shared_ptr<ossia::effect_lane> l, std::shared_ptr<ossia::effect_grid_node> g,
      std::shared_ptr<ossia::effect_routing> r)
      : layer_mix_node{ctx, std::move(n)}
      , lane{std::move(l)}
      , grid{std::move(g)}
      , routing{std::move(r)}
      , kind{kind}
  {
  }
  std::string label() const noexcept override { return "effect_mix"; }

  //! Whether the lane is added to what is there rather than put in its place. In
  //! parallel the first one that is open takes the place of the input, if one of
  //! those that are open would.
  bool over() const noexcept
  {
    if(!routing->parallel)
      return !lane->replaces(kind);
    bool replaced = false;
    bool before = true;
    for(const auto& l : grid->effect_lanes())
    {
      before &= l != lane;
      if(!l->gate.on() || !(l->gives >> kind & 1))
        continue;
      if(before)
        return true;
      replaced |= l->replaces(kind);
    }
    return !replaced;
  }

  void run(const ossia::token_request& tk, ossia::exec_state_facade e) noexcept override
  {
    using node = score::gfx::EffectLaneNode;
    const bool on = lane->gate.on();
    if(!on)
      set(node::Base, Effect, 0.f);
    else
    {
      const float level = lane->mix * lane->opening().level();
      const float base = baseLevel();
      if(over())
        set(base > 0.f ? node::Both : node::Lane, Over, level, base);
      else
        set(node::Lane, lane->replaces(kind) ? Effect : Alone, level);
    }
    gfx_exec_node::run(tk, e);
  }

  //! What is there is the input, at its level, for the first lane which is open while
  //! none that replaces it is.
  float baseLevel() const noexcept
  {
    bool first = true;
    bool before = true;
    for(const auto& l : grid->effect_lanes())
    {
      before &= l != lane;
      if(!l->gate.on() || !(l->gives >> kind & 1))
        continue;
      if(l->replaces(kind))
        return 1.f;
      first &= !before;
    }
    return first ? inputLevel(*routing) : 1.f;
  }

  const std::shared_ptr<ossia::effect_lane> lane;
  const std::shared_ptr<ossia::effect_grid_node> grid;
  const std::shared_ptr<ossia::effect_routing> routing;
  const int kind{};
};

//! After all the lanes: what goes through while all of them are closed is the input.
class dry_mix_node final : public layer_mix_node
{
public:
  dry_mix_node(
      GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> n, int kind,
      std::shared_ptr<ossia::effect_grid_node> g,
      std::shared_ptr<ossia::effect_routing> r)
      : layer_mix_node{ctx, std::move(n)}
      , grid{std::move(g)}
      , routing{std::move(r)}
      , kind{kind}
  {
  }
  std::string label() const noexcept override { return "effect_dry"; }

  void run(const ossia::token_request& tk, ossia::exec_state_facade e) noexcept override
  {
    using node = score::gfx::EffectLaneNode;
    const bool open = ossia::any_of(grid->effect_lanes(), [this](const auto& l) {
      return l->gate.on() && (l->gives >> kind & 1);
    });
    const float level = open ? 1.f : inputLevel(*routing);
    set(level > 0.f ? node::Lane : node::Nothing, Alone, level);
    gfx_exec_node::run(tk, e);
  }

  const std::shared_ptr<ossia::effect_grid_node> grid;
  const std::shared_ptr<ossia::effect_routing> routing;
  const int kind{};
};

Execution::OutputMix makeLayers(Process::PortType type, auto make)
{
  if(type == Process::PortType::Texture)
  {
    auto node = shaderNode(lane_shader, [](const auto&... args) {
      return std::make_unique<LaneTextureNode>(args...);
    });
    if(!node)
      return {};
    auto n = make(std::move(node));
    n->add_texture();
    const auto in = n->add_texture();
    n->amount = n->add_value_port();
    n->mode = n->add_value_port();
    n->under = n->add_value_port();
    const auto out = n->add_texture_out();
    return {std::move(n), in, out};
  }

  auto n = make(std::make_unique<score::gfx::EffectLaneNode>());
  n->add_geometry();
  const auto in = n->add_geometry();
  n->selection = n->add_value_port();
  const auto out = n->add_geometry_out();
  return {std::move(n), in, out};
}
}

opacity_node::opacity_node(
    GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> node, bool mixes)
    : id{ctx.ui->register_node(std::move(node))}
    , m_exec{ctx}
    , m_mixes{mixes}
{
}

opacity_node::~opacity_node()
{
  m_exec.ui->unregister_node(id);
}

void opacity_node::run(
    const ossia::nodes::forward_node& node, const ossia::token_request& t,
    ossia::exec_state_facade e, float opacity) noexcept
{
  const auto textures = node.inlet_of(ossia::texture_port::which);
  if(!textures || textures->sources.empty())
    return;
  m_exec.link(*textures, port_index{id, 0});

  if(m_mixes)
    for(const auto& other : m_above)
      if(const auto above = static_cast<const opacity_node*>(other.get()))
        m_exec.setEdgeIfDrawn(port_index{above->id, 0}, port_index{id, 2});

  const std::size_t inputs = m_mixes ? 3 : 2;
  auto msg = m_exec.allocateMessage(inputs);
  msg.node_id = id;
  msg.token.date = t.date;
  msg.token.parent_duration = t.parent_duration;
  msg.token.sample_rate = e.sampleRate();
  msg.input.resize(inputs);
  msg.input[1] = ossia::value{opacity};
  m_exec.ui->send_message(std::move(msg));
}

bool RenderedMixFactory::matches(Process::PortType type) const noexcept
{
  return type == Process::PortType::Texture || type == Process::PortType::Geometry;
}

Execution::OutputMix RenderedMixFactory::makePad(
    Process::PortType type, std::shared_ptr<ossia::rack_pad> pad,
    const Execution::Context& ctx) const
{
  auto& exec = ctx.doc.plugin<DocumentPlugin>().exec;
  if(type == Process::PortType::Texture)
  {
    auto node = shaderNode(opacity_shader, [](const auto&... args) {
      return std::make_unique<PadTextureNode>(args...);
    });
    if(!node)
      return {};
    auto n = std::make_shared<pad_mix_node>(exec, std::move(node), std::move(pad));
    const auto in = n->add_texture();
    n->state = n->add_value_port();
    const auto out = n->add_texture_out();
    return {std::move(n), in, out};
  }

  auto n = std::make_shared<pad_mix_node>(
      exec, std::make_unique<PadGeometryNode>(), std::move(pad));
  n->add_geometry();
  const auto in = n->add_geometry();
  n->state = n->add_value_port();
  const auto out = n->add_geometry_out();
  return {std::move(n), in, out};
}

Execution::OutputMix
RenderedMixFactory::makeMain(Process::PortType type, const Execution::Context& ctx) const
{
  if(type != Process::PortType::Geometry)
    return {};
  auto node = std::make_unique<score::gfx::EffectLaneNode>();
  node->selection = score::gfx::EffectLaneNode::Lane;
  auto n = std::make_shared<mix_node>(
      ctx.doc.plugin<DocumentPlugin>().exec, std::move(node));
  n->add_geometry();
  const auto in = n->add_geometry();
  n->add_value_port();
  const auto out = n->add_geometry_out();
  return {std::move(n), in, out};
}

Execution::OutputMix RenderedMixFactory::makeLane(
    Process::PortType type, std::shared_ptr<ossia::effect_lane> lane,
    std::shared_ptr<ossia::effect_grid_node> grid,
    std::shared_ptr<ossia::effect_routing> routing, const Execution::Context& ctx) const
{
  auto& exec = ctx.doc.plugin<DocumentPlugin>().exec;
  return makeLayers(type, [&](std::unique_ptr<score::gfx::Node> node) {
    return std::make_shared<lane_mix_node>(
        exec, std::move(node), int(Execution::portKind(type)), std::move(lane),
        std::move(grid), std::move(routing));
  });
}

Execution::OutputMix RenderedMixFactory::makeDry(
    Process::PortType type, std::shared_ptr<ossia::effect_grid_node> grid,
    std::shared_ptr<ossia::effect_routing> routing, const Execution::Context& ctx) const
{
  auto& exec = ctx.doc.plugin<DocumentPlugin>().exec;
  return makeLayers(type, [&](std::unique_ptr<score::gfx::Node> node) {
    return std::make_shared<dry_mix_node>(
        exec, std::move(node), int(Execution::portKind(type)), std::move(grid),
        std::move(routing));
  });
}

void RenderedMixFactory::show(Process::Outlet& outlet, const Execution::OutputMix& mix) const
{
  if(auto texture = qobject_cast<TextureOutlet*>(&outlet))
  {
    const auto node = dynamic_cast<const gfx_exec_node*>(mix.node.get());
    texture->nodeId = node ? node->id : score::gfx::invalid_node_index;
    texture->nodePort = node ? 0 : -1;
  }
}
}

namespace Gfx
{
std::shared_ptr<ossia::nodes::graphics_opacity> GfxExecutionAction::make_opacity(bool mixes)
{
  auto node = Nodal::shaderNode(
      mixes ? Nodal::mixed_opacity_shader : Nodal::opacity_shader,
      [](const auto&... args) {
    return std::make_unique<Nodal::ClipOpacityNode>(args...);
  });
  if(!node)
    return {};
  return std::make_shared<Nodal::opacity_node>(*this, std::move(node), mixes);
}
}
