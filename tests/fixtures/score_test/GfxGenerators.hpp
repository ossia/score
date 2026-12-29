#pragma once

#include <score_test/Gfx.hpp>

#include <catch2/generators/catch_generators_range.hpp>

// GENERATE(from_range(platform_backends())) recurs throughout the GPU suite.
// Keep the per-test lambda and tracker local but emit the common range and
// generator machinery just once, in the archive linked by this PCH's users.
namespace Catch::Generators
{
extern template class IteratorGenerator<score::gfx::GraphicsApi>;
extern template class Generators<score::gfx::GraphicsApi>;
extern template GeneratorWrapper<score::gfx::GraphicsApi> from_range(
    std::vector<score::gfx::GraphicsApi>::const_iterator,
    std::vector<score::gfx::GraphicsApi>::const_iterator);
extern template Generators<score::gfx::GraphicsApi>
makeGenerators(GeneratorWrapper<score::gfx::GraphicsApi>&&);
}
