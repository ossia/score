#pragma once
// Integer expressions of the raw pipeline shader formats: OUTPUTS WIDTH / HEIGHT,
// EXECUTION_MODEL COUNT, AUXILIARY sizes, VERTEX_COUNT / INSTANCE_COUNT.
//
// Nothing here creates or owns a GPU object: the evaluation reads the
// descriptor, the node's input ports, the textures currently bound to its input
// samplers and the byte sizes of its buffers.

#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <isf.hpp>

#include <ossia/detail/small_vector.hpp>

#include <score_plugin_gfx_export.h>

#include <QSize>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace score::gfx
{
//! The values expressions last gave, each with a hash of everything it was
//! evaluated from (rawPipelineExpressionKey). An expression is parsed and
//! compiled each time it is evaluated: with a cache it is evaluated again
//! only when something it can read has changed.
struct RawPipelineExpressionCache
{
  struct Entry
  {
    std::string expression;
    int fallback{};
    uint64_t key{};
    int value{};
  };
  ossia::small_vector<Entry, 8> entries;
  //! Where the next entry goes once `entries` is full.
  std::size_t next{0};
  static constexpr std::size_t maxEntries = 32;

  void clear() noexcept
  {
    entries.clear();
    next = 0;
  }
};

struct RawPipelineExpressionInputs
{
  const isf::descriptor& descriptor;

  //! The node's input ports, all of them.
  std::span<Port* const> inputs;

  //! Ports and sampler slots that come before those of descriptor.inputs[0]:
  //! {1, 0, 0} for a raw raster, whose port 0 is the Geometry input.
  port_counts firstPorts{};

  //! The node's input samplers, in the order of the canonical walker
  //! (walk_descriptor_inputs).
  std::span<const Sampler> inputSamplers;

  //! Byte size of the buffer currently bound under a name (INPUTS storage /
  //! uniform, AUXILIARY), 0 when none is. Feeds $COUNT_<name> and
  //! $BYTESIZE_<name>.
  std::function<int64_t(std::string_view)> bufferByteSize;

  //! Size of the node's outputs, when the expression may read it as
  //! $OUTPUT_WIDTH / $OUTPUT_HEIGHT (launch sizes); empty otherwise.
  QSize outputSize{};

  //! Size the render list draws at, read as $RENDER_WIDTH / $RENDER_HEIGHT:
  //! what the node's outputs are sized to when they declare nothing. An
  //! output declares a share of it to be drawn smaller. Empty: not known.
  QSize renderSize{};

  //! Prefix of the warning printed when an expression does not evaluate.
  const char* context = "RawRaster:";

  //! Where the values are kept between evaluations; null: every evaluation
  //! compiles its expression.
  RawPipelineExpressionCache* cache{};
};

//! A hash of what an expression can read through `in`: the sizes, the scalar
//! controls, the sizes of the input textures and, with `bufferSizes`, the byte
//! sizes of the buffers ($COUNT_ / $BYTESIZE_).
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t
rawPipelineExpressionKey(const RawPipelineExpressionInputs& in, bool bufferSizes);

//! The value of `expr`; `fallback` when it is empty or does not parse. A
//! literal integer gives max(1, value). An expression whose value is not a
//! usable dimension (NaN, below 1, past int) gives 1.
SCORE_PLUGIN_GFX_TEST_EXPORT
int resolveRawPipelineIntExpression(
    const RawPipelineExpressionInputs& in, const std::string& expr, int fallback);

//! The first OUTPUTS entry that declares both a width and a height above zero;
//! an empty size when none does.
SCORE_PLUGIN_GFX_TEST_EXPORT
QSize rawPipelineDeclaredOutputSize(const RawPipelineExpressionInputs& in);

//! Whether an OUTPUTS size expression reads $COUNT_ / $BYTESIZE_, and so has to
//! be evaluated again when a buffer changes size.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool rawPipelineOutputSizeReadsBufferSizes(const isf::descriptor& desc) noexcept;

//! EXECUTION_MODEL COUNT; 1 when it is not declared.
SCORE_PLUGIN_GFX_TEST_EXPORT
int rawPipelineManualInvocationCount(const RawPipelineExpressionInputs& in);

//! Launch size of MANUAL invocation @p i of a ray tracing pipeline:
//! EXECUTION_MODEL LAUNCH_SIZES[i] when declared, @p outputs otherwise. Each
//! side is at least 1. The expressions also read $OUTPUT_WIDTH and
//! $OUTPUT_HEIGHT.
SCORE_PLUGIN_GFX_TEST_EXPORT
QSize rawPipelineManualLaunchSize(
    const RawPipelineExpressionInputs& in, int i, QSize outputs);
}
