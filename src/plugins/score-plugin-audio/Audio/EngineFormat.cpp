#include "EngineFormat.hpp"

#include <Audio/Settings/Model.hpp>

#include <algorithm>

namespace Audio
{
EngineFormat engineFormat(const score::ApplicationContext& ctx)
{
  EngineFormat f;
  auto& set = ctx.settings<Audio::Settings::Model>();
  if(const int rate = set.getRate(); rate > 0)
    f.rate = rate;
  if(const int bs = set.getBufferSize(); bs > 0)
    f.buffer_size = bs;
  f.max_block = std::max(8192, 4 * f.buffer_size);
  return f;
}
}
