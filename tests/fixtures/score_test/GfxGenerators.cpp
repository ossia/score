#include <score_test/GfxGenerators.hpp>

namespace Catch::Generators
{
template class IteratorGenerator<score::gfx::GraphicsApi>;
template class Generators<score::gfx::GraphicsApi>;
template GeneratorWrapper<score::gfx::GraphicsApi> from_range(
    std::vector<score::gfx::GraphicsApi>::const_iterator,
    std::vector<score::gfx::GraphicsApi>::const_iterator);
template Generators<score::gfx::GraphicsApi>
makeGenerators(GeneratorWrapper<score::gfx::GraphicsApi>&&);
}
