#include <Gfx/Graph/RawPipelineExpressions.hpp>

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/SSBO.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/math/math_expression.hpp>

#include <boost/algorithm/string/replace.hpp>

#include <QDebug>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace score::gfx
{
uint64_t
rawPipelineExpressionKey(const RawPipelineExpressionInputs& in, bool bufferSizes)
{
  uint64_t key = 0xcbf29ce484222325ull;
  const auto mix = [&key](uint64_t v) { key = (key ^ v) * 0x100000001b3ull; };
  const auto size = [&mix](QSize s) {
    mix(uint64_t(uint32_t(s.width())) << 32 | uint32_t(s.height()));
  };
  size(in.outputSize);
  size(in.renderSize);
  // The scalar controls, where the evaluator reads them: the ports of the
  // float and long inputs.
  walk_descriptor_inputs(
      in.descriptor, in.firstPorts,
      [&](const isf::input& inp, const port_counts& cur, const port_counts&) {
    if(!ossia::get_if<isf::float_input>(&inp.data)
       && !ossia::get_if<isf::long_input>(&inp.data))
      return;
    auto port = cur.inlets < (int)in.inputs.size() ? in.inputs[cur.inlets] : nullptr;
    if(!port || !port->value)
    {
      mix(0x9E3779B97F4A7C15ull);
      return;
    }
    uint32_t v;
    std::memcpy(&v, port->value, sizeof(v));
    mix(v);
  });
  for(const auto& sampler : in.inputSamplers)
  {
    if(QRhiTexture* tex = sampler.texture)
    {
      size(tex->pixelSize());
      mix(uint64_t(uint32_t(tex->depth())) << 32 | uint32_t(tex->arraySize()));
      mix(uint64_t(int(tex->flags())));
    }
    else
      mix(0);
  }
  if(bufferSizes && in.bufferByteSize)
  {
    for(const auto& inp : in.descriptor.inputs)
      if(ossia::get_if<isf::storage_input>(&inp.data)
         || ossia::get_if<isf::uniform_input>(&inp.data))
        mix(uint64_t(in.bufferByteSize(inp.name)));
    for(const auto& aux : in.descriptor.auxiliary)
      mix(uint64_t(in.bufferByteSize(aux.name)));
  }
  return key;
}

namespace
{
int evaluateRawPipelineIntExpression(
    const RawPipelineExpressionInputs& in, const std::string& expr, int fallback);
}

// Generic integer-expression evaluator, shared by EXECUTION_MODEL=MANUAL
// (COUNT) and OUTPUTS.WIDTH / HEIGHT, with a pure-integer fast path for the
// common literal case. The variable surface matches CSF dispatch expressions:
// $WIDTH / $HEIGHT / $DEPTH / $LAYERS of the first input image, unsuffixed and
// per-name, plus scalar input values as $<inputName>; '$' rewrites to 'var_'.
int resolveRawPipelineIntExpression(
    const RawPipelineExpressionInputs& in, const std::string& expr, int fallback)
{
  if(expr.empty())
    return fallback;

  // Pure-integer fast path — std::stoi would otherwise silently accept
  // "6 * $x" as 6 (ignoring the variable reference entirely).
  {
    std::size_t i = 0;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    const std::size_t first_digit = i;
    while(i < expr.size() && std::isdigit((unsigned char)expr[i]))
      ++i;
    const std::size_t last_digit = i;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    if(first_digit < last_digit && i == expr.size())
    {
      try
      {
        return std::max(1, std::stoi(expr));
      }
      catch(...)
      {
      }
    }
  }

  if(!in.cache)
    return evaluateRawPipelineIntExpression(in, expr, fallback);

  // The value this expression gave the last time, if what it reads is what
  // it read then.
  const bool readsBuffers = expr.find("$COUNT_") != std::string::npos
                            || expr.find("$BYTESIZE_") != std::string::npos;
  const uint64_t key = rawPipelineExpressionKey(in, readsBuffers);
  auto& cache = *in.cache;
  RawPipelineExpressionCache::Entry* entry{};
  for(auto& e : cache.entries)
    if(e.fallback == fallback && e.expression == expr)
    {
      entry = &e;
      break;
    }
  if(entry && entry->key == key)
    return entry->value;
  if(!entry)
  {
    if(cache.entries.size() < RawPipelineExpressionCache::maxEntries)
      entry = &cache.entries.emplace_back();
    else
      entry = &cache.entries[cache.next++ % cache.entries.size()];
    entry->expression = expr;
    entry->fallback = fallback;
  }
  entry->key = key;
  entry->value = evaluateRawPipelineIntExpression(in, expr, fallback);
  return entry->value;
}

namespace
{
int evaluateRawPipelineIntExpression(
    const RawPipelineExpressionInputs& in, const std::string& expr, int fallback)
{
  ossia::math_expression e;
  ossia::small_pod_vector<double, 16> data;
  // ossia::math_expression::add_constant stores a double& into `data`, so the
  // reserve must cover every emplace_back below: a realloc past capacity
  // dangles every previously registered reference. Upper bound: up to 4 doubles
  // per image input plus 4 one-time, 1 per scalar input, and 2 per INPUTS
  // storage/uniform and per top-level AUXILIARY. 6*inputs covers the inputs and
  // the fixed 16 absorbs the one-time set.
  const auto& desc = in.descriptor;
  data.reserve(16 + 6 * desc.inputs.size() + 2 * desc.auxiliary.size());

  auto register_size = [&](const std::string& name, QRhiTexture* tex,
                           bool& first) {
    QSize px = tex ? tex->pixelSize() : QSize{1280, 720};
    int depth = 1, layers = 1;
    if(tex)
    {
      if((int)(tex->flags() & QRhiTexture::ThreeDimensional))
        depth = std::max(1, tex->depth());
      if((int)(tex->flags() & QRhiTexture::TextureArray))
        layers = std::max(1, tex->arraySize());
    }
    if(px.width() <= 0)
      px.setWidth(1280);
    if(px.height() <= 0)
      px.setHeight(720);
    e.add_constant("var_WIDTH_" + name, data.emplace_back(px.width()));
    e.add_constant("var_HEIGHT_" + name, data.emplace_back(px.height()));
    e.add_constant("var_DEPTH_" + name, data.emplace_back(depth));
    e.add_constant("var_LAYERS_" + name, data.emplace_back(layers));
    if(first)
    {
      e.add_constant("var_WIDTH", data.emplace_back(px.width()));
      e.add_constant("var_HEIGHT", data.emplace_back(px.height()));
      e.add_constant("var_DEPTH", data.emplace_back(depth));
      e.add_constant("var_LAYERS", data.emplace_back(layers));
      first = false;
    }
  };

  // Walk the descriptor's image-style inputs in declared order so the
  // first one supplies the unsuffixed $WIDTH / $HEIGHT family, matching
  // CSF's `registerCommonExpressionVariables` semantics. Scalar inputs mirror
  // the $<inputName> surface from their live port values. Ports and sampler
  // slots are not one per input: the node's leading ports (the Geometry input
  // of a raw raster) come first, and an input may own none or several, so both
  // come from the canonical walker.
  if(in.outputSize.isValid())
  {
    e.add_constant("var_OUTPUT_WIDTH", data.emplace_back(in.outputSize.width()));
    e.add_constant("var_OUTPUT_HEIGHT", data.emplace_back(in.outputSize.height()));
  }

  if(in.renderSize.isValid())
  {
    e.add_constant("var_RENDER_WIDTH", data.emplace_back(in.renderSize.width()));
    e.add_constant("var_RENDER_HEIGHT", data.emplace_back(in.renderSize.height()));
  }

  bool first_image = true;
  walk_descriptor_inputs(
      desc, in.firstPorts,
      [&](const isf::input& inp, const port_counts& cur, const port_counts&) {
    if(ossia::get_if<isf::texture_input>(&inp.data)
       || ossia::get_if<isf::image_input>(&inp.data))
    {
      QRhiTexture* t = nullptr;
      if(cur.samplers < (int)in.inputSamplers.size())
        t = in.inputSamplers[cur.samplers].texture;
      register_size(inp.name, t, first_image);
      return;
    }
    auto port = cur.inlets < (int)in.inputs.size() ? in.inputs[cur.inlets] : nullptr;
    if(!port || !port->value)
      return;
    if(ossia::get_if<isf::float_input>(&inp.data))
      e.add_constant("var_" + inp.name, data.emplace_back(*(float*)port->value));
    else if(ossia::get_if<isf::long_input>(&inp.data))
      e.add_constant("var_" + inp.name, data.emplace_back(*(int*)port->value));
  });

  // Register $COUNT_<bufferName> / $BYTESIZE_<bufferName> for every SSBO and UBO
  // the pipeline binds. Same semantics as CSF: COUNT is the flexible array's
  // element count, or 1 for UBOs and fixed-layout SSBOs; BYTESIZE is the raw
  // byte size. Lets OUTPUTS.WIDTH / HEIGHT and MANUAL-count expressions size
  // themselves against upstream buffer extents by name.
  //
  // Live sizes come from the node (in.bufferByteSize), layout from the
  // descriptor, cross-referenced by name.
  {
    ossia::hash_set<std::string> registered;

    // The live byte size for a given buffer name; 0 if the binding isn't yet
    // live (first frame, unbound edge, etc.): count then resolves to 1, which
    // is the zero-copy-safe default.
    auto find_aux_size = [&](const std::string& name) -> int64_t {
      return in.bufferByteSize ? in.bufferByteSize(name) : 0;
    };

    // Register a buffer whose storage-side layout is available. SSBOs
    // use the layout to derive element stride (fixed part + flexible-
    // array element), UBOs skip the layout lookup since they're always
    // one struct instance with $COUNT = 1.
    auto register_ssbo
        = [&](const std::string& name, int64_t byte_size,
              std::span<const isf::storage_input::layout_field> layout) {
      if(name.empty() || registered.contains(name))
        return;
      int64_t element_count = 1;
      const int64_t fixed_part
          = score::gfx::calculateStorageBufferSize(layout, 0, desc);
      const int64_t with_one
          = score::gfx::calculateStorageBufferSize(layout, 1, desc);
      const int64_t stride = with_one - fixed_part;
      if(stride > 0 && byte_size > fixed_part)
        element_count = (byte_size - fixed_part) / stride;
      if(element_count < 1)
        element_count = 1;
      e.add_constant(
          "var_COUNT_" + name, data.emplace_back((double)element_count));
      e.add_constant(
          "var_BYTESIZE_" + name, data.emplace_back((double)byte_size));
      registered.insert(name);
    };

    auto register_ubo
        = [&](const std::string& name, int64_t byte_size) {
      if(name.empty() || registered.contains(name))
        return;
      e.add_constant("var_COUNT_" + name, data.emplace_back(1.0));
      e.add_constant(
          "var_BYTESIZE_" + name, data.emplace_back((double)byte_size));
      registered.insert(name);
    };

    // INPUTS storage_input / uniform_input
    for(const auto& inp : desc.inputs)
    {
      if(auto* s = ossia::get_if<isf::storage_input>(&inp.data))
        register_ssbo(inp.name, find_aux_size(inp.name), s->layout);
      else if(ossia::get_if<isf::uniform_input>(&inp.data))
        register_ubo(inp.name, find_aux_size(inp.name));
    }

    // Top-level AUXILIARY entries (declared at descriptor root).
    for(const auto& aux : desc.auxiliary)
    {
      if(aux.is_uniform)
        register_ubo(aux.name, find_aux_size(aux.name));
      else
        register_ssbo(aux.name, find_aux_size(aux.name), aux.layout);
    }
  }

  std::string eval_expr = expr;
  boost::algorithm::replace_all(eval_expr, "$", "var_");
  e.register_symbol_table();
  if(e.set_expression(eval_expr))
    if(const double v = e.value(); is_texture_dimension(v))
      return int(v);
    else
      return 1;

  qWarning() << in.context << "integer expression failed:"
             << e.error().c_str() << eval_expr.c_str();
  return fallback;
}
}

QSize rawPipelineDeclaredOutputSize(const RawPipelineExpressionInputs& in)
{
  // First non-zero explicit WIDTH/HEIGHT wins. Depth outputs participate
  // too: shadow_cascades.frag (depth-only, no colour outputs at all)
  // declares the shadow-map resolution on its depth output, and we want
  // that to drive the RT size rather than falling through to renderSize.
  for(const auto& out : in.descriptor.outputs)
  {
    const int w = out.width_expression.empty()
                      ? out.width
                      : resolveRawPipelineIntExpression(in, out.width_expression, 0);
    const int h = out.height_expression.empty()
                      ? out.height
                      : resolveRawPipelineIntExpression(in, out.height_expression, 0);
    if(w > 0 && h > 0)
      return QSize(w, h);
  }
  return {};
}

bool rawPipelineOutputSizeReadsBufferSizes(const isf::descriptor& desc) noexcept
{
  auto reads = [](const std::string& e) {
    return e.find("$COUNT_") != std::string::npos
           || e.find("$BYTESIZE_") != std::string::npos;
  };
  return std::any_of(
      desc.outputs.begin(), desc.outputs.end(),
      [&](const auto& o) { return reads(o.width_expression) || reads(o.height_expression); });
}

int rawPipelineManualInvocationCount(const RawPipelineExpressionInputs& in)
{
  return resolveRawPipelineIntExpression(
      in, in.descriptor.execution_model.count_expression, 1);
}

QSize rawPipelineManualLaunchSize(
    const RawPipelineExpressionInputs& in, int i, QSize outputs)
{
  const auto& sizes = in.descriptor.execution_model.launch_sizes;
  if(!ossia::valid_index(i, sizes))
    return outputs;
  const auto& [w, h] = sizes[i];
  if(w.empty() || h.empty())
    return outputs;
  RawPipelineExpressionInputs with_outputs = in;
  with_outputs.outputSize = outputs;
  return QSize{
      std::max(1, resolveRawPipelineIntExpression(with_outputs, w, outputs.width())),
      std::max(1, resolveRawPipelineIntExpression(with_outputs, h, outputs.height()))};
}
}
